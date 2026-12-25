#pragma once

/** \file
 * (internal) What the parts of GeometryBuffers share: its errors, and lists of runs.
 */

#include "coredcc/base/status.h"
#include "coredcc/scene/render_geometry.h"

#include <string>

namespace coredcc::detail {

/** An error of GeometryBuffers, which its message says. */
Status bufferError(StatusCode code, const std::string &what);

/** Sorts the runs and joins those that touch or overlap. */
void joinRuns(GeometryRuns &runs);
/** Cuts sorted runs off at `size`. */
void clipRuns(GeometryRuns &runs, uint32_t size);
void addRuns(GeometryRuns &into, const GeometryRuns &from);
/** The counts, added up. */
size_t totalOf(const GeometryRuns &runs);

} // namespace coredcc::detail
