#pragma once

/* The test app's box data type, `testapp.Box` (TA3): a cube of a half-size, with bounds
 * (Spatial, so it can be picked), an overlay (OverlayDrawable, so it can be seen) and
 * triangles (RenderGeometry, so it can be rendered). */
#include "coredcc/api/context.h"
#include "coredcc/lib/library.h"
#include "coredcc/scene/render_geometry.h"

#include <string>

namespace testapp {

struct Box {
  double half = 0.5;
};

/** Registers the block type, its capabilities and its struct (`size`). */
void registerBoxes(coredcc::Runtime &rt);
/** A new box block (a GC root until an object uses it), as pointer text for an
 * invocation's `data` input; empty on failure. */
std::string createBox(coredcc::Context &ctx, double half);
/** Writes a box around the origin, for RenderGeometry::fill: 24 vertices, each face its
 * own four, with `normal` and `uv`. */
coredcc::Status fillBox(coredcc::GeometrySink &sink, const coredcc::double3 &half);

} // namespace testapp
