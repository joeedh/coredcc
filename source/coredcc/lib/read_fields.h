#pragma once

/** \file
 * A payload's fields read without the provider that wrote it
 * (docs/plans/2026-12-11-a5-schemas-and-custom-props.md §4.7): what a placeholder of a kit
 * that isn't loaded holds, read with the defs its schema's meta carries (props/def_data.h).
 *
 * Nothing here changes the block or its payload: a placeholder stays one, and a save writes
 * what it read, byte for byte.
 */

#include "coredcc/base/status.h"
#include "coredcc/lib/block.h"
#include "coredcc/props/def.h"
#include "coredcc/props/value.h"

#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <cstdint>
#include <memory>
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
   * for meta that isn't a def (damaged, nested too deep, of a kind this build doesn't know).
   */
  Status why;
  /** The def's data had parts this build doesn't know (defFromValue's `ignored`). */
  bool ignored = false;
  /** The field's type is of a later build's (a tag litestl skips): readFields leaves its
   * value out. */
  bool laterType = false;
};

/** The schema's fields, in its order, with their defs. A target name the Runtime doesn't
 * know is added to `names`, when given. */
litestl::util::Vector<FieldDefInfo>
fieldDefs(const Runtime &rt, const PayloadSchema &schema, NameTable *names = nullptr);

/**
 * The fields of the block's payload: a placeholder's (one whose type isn't registered),
 * or a live block's as writePayload writes it. Unsupported for a payload without a schema
 * (named entries, read with BlockReader::entries); FailedPrecondition for a block with
 * neither (a bare placeholder, a host-owned block). Target names go to lib.fileNames().
 */
Result<litestl::util::Vector<FieldDefInfo>> fieldDefs(Library &lib, BlockHandle h);
/** The same, of the block's attachment of type `typeName`: opaque or registered. NotFound
 * when the block has none. */
Result<litestl::util::Vector<FieldDefInfo>>
attachmentFieldDefs(Library &lib, BlockHandle h, std::string_view typeName);

/**
 * The block's payload's fields as a struct value, one member per field with a value, in
 * the schema's order (a name twice: the last). Each value is what its def (fieldDefs)
 * takes it as, by coerce(); one it would change, or one without a def, is the value as
 * stored: Ints and Floats, Strings for enum keys, Lists and struct values. A pointer into a
 * block names the block its ref-table row holds, null when the save nulled it. A field of a
 * later type, or one whose value can't be made, is left out. Errors as fieldDefs; also
 * InvalidArgument for a payload that doesn't fit its schema, OutOfRange past `budget`
 * bytes.
 */
Result<PropValue>
readFields(Library &lib, BlockHandle h, uint64_t budget = uint64_t(256) << 20);
/** The same, of the block's attachment of type `typeName`. */
Result<PropValue> readAttachmentFields(Library &lib,
                                       BlockHandle h,
                                       std::string_view typeName,
                                       uint64_t budget = uint64_t(256) << 20);

/** fieldDefs and readFields of a payload: what those find, given the payload. */
Result<litestl::util::Vector<FieldDefInfo>> payloadFieldDefs(Library &lib,
                                                             const BlockPayload &payload);
Result<PropValue>
readPayloadFields(Library &lib, const BlockPayload &payload, uint64_t budget = uint64_t(256) << 20);

} // namespace coredcc
