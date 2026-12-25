#pragma once

/** \file
 * Render geometry for scripts (scene/render_geometry.h): what a script object type's
 * `geometryFill`, `geometryChanges` and `geometryMaterialNames` slots call
 * (bind/foreign_object.h).
 *
 * - The sinks and the names are the slots' arguments, and are valid during the call only.
 * - A write that fails returns its Status, and fails the caller's update whether or not
 * the script passes it on, as a native block's does.
 * - On N-API a Float32Array or Uint32Array is read where it is. On WASM, and for any other
 * array, the values are copied in one by one.
 */

#include "coredcc/bind/facades.h"
#include "coredcc/scene/render_geometry.h"

#include <span>

namespace litestl::binding {
struct BindingManager;
}

namespace coredcc::script {

/** Which array geometrySinkRunCount and geometrySinkReadRuns mean, when not an
 * attribute's index. */
inline constexpr int32_t kGeometryPositions = -1;
inline constexpr int32_t kGeometryIndices = -2;
inline constexpr int32_t kGeometryMaterials = -3;

/** GeometrySink::writePositions: three floats per vertex, from vertex `first`. */
Status geometrySinkWritePositions(GeometrySink &sink,
                                  uint32_t first,
                                  std::span<const float> values);
/** GeometrySink::writeIndices: from index `first`. */
Status
geometrySinkWriteIndices(GeometrySink &sink, uint32_t first, std::span<const uint32_t> values);
/** GeometrySink::writeMaterials: one number for each triangle, from triangle `first`. */
Status geometrySinkWriteMaterials(GeometrySink &sink,
                                  uint32_t first,
                                  std::span<const uint32_t> numbers);
/** GeometrySink::writeAttribute. */
Status geometrySinkWriteAttribute(GeometrySink &sink,
                                  int32_t attribute,
                                  uint32_t first,
                                  std::span<const float> values);
/** The name of a wanted attribute; empty for an index that doesn't exist. */
string geometrySinkAttributeName(const GeometrySink &sink, int32_t attribute);
/** GeometrySink::setBounds: the minimum, then the maximum. */
void geometrySinkSetBounds(GeometrySink &sink,
                           double minX,
                           double minY,
                           double minZ,
                           double maxX,
                           double maxY,
                           double maxZ);
/** How many runs are wanted of `array`: kGeometryPositions, kGeometryIndices,
 * kGeometryMaterials (runs of triangles), or an attribute's index. 0 when everything is
 * wanted, and for an array that doesn't exist. */
int32_t geometrySinkRunCount(const GeometrySink &sink, int32_t array);
/** Those runs into `out`, as pairs: first, then count. InvalidArgument unless `out` has
 * two numbers for each. */
Status geometrySinkReadRuns(const GeometrySink &sink, int32_t array, std::span<uint32_t> out);

/** GeometryChangeSink::attribute. */
Status geometryChangesAttribute(GeometryChangeSink &sink,
                                const string &name,
                                uint32_t first,
                                uint32_t count);

/** MaterialNames::add. */
Status materialNamesAdd(MaterialNames &names, const string &name);

/**
 * activeAttribute (scene/active_attributes.h): the active set of `role` on `block`
 * (pointer text), empty for none. `role` is `uv`, `color`, `normal` or `tangent`.
 * NotFound for no such block, InvalidArgument for another role.
 */
StringResult activeAttribute(Context &ctx, const string &block, const string &role);
/**
 * setActiveAttribute: writes it, with no undo; an empty `set` clears. For a script host
 * that saves its own objects, when it makes or restores one. `role` is `uv`, `color` or
 * `normal`. Busy inside a script's slot and while a scene evaluates.
 *
 * FailedPrecondition for a block of a type coredcc saves: its names are saved with it, and
 * a name that appeared or went outside the history could break the undo of earlier steps.
 */
Status setActiveAttribute(Context &ctx,
                          const string &block,
                          const string &role,
                          const string &set);

/** Adds the two sinks, MaterialNames and the facades above to the bindings
 * (manager.cc). */
void addGeometryBindings(litestl::binding::BindingManager *mgr);

} // namespace coredcc::script
