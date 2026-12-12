/* Fields of a schema in a payload (plan A5 §4.5): FieldLayout, BlockWriter::fields and
 * BlockReader::fields, and the mapping of a file's schema onto a layout's, kept for a load.
 * The litestl side is lib/field_map/'s. */
#include "coredcc/lib/field_layout.h"

#include "coredcc/base/text.h"
#include "coredcc/lib/field_map.h"
#include "coredcc/lib/field_map/common.h"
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

/* Plans by the two schemas, and the layout's former names (copies of a layout share its
 * schema, not its aliases). A load's (Library::fieldMatches_) holds its schemas while it
 * lasts, so their addresses aren't reused; the Library's other one (idleMatches_), for
 * reads outside a load (an undo, a copy), holds them by weak pointers, takes an entry whose
 * schema has gone for a stale one, and drops such entries as it grows. */
struct FieldMatches {
  struct Entry {
    SchemaPtr file, layout;
    std::weak_ptr<const PayloadSchema> weakFile, weakLayout;
    bool planned = false;
    bool same = false;
    bool ok = true;
    bool clean = true; /* no NUL in a name (cleanNames) */
    Vector<FieldPlan> plans;
    std::string aliases; /* the layout's former names, by content (aliasKey) */
    /* tailIsLayout's answer for the file's fields past the layout's count: -2 unknown. */
    int tail = -2;
    /* Per field of the file, its type kept alone (FieldRead::keptTypes). */
    Vector<Vector<uint8_t>> keptTypes;
    /* FieldView::byPosition's plans, once `tail` says the file ends in the layout. */
    Vector<FieldPlan> positional;
    /* By name for a view that reads by position: `plans` with FieldView::lastOfName's
     * earlier fields kept whole. -1 not made yet, 0 the same as `plans`, 1 made. */
    int8_t lastMade = -1;
    Vector<FieldPlan> lastOnly;
  };
  /* One entry per set of former names, since layouts of one schema may differ in those. */
  std::map<std::pair<const void *, const void *>, Vector<Entry>> byPair;
  size_t sweepAt = 64;
  /* Schemas written for kept fields and a layout, by the layout's schema and the fields'
   * types: objects whose kept fields are alike write one schema, which reads of their
   * payloads then share (idleMatches_'s only). An entry goes with its schema's last
   * holder (written's deleter), so the keys take no memory past the schemas' lives. */
  struct Interned {
    std::weak_ptr<const PayloadSchema> schema, layout;
  };
  std::map<std::string, Interned> interned;
  /* While loading: what BlockReader::chargeOnce has charged this load, held. */
  std::map<std::pair<const void *, const void *>, std::shared_ptr<const void>> chargedOnce;

  /* The schema of `unread`, each a kept field, followed by `layout`'s. */
  static Result<SchemaPtr> written(Library &lib,
                                   const FieldLayout &layout,
                                   std::span<const BlockEntry> unread)
  {
    std::string key;
    const void *ls = layout.schema().get();
    key.append(reinterpret_cast<const char *>(&ls), sizeof(ls));
    for (const BlockEntry &e : unread) {
      std::span<const uint8_t> type, value;
      if (!fmap::isKeptField(e) ||
          !fmap::splitKept(std::span<const uint8_t>(e.raw.data(), e.raw.size()), type, value))
      {
        return schemaWithUnread(layout, unread);
      }
      const uint32_t n = uint32_t(type.size());
      key.append(reinterpret_cast<const char *>(&n), sizeof(n));
      key.append(reinterpret_cast<const char *>(type.data()), type.size());
    }
    if (!lib.idleMatches_) {
      lib.idleMatches_ = std::make_shared<FieldMatches>();
    }
    FieldMatches &m = *lib.idleMatches_;
    const auto [at, fresh] = m.interned.try_emplace(std::move(key));
    if (!fresh) {
      /* Its schema is alive (its deleter drops the entry); its layout may have gone, and
       * an address of the key with it: then this one isn't interned. */
      SchemaPtr found = at->second.schema.lock();
      return found && !at->second.layout.expired() ? Result<SchemaPtr>(std::move(found))
                                                   : schemaWithUnread(layout, unread);
    }
    Result<SchemaPtr> made = schemaWithUnread(layout, unread);
    if (!made.ok()) {
      m.interned.erase(at);
      return made;
    }
    /* The schema, with a deleter that drops its entry. It runs on the Library's thread,
     * where every holder (UnreadFields, payloads, snapshots, a save) lives; the evaluator's
     * threads never hold payloads. A holder on another thread would need a lock here. */
    const std::weak_ptr<FieldMatches> owner = lib.idleMatches_;
    SchemaPtr inner = std::move(made).value();
    const PayloadSchema *raw = inner.get();
    SchemaPtr out(raw, [inner = std::move(inner), owner, at](const PayloadSchema *) mutable {
      if (const std::shared_ptr<FieldMatches> live = owner.lock()) {
        live->interned.erase(at);
      }
      inner.reset();
    });
    at->second.schema = out;
    at->second.layout = layout.schema();
    return out;
  }

