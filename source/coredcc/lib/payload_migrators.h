#pragma once

/** \file
 * Migrators of payloads of fields, per type and version (plan A5 §4.6, level 3), and the
 * helpers a migrator edits a struct value with.
 *
 * A type whose provider reads with BlockReader::fields can register a function per
 * payload version that rewrites the payload's fields before the provider sees them:
 *
 *     rt.ext<PayloadMigrators>().add(TypeNameKind::Block, "acme.Light", 1,
 *         [](PropValue &fields, const Library &) {
 *           fields = renamedField(fields, "power", "watts");
 *           return Status();
 *         });
 *
 * migrates a version 1 payload of the block type acme.Light to version 2. When a library
 * reads a payload (a load, an append, readPayload, a block snapshot's restore), it runs
 * the migrators from the payload's version up to the type's registered one, in order,
 * then gives the result to the provider's bag or view. docs/values.md ("In files") says
 * what a migrator sees and what it may do.
 */

#include "coredcc/base/status.h"
#include "coredcc/lib/type_names.h"
#include "coredcc/props/value.h"

#include "litestl/util/function.h"
#include "litestl/util/vector.h"

#include <cstdint>
#include <string_view>

namespace coredcc {

class Library;
class Runtime;

/**
 * Migrators of payloads (`rt.ext<PayloadMigrators>()`), by the kind of type (a block or
 * an attachment type), the type and the version they migrate from.
 *
 * Once a type has a migrator, it needs one for every version from the oldest payload it
 * reads up to the registered one: a read whose chain has a gap fails, as for a damaged
 * payload, and runs none of them. A version that changed nothing a migrator would see
 * gets a migrator that returns ok. A type without migrators reads every older payload by
 * name and by its layout's former names only.
 *
 * A migrator belongs to the kit in scope when it is added (docs/kits.md), as a type does.
 */
class PayloadMigrators {
public:
  static constexpr const char *kExtName = "coredcc.PayloadMigrators";

  /**
   * Rewrites `fields`, a struct value of the payload's fields by the names they were
   * written with, from version `fromVersion` to `fromVersion + 1`: it may add, remove,
   * rename and change them, and leaves a struct value (an empty one when no field is
   * left). A pointer into a block names the block, which the payload's references are
   * taken from again afterwards. It makes no blocks and changes nothing in the library.
   * An error fails the read: the block stays a placeholder (an attachment stays opaque)
   * with the error as its issue, and keeps its payload as it was.
   */
  using Fn = litestl::util::function<Status(PropValue &fields, const Library &lib)>;

  explicit PayloadMigrators(Runtime *rt) : rt_(*rt)
  {
  }
  ~PayloadMigrators();
  PayloadMigrators(const PayloadMigrators &) = delete;
  PayloadMigrators &operator=(const PayloadMigrators &) = delete;

  /**
   * Adds the migrator of `type`'s payloads of version `fromVersion`. `kind` is Block or
   * Attachment, and `type` the name the type is registered with (its current name, when
   * it was renamed with TypeAliases). InvalidArgument for another kind, an empty name,
   * `fromVersion` 0 or UINT32_MAX, or an empty `fn`; AlreadyExists for a second one of
   * the same kind, type and version. In strict kit mode, FailedPrecondition outside a
   * kit.
   */
  Status add(TypeNameKind kind, std::string_view type, uint32_t fromVersion, Fn fn);

  /** Whether `type` has any migrator. */
  bool has(TypeNameKind kind, TypeId type) const;
  /** The migrator from `fromVersion`, or null. */
  const Fn *find(TypeNameKind kind, TypeId type, uint32_t fromVersion) const;
  /** How many there are. */
  int size() const
  {
    return int(entries_.size());
  }

private:
  struct Entry {
    TypeNameKind kind = TypeNameKind::Block;
    TypeId type;
    uint32_t from = 0;
    Fn fn;
  };
  Runtime &rt_;
  /* One allocation each, so a found Fn stays where it is while others are added. */
  litestl::util::Vector<Entry *> entries_;
};

/* ---- editing a struct value, for migrators ---- */

/** `fields` with the field `name` set to `value`: replaced where it is, or added at the
 * end. An Undefined `value` removes it. `fields` is a struct value, or Undefined for
 * none. */
PropValue
withField(const PropValue &fields, std::string_view name, const PropValue &value);
/** `fields` without the field `name`. */
PropValue withoutField(const PropValue &fields, std::string_view name);
/** `fields` with the field `from` called `to`, in its place; one called `to` already is
 * replaced. Unchanged when it has no `from`. */
PropValue
renamedField(const PropValue &fields, std::string_view from, std::string_view to);

} // namespace coredcc
