#pragma once

/* The test app's box data type, `testapp.Box` (TA3): a cube of a half-size, with bounds
 * (Spatial, so it can be picked), an overlay (OverlayDrawable, so it can be seen) and
 * triangles (RenderGeometry, so it can be rendered) of two materials: its faces across z
 * are `cap`, number 0, and the other four `side`, number 1. */
#include "coredcc/api/context.h"
#include "coredcc/lib/library.h"
#include "coredcc/scene/pick.h"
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
 * own four, with `normal` and `uv`. It writes no material numbers. */
coredcc::Status fillBox(coredcc::GeometrySink &sink, const coredcc::double3 &half);
/** Writes the material numbers of such a box after fillBox: 0 for its faces across z, and
 * 1 for the other four. */
coredcc::Status writeBoxMaterials(coredcc::GeometrySink &sink);
/** A corner of the same box: `face` is axis * 2, and 1 more for the positive side. The
 * corners 0 to 3 are counter-clockwise from outside. */
coredcc::double3 boxCorner(int face, int corner, const coredcc::double3 &half);
/** Gives the same triangles to a pick, as Face elements 0 to 5. */
void pickBox(coredcc::PickSink &sink, const coredcc::double3 &half);

} // namespace testapp