  /* What BlockReader::chargeOnce charged a load (by its budget, a LibraryFiller's): whether
   * `key` is (charged), and marking it so (markCharged), held until the filler goes
   * (forgetLoadCharges). */
  static bool charged(const Library &lib, const void *load, const void *key)
  {
    return lib.loading_ && lib.fieldMatches_ &&
           lib.fieldMatches_->chargedOnce.count({load, key}) > 0;
  }
  static void markCharged(Library &lib, const void *load, const std::shared_ptr<const void> &key)
  {
    if (!lib.loading_) {
      return;
    }
    if (!lib.fieldMatches_) {
      lib.fieldMatches_ = std::make_shared<FieldMatches>();
    }
    lib.fieldMatches_->chargedOnce.try_emplace({load, key.get()}, key);
  }
  static void forget(Library &lib, const void *load)
  {
    if (lib.fieldMatches_) {
      std::erase_if(lib.fieldMatches_->chargedOnce,
                    [load](const auto &e) { return e.first.first == load; });
    }
  }

  static size_t internedOf(const Library &lib)
  {
    return lib.idleMatches_ ? lib.idleMatches_->interned.size() : 0;
  }

  static std::string aliasKey(const FieldLayout &layout)
  {
    std::string k;
    for (const FieldLayout::Alias &a : layout.aliases()) {
      k.append(a.field.c_str()).push_back('\0'); /* neither name holds a NUL */
      k.append(a.formerly.c_str()).push_back('\0');
    }
    return k;
  }

  /* The entry of `file` read with `layout`, planned. */
  static Entry &find(Library &lib, const SchemaPtr &file, const FieldLayout &layout, bool *made = nullptr)
  {
    const bool loading = lib.loading_;
    std::shared_ptr<FieldMatches> &slot = loading ? lib.fieldMatches_ : lib.idleMatches_;
    if (!slot) {
      slot = std::make_shared<FieldMatches>();
    }
    FieldMatches &m = *slot;
    if (!loading && m.byPair.size() >= m.sweepAt) {
      std::erase_if(m.byPair, [](auto &kv) {
        Vector<Entry> &v = kv.second;
        return v.size() == 0 || v[0].weakFile.expired() || v[0].weakLayout.expired();
      });
      m.sweepAt = std::max<size_t>(64, 2 * m.byPair.size());
    }
    const SchemaPtr &ls = layout.schema();
    Vector<Entry> &of = m.byPair[{file.get(), ls.get()}];
    if (!loading && of.size() > 0 && (of[0].weakFile.expired() || of[0].weakLayout.expired())) {
      of.clear(); /* of schemas that have gone, whose addresses these reuse */
    }
    const std::string aliases = aliasKey(layout);
    Entry *at = nullptr;
    for (Entry &e : of) {
      at = e.aliases == aliases ? &e : at;
    }
    if (!at) {
      of.append(Entry());
      at = &of[int(of.size()) - 1];
      at->aliases = aliases;
    }
    if (!at->planned) {
      if (loading) {
        at->file = file;
        at->layout = ls;
      }
      at->weakFile = file;
      at->weakLayout = ls;
      at->same = sameSchema(file, ls);
      at->clean = at->same || cleanNames(*file);
      at->ok = at->same || planFields(*file, layout, at->plans);
      at->planned = true;
      if (made) {
        *made = true;
      }
    }
    return *at;
  }
};

