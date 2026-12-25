#pragma once

/** \file
 * Triangles in groups by their material number, for a renderer that draws a mesh in one
 * call for each material (docs/mesh-materials.md). GeometryBuffers::groupedIndices gives
 * them.
 */

#include "coredcc/scene/render_geometry.h"

#include "litestl/util/vector.h"

#include <cstdint>
#include <span>

namespace coredcc {

/** The triangles of one material number: a run of a GroupedIndices' indices. */
struct MaterialGroup {
  /** A number, or kGeometryNoMaterial. */
  uint32_t material = 0;
  uint32_t firstIndex = 0;
  uint32_t indexCount = 0;
};

/** What a renderer draws of a mesh with materials: one draw call for each group. */
struct GroupedIndices {
  /** The block's own array if its order is right already, else a sorted copy. */
  std::span<const uint32_t> indices;
  /** By number, kGeometryNoMaterial last. Only those that have triangles. */
  std::span<const MaterialGroup> groups;
  /** What to upload: all of `indices`, else the runs of it in `changed`. */
  bool changedAll = false;
  /** Sorted and apart. Empty when changedAll is set. */
  std::span<const GeometryRun> changed;
};

/**
 * Puts triangles in groups by their numbers. Inside a group they keep their order.
 *
 * - `numbers` has one for each triangle, each below kGeometryMaxMaterials or
 * kGeometryNoMaterial. This isn't looked at. Empty means that all are 0.
 * - Returns whether `sorted` was written: the indices in the order of the groups. If the
 * order is right already the groups are runs of `indices`, and `sorted` is empty and
 * holds no memory.
 * - A failed allocation ends the process, as everywhere in coredcc.
 */
bool groupByMaterial(std::span<const uint32_t> indices,
                     std::span<const uint32_t> numbers,
                     litestl::util::Vector<MaterialGroup> &groups,
                     litestl::util::Vector<uint32_t> &sorted);

} // namespace coredcc
