/* Fields of a schema in a payload (plan A5 §4.5): FieldLayout, BlockWriter::fields and
 * BlockReader::fields, and the mapping of a file's schema onto a layout's, kept for a load.
 * The litestl side is lib/field_map/'s. */
#include "coredcc/lib/field_layout.h"

#include "coredcc/base/text.h"
#include "coredcc/lib/field_map.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/payload_migrate.h"
#include "coredcc/props/pointer_walk.h"
#include "coredcc/lib/unread_access.h"

#include <map>
#include <memory>
#include <string>
#include <utility>

namespace coredcc {

using litestl::util::Vector;

/* ---- FieldLayout ---- */

Result<FieldLayout>
FieldLayout::make(const Runtime &rt, std::string_view typeName, Vector<PropertyDef> defs)
{
  return make(rt, typeName, std::move(defs), {});
}

Result<FieldLayout> FieldLayout::make(const Runtime &rt,
                                      std::string_view typeName,
                                      Vector<PropertyDef> defs,
                                      std::span<const PropValue> data,
                                      const NameTable *names)
{
  const auto twice = [](const PropertyDef &def) {
    return Status::error(
        StatusCode::InvalidArgument,
        ("FieldLayout: two defs called '" + std::string(def.apiName().c_str()) + "'").c_str());
  };
  const bool indexed = int(defs.size()) >= kIndexFrom;
  for (int i = 0; i < int(defs.size()); i++) {
    const std::string name = defs[i].apiName().c_str();
    if (defs[i].kind() == PropKind::Collection) {
      return Status::error(StatusCode::InvalidArgument,
                           ("FieldLayout: '" + name + "' is a Collection, which a bag can't hold")
                               .c_str());
    }
    if (Status s = defs[i].validate(); !s.ok()) {
      return Status::error(StatusCode::InvalidArgument,
                           ("FieldLayout: '" + name + "': " + s.message()).c_str());
    }
    for (int k = 0; !indexed && k < i; k++) {
      if (defs[k].apiName() == defs[i].apiName()) {
        return twice(defs[i]);
      }
    }
  }
  FieldLayout l;
  l.rt_ = &rt;
  l.typeName_ = lsString(typeName);
  l.defs_ = std::move(defs);
  if (indexed) {
    if (const int dup = l.makeIndex(); dup >= 0) {
      return twice(l.defs_[dup]); /* a large layout finds them by its index */
    }
  }
  CDCC_TRY(detail::buildLayout(rt,
                               typeName,
                               std::span<const PropertyDef>(l.defs_.data(), l.defs_.size()),
                               data,
                               names,
                               l.schema_,
                               l.pointer_));
  return l;
}

int FieldLayout::indexOf(std::string_view name) const
{
  if (index_) {
    const int at = indexed(name);
    return at >= 0 && name == defs_[at].apiName().c_str() ? at : -1;
  }
  for (int i = 0; i < int(defs_.size()); i++) {
    if (name == defs_[i].apiName().c_str()) {
      return i;
    }
  }
  return -1;
}

/* ---- the mapping, kept for a load ---- */

namespace detail {

/* Plans by the two schemas, each held while it is a key, and the layout's former names
 * (copies of a layout share its schema, not its aliases). Lives while a load's
 * LibraryFiller::Scope is open (Library::fieldMatches_); nothing static keeps one. */
struct FieldMatches {
  struct Entry {
    SchemaPtr file, layout;
    bool same = false;
    bool ok = true;
    bool clean = true; /* no NUL in a name (cleanNames) */
    Vector<FieldPlan> plans;
    std::string aliases; /* the layout's former names, by content (aliasKey) */
  };
  /* By the two schemas, which the entries hold, so their addresses aren't reused; one
   * entry per set of former names, since layouts of one schema may differ in those. */
  std::map<std::pair<const void *, const void *>, Vector<Entry>> byPair;
  /* BlockReader::loadCache's, by the client's key. */
  std::map<const void *, std::shared_ptr<void>> clients;

