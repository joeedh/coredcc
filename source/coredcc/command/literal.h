#pragma once

/** \file
 * Property values as invocation literals: the text form command logs, LastUsed files and
 * `invoke` use. formatLiteral and parseLiteral round-trip for every kind but Collection.
 *
 * A sequence, `(a, b)` or `[a, b]`, is what the def makes of it: a vector for a Vec, Quat
 * or Mat4 def, a list for a List def, and keys for a Flags def.
 */

#include "coredcc/api/context.h"
#include "coredcc/parse/invocation.h"
#include "coredcc/props/def.h"

#include <string>

namespace coredcc {

/**
 * `value` (already coerced to `def`) as a literal:
 * - Bool: `true` / `false`; Int: digits; Float: the shortest round-trip form
 *   (`nan`, `inf` and `-inf` as identifiers);
 * - String: a quoted string;
 * - Enum: the item's key; Flags: `"A|B"`, or `0` for none;
 * - vectors, Quat and Mat4: a tuple of numbers;
 * - Pointer: its text (api/ref_text.h), quoted; `""` for none (Undefined);
 * - List: `[a, b]`, each item as its def writes it; StructValue: `{name=value name=value}`;
 *   Bytes: `x"00ff"`.
 * Collection is Unsupported. An Enum value with no item is InvalidArgument, and so is an
 * Undefined value of any kind but Pointer.
 */
Result<std::string>
formatLiteral(const Runtime &rt, const PropertyDef &def, const PropValue &value);

/** A parsed literal as a value of `def`, coerced (so clamped). A dynamic def must be
 * resolved for its owner first. An error inside a list or struct names the place:
 * `stops[1].position: expected a number, got 'x'`. A struct's field that isn't given gets
 * its default. */
Result<PropValue>
parseLiteral(const Runtime &rt, const PropertyDef &def, const RawValue &raw);

/** parseLiteral of one literal written as text (`(1, 2, 3)`, `"x"`, `A|B` quoted as
 * `"A|B"`): the value parseRawValue reads, as a value of `def`. */
Result<PropValue>
parseLiteralText(const Runtime &rt, const PropertyDef &def, std::string_view text);

/** Whether a literal could be a value of `def`. A dynamic def's kind is all that counts:
 * its items and length depend on its owner. */
Status checkLiteral(const Runtime &rt, const PropertyDef &def, const RawValue &raw);

/** `ref` as a value of a Pointer def. A target whose struct inherits from the def's is
 * accepted. */
Result<PropValue> coercePointer(Runtime &rt, const PropertyDef &def, StableRef ref);

/**
 * As above for a Pointer, in a Context: the string is a reference's text, or a datapath,
 * which is resolved now (with the Context's prefix). A datapath names a struct, or a
 * Pointer member, whose target is meant. A target whose struct inherits from the def's is
 * accepted. Empty text, and a Pointer member that is empty, give Undefined without a
 * check: setting it on the input decides whether it may be empty.
 */
Result<PropValue> parsePointer(Context &ctx, const PropertyDef &def, const RawValue &raw);

/**
 * An invocation's argument as a value of `def`: parsePointer for a Pointer, parseLiteral
 * for a def that holds no pointer, and for a List or Struct that holds some, a literal
 * whose pointers are each read as parsePointer reads one. So an item of a list of pointers
 * may be a datapath, and `""` is an absent item.
 */
Result<PropValue> parseArgument(Context &ctx, const PropertyDef &def, const RawValue &raw);

} // namespace coredcc
