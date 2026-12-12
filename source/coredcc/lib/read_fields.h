#pragma once

/** \file
 * A payload's fields read without the provider that wrote it
 * (docs/plans/2026-12-11-a5-schemas-and-custom-props.md §4.7): what a placeholder of a kit
 * that isn't loaded holds, read with the defs its schema's meta carries (props/def_data.h).
 *
 * Nothing here changes the block or its payload, the Library or the Runtime: a placeholder
 * stays one, a save writes what it read, byte for byte, and names a read needs that the
 * Runtime doesn't know come back with what it read.
 */

#include "coredcc/base/status.h"
#include "coredcc/lib/block.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/props/def.h"
#include "coredcc/props/value.h"

#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

namespace coredcc {

class Library;
class NameTable;
class PayloadSchema;
class Runtime;

/** A field of a payload's schema, and the def its meta carries. */
struct FieldDefInfo {
  litestl::util::string name;
  /** Null when the meta gives none; `why` then says why. */
  std::shared_ptr<const PropertyDef> def;
  /**
   * Ok with a def. Else: NotFound for a field without meta (a schema written before stage
   * F4, or a field of a struct value's, whose def is inside its struct's); InvalidArgument
   * for meta that isn't a def (damaged, nested too deep, of a kind this build doesn't know),
   * or a def whose field type isn't the field's (the def says one thing, the bytes another).
   */
  Status why;
  /** The def's data had parts this build doesn't know (defFromValue's `ignored`). */
  bool ignored = false;
  /** The field's type is of a later build's (a tag litestl skips): readFields leaves its
   * value out. Its def isn't checked against the type. */
  bool isLaterType = false;
  /** The field holds a named entry kept whole (an entry this build or the writer couldn't
   * type, lib/field_map.h kEntryFieldTag): readFields leaves its value out. */
  bool isNamedEntry = false;
  /**
   * The names of the def's targets that the Runtime doesn't know, by id (StructId's domain):
   * one table for all the fields of one call, null when the call gave none. The Library and
   * the Runtime don't get them: give the table to FieldLayout::make with the defs.
   */
  std::shared_ptr<const NameTable> names;
};

/** The schema's fields, in its order, with their defs. A target name the Runtime doesn't
 * know is added to `names`, when given. */
litestl::util::Vector<FieldDefInfo>
fieldDefs(const Runtime &rt, const PayloadSchema &schema, NameTable *names = nullptr);

/**
 * The fields of the block's payload: a placeholder's (one whose type isn't registered),
 * or a live block's as writePayload writes it. Unsupported for a payload without a schema
 * (named entries, read with BlockReader::entries); FailedPrecondition for a block with
 * neither (a bare placeholder, a host-owned block). Reads change neither the Library nor
 * the Runtime: target names they don't know are in each FieldDefInfo's `names`.
 */
Result<litestl::util::Vector<FieldDefInfo>> fieldDefs(Library &lib, BlockHandle h);
/** The same, of the block's attachment of type `typeName`: opaque or registered. NotFound
 * when the block has none. */
Result<litestl::util::Vector<FieldDefInfo>>
attachmentFieldDefs(Library &lib, BlockHandle h, std::string_view typeName);

/** What readFields reads. */
struct FieldValues {
  /** A struct value, one member per field with a value, in the schema's order. */
  PropValue fields;
  /** Per member of `fields`, in its order: whether it is its def's value (coerce()), or
   * else the value as stored (no def, or one that would change it). */
  litestl::util::Vector<bool> typed;
  /** A field of the schema: its value as `fields` would hold it, Undefined where readFields
   * leaves it out, and whether it is typed. */
  struct Field {
    PropValue value;
    bool typed = false;
  };
  /** One per field of the schema, in its order and of its length: fieldDefs of the same
   * payload joins it by position. A name stored twice has an entry at each place, where
   * `fields` holds only the last. */
  litestl::util::Vector<Field> byField;
  /** The names of the pointers' struct types that the Runtime doesn't know, by id; null
   * when there are none. */
  std::shared_ptr<const NameTable> names;
};

/**
 * The block's payload's fields (FieldValues). Each value is what its def (fieldDefs) takes
 * it as, by coerce(); one it would change, or one without a def, is the value as stored:
 * Ints and Floats, Strings for enum keys, Lists and struct values. A pointer into a block
 * names the block its ref-table row holds, null when the save nulled it. A field of a later
 * type, a named entry, or one whose value can't be made, is left out (a name twice: the
 * last). Errors as fieldDefs; also InvalidArgument for a payload that doesn't fit its
 * schema, OutOfRange past `budget` bytes. Changes neither the Library nor the Runtime.
 */
Result<FieldValues> readFields(Library &lib, BlockHandle h, uint64_t budget = uint64_t(256) << 20);
/** The same, of the block's attachment of type `typeName`. */
Result<FieldValues> readAttachmentFields(Library &lib,
                                         BlockHandle h,
                                         std::string_view typeName,
                                         uint64_t budget = uint64_t(256) << 20);

/**
 * The value of an unread field kept whole (UnreadFields, a BlockEntry of kKeptFieldTag),
 * decoded by its field type alone, as FieldView::takesStored gives one: a Bool, an I64, an
 * F64, a String, an Enum (its item's key, or its number when it has none), or a fixed Array
 * of 2, 3, 4 or 16 F64 (a Vec2, Vec3, Vec4 or Mat4). Nullopt for a field of any other type,
 * one with references, and an entry that isn't a field kept whole. For a provider that
 * offers such a field to what it has come to know since the read (a transform type
 * registered later): no def is made for it.
 */
std::optional<PropValue> plainKeptValue(const BlockEntry &kept);

/**
 * A field kept whole, under another name: its field type, value bytes and references as
 * they were. Its def, when its meta has one, is renamed too (the def's `name` part; its other
 * parts, those this build doesn't know included, stay), so a reader sees a field and a def
 * of the new name. InvalidArgument for an entry that isn't a field kept whole, or a name a
 * field can't have; a meta that isn't a def is kept as it is.
 */
Result<BlockEntry> renamedKeptField(const Runtime &rt, const BlockEntry &kept, std::string_view name);

/** fieldDefs and readFields of a payload: what those find, given the payload. */
Result<litestl::util::Vector<FieldDefInfo>> payloadFieldDefs(Library &lib,
                                                             const BlockPayload &payload);
Result<FieldValues>
readPayloadFields(Library &lib, const BlockPayload &payload, uint64_t budget = uint64_t(256) << 20);

} // namespace coredcc