  static std::string aliasKey(const FieldLayout &layout)
  {
    std::string k;
    for (const FieldLayout::Alias &a : layout.aliases()) {
      k.append(a.field.c_str()).push_back('\0'); /* neither name holds a NUL */
      k.append(a.formerly.c_str()).push_back('\0');
    }
    return k;
  }

  /* The library's, while it loads; null otherwise. */
  static FieldMatches *of(Library &lib)
  {
    if (!lib.loading_) {
      return nullptr;
    }
    if (!lib.fieldMatches_) {
      lib.fieldMatches_ = std::make_shared<FieldMatches>();
    }
    return lib.fieldMatches_.get();
  }

  static void plan(Entry &e, const FieldLayout &layout)
  {
    e.same = sameSchema(e.file, e.layout);
    e.clean = e.same || cleanNames(*e.file);
    e.ok = e.same || planFields(*e.file, layout, e.plans);
  }
};

} // namespace detail

namespace {

using detail::FieldPlan;

/* ---- what a write reads from ---- */

bool dynamicEnum(const PropertyDef &def)
{
  return (def.kind() == PropKind::Enum || def.kind() == PropKind::Flags) &&
         (def.isDynamic() || def.hasItemsAtRunTime());
}

/* A bag and its refs as a view: what BlockWriter::bag writes, but values as they are. */
class BagView final : public FieldView {
public:
  BagView(const PropertyBag &bag, const BagRefs &refs) : bag_(bag), refs_(refs)
  {
  }
  int count() const override
  {
    return bag_.size();
  }
  bool isSet(int i) const override
  {
    return refs_.isSet(bag_, i);
  }
  PropValue stored(int i) const override
  {
    const PropertyDef &def = bag_.def(i);
    if (def.holdsPointer()) {
      return refs_.value(bag_, i);
    }
    return dynamicEnum(def) ? storedValue(bag_.resolvedDef(i), bag_.value(i)) : bag_.value(i);
  }
  std::span<const RefCell> cells(int i) const override
  {
    cells_.clear();
    const PropertyDef &def = bag_.def(i);
    if (!def.holdsPointer()) {
      return {};
    }
    const PropValue v = refs_.value(bag_, i);
    if (def.kind() == PropKind::Pointer) {
      const StableRef *ref = v.tryPointer();
      const RefCell *cell = refs_.find(def.apiName().c_str());
      if (ref && ref->owner.kind == OwnerKey::Kind::Block && cell) {
        cells_.append(*cell);
      }
    } else {
      visitPointers(v, [&](const StableRef &ref) {
        if (ref.owner.kind == OwnerKey::Kind::Block) {
          RefCell cell(refs_.kind());
          cell.target = ref.owner.block;
          cells_.append(cell);
        }
        return true;
      });
    }
    return {cells_.data(), cells_.size()};
  }
  bool set(int, const PropValue &) override
  {
    return false; /* reads go through BagTarget */
  }
  void unset(int) override
  {
  }

private:
  const PropertyBag &bag_;
  const BagRefs &refs_;
  mutable Vector<RefCell> cells_;
};

/* ---- what a read sets into ---- */

struct BagTarget final : BlockReader::FieldTarget {
  const Runtime &rt;
  const FieldLayout &layout;
  PropertyBag &bag;
  BagRefs &refs;
  BagTarget(const Runtime &r, const FieldLayout &l, PropertyBag &b, BagRefs &f)
      : rt(r), layout(l), bag(b), refs(f)
  {
  }
  int indexOf(std::string_view name) const override
  {
    return layout.takerOf(name); /* the bag holds the layout's defs in order */
  }
  bool take(int at, const PropValue &value) override
  {
    return detail::setExactly(rt, bag, refs, at, value);
  }
};

struct ViewTarget final : BlockReader::FieldTarget {
  const Runtime &rt;
  const FieldLayout &layout;
  FieldView &view;
  ViewTarget(const Runtime &r, const FieldLayout &l, FieldView &v) : rt(r), layout(l), view(v)
  {
  }
  int indexOf(std::string_view name) const override
  {
    return layout.takerOf(name);
  }
  bool take(int at, const PropValue &value) override
  {
    if (view.takesStored(at)) {
      return view.set(at, value);
    }
    const PropertyDef &def = layout.def(at);
    std::unique_ptr<PropertyDef> resolved; /* a def is 680 bytes: off the stack */
    if (def.isDynamic()) {
      resolved = std::make_unique<PropertyDef>(def.resolved(view.owner()));
    }
    Result<PropValue> v = coerce(rt, resolved ? *resolved : def, value);
    if (!v.ok() && value.isUndefined() && def.kind() == PropKind::Pointer) {
      view.unset(at); /* a required pointer set to null, or nulled by a save: not set */
      return true;
    }
    return v.ok() && detail::keptValue(value, *v) && view.set(at, *v);
  }
};

/* The record's bytes go straight into the payload's writer. */
class BytesSink final : public litestl::io::RecordSink {
public:
  explicit BytesSink(BytesWriter &out) : out_(out)
  {
  }
  bool write(const uint8_t *data, size_t size) override
  {
    out_.raw(std::span<const uint8_t>(data, size));
    return out_.status().ok();
  }

private:
  BytesWriter &out_;
};

Status internal(const std::string &why)
{
  return Status::error(StatusCode::Internal, why.c_str());
}

/* Whether the bag holds the layout's defs in its order. */
Status checkBag(const FieldLayout &layout, const PropertyBag &bag, const char *what)
{
  bool same = bag.size() == layout.size();
  for (int i = 0; same && i < bag.size(); i++) {
    same = bag.def(i).apiName() == layout.def(i).apiName();
  }
  return same ? Status()
              : internal(std::string(what) + ": the bag doesn't hold the layout's defs, in order");
}

Status checkLayout(const FieldLayout &layout, const Runtime &rt, const char *what)
{
  if (!layout.valid()) {
    return internal(std::string(what) + ": an empty layout");
  }
  if (!layout.status().ok()) {
    return internal(std::string(what) + ": " + layout.status().message());
  }
  return layout.runtime() == &rt ? Status()
                                 : internal(std::string(what) + ": a layout of another Runtime");
}

} // namespace

/* ---- BlockWriter ---- */

void BlockWriter::fields(const FieldLayout &layout,
                         const PropertyBag &bag,
                         const BagRefs &refs,
                         const UnreadFields &unreadFields)
{
  const std::span<const BlockEntry> unread = detail::UnreadAccess::view(unreadFields);
  if (Status s = checkBag(layout, bag, "fields"); !s.ok()) {
    bytes_.fail(std::move(s));
    return;
  }
  for (int i = 0; i < bag.size(); i++) {
    const PropertyDef &def = bag.def(i);
    if (def.kind() != PropKind::Pointer && def.holdsPointer() && refs.isSet(bag, i) &&
        !refs.inStep(bag, i))
    {
      bytes_.fail(internal(std::string("a bag's '") + def.apiName().c_str() +
                           "' holds pointers that its BagRefs has no cells for: it was set "
                           "without it"));
      return;
    }
  }
  const BagView view(bag, refs);
  writeFields(layout, view, &bag, unread);
}

void BlockWriter::fields(const FieldLayout &layout,
                         const FieldView &view,
                         const UnreadFields &unread)
{
  writeFields(layout, view, nullptr, detail::UnreadAccess::view(unread));
}

void BlockWriter::writeFields(const FieldLayout &layout,
                              const FieldView &view,
                              const PropertyBag *,
                              std::span<const BlockEntry> unread)
{
  if (!bytes_.status().ok()) {
    return;
  }
  if (fieldsBytes_ >= 0 || bytes_.data().size() > 0 || refs_.size() > 0 || schema_) {
    bytes_.fail(internal("fields: a payload of fields holds nothing else, and fields comes once"));
    return;
  }
  Status s = checkLayout(layout, lib_.runtime(), "fields");
  if (s.ok()) {
    s = detail::checkMigrators(lib_.runtime(), subjectKind_, subjectType_, subjectVersion_, layout);
  }
  if (s.ok() && view.count() != layout.size()) {
    s = internal("fields: the view's count isn't the layout's");
  }
  Result<SchemaPtr> schema =
      unread.empty() ? Result<SchemaPtr>(layout.schema()) : detail::schemaWithUnread(layout, unread);
  if (s.ok() && !schema.ok()) {
    s = schema.status();
  }
  if (!s.ok()) {
    bytes_.fail(std::move(s));
    return;
  }
  BytesSink sink(bytes_);
  /* Writing only looks names up, so a const Library's table is safe here. */
  detail::FieldWrite c{
      lib_.runtime(), &const_cast<Library &>(lib_).fileNames(), refs_, Status()};
  if (!detail::writeRecord(c, layout, *schema, view, unread, sink)) {
    bytes_.fail(c.status);
    return;
  }
  schema_ = std::move(*schema);
  fieldsBytes_ = int64_t(bytes_.data().size());
  fieldsRows_ = int64_t(refs_.size());
}

/* ---- BlockReader ---- */

std::shared_ptr<void> *BlockReader::loadCache(const void *key)
{
  detail::FieldMatches *cache = detail::FieldMatches::of(lib_);
  return cache ? &cache->clients[key] : nullptr;
}

void BlockReader::fields(const FieldLayout &layout,
                         PropertyBag &bag,
                         BagRefs &refs,
                         UnreadFields &unread)
{
  if (Status s = checkBag(layout, bag, "fields"); !s.ok()) {
    bytes_.fail(std::move(s));
    return;
  }
  BagTarget target(lib_.runtime(), layout, bag, refs);
  readFields(layout, target, detail::UnreadAccess::entries(unread));
}

void BlockReader::fields(const FieldLayout &layout, FieldView &view, UnreadFields &unread)
{
  if (view.count() != layout.size()) {
    bytes_.fail(internal("fields: the view's count isn't the layout's"));
    return;
  }
  ViewTarget target(lib_.runtime(), layout, view);
  readFields(layout, target, detail::UnreadAccess::entries(unread));
}

/* An entry of tag kKeptFieldTag whose bytes are a kept field (a u32 length, a one-field
 * type, the field's value; its refs the field's Refs): read as a one-field record, so a
 * def of its name takes it, and readRecord keeps it as the same field if none does. False
 * when the bytes aren't one, and the caller keeps the entry as it is. */
bool BlockReader::readKeptEntry(const FieldLayout &layout,
                                FieldTarget &target,
                                const BlockEntry &e,
                                Vector<BlockEntry> &unread)
{
  if (e.unknownTag != kKeptFieldTag || e.raw.size() < 4) {
    return false;
  }
  const uint8_t *raw = e.raw.data();
  const uint32_t n = uint32_t(raw[0]) | uint32_t(raw[1]) << 8 | uint32_t(raw[2]) << 16 |
                     uint32_t(raw[3]) << 24;
  if (n > uint64_t(e.raw.size()) - 4) {
    return false;
  }
  Result<SchemaPtr> schema = PayloadSchema::read(std::span<const uint8_t>(raw + 4, n));
  Vector<FieldPlan> plans;
  if (!schema.ok() || !*schema || (*schema)->type().fieldCount() != 1 ||
      !detail::cleanNames(**schema) || !detail::planFields(**schema, layout, plans) ||
      !charge(uint64_t(e.raw.size())))
  {
    return false;
  }
  Vector<uint8_t> record; /* one field, present, then its value */
  record.append(1);
  for (size_t i = 4 + n; i < size_t(e.raw.size()); i++) {
    record.append(raw[i]);
  }
  detail::FieldRead c{
      lib_.runtime(),
      &lib_.fileNames(),
      std::span<const RefCell>(e.refs.data(), e.refs.size()),
      [this](uint64_t k) { return charge(k); },
      [this](BlockEntry &x, uint8_t tag, std::span<const uint8_t> body) {
        return readEntryBody(x, tag, body);
      },
      [this, &target](BlockEntry &x, uint8_t tag) { return offer(target, x, tag); },
      Status()};
  Vector<BlockEntry> kept;
  if (!detail::readRecord(c, layout, **schema, &plans,
                          std::span<const uint8_t>(record.data(), record.size()), target, kept))
  {
    return false;
  }
  for (BlockEntry &k : kept) {
    unread.append(std::move(k));
  }
  return true;
}

void BlockReader::readEntriesIntoFields(const FieldLayout &layout,
                                        FieldTarget &target,
                                        Vector<BlockEntry> &unread)
{
  const uint32_t n = entryCount();
  for (uint32_t i = 0; i < n; i++) {
    BlockEntry e;
    Body body;
    if (!readEntry(e, body)) {
      return;
    }
    if (!readKeptEntry(layout, target, e, unread) && !offer(target, e, body.tag) &&
        !keepAside(e, body, unread))
    {
      return;
    }
  }
}

void BlockReader::readFields(const FieldLayout &layout,
                             FieldTarget &target,
                             Vector<BlockEntry> &unread)
{
  if (afterFields("fields")) {
    return;
  }
  fieldsRead_ = true;
  if (bytes_.remaining() != payload_.bytes.size()) {
    bytes_.fail(StatusCode::Internal, "fields: called after something else read the payload");
    return;
  }
  if (Status s = checkLayout(layout, lib_.runtime(), "fields"); !s.ok()) {
    bytes_.fail(std::move(s));
    return;
  }
  if (!bytes_.ok()) {
    return;
  }
  detail::MigrationChain chain; /* lib/payload_migrate.cc */
  if (!chainOf(layout, chain)) {
    return;
  }
  const bool migrate = chain.steps.size() > 0;
  if (!payload_.schema) {
    /* A payload from before the provider's move. */
    if (migrate) {
      migrateEntries(chain, target, unread);
    } else {
      readEntriesIntoFields(layout, target, unread);
    }
    return;
  }
  const auto failPlan = [this](bool clean) {
    if (clean) {
      bytes_.fail(StatusCode::OutOfRange, "fields: out of memory matching a schema");
    } else {
      bytes_.fail(StatusCode::InvalidArgument, "fields: a schema with a NUL in a name");
    }
  };
  /* The layout's own schema reads by index; any other through matchFields. */
  const Vector<FieldPlan> *plans = nullptr;
  Vector<FieldPlan> local;
  if (payload_.schema != layout.schema()) {
    if (detail::FieldMatches *cache = detail::FieldMatches::of(lib_)) {
      Vector<detail::FieldMatches::Entry> &of =
          cache->byPair[{payload_.schema.get(), layout.schema().get()}];
      const std::string aliases = detail::FieldMatches::aliasKey(layout);
      detail::FieldMatches::Entry *at = nullptr;
      for (detail::FieldMatches::Entry &e : of) {
        at = e.aliases == aliases ? &e : at;
      }
      if (!at) {
        detail::FieldMatches::Entry e;
        e.file = payload_.schema;
        e.layout = layout.schema();
        e.aliases = aliases;
        detail::FieldMatches::plan(e, layout);
        of.append(std::move(e));
        at = &of[int(of.size()) - 1];
      }
      if (!at->ok || !at->clean) {
        failPlan(at->clean);
        return;
      }
      plans = at->same ? nullptr : &at->plans;
    } else if (!sameSchema(payload_.schema, layout.schema())) {
      const bool clean = detail::cleanNames(*payload_.schema);
      if (!clean || !detail::planFields(*payload_.schema, layout, local)) {
        failPlan(clean);
        return;
      }
      plans = &local;
    }
  }
  detail::FieldRead c{
      lib_.runtime(),
      &lib_.fileNames(),
      std::span<const RefCell>(payload_.refs.data(), payload_.refs.size()),
      [this](uint64_t n) { return charge(n); },
      [this](BlockEntry &e, uint8_t tag, std::span<const uint8_t> raw) {
        return readEntryBody(e, tag, raw);
      },
      [this, &target](BlockEntry &e, uint8_t tag) { return offer(target, e, tag); },
      Status()};
  if (migrate) {
    migrateRecord(chain, c, layout, plans, target, unread);
    return;
  }
  const std::span<const uint8_t> bytes(payload_.bytes.data(), payload_.bytes.size());
  if (!detail::readRecord(c, layout, *payload_.schema, plans, bytes, target, unread)) {
    bytes_.fail(c.status);
    return;
  }
  bytes_.raw(bytes_.remaining()); /* all of it was the record */
}

} // namespace coredcc
