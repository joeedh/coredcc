/* Migration of a payload read through BlockReader::fields (plan A5 §4.6, level 3): the
 * chain of PayloadMigrators from the payload's version to the type's, run on the
 * payload's fields as a struct value before the provider's bag or view sees any of them.
 *
 * Both payload shapes are read the same way: every field (or named entry) this build can
 * read as a value goes into the struct by the name it was stored under; of a name stored
 * twice, only the last, the earlier ones being kept unread as they were (§4.5). What
 * can't be read (a later type, an entry kept whole) is kept unread too and isn't shown.
 * After the chain, each field of the result goes to the def of its name or former name,
 * by the rules of a read without migration; what no def takes is kept unread as a value,
 * and a save writes it with a type made from the value. Pointers name their blocks, so
 * the target and the unread entries take their references from the value again. */
#include "coredcc/lib/payload_migrate.h"

#include "coredcc/lib/field_map.h"
#include "coredcc/lib/library.h"
#include "coredcc/props/pointer_walk.h"

#include <map>
#include <string>
#include <utility>

namespace coredcc {

using litestl::util::Vector;

namespace {

const char *kindName(TypeNameKind kind)
{
  return kind == TypeNameKind::Attachment ? "attachment" : "block";
}

/* A value no def took after the chain, kept as an entry with a row per pointer into a
 * block: the kind the payload's row for that block had, or OptStrong for a block the
 * payload didn't name. */
BlockEntry asUnread(const litestl::util::string &name,
                    const PropValue &value,
                    const Vector<RefCell> &rows)
{
  BlockEntry e;
  e.name = name;
  e.value = value;
  visitPointers(value, [&](const StableRef &ref) {
    if (ref.owner.kind != OwnerKey::Kind::Block) {
      return true;
    }
    RefKind kind = RefKind::OptStrong;
    for (const RefCell &row : rows) {
      if (row.target == ref.owner.block) {
        kind = row.kind;
        break;
      }
    }
    RefCell cell(kind);
    cell.target = ref.owner.block;
    e.refs.append(cell);
    return true;
  });
  return e;
}

} // namespace

bool BlockReader::chainOf(detail::MigrationChain &out)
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
  const PayloadMigrators *m = lib_.runtime().findExt<PayloadMigrators>();
  if (stored == subjectVersion_ || !m || !m->has(subjectKind_, subjectType_)) {
    return true;
  }
  for (uint32_t v = stored; v < subjectVersion_; v++) {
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
  out.from = stored;
  return true;
}

bool BlockReader::runChain(const detail::MigrationChain &chain,
                           Vector<detail::Collected> &shown,
                           FieldTarget &target,
                           Vector<BlockEntry> &unread)
{
  /* A pointer set to null, of a pointer def, leaves the def not set, as it is in a fresh
   * target: it isn't shown, and nothing is given to the target for it. */
  Vector<PropValue::Field> fields;
  for (detail::Collected &c : shown) {
    if (!c.value.isUndefined()) {
      fields.append(PropValue::Field{std::move(c.name), std::move(c.value)});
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
  for (size_t i = 0; !value.isUndefined() && i < value.structSize(); i++) {
    const litestl::util::string &name = value.structName(i);
    const PropValue v = value.structValue(i);
    const int at = target.indexOf(name.c_str());
    if (at < 0 || !target.take(at, v)) {
      unread.append(asUnread(name, v, payload_.refs));
    }
  }
  return true;
}

void BlockReader::migrateEntries(const detail::MigrationChain &chain,
                                 const FieldLayout &layout,
                                 FieldTarget &target,
                                 Vector<BlockEntry> &unread)
{
  struct Item {
    BlockEntry e;
    Body body;
    bool plain = false;
  };
  Vector<Item> items;
  const uint32_t n = entryCount();
  for (uint32_t i = 0; i < n; i++) {
    Item it;
    if (!readEntry(it.e, it.body)) {
      return;
    }
    it.plain = plainEntry(it.e, it.body.tag);
    items.append(std::move(it));
  }
  /* Of a name stored twice, the last plain one stands. Decided before any entry moves. */
  std::map<std::string_view, int> last;
  for (int k = 0; k < int(items.size()); k++) {
    if (items[k].plain) {
      last[std::string_view(items[k].e.name.c_str())] = k;
    }
  }
  Vector<int> defs;
  Vector<bool> stands;
  for (int k = 0; k < int(items.size()); k++) {
    const Item &it = items[k];
    const std::string_view name = it.e.name.c_str();
    const int def = target.indexOf(name);
    const bool nullable = def >= 0 && layout.def(def).kind() == PropKind::Pointer;
    defs.append(def);
    stands.append(
        it.plain && last[name] == k && !name.empty() &&
        (it.e.value.isUndefined() ? nullable : it.e.value.depth() < kValueMaxDepth));
  }
  last.clear();
  Vector<detail::Collected> shown;
  for (int k = 0; k < int(items.size()); k++) {
    Item &it = items[k];
    if (!stands[k]) {
      if (!keepAside(it.e, it.body, unread)) {
        return;
      }
      continue;
    }
    shown.append(
        detail::Collected{k, defs[k], std::move(it.e.name), std::move(it.e.value)});
  }
  runChain(chain, shown, target, unread);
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
  Vector<detail::Collected> shown;
  const std::span<const uint8_t> bytes(payload_.bytes.data(), payload_.bytes.size());
  if (!detail::collectRecord(c, layout, *payload_.schema, plans, bytes, shown, unread)) {
    bytes_.fail(c.status);
    return;
  }
  if (runChain(chain, shown, target, unread)) {
    bytes_.raw(bytes_.remaining()); /* all of it was the record */
  }
}

} // namespace coredcc
