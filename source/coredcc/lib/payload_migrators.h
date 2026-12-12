#pragma once

/** \file
 * Migrators of payloads of fields, per type and version (plan A5 §4.6, level 3), and the
 * helpers a migrator edits a struct value with.
 *
 * A type whose provider reads with BlockReader::fields can register a function per
 * payload version that rewrites the payload's fields before the provider sees them:
 *
 *     rt.ext<PayloadMigrators>().add(PayloadKind::Block, "acme.Light", 1,
 *         [](PropValue &fields, const Library &) {
 *           return fieldedit::renameField(fields, "power", "watts");
 *         });
 *
 * migrates a version 1 payload of the block type acme.Light to version 2. When a library
 * reads a payload (a load, an append, readPayload, a block snapshot's restore), it runs
 * the migrators from the payload's version up to the type's registered one, in order,
 * then gives the result to the provider's bag or view. docs/schemas.md ("Renames and
 * migrators") says what a migrator sees and what it may do; below, per kind, too.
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
 * Once a type has a migrator, it needs one for every version from its lowest migrator up
 * to the registered one: a read whose chain has a gap there fails, as for a damaged
 * payload, and runs none of them. A version that changed nothing a migrator would see
 * gets a migrator that returns ok. A payload older than the lowest migrator (version 0
 * included) enters the chain at the lowest one, so that migrator reads every older
 * payload too: a type that adds its first migrator late writes it to take all of them.
 * A type without migrators reads every older payload by name and by its layout's former
 * names only.
 *
 * A type with migrators has no former names: BlockReader::fields and BlockWriter::fields
 * fail with FailedPrecondition for a layout with formerly() names, at any payload version.
 * Rename the field in a migrator instead (fieldedit::renameField), in the one from the
 * version that renamed it; or, when the first migrator comes after the rename, in the
 * lowest one, which also sees the payloads from before it. Both also refuse a lowest
 * migrator at or above the registered version, which would never run.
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
   *
   * **The input is untrusted.** A file states its own payload version, and its checksum
   * is no secret, so a migrator can meet fields it wasn't written for: missing, of
   * another kind, out of range, or a later version's. It checks what it reads (tryFloat
   * and the like) and returns an error rather than assume a shape; the helpers below
   * answer one too, never asserting.
   *
   * **What it sees depends on the file alone,** never on the type's current layout, so a
   * migrator gives the same result after a later version drops or retypes a field it
   * reads. A payload of fields (one with a schema) shows each field as readFields
   * (lib/read_fields.h) reads it: by the field's own type and the def its schema stores,
   * coerced by that def where that keeps the value. Per kind:
   *
   *   - Bool, Int, Float, String: the value. An integer field is an Int whatever its width.
   *   - Enum, Flags: the keys, as a String ("B", "A|B"), never the stored def's numbers,
   *     so a def numbered otherwise takes them by key after a rename. Also so when the
   *     stored def's items come at run time or no def is stored: the stored keys. A value
   *     no item names (and Flags 0) is the number. In a list or struct value the same.
   *     A migrator that writes one writes its key; a number is taken as the current
   *     def's.
   *   - Vec2, Vec3, Vec4, Quat, Mat4: the components, Quat by the stored def.
   *   - Bytes: the bytes.
   *   - Pointer: a pointer naming the block its ref-table row holds, or its runtime owner
   *     and key. A pointer whose row a save nulled isn't shown.
   *   - List: a List of the items, each by these rules; a struct value: its fields, so.
   *   - A field of a type this build doesn't know isn't shown, and is kept as stored.
   *
   * A payload of named entries (from before the provider read fields) shows each entry's
   * value as value_io stored it. Of a name stored more than once, only the last is shown.
   * A field the chain leaves as it was reaches the type as a read without migration
   * gives it, and is kept as stored when the type doesn't take it.
   *
   * It sees each field under the name it was stored with. A type that has migrators
   * renames a field in the migrator of the version that renamed it (fieldedit::renameField):
   * formerly() is for a type without migrators, and fields() refuses the two together.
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
  Status add(PayloadKind kind, std::string_view type, uint32_t fromVersion, Fn fn);

  /** Whether `type` has any migrator. */
  bool has(PayloadKind kind, TypeId type) const;
  /** The lowest version `type` has a migrator from; 0 for none. */
  uint32_t lowest(PayloadKind kind, TypeId type) const;
  /** The migrator from `fromVersion`, or null. */
  const Fn *find(PayloadKind kind, TypeId type, uint32_t fromVersion) const;
  /** How many there are. */
  int size() const
  {
    return int(entries_.size());
  }

private:
  struct Entry {
    PayloadKind kind = PayloadKind::Block;
    TypeId type;
    uint32_t from = 0;
    Fn fn;
  };
  Runtime &rt_;
  /* One allocation each, so a found Fn stays where it is while others are added. */
  litestl::util::Vector<Entry *> entries_;
};

/* ---- editing a struct value, for migrators ----
 *
 * Each edits `fields` in place and answers a Status a migrator can return as it is. They
 * take file data, so they never assert: `fields` that aren't a struct value, a name that
 * is empty or holds a NUL, and a result makeStruct refuses (more than kStructMaxFields
 * fields, nested too deep) answer an error and leave `fields` unchanged. */

/** The helpers live in a namespace of their own, so that a host's own setField and the
 * like, called unqualified, never meet them by argument-dependent lookup. */
namespace fieldedit {

/** Sets the field `name` to `value`: replaced where it is, or added at the end. An
 * Undefined `value` removes it. An Undefined `fields` is an empty struct. */
Status setField(PropValue &fields, std::string_view name, const PropValue &value);
/** Removes the field `name`, if there is one. */
Status removeField(PropValue &fields, std::string_view name);
/** Calls the field `from` `to`, in its place; one called `to` already is replaced.
 * Nothing changes when there is no `from`. */
Status renameField(PropValue &fields, std::string_view from, std::string_view to);

} // namespace fieldedit

} // namespace coredcc
