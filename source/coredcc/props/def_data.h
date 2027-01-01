#pragma once

/** \file
 * A PropertyDef as data, and back (retired plan 2026-12-11-a5-schemas-and-custom-props
 * §4.7): what a field of a payload's schema keeps in its `meta`, so that a reader without
 * the kit that wrote it knows the field's kind, names, units, ranges and items.
 *
 * **The value** is a struct value. Each part is a field, left out when it holds its
 * **format constant**: the value the part has when it is left out (namespace `defdata`
 * below). The format constants are the file format's, fixed for good, and are stated
 * apart from the code's defaults (NumericMeta's, kListMaxItems, kBytesMaxSize,
 * uiNameFromApiName, PropAccess's bits): a writer leaves a part out only when it equals its
 * format constant, and a reader puts the format constant in, whatever a def built the
 * ordinary way holds. So a change of a code default never changes what an older file
 * means. docs/file-format.md has the encoding byte by byte.
 *
 * | Field | Value | Left out when (its format constant) |
 * |---|---|---|
 * | `kind` | String: defdata::kindKey ("FLOAT", "STRUCT_VALUE") | never |
 * | `name` | String: the API name | never |
 * | `uiName` | String | it is the API name itself |
 * | `description`, `icon` | String | empty |
 * | `subtype` | String: defdata::subtypeKey ("COLOR_GAMMA") | NONE |
 * | `access` | Int: defdata::kAccessBits's bits, not PropAccess's | no bits |
 * | `ui` | Struct of `iconsOnly`, `expand`, `multiline` (Bool) and `slider` (String: SLIDER, NUMBER) | all false, slider DEFAULT |
 * | `default` | the default value itself | it equals defdata::formatDefault and wasn't set explicitly |
 * | `context` | String: fromContext's path | empty |
 * | `itemsAtRunTime` | Bool | false |
 * | `dynamic` | Bool: the def had a hook | no hook |
 * | `hardMin`, `hardMax`, `softMin`, `softMax`, `step` | Float | -inf, +inf, -inf, +inf, 0 |
 * | `precision` | Int | 0 for an INT, 3 for every other numeric kind |
 * | `unit` | String: defdata::unitKey ("LENGTH") | NONE |
 * | `displayUnit` | String | empty |
 * | `items` | List of Struct of `key` (String), `value` (Int), `uiName`, `description`, `icon` (String; an item's `uiName` left out when it is its key) | not Enum or Flags |
 * | `maxLength` | Int | 0 |
 * | `target` | String: the struct's name; Int: its raw id when no name is known | no target |
 * | `item` | Struct: the List's item def, as data | not a List |
 * | `minCount`, `maxCount` | Int | 0, 16,777,216 |
 * | `fields` | List of Struct: the StructValue's field defs, as data | not a StructValue |
 * | `maxSize` | Int | 67,108,864 |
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
#include <limits>
#include <span>

namespace coredcc {

class NameTable;
class Runtime;

/**
 * Def data's format constants and spellings: what a part left out means, and how kinds,
 * subtypes, units, slider styles and access flags are spelled. Part of the file format:
 * these never change, whatever the code's defaults become (test_def_data pins each by
 * value). Keys are UPPER_SNAKE, as stored enum keys are (docs/naming.md).
 */
namespace defdata {
inline constexpr double kHardMin = -std::numeric_limits<double>::infinity();
inline constexpr double kHardMax = std::numeric_limits<double>::infinity();
inline constexpr double kSoftMin = -std::numeric_limits<double>::infinity();
inline constexpr double kSoftMax = std::numeric_limits<double>::infinity();
inline constexpr double kStep = 0.0;
/** An INT's precision when the part is left out. */
inline constexpr int64_t kIntPrecision = 0;
/** Every other numeric kind's (FLOAT, VEC2 to VEC4, QUAT, MAT4). */
inline constexpr int64_t kPrecision = 3;
inline constexpr int64_t kMaxLength = 0;
inline constexpr int64_t kMinCount = 0;
inline constexpr int64_t kMaxCount = 16777216;
inline constexpr int64_t kMaxSize = 67108864;

/** An access flag and its bit in the `access` part. The bits are the format's own: a
 * PropAccess that moves keeps its bit here. */
struct AccessBit {
  PropAccess flag;
  uint64_t bit;
};
inline constexpr AccessBit kAccessBits[] = {
    {PropAccess::ReadOnly, 1},
    {PropAccess::Private, 2},
    {PropAccess::NoUndo, 4},
    {PropAccess::Optional, 8},
    {PropAccess::SaveLastValue, 16},
    {PropAccess::Animatable, 32},
    {PropAccess::NotRemembered, 64},
};
constexpr uint16_t mappedAccess()
{
  uint16_t all = 0;
  for (const AccessBit &b : kAccessBits) {
    all |= uint16_t(b.flag);
  }
  return all;
}
/* A flag without a bit would be dropped from files without a word. */
static_assert(mappedAccess() == uint16_t(kEveryPropAccess),
              "a PropAccess flag has no bit in defdata::kAccessBits");

/**
 * The format constant of `default`: the value a def of `def`'s kind and parts holds when
 * the part is left out. BOOL false; INT 0; FLOAT 0.0; STRING ""; VEC2, VEC3, VEC4 zeros;
 * QUAT (x, y, z, w) = (0, 0, 0, 1); MAT4 the identity; ENUM the first item's value (0
 * without items); FLAGS 0; POINTER and COLLECTION none; LIST empty; BYTES empty;
 * STRUCT_VALUE a struct of its fields' defaults, in order, without its Optional fields.
 */
PropValue formatDefault(const PropertyDef &def);

/** A kind's key in the `kind` part: BOOL, INT, FLOAT, STRING, ENUM, FLAGS, VEC2, VEC3,
 * VEC4, MAT4, QUAT, POINTER, COLLECTION, LIST, STRUCT_VALUE, BYTES. */
const char *kindKey(PropKind kind);
/** A subtype's key: NONE, COLOR, COLOR_GAMMA, ANGLE, DISTANCE, FACTOR, PERCENTAGE, TIME,
 * DIRECTION, EULER, XYZ, FILE_PATH, PASSWORD (the custom-property command's keys). */
const char *subtypeKey(PropSubtype subtype);
/** A unit family's key: NONE, LENGTH, ANGLE, TIME, MASS, FACTOR, ILLUMINANCE,
 * LUMINOUS_INTENSITY, LUMINANCE, EXPOSURE. */
const char *unitKey(UnitFamily unit);
/** A slider style's key: DEFAULT, SLIDER, NUMBER. */
const char *sliderKey(SliderStyle slider);
} // namespace defdata

/** How deep a def may nest as data. A List's item def (or a StructValue's fields) is one
 * level below the def that holds it. A deeper value would exceed kValueMaxDepth. */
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
