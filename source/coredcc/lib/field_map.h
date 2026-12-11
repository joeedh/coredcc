#pragma once

/** \file
 * Internal to lib/: how defs and values map onto litestl field types, and records of them
 * written and read (plan A5 §4.1, §4.5). lib/field_map/ (types.cc, write.cc, read.cc) is the
 * only code of coredcc that names a litestl field type; lib/block_fields.cc calls it for
 * BlockWriter::fields and BlockReader::fields.
 *
 * The mapping, by def kind:
 *
 * | Def | Field type |
 * |---|---|
 * | Bool, Int, Float, String, Bytes | Bool, I64, F64, String, Bytes |
 * | Vec2, Vec3, Vec4, Quat, Mat4 | a fixed Array of F64 |
 * | Enum, Flags with static items | Enum, Flags, with the def's keys as the items |
 * | Enum, Flags of a dynamic def (or items at run time) | String: the keys, or the number |
 * | List | an Array of the item def's type, whose items can be absent |
 * | StructValue | a Struct of the fields' types |
 * | Pointer | the pointer's Struct, below |
 *
 * The pointer's Struct has six fields, each present only when
 * it has something: `block` (a Ref), `owner` (a Runtime owner's name) or `ownerId` (its raw
 * id, when no name is known), `key` (an Array of Structs of `member`, `key` or `handle`, one
 * of the three present), `type` (the struct's name) or `typeId` (its raw id; 0 for none).
 * The type is left out when it is the writer's target, which the 	ype field's meta holds
 * (kTargetName and the name, or kTargetId and 8 bytes of id; empty for no target), so two
 * targets give two field types and a reader resolves a left-out type against the file's
 * target, never its own def's. A pointer set to null has no parts; any pointer def reads
 * one as not set.
 */

#include "coredcc/base/name_table.h"
#include "coredcc/base/runtime.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/field_layout.h"

#include "litestl/io/record.h"
#include "litestl/util/function.h"
#include "litestl/util/vector.h"

#include <span>

namespace coredcc::detail {

/** BlockReader::bag's rules, which fields() shares (block_io.cc). Whether coercing `from`
 * to `to` lost nothing. */
bool keptValue(const PropValue &from, const PropValue &to);
/** Sets entry `at` to `value`, unless the value would change. */
bool setExactly(const Runtime &rt,
                PropertyBag &bag,
                BagRefs &refs,
                int at,
                const PropValue &value);

/**
 * litestl's tag (a field type of a later version, to litestl) of a field that holds a named
 * entry's value as the entry's own bytes: for an unread entry that has no field type, one
 * of a tag this build doesn't know or a List or Struct kept whole. The type's body is the
 * entry's tag; the value is the entry's body, with the entry's refs as its Refs.
 */
inline constexpr uint8_t kEntryFieldTag = 0xfe;

/** The layout's record type and the pointer's one-field type. */
Status buildLayout(const Runtime &rt,
                   std::string_view typeName,
                   std::span<const PropertyDef> defs,
                   SchemaPtr &schema,
                   SchemaPtr &pointer);

/** The schema of `unread` and then the layout's fields. */
Result<SchemaPtr> schemaWithUnread(const FieldLayout &layout, std::span<const BlockEntry> unread);

/** What writing a record needs beside the writer. */
struct FieldWrite {
  const Runtime &rt;
  NameTable *names;
  /** Rows of the payload's ref table, appended in the order of the Refs. */
  litestl::util::Vector<RefCell> &rows;
  /** The first failure, with its code; the writer then fails too. */
  Status status;
};

/** Writes the record: `unread` first, then each field `view` has set. False, with
 * `c.status`, on a failure. `sink` gets the bytes. */
bool writeRecord(FieldWrite &c,
                 const FieldLayout &layout,
                 const SchemaPtr &schema,
                 const FieldView &view,
                 std::span<const BlockEntry> unread,
                 litestl::io::RecordSink &sink);

/** How a field of a file's schema is read: for the length of a load, by the two schemas
 * (block_fields.cc keeps them). */
struct FieldPlan {
  /** The layout's def that takes it, or -1. */
  int def = -1;
  /** Its type is the def's field type, byte for byte. */
  bool sameType = false;
  /** 0: a value; 1: of a type this build can't read, so unread; 2: a named entry's value
   * (kEntryFieldTag). */
  uint8_t form = 0;
};
/** The plans of `file`'s fields against `layout`'s schema. False when memory runs out. */
bool planFields(const PayloadSchema &file,
                const FieldLayout &layout,
                litestl::util::Vector<FieldPlan> &out);
/** Whether every name in `file`'s type (fields at any depth, enum and flags items) holds no
 * NUL: litestl allows one, and a name with one can't become a coredcc string. */
bool cleanNames(const PayloadSchema &file);

/** What reading a record needs beside the reader. */
struct FieldRead {
  const Runtime &rt;
  NameTable *names;
  std::span<const RefCell> rows;
  /** Charges memory about to be allocated; false fails the read. */
  litestl::util::function<bool(uint64_t)> charge;
  /** Reads a named entry kept in a field (kEntryFieldTag): `e` has its name and refs.
   * False fails the read. */
  litestl::util::function<bool(BlockEntry &e, uint8_t tag, std::span<const uint8_t> raw)>
      readEntry;
  /** Offers such an entry to the target; whether it took it. */
  litestl::util::function<bool(BlockEntry &e, uint8_t tag)> offerEntry;
  /** The first failure: the payload is damaged. */
  Status status;
};

/**
 * Reads the record of `schema` from `bytes` into `target`, with `plans` (null: the schema
 * is the layout's own, and field i is def i). What the target doesn't take lands in
 * `unread` as kept fields (kKeptFieldTag). False, with `c.status`, when the payload is
 * damaged: bytes that don't fit the schema, or Refs past the rows.
 */
bool readRecord(FieldRead &c,
                const FieldLayout &layout,
                const PayloadSchema &schema,
                const litestl::util::Vector<FieldPlan> *plans,
                std::span<const uint8_t> bytes,
                BlockReader::FieldTarget &target,
                litestl::util::Vector<BlockEntry> &unread);

/** A field a migrator sees (lib/payload_migrate.cc): by the name it was stored under. */
struct Collected {
  /** The field's index in the record's type, or the entry's in the payload. */
  int field = -1;
  /** The layout's def that takes it by name or former name, or -1. */
  int def = -1;
  litestl::util::string name;
  /** Undefined: a pointer set to null, for a pointer def, which leaves it not set. It
   * counts as the last field of its name, and a migrator doesn't see it. */
  PropValue value;
};

/**
 * Reads the record for migration: every field it can read as a value goes to `out`, also
 * one no def has (read by the def that takes it, if one does, so a dynamic enum's number
 * reads as one); of a name stored twice only the last such one, in the record's order.
 * The rest (a type this build can't read, a value it can't make, an earlier field of a
 * name) is kept in `unread`, as readRecord keeps it. `c.offerEntry` only answers whether an
 * entry kept in a field is one a def could take. False, with `c.status`, when damaged.
 */
bool collectRecord(FieldRead &c,
                   const FieldLayout &layout,
                   const PayloadSchema &schema,
                   const litestl::util::Vector<FieldPlan> *plans,
                   std::span<const uint8_t> bytes,
                   litestl::util::Vector<Collected> &out,
                   litestl::util::Vector<BlockEntry> &unread);

} // namespace coredcc::detail
