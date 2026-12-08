#pragma once

/** \file
 * The check setValue makes of the Pointers in a value that a member keeps
 * (ValueAccessor::getStored): a List or StructValue with pointers inside.
 */

#include "coredcc/api/resolve.h"

#include <string_view>

namespace coredcc::detail {

/**
 * Whether each Pointer in `value` may be written to the member: it resolves to a struct of
 * its place's target, as a Pointer member's new target must. A Pointer that `stored` (the
 * member's stored view) already has passes without resolving, so a write of one item of a
 * list keeps the links to blocks that aren't Live.
 *
 * `value` is what coerce made of the input for `def`. An error names the place:
 * `materials[3]: ...`.
 *
 * "Already has" compares 64-bit hashes of the targets, in the order of the walk first and
 * then in a sorted copy, made once and only when a pointer isn't where it was.
 */
Status checkKeptTargets(Context &ctx,
                        const PropertyDef &def,
                        std::string_view member,
                        const PropValue &value,
                        const PropValue &stored);

} // namespace coredcc::detail
