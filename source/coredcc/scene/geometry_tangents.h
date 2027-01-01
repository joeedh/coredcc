#pragma once

/** \file
 * Tangents for a mesh that has none of its own, from MikkTSpace (extern/mikktspace).
 * GeometryBuffers calls it (docs/render-geometry.md, "Computed tangents").
 */

#include <cstdint>
#include <span>

namespace coredcc {

/** Why a tangent attribute holds the default instead of computed values. */
enum class TangentFallback : uint8_t {
  /** It was computed, or the block wrote it. */
  None,
  /** Its UV attribute isn't wanted, or the block doesn't have it. */
  NoUv,
  /** No triangle has area both in space and in UV: no triangles, or UVs all of one value. */
  NoUvArea,
  /** More than kTangentMaxCornersAtPosition corners at one position, or so many corners
   * at crowded positions that MikkTSpace would take several times as long as it does for
   * an ordinary mesh (kTangentMaxMeanCorners). */
  TooDense,
  /** More than kTangentMaxTriangles triangles, or more than three times as many vertices. */
  TooLarge,
  /** MikkTSpace couldn't allocate. */
  OutOfMemory,
};

/** MikkTSpace recurses once for each triangle around a vertex: past this many at one
 * position it isn't called. */
inline constexpr uint32_t kTangentMaxCornersAtPosition = 1024;
/** It also compares the triangles around a vertex pair by pair, so its time grows with the
 * square of the corners at a position, summed over positions: about 20 ns for each pair
 * (bench_geometry). That sum may be this many times the number of corners, which keeps it
 * within a few times what an ordinary mesh costs; an ordinary mesh has 6. */
inline constexpr uint32_t kTangentMaxMeanCorners = 64;
/** A sum under this is let through whatever the mesh's size: a third of a second. */
inline constexpr uint64_t kTangentDenseFloor = uint64_t(1) << 24;
/** Its sizes are 32-bit products on WASM, and it needs about 300 bytes for each triangle
 * while it runs. */
inline constexpr uint32_t kTangentMaxTriangles = 1u << 24;

namespace detail {

/** One mesh: three floats for each vertex's position and unit normal, two for its UV, and
 * three indices for each triangle, each below the vertex count. All finite. */
struct TangentMesh {
  std::span<const float> positions;
  std::span<const float> normals;
  std::span<const float> uvs;
  std::span<const uint32_t> indices;
};

struct TangentResult {
  TangentFallback fallback = TangentFallback::None;
  /** Vertices whose corners wanted different tangents, of which the first was kept. */
  uint32_t conflicts = 0;
};

/**
 * Writes four floats for each vertex to `out`: x, y, z of unit length at a right angle to
 * the vertex's normal, and a w of 1 or -1, with the bitangent `w * cross(normal, tangent)`.
 *
 * - A triangle with two corners at one position isn't given to MikkTSpace. One with no
 * area in UV is, and what comes back for its corners isn't used. The others are good.
 * - A vertex gets the tangent of its first good corner, in index order. A later good
 *   corner that differs (in sign, or by more than two degrees) makes a conflict.
 * - A vertex with no good corner (or whose answer has no length) gets a vector at a right
 *   angle to its normal, and a w of 1.
 * - When the result is a fallback, `out` isn't written.
 */
TangentResult computeTangents(const TangentMesh &mesh, std::span<float> out);

} // namespace detail

} // namespace coredcc
