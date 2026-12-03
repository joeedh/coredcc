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
  /** More than kTangentMaxCornersAtPosition corners at one position. */
  TooDense,
  /** More than kTangentMaxTriangles triangles. */
  TooLarge,
  /** MikkTSpace couldn't allocate. */
  OutOfMemory,
};

/** MikkTSpace recurses once for each triangle around a vertex, and compares the triangles
 * around it pair by pair: past this it isn't called. */
inline constexpr uint32_t kTangentMaxCornersAtPosition = 1024;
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
 * corner that differs (another sign, or more than two degrees away) makes a conflict.
 * - A vertex with no good corner, or whose answer has no length, gets a vector at a right
 * angle to its normal, and a w of 1.
 * - With a fallback, `out` isn't written.
 */
TangentResult computeTangents(const TangentMesh &mesh, std::span<float> out);

} // namespace detail

} // namespace coredcc