size_t internedSchemas(const Library &lib)
{
  return FieldMatches::internedOf(lib);
}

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
  bool keepsAbsent() const override
  {
    return view.keepsAbsent();
  }
  bool byPosition() const override
  {
    return view.byPosition();
  }
  bool lastOfName(int at) const override
  {
    return view.lastOfName(at);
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

/* Makes `at.lastOnly` the first time: of each def FieldView::lastOfName names, the fields
 * before the last that maps to it kept whole (form 1: not offered, nor shown to a chain). */
bool lastOnly(BlockReader &r,
              detail::FieldMatches::Entry &at,
              const FieldLayout &layout,
              const BlockReader::FieldTarget &target)
{
  if (at.lastMade >= 0) {
    return true;
  }
  Vector<int> last;
  last.resize(size_t(layout.size()));
  for (int d = 0; d < layout.size(); d++) {
    last[d] = target.lastOfName(d) ? -1 : -2;
  }
  bool earlier = false;
  for (int i = int(at.plans.size()) - 1; i >= 0; i--) {
    const int d = at.plans[i].def;
    if (d >= 0 && last[d] != -2) {
      earlier = earlier || last[d] >= 0;
      last[d] = last[d] >= 0 ? last[d] : i;
    }
  }
  if (!earlier) {
    at.lastMade = 0;
    return true;
  }
  if (!r.charge(uint64_t(at.plans.size()) * sizeof(FieldPlan))) {
    return false;
  }
  at.lastOnly.resize(at.plans.size());
  for (int i = 0; i < int(at.plans.size()); i++) {
    const int d = at.plans[i].def;
    const bool kept = d >= 0 && last[d] >= 0 && last[d] != i;
    at.lastOnly[i] = kept ? FieldPlan{-1, false, 1} : at.plans[i];
  }
  at.lastMade = 1;
  return true;
}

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
  writeFields(layout, view, &bag, unreadFields);
}

void BlockWriter::fields(const FieldLayout &layout,
                         const FieldView &view,
                         const UnreadFields &unread)
{
  writeFields(layout, view, nullptr, unread);
}

void BlockWriter::writeFields(const FieldLayout &layout,
                              const FieldView &view,
                              const PropertyBag *,
                              const UnreadFields &unreadFields)
{
  const std::span<const BlockEntry> unread = detail::UnreadAccess::view(unreadFields);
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
  /* The unread fields' schema, when they keep one for this layout: the same fields. */
  const SchemaPtr *kept = unread.empty()
                             ? &layout.schema()
                             : detail::UnreadAccess::schemaFor(unreadFields, layout.schema());
  Result<SchemaPtr> schema =
      kept ? Result<SchemaPtr>(*kept)
           : detail::FieldMatches::written(const_cast<Library &>(lib_), layout, unread);
  if (s.ok() && schema.ok() && !kept) {
    detail::UnreadAccess::keepSchema(unreadFields, *schema, layout.schema());
  }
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

bool BlockReader::chargeOnce(const std::shared_ptr<const void> &key, uint64_t bytes)
{
  const void *load = codec_.budget;
  if (!load) {
    return charge(bytes);
  }
  if (detail::FieldMatches::charged(lib_, load, key.get())) {
    return true;
  }
  if (!charge(bytes)) {
    return false; /* not marked: the next block of the load is charged it again */
  }
  detail::FieldMatches::markCharged(lib_, load, key);
  return true;
}

namespace detail {

void forgetLoadCharges(Library &lib, const void *load)
{
  FieldMatches::forget(lib, load);
}

} // namespace detail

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
  readFields(layout, target, unread);
}

