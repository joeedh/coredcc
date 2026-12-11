/* Migration of a payload read through BlockReader::fields (plan A5 §4.6, level 3): the
 * chain of PayloadMigrators from the payload's version to the type's, run on the
 * payload's fields as a struct value before the provider's bag or view sees any of them.
 *
 * Both payload shapes are read the same way, and the rule is that a field the chain
 * didn't change comes out as it would from a read without migration. Every field is
 * collected in the payload's order. The last field of each name that this build reads as
 * a value is shown to the chain, by the name it was stored under. The others are not
 * shown: an earlier field of a name, a null pointer and a value nested too deep are
 * offered to their def in their place, as without migration; a type this build can't read
 * and an entry kept whole are kept unread as stored. After the chain, the fields are
 * given to the target in the payload's order, each shown one with the chain's value of
 * its name, then the fields the chain added. One no def takes is kept as stored if the
 * chain left it as it was, else as its value, whose references keep the kinds of the
 * field's rows. */
#include "coredcc/lib/payload_migrate.h"

#include "coredcc/lib/field_map.h"
#include "coredcc/lib/library.h"
#include "coredcc/props/pointer_walk.h"

#include <map>
#include <optional>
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
      ok = keepStored(k, std::move(c.value));
    } else if (c.role == Role::Offered) {
      if (c.def < 0 || !target.take(c.def, c.value)) {
        ok = keepStored(k, std::move(c.value));
      }
    } else if (const auto at = byName.find(std::string_view(c.name.c_str()));
               at != byName.end())
    {
      given[int(at->second)] = true;
      const PropValue v = value.structValue(at->second);
      if (!give(c.name, v)) {
        ok = v == c.value ? keepStored(k, std::move(c.value))
                          : (unread.append(asUnread(c.name, v, c.rows)), true);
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
    c.value = std::move(it.e.value); /* given back to the entry if it is kept as stored */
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
