#pragma once

/** \file
 * Unit families for numeric properties: formatting a value in a display unit, and
 * parsing user text back. Values are always stored in the family's base unit (meters,
 * radians, seconds, kilograms, factor, lux, candela, nits, EV). No expressions: one number
 * and an optional unit. Frames are in props/unit_settings.h.
 */

#include "coredcc/base/status.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace coredcc {

/**
 * What a number measures. The numbers aren't saved anywhere (files hold keys and symbols,
 * scripts names), but new families go at the end all the same.
 *
 * - Illuminance: lux (`lx`) and footcandles (`fc`).
 * - LuminousIntensity: candela (`cd`).
 * - Luminance: nits, printed as `cd/m²`; `nit`, `nits`, `nt` and `cd/m2` parse too.
 * - Exposure: exposure value at ISO 100 (`EV`, as "15 EV"), a label and nothing more. EV
 *   is a base-2 logarithm of exposure, not a multiple of a base unit, so the Unit model
 *   (a number times a scale) can convert it to nothing, and the family has this one unit
 *   with scale 1. Another unit (EV at another ISO, lux-seconds) would need an affine or
 *   logarithmic map and a calibration constant, which Unit doesn't have. It tells a
 *   property sheet that the number is an exposure, and stores it as given.
 *
 * A family that gains an enumerator also needs: its name in unitFamilyName, its key in
 * defdata::unitKey and in the `unit` input of core.customProperty.add and .edit, a TS name in
 * bind/ts/index.ts, and, if it has more than one unit, a scene field (scene_io.cc) and a
 * member of coredcc.UnitSettings (api/format.cc). tests/scene/test_unit_families.cc
 * walks every family and fails for a list that misses one.
 */
enum class UnitFamily : uint8_t {
  None,
  Length,
  Angle,
  Time,
  Mass,
  Factor,
  Illuminance,
  LuminousIntensity,
  Luminance,
  Exposure,
};
/** How many families there are: one past the last enumerator. */
inline constexpr int kUnitFamilyCount = int(UnitFamily::Exposure) + 1;

const char *unitFamilyName(UnitFamily family);
/** The family of that name, if there is one. */
std::optional<UnitFamily> unitFamilyOfName(std::string_view name);

namespace units {

struct Unit {
  /** e.g. "centimeter". */
  const char *name;
  /** What format() prints and parse() reads, e.g. "cm". */
  const char *symbol;
  /** Base units per one of this unit. */
  double scale;
  /** Whether format() puts a space before the symbol ("1 m", but "90°", "50%"). */
  bool spaced;
  /** Further spellings parse() accepts, e.g. "deg", "degrees". Null-terminated. */
  const char *const *aliases;
};

/** The units of a family, base unit first. Empty for None. */
std::span<const Unit> unitsOf(UnitFamily family);

/** A unit of `family` by symbol, name, plural name or alias, or null. */
const Unit *findUnit(UnitFamily family, std::string_view text);

/**
 * `baseValue` in `unit` (a symbol or name; the base unit if unknown), with at most
 * `precision` decimals and trailing zeros removed, e.g. "1.25 m". Family None prints the
 * bare number.
 */
std::string
format(double baseValue, UnitFamily family, std::string_view unit, int precision);

/**
 * Parses "1.5", "1.5 cm" or "-2e3mm" into base units. A bare number is in
 * `displayUnit`. Errors: no number, an unknown unit (with suggestions), trailing text, a
 * non-finite result, or an unknown `displayUnit`.
 */
Result<double>
parse(std::string_view text, UnitFamily family, std::string_view displayUnit);

} // namespace units
} // namespace coredcc

namespace litestl::binding {
/** UnitFamily, bound as an enum (props/bindings.cc), as PropKind is. */
template <> struct Binder<coredcc::UnitFamily> {
  static const BindingBase *bind();
};
} // namespace litestl::binding
