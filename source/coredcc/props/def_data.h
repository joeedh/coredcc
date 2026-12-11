#pragma once

/** \file
 * A PropertyDef as data, and back (docs/plans/2026-12-11-a5-schemas-and-custom-props.md
 * §4.7): what a field of a payload's schema keeps in its `meta`, so that a reader without
 * the kit that wrote it knows the field's kind, names, units, ranges and items.
 *
 * **The value** is a struct value. Each part is a field, left out when it holds what a def
 * of its kind holds when nothing was said, so that `defFromValue` gets the same back by
 * building the def the ordinary way:
 *
 * | Field | Value | Left out when |
 * |---|---|---|
 * | `kind` | String: propKindName ("Float", "StructValue") | never |
 * | `name` | String: the API name | never |
 * | `uiName` | String | it is the one derived from the API name |
 * | `description`, `icon` | String | empty |
 * | `subtype` | String: propSubtypeName | None |
 * | `access` | Int: PropAccess's bits | no bits |
 * | `ui` | Struct of `iconsOnly`, `expand`, `multiline` (Bool) and `slider` (String) | all default |
 * | `default` | the default value itself | the default is implicit |
 * | `context` | String: fromContext's path | empty |
 * | `itemsAtRunTime` | Bool | false |
 * | `dynamic` | Bool: the def had a hook | no hook |
 * | `hardMin`, `hardMax`, `softMin`, `softMax`, `step` | Float | the kind's own (infinite, 0) |
 * | `precision` | Int | the kind's own (0 for Int, 3 otherwise) |
 * | `unit` | String: unitFamilyName | None |
 * | `displayUnit` | String | empty |
 * | `items` | List of Struct of `key` (String), `value` (Int), `uiName`, `description`, `icon` (String; an item's `uiName` left out when derived from its key) | not Enum or Flags |
 * | `maxLength` | Int | 0 |
 * | `target` | String: the struct's name; Int: its raw id when no name is known | no target |
 * | `item` | Struct: the List's item def, as data | not a List |
 * | `minCount`, `maxCount` | Int | 0, kListMaxItems |
 * | `fields` | List of Struct: the StructValue's field defs, as data | not a StructValue |
 * | `maxSize` | Int | kBytesMaxSize |
 * | `format` | String | empty |
 *
 * **What isn't data:** a `dynamic` hook, which is code. The value says only that there was
 * one (`dynamic`), and `defFromValue` gives a def without a hook: an Enum or Flags of such a
 * def is marked itemsAtRunTime(), so its items may be missing and it still validates, and
 * its field type stays a String of keys (lib/field_map.h). For other kinds the static def is
 * what a reader gets: the ranges, items or flags the hook would have set for an instance are
 * not there.
 *
 * **A newer writer:** a field of the value that this build doesn't know is ignored, and so
 * are bits of `access`, a `subtype`, a `unit` or a `slider` it doesn't know (the def keeps
 * its own default for them). `defFromValue` says so through `ignored`; a caller that writes
 * the def again keeps the value it read and writes that back, until the def is edited here
 * (FieldLayout::make takes it). A `kind` it doesn't know fails the def.
 */

#include "coredcc/base/status.h"
#include "coredcc/props/def.h"
#include "coredcc/props/value.h"

#include "litestl/util/vector.h"

#include <cstdint>
#include <span>

namespace coredcc {

class NameTable;
class Runtime;

/** How deep a def may nest as data: a List's item def, or a StructValue's fields, is one
 * level below it. Deeper, its value would pass kValueMaxDepth. */
inline constexpr int kDefMaxNesting = 12;

/** How deep `def` nests: 0 for a def that is neither a List nor a StructValue. Stops counting
 * past kDefMaxNesting + 1. */
int defNesting(const PropertyDef &def);

/**
 * `def` as a struct value, as the table above has it. A pointer's target is written by the
 * name the Runtime, or else `names` (a Library's fileNames()), has for it, and by its raw id
 * when neither has one. InvalidArgument for a def nested deeper than kDefMaxNesting.
 */
Result<PropValue>
defToValue(const PropertyDef &def, const Runtime &rt, const NameTable *names = nullptr);

/**
 * The def a value of defToValue describes, validated for `use`. A value from a file is
 * untrusted: anything malformed (a part of the wrong type, a part of another kind's, a kind
 * this build doesn't know, nesting past kDefMaxNesting, items that repeat a key or a value)
 * is InvalidArgument, never a def that later code trips over. A target's name that the
 * Runtime doesn't know is added to `names`, when given, so it keeps its name. `ignored`, when
 * given, is set to whether the value had parts this build doesn't know.
 */
Result<PropertyDef> defFromValue(const PropValue &value,
                                 const Runtime &rt,
                                 NameTable *names = nullptr,
                                 bool *ignored = nullptr,
                                 DefUse use = DefUse::Any);

/** defToValue in value_io's binary form (props/value_io.h): the bytes of a field's meta. */
Status defToBytes(const PropertyDef &def,
                  const Runtime &rt,
                  const NameTable *names,
                  litestl::util::Vector<uint8_t> &out);

/**
 * A value that defToBytes wrote, from bytes that may be hostile: InvalidArgument for bytes
 * that aren't one value, OutOfRange when reading it would allocate more than `budget` bytes.
 * It isn't checked as a def: give it to defFromValue.
 */
Result<PropValue> defValueFromBytes(std::span<const uint8_t> bytes,
                                    const Runtime &rt,
                                    NameTable *names,
                                    uint64_t budget = uint64_t(16) << 20);

} // namespace coredcc
