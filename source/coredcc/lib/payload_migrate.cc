/* Migration of a payload read through BlockReader::fields (plan A5 §4.6, level 3): the
 * chain of PayloadMigrators from the payload's version to the type's, run on the
 * payload's fields as a struct value before the provider's bag or view sees any of them.
 *
 * Both payload shapes are read the same way, and the rule is that a field the chain
 * didn't change comes out as it would from a read without migration. Every field is
 * collected in the payload's order. The last field of each name that this build reads as
 * a value is shown to the chain, by the name it was stored under, as the file alone gives
 * it (fileValues); a field it leaves as it was gets the layout's read. The others are not
 * shown: an earlier field of a name, a null pointer and a value nested too deep are
 * offered to their def in their place, as without migration; a type this build can't read
 * and an entry kept whole are kept unread as stored. After the chain, the fields are
 * given to the target in the payload's order, each shown one with the chain's value of
 * its name, then the fields the chain added. One no def takes is kept as stored if the
 * chain left it as it was, else as its value, whose references keep the kinds of the
 * field's rows. */
#include "coredcc/lib/payload_migrate.h"

#include "coredcc/lib/field_map.h"
#include "coredcc/lib/field_map/common.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/payload_schema.h"
#include "coredcc/lib/read_fields.h"
#include "coredcc/props/pointer_walk.h"

#include <algorithm>
#include <map>
#include <span>
#include <optional>
#include <string>
#include <utility>

