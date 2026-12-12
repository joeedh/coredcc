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
 * The type is left out when it is the writer's target, which the `type` field's meta holds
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
 * A litestl field type tag of coredcc's own: a field that holds a named entry's value as
 * the entry's own bytes, for an unread entry that has no field type (one of a value tag
 * this build doesn't know, or a List or Struct kept whole). The type's body is the
 * entry's value tag; the value is the entry's body, with the entry's refs as its Refs.
 *
 * It is in the range litestl reserves for clients, litestl::io::kFirstClientTag to
 * kLastClientTag (0xF0 to 0xFF): litestl never defines it, and every litestl reader reads
 * it as a later type's (FieldKind::Unknown). The value is coredcc's own, part of its file
 * format; the static_assert below ties it to litestl's range.
 */
inline constexpr uint8_t kEntryFieldTag = 0xfe;
static_assert(kEntryFieldTag >= litestl::io::kFirstClientTag &&
                  kEntryFieldTag <= litestl::io::kLastClientTag,
              "kEntryFieldTag must be in litestl's range of client tags");

/** The layout's record type and the pointer's one-field type. Each field's meta is its def
 * as data, or data[i] where that isn't Undefined (FieldLayout::make). A target's name comes
 * from the Runtime, or else `names` (may be null). */
Status buildLayout(const Runtime &rt,
                   std::string_view typeName,
                   std::span<const PropertyDef> defs,
                   std::span<const PropValue> data,
                   const NameTable *names,
                   SchemaPtr &schema,
                   SchemaPtr &pointer);

/** Where a pointer's `type` meta gets its target's name: the Runtime, or else `names` (may be
 * null); by raw id for every target when `byId`. */
struct TypeNames {
  const Runtime &rt;
  const NameTable *names = nullptr;
  bool byId = false;
};

/** A record type of one field, `def`'s field type, as buildLayout makes it. False for a def
 * that can't be a field. */
bool defFieldType(const TypeNames &t, const PropertyDef &def, litestl::io::RecordType &out);

/** The schema of `unread` and then the layout's fields. */
Result<SchemaPtr> schemaWithUnread(const FieldLayout &layout, std::span<const BlockEntry> unread);

/** How many schemas written for kept fields `lib` holds interned (block_fields.cc): for
 * tests, which check that an entry goes with its schema. */
size_t internedSchemas(const Library &lib);
/** Ends what BlockReader::chargeOnce remembers of the load whose budget is `load`: a
 * LibraryFiller's, when it goes. Another load is charged again, a nested one too. */
void forgetLoadCharges(Library &lib, const void *load);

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
/** Whether `file`'s type is `layout`'s with `kept` fields before its own: the same record
 * name, and after the first `kept` fields, the layout's, by name, meta and type. */
bool tailIsLayout(const PayloadSchema &file, const FieldLayout &layout, int kept);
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
  /** Null, or per field of the schema, the type bytes of the field kept alone, made the
   * first time one is kept: shared by the reads of one schema and layout. */
  litestl::util::Vector<litestl::util::Vector<uint8_t>> *keptTypes;
  /** FieldView::keepsAbsent: keep the fields no def takes that the record leaves out. */
  bool keepAbsent = false;
};

/**
 * Reads the record of `schema` from `bytes` into `target`, with `plans` (null: the schema
 * is the layout's own, and field i is def i). What the target doesn't take lands in
 * `unread` as kept fields (kKeptFieldTag). False, with `c.status`, when the payload is
 * damaged: bytes that don't fit the schema, or Refs past the rows. `keptPrefix`, when
 * given, gets how many fields were kept if they were the schema's first ones in order and
 * nothing else was (a named entry's field taken counts as not kept), else -1.
 */
bool readRecord(FieldRead &c,
                const FieldLayout &layout,
                const PayloadSchema &schema,
                const litestl::util::Vector<FieldPlan> *plans,
                std::span<const uint8_t> bytes,
                BlockReader::FieldTarget &target,
                litestl::util::Vector<BlockEntry> &unread,
                int *keptPrefix = nullptr);

/** A field of a payload being migrated (lib/payload_migrate.cc), in payload order. */
struct Collected {
  /** What the read does with it. Kept: it is kept unread as stored, never offered (a type
   * this build can't read, an entry kept whole). Offered: given to its def in its place,
   * as without migration, and kept as stored if not taken (an earlier field of a name, a
   * null pointer, a value nested too deep). Shown: the last of its name, given to the
   * chain. */
  enum class Role : uint8_t { Kept, Offered, Shown };
  Role role = Role::Kept;
  /** Its index in the record's type (a record's only). */
  int field = -1;
  /** The layout's def that takes it by name or former name, or -1. */
  int def = -1;
  litestl::util::string name;
  /** What the chain sees: the value as the file alone gives it, read by the field's own
   * type and the def its schema stores (readFields, lib/read_fields.h), never by the
   * layout. Of named entries, the entry's value. */
  PropValue value;
  /** What a read without migration gives the layout's def: read by that def, so a
   * dynamic enum's number reads as one. Given in place of `value` when the chain leaves
   * the field as it was. */
  PropValue asRead;
  /** Its rows, in order: the kinds a changed value's references keep by position. */
  litestl::util::Vector<RefCell> rows;
};

/**
 * Reads the record for migration: one Collected per field of the record's type, in order,
 * with its value as the layout reads it (in both `value` and `asRead`: the caller puts
 * the file's own in `value`) if this build can read it as one, and `spans[i]`, field i's
 * bytes and
 * rows, for keepRecordField. Roles are Kept or Offered; the caller picks those it shows.
 * `c.offerEntry` only answers whether an entry kept in a field is one a def could take.
 * False, with `c.status`, when damaged.
 */
bool collectRecord(FieldRead &c,
                   const FieldLayout &layout,
                   const PayloadSchema &schema,
                   const litestl::util::Vector<FieldPlan> *plans,
                   std::span<const uint8_t> bytes,
                   litestl::util::Vector<Collected> &out,
                   litestl::util::Vector<litestl::io::Skipped> &spans);

/** Keeps field `i` of the record unread as it was stored, as readRecord keeps a field no
 * def took: its type, bytes and rows, under kKeptFieldTag. False, with `c.status`. */
bool keepRecordField(FieldRead &c,
                     const PayloadSchema &schema,
                     int i,
                     const litestl::io::Skipped &span,
                     litestl::util::Vector<BlockEntry> &unread);

/**
 * Reads every present field of `schema`'s record with no layout's defs to fit (readFields,
 * lib/read_fields.h): out[i] is field i's value, as readRecord would offer it to defs[i]
 * (null: none), before coercion; Undefined for an absent field, one of a type this build
 * can't read, or one whose value can't be made. A type is never trusted to be its def's.
 * `layout` gives only the pointer's type. False, with `c.status`, when the payload is
 * damaged, as for readRecord.
 */
bool readRecordValues(FieldRead &c,
                      const FieldLayout &layout,
                      const PayloadSchema &schema,
                      std::span<const PropertyDef *const> defs,
                      std::span<const uint8_t> bytes,
                      litestl::util::Vector<PropValue> &out);

} // namespace coredcc::detail