void BlockReader::fields(const FieldLayout &layout, FieldView &view, UnreadFields &unread)
{
  if (view.count() != layout.size()) {
    bytes_.fail(internal("fields: the view's count isn't the layout's"));
    return;
  }
  ViewTarget target(lib_.runtime(), layout, view);
  readFields(layout, target, unread);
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
  if (e.unknownTag != kKeptFieldTag || e.raw.size() < 4 ||
      (e.value.type() == PropValue::Type::Bool && !e.value.asBool()))
  {
    return false; /* an absent one (kKeptFieldTag's absent form) has no value to offer */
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
      Status(),
      nullptr};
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
                             UnreadFields &unreadFields)
{
  Vector<BlockEntry> &unread = detail::UnreadAccess::entries(unreadFields);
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
  detail::FieldMatches::Entry *at = nullptr;
  if (payload_.schema != layout.schema()) {
    bool made = false;
    at = &detail::FieldMatches::find(lib_, payload_.schema, layout, &made);
    if (!at->ok || !at->clean) {
      failPlan(at->clean);
      return;
    }
    /* A new plan, kept for the load: the entry, the map's node, its plans, and a slot per
     * field for its type kept alone (FieldRead::keptTypes; keepField charges the types). */
    if (made && !charge(sizeof(detail::FieldMatches::Entry) + 128 +
                        uint64_t(at->plans.size()) * sizeof(FieldPlan) +
                        uint64_t(at->aliases.size()) +
                        uint64_t(payload_.schema->type().fieldCount()) * sizeof(Vector<uint8_t>)))
    {
      return;
    }
    plans = at->same ? nullptr : &at->plans;
    if (!at->same && !migrate && target.byPosition()) {
      if (at->tail == -2) {
        const int k = payload_.schema->type().fieldCount() - layout.size();
        at->tail = detail::tailIsLayout(*payload_.schema, layout, k) ? k : -1;
      }
      if (at->tail >= 0 && at->positional.size() == 0) {
        if (!charge(uint64_t(at->plans.size()) * sizeof(FieldPlan))) {
          return;
        }
        /* The fields before the tail kept whole (a named entry too, offered to nothing);
         * the tail's by index. */
        at->positional.resize(at->plans.size());
        for (int i = 0; i < int(at->plans.size()); i++) {
          const bool own = i >= at->tail;
          at->positional[i] = FieldPlan{own ? i - at->tail : -1, own,
                                        uint8_t(own ? 0 : at->plans[i].form == 2 ? 1 : at->plans[i].form)};
        }
      }
      if (at->tail >= 0) {
        plans = &at->positional;
      }
    }
    /* By name, an object's own fields take the last of their names (FieldView::lastOfName). */
    if (!at->same && target.byPosition() && plans == &at->plans) {
      if (!lastOnly(*this, *at, layout, target)) {
        return;
      }
      plans = at->lastMade == 1 ? &at->lastOnly : plans;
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
      Status(),
      at ? &at->keptTypes : nullptr,
      target.keepsAbsent()};
  if (migrate) {
    migrateRecord(chain, c, layout, plans, target, unread);
    return;
  }
  const std::span<const uint8_t> bytes(payload_.bytes.data(), payload_.bytes.size());
  const int before = int(unread.size());
  int prefix = -1;
  if (!detail::readRecord(c, layout, *payload_.schema, plans, bytes, target, unread, &prefix)) {
    bytes_.fail(c.status);
    return;
  }
  bytes_.raw(bytes_.remaining()); /* all of it was the record */
  /* Written back with this layout, the fields kept give the payload's own schema: kept with
   * them, a write reuses it. */
  if (at && before == 0 && prefix > 0 && prefix == int(unread.size())) {
    if (at->tail == -2) {
      const int k = payload_.schema->type().fieldCount() - layout.size();
      at->tail = detail::tailIsLayout(*payload_.schema, layout, k) ? k : -1;
    }
    if (at->tail == prefix) {
      detail::UnreadAccess::keepSchema(unreadFields, payload_.schema, layout.schema());
    }
  }
}

} // namespace coredcc
