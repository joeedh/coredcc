#pragma once

/** \file
 * Paths into a List or StructValue member's value: `stops[2].position`, `stops.length`,
 * `stops[2].color[0]`. The steps are checked against the member's def when the path is
 * resolved, and walked on the value when it is read or written, so an index past a list's
 * end is found then.
 */

#include "coredcc/api/resolve.h"

#include <span>
#include <string>

namespace coredcc::detail {

using InsideStep = ResolvedPath::Step;

/** Checks `path[from..]` against `def`, a List or StructValue def, and appends a step for
 * each segment. On an error `failedAt` is the segment that doesn't fit; the caller places
 * the error there. */
Status insideSteps(const PropertyDef &def,
                   const Path &path,
                   int from,
                   litestl::util::Vector<InsideStep, 2> &out,
                   int &failedAt);

/** The def of the place the steps lead to: an item's or a field's; for a length, a
 * read-only Int; for a component, a Float with the vector's range and unit; for an enum
 * key, a Bool. */
PropertyDef insideDef(const PropertyDef &def, std::span<const InsideStep> steps);

/** How the place reads in an error: `stops[2].position`. */
std::string insidePlace(std::string_view member, std::span<const InsideStep> steps);

/** The value at the steps. OutOfRange for an index past a list's end. */
Result<PropValue> insideGet(const PropValue &whole,
                            std::string_view member,
                            std::span<const InsideStep> steps);

/** `whole` with the value at the steps replaced by `value`, which the place's def coerces
 * first. The other items and fields are the ones `whole` has. FailedPrecondition for a
 * length. */
Result<PropValue> insideSet(const Runtime &rt,
                            const PropertyDef &def,
                            const PropValue &whole,
                            std::string_view member,
                            std::span<const InsideStep> steps,
                            const PropValue &value);

} // namespace coredcc::detail
