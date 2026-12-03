#include "coredcc/scene/geometry_tangents.h"

#include "mikktspace.h"

#include <cmath>
#include <cstring>
#include <vector>

namespace coredcc::detail {

namespace {

constexpr uint8_t kSet = 1;
constexpr uint8_t kConflict = 2;
/* The cosine of two degrees: tangents nearer than that are one. */
constexpr float kSameCos = 0.9994f;
/* MikkTSpace tests against FLT_MIN; this leaves room for rounding that differs from its. */
constexpr float kTiny = 1e-30f;

/* What the callbacks read and write. */
struct Job {
  const TangentMesh *mesh = nullptr;
  std::span<float> out;
  /* The triangles given to MikkTSpace, by their number in the mesh. */
  std::vector<uint32_t> faces;
  /* For each triangle of the mesh, whether its corners' answers are used. */
  std::vector<uint8_t> good;
  /* For each vertex: kSet, kConflict. */
  std::vector<uint8_t> state;
  uint32_t conflicts = 0;
  /* A callback was asked for a face or a corner that doesn't exist. */
  bool broken = false;
};

Job &jobOf(const SMikkTSpaceContext *context)
{
  return *static_cast<Job *>(context->m_pUserData);
}

/* The vertex of a corner; false, and a broken job, for one that doesn't exist. */
bool vertexOf(Job &job, int face, int corner, uint32_t &vertex)
{
  if (face < 0 || size_t(face) >= job.faces.size() || corner < 0 || corner > 2) {
    job.broken = true;
    return false;
  }
  vertex = job.mesh->indices[size_t(job.faces[size_t(face)]) * 3 + size_t(corner)];
  return true;
}

int faceCount(const SMikkTSpaceContext *context)
{
  return int(jobOf(context).faces.size());
}

int cornersOfFace(const SMikkTSpaceContext *, const int)
{
  return 3;
}

/* Copies `count` floats of a corner's vertex from `values`; zeros for a corner that
 * doesn't exist. */
void readCorner(const SMikkTSpaceContext *context,
                std::span<const float> values,
                size_t count,
                float out[],
                int face,
                int corner)
{
  Job &job = jobOf(context);
  uint32_t vertex = 0;
  if (!vertexOf(job, face, corner, vertex)) {
    memset(out, 0, count * sizeof(float));
    return;
  }
  memcpy(out, values.data() + size_t(vertex) * count, count * sizeof(float));
}

void position(const SMikkTSpaceContext *context, float out[], const int face, const int corner)
{
  readCorner(context, jobOf(context).mesh->positions, 3, out, face, corner);
}

void normal(const SMikkTSpaceContext *context, float out[], const int face, const int corner)
{
  readCorner(context, jobOf(context).mesh->normals, 3, out, face, corner);
}

void texCoord(const SMikkTSpaceContext *context, float out[], const int face, const int corner)
{
  readCorner(context, jobOf(context).mesh->uvs, 2, out, face, corner);
}

/* MikkTSpace calls this for every corner, face by face in order, when all else is done:
 * so the first good corner of a vertex in index order is the one kept. */
void setTangent(const SMikkTSpaceContext *context,
                const float tangent[],
                const float sign,
                const int face,
                const int corner)
{
  Job &job = jobOf(context);
  uint32_t vertex = 0;
  if (!vertexOf(job, face, corner, vertex) || !job.good[job.faces[size_t(face)]]) {
    return;
  }
  float *kept = job.out.data() + size_t(vertex) * 4;
  uint8_t &state = job.state[vertex];
  if (!(state & kSet)) {
    kept[0] = tangent[0];
    kept[1] = tangent[1];
    kept[2] = tangent[2];
    kept[3] = sign;
    state |= kSet;
    return;
  }
  if (state & kConflict) {
    return;
  }
  const float dot = kept[0] * tangent[0] + kept[1] * tangent[1] + kept[2] * tangent[2];
  /* Written so that a NaN is a conflict. */
  if (kept[3] != sign || !(dot >= kSameCos)) {
    state |= kConflict;
    job.conflicts++;
  }
}

bool samePoint(const float *a, const float *b)
{
  return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

/* Whether MikkTSpace gives this triangle's corners answers of their own: its test for a
 * triangle with area in UV (InitTriInfo), with kTiny for its FLT_MIN. */
bool hasUvArea(const float *p0,
               const float *p1,
               const float *p2,
               const float *t0,
               const float *t1,
               const float *t2)
{
  const float t21x = t1[0] - t0[0], t21y = t1[1] - t0[1];
  const float t31x = t2[0] - t0[0], t31y = t2[1] - t0[1];
  const float area = std::fabs(t21x * t31y - t21y * t31x);
  if (!(area > kTiny)) {
    return false;
  }
  float os2 = 0.0f, ot2 = 0.0f;
  for (int k = 0; k < 3; k++) {
    const float d1 = p1[k] - p0[k], d2 = p2[k] - p0[k];
    const float os = t31y * d1 - t21y * d2;
    const float ot = t21x * d2 - t31x * d1;
    os2 += os * os;
    ot2 += ot * ot;
  }
  return std::sqrt(os2) / area > kTiny && std::sqrt(ot2) / area > kTiny;
}

uint32_t hashPoint(const float *p)
{
  uint32_t h = 2166136261u;
  for (int k = 0; k < 3; k++) {
    /* -0 and 0 are one position. */
    const float f = p[k] + 0.0f;
    uint32_t bits;
    memcpy(&bits, &f, sizeof(bits));
    h = (h ^ bits) * 16777619u;
    h ^= h >> 15;
  }
  /* Mixed once more, so that the last coordinate doesn't choose the slot by itself. */
  h = (h ^ (h >> 16)) * 0x85ebca6bu;
  h = (h ^ (h >> 13)) * 0xc2b2ae35u;
  return h ^ (h >> 16);
}

/* Whether the triangles in `faces` crowd too many corners at one position for MikkTSpace:
 * more than `limit` at one, or squares of the counts that add up past the budget. */
bool tooDense(const TangentMesh &mesh, const std::vector<uint32_t> &faces, uint32_t limit)
{
  const size_t vertexCount = mesh.positions.size() / 3;
  /* Corners at each vertex, then added up over the vertices that share a position. */
  std::vector<uint32_t> corners(vertexCount, 0);
  for (uint32_t face : faces) {
    for (size_t k = 0; k < 3; k++) {
      if (++corners[mesh.indices[size_t(face) * 3 + k]] > limit) {
        return true;
      }
    }
  }
  size_t slots = 16;
  while (slots < vertexCount * 2) {
    slots = slots * 2;
  }
  /* The first vertex seen at each position, plus one; 0 for an empty slot. */
  std::vector<uint32_t> table(slots, 0);
  const float *positions = mesh.positions.data();
  /* A table half empty is found in a step or two. Positions made to share their slots
   * would take a step for each pair: such a mesh is refused. */
  size_t steps = 0;
  const size_t mostSteps = vertexCount * 64 + 1024;
  for (size_t v = 0; v < vertexCount; v++) {
    if (corners[v] == 0) {
      continue;
    }
    const float *p = positions + v * 3;
    size_t slot = hashPoint(p) & (slots - 1);
    while (table[slot] != 0 && !samePoint(positions + size_t(table[slot] - 1) * 3, p)) {
      slot = (slot + 1) & (slots - 1);
      if (++steps > mostSteps) {
        return true;
      }
    }
    if (table[slot] == 0) {
      table[slot] = uint32_t(v) + 1;
      continue;
    }
    uint32_t &total = corners[table[slot] - 1];
    total += corners[v];
    /* Counted at the first vertex of the position. */
    corners[v] = 0;
    if (total > limit) {
      return true;
    }
  }
  uint64_t pairs = 0;
  for (size_t v = 0; v < vertexCount; v++) {
    pairs += uint64_t(corners[v]) * corners[v];
  }
  const uint64_t budget = uint64_t(faces.size()) * 3 * kTangentMaxMeanCorners;
  return pairs > (budget > kTangentDenseFloor ? budget : kTangentDenseFloor);
}

/* A unit vector at a right angle to the unit vector `n`, with a w of 1. */
void perpendicular(const float *n, float *out)
{
  /* The axis the normal leans on least, less its part along the normal. */
  int axis = 0;
  if (std::fabs(n[1]) < std::fabs(n[axis])) {
    axis = 1;
  }
  if (std::fabs(n[2]) < std::fabs(n[axis])) {
    axis = 2;
  }
  float t[3] = {0.0f, 0.0f, 0.0f};
  t[axis] = 1.0f;
  const float along = n[axis];
  float len2 = 0.0f;
  for (int k = 0; k < 3; k++) {
    t[k] -= n[k] * along;
    len2 += t[k] * t[k];
  }
  /* A unit normal leaves at least two thirds; anything else isn't one. */
  const bool ok = len2 > 0.25f;
  const float scale = ok ? 1.0f / std::sqrt(len2) : 0.0f;
  out[0] = ok ? t[0] * scale : 1.0f;
  out[1] = t[1] * scale;
  out[2] = t[2] * scale;
  out[3] = 1.0f;
}

/* Makes a vertex's answer unit length and at a right angle to its normal; false for one
 * that has no length left, or isn't finite. */
bool settle(const float *n, float *t)
{
  const float along = t[0] * n[0] + t[1] * n[1] + t[2] * n[2];
  float v[3];
  float len2 = 0.0f;
  for (int k = 0; k < 3; k++) {
    v[k] = t[k] - n[k] * along;
    len2 += v[k] * v[k];
  }
  /* MikkTSpace gives unit length or nothing; a quarter of it left is nothing. A NaN
   * fails too. */
  if (!(len2 > 0.0625f && len2 < 4.0f)) {
    return false;
  }
  const float scale = 1.0f / std::sqrt(len2);
  t[0] = v[0] * scale;
  t[1] = v[1] * scale;
  t[2] = v[2] * scale;
  return true;
}

} // namespace

TangentResult computeTangents(const TangentMesh &mesh, std::span<float> out)
{
  TangentResult result;
  const size_t vertexCount = mesh.positions.size() / 3;
  const size_t triangleCount = mesh.indices.size() / 3;
  const float *positions = mesh.positions.data();
  const float *uvs = mesh.uvs.data();

  /* Before anything of the mesh's size is allocated here. */
  if (triangleCount > kTangentMaxTriangles ||
      vertexCount > size_t(kTangentMaxTriangles) * 3)
  {
    result.fallback = TangentFallback::TooLarge;
    return result;
  }
  Job job;
  job.mesh = &mesh;
  job.out = out;
  job.good.assign(triangleCount, 0);
  size_t goodCount = 0;
  for (size_t t = 0; t < triangleCount; t++) {
    const uint32_t *ix = mesh.indices.data() + t * 3;
    const float *p0 = positions + size_t(ix[0]) * 3;
    const float *p1 = positions + size_t(ix[1]) * 3;
    const float *p2 = positions + size_t(ix[2]) * 3;
    if (samePoint(p0, p1) || samePoint(p0, p2) || samePoint(p1, p2)) {
      continue;
    }
    job.faces.push_back(uint32_t(t));
    if (hasUvArea(p0,
                  p1,
                  p2,
                  uvs + size_t(ix[0]) * 2,
                  uvs + size_t(ix[1]) * 2,
                  uvs + size_t(ix[2]) * 2))
    {
      job.good[t] = 1;
      goodCount++;
    }
  }
  if (goodCount == 0) {
    result.fallback = TangentFallback::NoUvArea;
    return result;
  }
  if (tooDense(mesh, job.faces, kTangentMaxCornersAtPosition)) {
    result.fallback = TangentFallback::TooDense;
    return result;
  }

  job.state.assign(vertexCount, 0);
  SMikkTSpaceInterface callbacks = {};
  callbacks.m_getNumFaces = faceCount;
  callbacks.m_getNumVerticesOfFace = cornersOfFace;
  callbacks.m_getPosition = position;
  callbacks.m_getNormal = normal;
  callbacks.m_getTexCoord = texCoord;
  callbacks.m_setTSpaceBasic = setTangent;
  SMikkTSpaceContext context = {};
  context.m_pInterface = &callbacks;
  context.m_pUserData = &job;
  if (!genTangSpaceDefault(&context) || job.broken) {
    result.fallback = TangentFallback::OutOfMemory;
    return result;
  }

  const float *normals = mesh.normals.data();
  for (size_t v = 0; v < vertexCount; v++) {
    float *t = out.data() + v * 4;
    const float *n = normals + v * 3;
    if (!(job.state[v] & kSet) || !settle(n, t)) {
      perpendicular(n, t);
    }
  }
  result.conflicts = job.conflicts;
  return result;
}

} // namespace coredcc::detail