namespace coredcc {

using litestl::util::Vector;

namespace {

const char *kindName(PayloadKind kind)
{
  return kind == PayloadKind::Attachment ? "attachment" : "block";
}

/* A value no def took after the chain, kept as an entry with a row per pointer into a
 * block. The n-th pointer keeps the kind of the field's n-th row that isn't null (null
 * rows are pointers that read as null, which the value doesn't hold); OptStrong past
 * them. */
BlockEntry asUnread(const litestl::util::string &name,
                    const PropValue &value,
                    const Vector<RefCell> &rows)
{
  BlockEntry e;
  e.name = name;
  e.value = value;
  int next = 0;
  visitPointers(value, [&](const StableRef &ref) {
    if (ref.owner.kind != OwnerKey::Kind::Block) {
      return true;
    }
    while (next < int(rows.size()) && rows[next].isNull()) {
      next++;
    }
    RefCell cell(next < int(rows.size()) ? rows[next].kind : RefKind::OptStrong);
    next++;
    cell.target = ref.owner.block;
    e.refs.append(cell);
    return true;
  });
  return e;
}

/* Picks the fields the chain sees: of those offered (read whole as a value), the last of
 * each name, unless it is a null pointer or nested too deep to go in a struct value. */
void pickShown(Vector<detail::Collected> &items)
{
  std::map<std::string_view, int> last;
  for (int k = 0; k < int(items.size()); k++) {
    if (items[k].role == detail::Collected::Role::Offered) {
      last[std::string_view(items[k].name.c_str())] = k;
    }
  }
  for (const auto &[name, k] : last) {
    const PropValue &v = items[k].value;
    if (!name.empty() && !v.isUndefined() && v.depth() < kValueMaxDepth) {
      items[k].role = detail::Collected::Role::Shown;
    }
  }
}

/* An Enum or Flags of the stored def's static items as its keys ("B", "A|B"), so that a
 * def numbered otherwise takes it by key; in lists and struct values too. A value an item
 * doesn't name, and Flags 0, stay numbers. */
PropValue asKeys(const PropertyDef &def, const PropValue &v)
{
  const EnumMeta *m = def.enumMeta();
  if (m && !detail::fmap::itemsAtRunTime(def) && m->items.size() > 0) {
    if (const std::optional<int64_t> e = v.tryEnum()) {
      const EnumItem *it = m->findValue(*e);
      return it ? PropValue::ofString(it->key.c_str()) : v;
    }
    if (const std::optional<uint64_t> f = v.tryFlags(); f && *f != 0) {
      std::string keys;
      uint64_t covered = 0;
      for (const EnumItem &it : m->items) {
        if (*f & uint64_t(it.value)) {
          keys += (keys.empty() ? "" : "|") + std::string(it.key.c_str());
          covered |= uint64_t(it.value);
        }
      }
      return covered == *f ? PropValue::ofString(keys) : v;
    }
    return v;
  }
  if (const ListMeta *l = def.listMeta(); l && l->item && v.type() == PropValue::Type::List) {
    Vector<PropValue> items;
    v.listEach([&](size_t, const PropValue &it) {
      items.append(asKeys(*l->item, it));
      return true;
    });
    Result<PropValue> made = PropValue::makeList(std::move(items));
    return made.ok() ? std::move(made).value() : v;
  }
  if (const StructMeta *s = def.structMeta(); s && v.type() == PropValue::Type::Struct) {
    Vector<PropValue::Field> fields;
    for (size_t i = 0; i < v.structSize(); i++) {
      const PropertyDef *f = s->find(v.structName(i).c_str());
      fields.append(PropValue::Field{v.structName(i), f ? asKeys(*f, v.structValue(i)) : v.structValue(i)});
    }
    Result<PropValue> made = PropValue::makeStruct(std::move(fields));
    return made.ok() ? std::move(made).value() : v;
  }
  return v;
}

/* What the chain sees of a record: each field read by its own type and the def its schema
 * stores, coerced by that def where that keeps the value, as readFields gives it, with
 * static items' values as keys (asKeys). The layout plays no part, so a migrator's input
 * depends on the file alone. */
bool fileValues(detail::FieldRead &c,
                const FieldLayout &layout,
                const PayloadSchema &schema,
                std::span<const uint8_t> bytes,
                Vector<detail::Collected> &items)
{
  const Vector<FieldDefInfo> defs = fieldDefs(c.rt, schema, c.names);
  Vector<const PropertyDef *> byIndex;
  for (const FieldDefInfo &d : defs) {
    byIndex.append(d.def.get());
  }
  Vector<PropValue> values;
  if (!detail::readRecordValues(c,
                                layout,
                                schema,
                                std::span<const PropertyDef *const>(byIndex.data(), byIndex.size()),
                                bytes,
                                values))
  {
    return false;
  }
  for (detail::Collected &item : items) {
    const int i = item.field;
    if (item.role == detail::Collected::Role::Kept ||
        detail::fmap::formOf(schema.type().field(i).type()) != 0)
    {
      continue; /* kept whole, or a named entry: its value is the file's already */
    }
    PropValue v = std::move(values[i]);
    if (const PropertyDef *def = byIndex[i]; def && !v.isUndefined()) {
      Result<PropValue> t = coerce(c.rt, *def, v);
      if (t.ok() && detail::keptValue(v, *t)) {
        v = std::move(*t);
      }
      v = asKeys(*def, v);
    }
    item.value = std::move(v);
  }
  return true;
}

} // namespace

Status detail::checkMigrators(const Runtime &rt,
                              PayloadKind kind,
                              TypeId type,
                              uint32_t version,
                              const FieldLayout &layout)
{
  const PayloadMigrators *m = rt.findExt<PayloadMigrators>();
  const uint32_t lowest = m && version != 0 ? m->lowest(kind, type) : 0;
  if (lowest == 0) {
    return Status();
  }
  const char *name = rt.nameOf(IdDomain::Type, type.value);
  const std::string what = std::string(kindName(kind)) + " type '" + (name ? name : "?") + "'";
  if (layout.aliases().size() > 0) {
    return Status::error(
        StatusCode::FailedPrecondition,
        ("fields: the " + what + " has migrators and its layout has former names (" +
         layout.aliases()[0].formerly.c_str() + " for " + layout.aliases()[0].field.c_str() +
         "): rename the field in the migrator of the version that renamed it, with "
         "fieldedit::renameField, and drop formerly()")
            .c_str());
  }
  if (lowest >= version) {
    return Status::error(StatusCode::FailedPrecondition,
                         ("fields: the " + what + " has its lowest migrator from version " +
                          std::to_string(lowest) + ", not below the version it registered, " +
                          std::to_string(version) + ", so it would never run")
                             .c_str());
  }
  return Status();
}

bool BlockReader::chainOf(const FieldLayout &layout, detail::MigrationChain &out)
{
  if (subjectVersion_ == 0) {
    return true; /* a reader the library didn't say anything to: no migrators */
  }
  const uint32_t stored = payload_.version;
  const char *type = lib_.runtime().nameOf(IdDomain::Type, subjectType_.value);
  const std::string what =
      std::string(kindName(subjectKind_)) + " type '" + (type ? type : "?") + "'";
  if (stored > subjectVersion_) {
    bytes_.fail(
        StatusCode::Unsupported,
        ("fields: the payload was written by a newer version of the " + what).c_str());
    return false;
  }
  /* Whatever the payload's version: one rule for every read and write of the type. */
  if (Status s = detail::checkMigrators(lib_.runtime(), subjectKind_, subjectType_,
                                        subjectVersion_, layout);
      !s.ok())
  {
    bytes_.fail(std::move(s));
    return false;
  }
  const PayloadMigrators *m = lib_.runtime().findExt<PayloadMigrators>();
  const uint32_t lowest = m ? m->lowest(subjectKind_, subjectType_) : 0;
  if (stored == subjectVersion_ || lowest == 0) {
    return true;
  }
  /* A payload older than the lowest migrator enters the chain there: that migrator reads
   * every older payload. A gap above it is still an error. */
  const uint32_t start = std::max(stored, lowest);
  for (uint32_t v = start; v < subjectVersion_; v++) {
    const PayloadMigrators::Fn *fn = m->find(subjectKind_, subjectType_, v);
    if (!fn) {
      bytes_.fail(StatusCode::FailedPrecondition,
                  ("fields: the " + what + " has no migrator from version " +
                   std::to_string(v) + ", so its payload of version " +
                   std::to_string(stored) + " can't be read as version " +
                   std::to_string(subjectVersion_))
                      .c_str());
      return false;
    }
    out.steps.append(fn);
  }
  out.from = start;
  return true;
}

bool BlockReader::runChain(
    const detail::MigrationChain &chain,
    Vector<detail::Collected> &items,
    FieldTarget &target,
    Vector<BlockEntry> &unread,
    const litestl::util::function<bool(int, PropValue &&)> &keepStored)
{
  using Role = detail::Collected::Role;
  pickShown(items);
  /* A copy: a field the chain leaves as it was is kept as stored, which takes comparing.
   */
  Vector<PropValue::Field> fields;
  for (const detail::Collected &c : items) {
    if (c.role == Role::Shown) {
      fields.append(PropValue::Field{c.name, c.value});
    }
  }
  Result<PropValue> made = PropValue::makeStruct(std::move(fields));
  if (!made.ok()) {
    bytes_.fail(made.status().code(),
                (std::string("fields: the payload's fields don't make a struct value: ") +
                 made.status().message())
                    .c_str());
    return false;
  }
  PropValue value = std::move(made).value();
  const char *type = lib_.runtime().nameOf(IdDomain::Type, subjectType_.value);
  for (int k = 0; k < int(chain.steps.size()); k++) {
    const std::string what = std::string("migrating the ") + kindName(subjectKind_) +
                             " type '" + (type ? type : "?") + "' from version " +
                             std::to_string(chain.from + uint32_t(k)) + ": ";
    const Status s = (*chain.steps[k])(value, lib_);
    if (!s.ok()) {
      bytes_.fail(s.code(), (what + s.message()).c_str());
      return false;
    }
    if (!value.isUndefined() && value.type() != PropValue::Type::Struct) {
      bytes_.fail(
          StatusCode::Internal,
          (what + "the migrator left something other than a struct value").c_str());
      return false;
    }
  }
  const size_t n = value.isUndefined() ? 0 : value.structSize();
  std::map<std::string_view, size_t> byName;
  for (size_t i = 0; i < n; i++) {
    byName[std::string_view(value.structName(i).c_str())] = i;
  }
  Vector<bool> given;
  given.resize(n);
  const auto give = [&](const litestl::util::string &name, const PropValue &v) {
    const int at = target.indexOf(name.c_str());
    return at >= 0 && target.take(at, v);
  };
  /* In the payload's order, as a read without migration gives them. */
  for (int k = 0; k < int(items.size()); k++) {
    detail::Collected &c = items[k];
    bool ok = true;
    if (c.role == Role::Kept) {
      ok = keepStored(k, std::move(c.asRead));
    } else if (c.role == Role::Offered) {
      if (c.def < 0 || !target.take(c.def, c.asRead)) {
        ok = keepStored(k, std::move(c.asRead));
      }
    } else if (const auto at = byName.find(std::string_view(c.name.c_str()));
               at != byName.end())
    {
      given[int(at->second)] = true;
      const PropValue v = value.structValue(at->second);
      if (v == c.value) {
        /* Left as it was: as a read without migration gives it. */
        if (c.def < 0 || !target.take(c.def, c.asRead)) {
          ok = keepStored(k, std::move(c.asRead));
        }
      } else if (!give(c.name, v)) {
        unread.append(asUnread(c.name, v, c.rows));
      }
    } /* else the chain removed it, or renamed it: the new name comes below */
    if (!ok) {
      return false;
    }
  }
  /* What the chain added or renamed, in its order. */
  const Vector<RefCell> none;
  for (size_t i = 0; i < n; i++) {
    if (!given[int(i)] && !give(value.structName(i), value.structValue(i))) {
      unread.append(asUnread(value.structName(i), value.structValue(i), none));
    }
  }
  migrated_ = true;
  return true;
}

void BlockReader::migrateEntries(const detail::MigrationChain &chain,
                                 FieldTarget &target,
                                 Vector<BlockEntry> &unread)
{
  struct Item {
    BlockEntry e;
    Body body;
  };
  Vector<Item> stored;
  Vector<detail::Collected> items;
  const uint32_t n = entryCount();
  for (uint32_t i = 0; i < n; i++) {
    Item it;
    if (!readEntry(it.e, it.body)) {
      return;
    }
    detail::Collected c;
    const bool plain = plainEntry(it.e, it.body.tag);
    c.role = plain ? detail::Collected::Role::Offered : detail::Collected::Role::Kept;
    c.def = plain ? target.indexOf(it.e.name.c_str()) : -1;
    c.name = it.e.name;
    c.asRead = std::move(it.e.value); /* given back to the entry if it is kept as stored */
    c.value = c.asRead;               /* an entry's value is the file's alone */
    for (const RefCell &from : it.e.refs) {
      RefCell cell(
          from.kind); /* a RefCell isn't copied: it may be linked to its target */
      cell.target = from.target;
      c.rows.append(cell);
    }
    items.append(std::move(c));
    stored.append(std::move(it));
  }
  runChain(chain, items, target, unread, [&](int k, PropValue &&v) {
    stored[k].e.value = std::move(v);
    return keepAside(stored[k].e, stored[k].body, unread);
  });
}

void BlockReader::migrateRecord(const detail::MigrationChain &chain,
                                detail::FieldRead &c,
                                const FieldLayout &layout,
                                const Vector<detail::FieldPlan> *plans,
                                FieldTarget &target,
                                Vector<BlockEntry> &unread)
{
  /* collectRecord asks only whether an entry kept in a field is one a def could take. */
  c.offerEntry = [this](BlockEntry &e, uint8_t tag) { return plainEntry(e, tag); };
  Vector<detail::Collected> items;
  Vector<litestl::io::Skipped> spans;
  const std::span<const uint8_t> bytes(payload_.bytes.data(), payload_.bytes.size());
  if (!detail::collectRecord(c, layout, *payload_.schema, plans, bytes, items, spans)) {
    bytes_.fail(c.status);
    return;
  }
  if (!fileValues(c, layout, *payload_.schema, bytes, items)) {
    bytes_.fail(c.status);
    return;
  }
  const bool ran = runChain(chain, items, target, unread, [&](int k, PropValue &&) {
    const int i = items[k].field;
    if (!detail::keepRecordField(c, *payload_.schema, i, spans[i], unread)) {
      bytes_.fail(c.status);
      return false;
    }
    return true;
  });
  if (ran) {
    bytes_.raw(bytes_.remaining()); /* all of it was the record */
  }
}

} // namespace coredcc
