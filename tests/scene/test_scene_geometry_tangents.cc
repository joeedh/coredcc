/* Tangents that GeometryBuffers computes with MikkTSpace for a block that writes none (A3,
 * stage G5): their values, which corner a shared vertex takes, the conflicts counted, the
 * triangles that don't count, the fallbacks, and when they are computed again. */
#include "scene_doc.h"

#include "coredcc/scene/geometry_buffers.h"
#include "coredcc/scene/render_geometry.h"

#include "mikktspace.h"

#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <vector>

test_init;

using namespace scene_test;

namespace {

/* Any triangles, with attributes by name: test.Mesh. What `changes` tells is the test's to
 * say. */
struct Mesh {
  std::vector<float> positions;
  std::vector<uint32_t> indices;
  std::map<std::string, std::vector<float>> attributes;
  double versionValue = 1.0;
  std::function<void(GeometryChangeSink &)> tell;
  /* Writes everything, whatever is asked. */
  bool writeAll = false;
  bool failFill = false;

  uint32_t vertices() const
  {
    return uint32_t(positions.size() / 3);
  }
  uint32_t vertex(float x, float y, float z, float u, float v)
  {
    positions.insert(positions.end(), {x, y, z});
    std::vector<float> &uvs = attributes["uv"];
    uvs.insert(uvs.end(), {u, v});
    return vertices() - 1;
  }
  void triangle(uint32_t a, uint32_t b, uint32_t c)
  {
    indices.insert(indices.end(), {a, b, c});
  }
  /* The same value of `name` for every vertex. */
  void all(const char *name, std::vector<float> value)
  {
    std::vector<float> &values = attributes[name];
    values.clear();
    for (uint32_t v = 0; v < vertices(); v++) {
      values.insert(values.end(), value.begin(), value.end());
    }
  }

  double version() const
  {
    return versionValue;
  }
  Status fill(GeometrySink &sink) const
  {
    if (failFill) {
      return Status::error(StatusCode::Internal, "the mesh refuses");
    }
    CDCC_TRY(sink.begin(vertices(), uint32_t(indices.size())));
    const bool all = sink.wantsAll() || writeAll;
    GeometryRuns whole, wholeIndices;
    whole.append(GeometryRun{0, vertices()});
    wholeIndices.append(GeometryRun{0, uint32_t(indices.size())});
    for (const GeometryRun &r : all ? whole : sink.positionRuns()) {
      CDCC_TRY(sink.writePositions(
          r.first, std::span<const float>(positions.data() + size_t(r.first) * 3, size_t(r.count) * 3)));
    }
    for (const GeometryRun &r : all ? wholeIndices : sink.indexRuns()) {
      CDCC_TRY(sink.writeIndices(
          r.first, std::span<const uint32_t>(indices.data() + r.first, r.count)));
    }
    for (int a = 0; a < sink.attributeCount(); a++) {
      const auto found = attributes.find(std::string(sink.attributeName(a)));
      if (found == attributes.end()) {
        continue;
      }
      const size_t n = size_t(sink.attributeComponentCount(a));
      for (const GeometryRun &r : all ? whole : sink.attributeRuns(a)) {
        CDCC_TRY(sink.writeAttribute(
            a,
            r.first,
            std::span<const float>(found->second.data() + size_t(r.first) * n, size_t(r.count) * n)));
      }
    }
    return Status();
  }
  void changes(double, GeometryChangeSink &sink) const
  {
    if (tell) {
      tell(sink);
    } else {
      sink.all();
    }
  }
  static lbt::Struct<Mesh> *defineBindings()
  {
    auto *st = new lbt::Struct<Mesh>("test::Mesh", sizeof(Mesh));
    BIND_STRUCT_METHOD(st, version, MARGS());
    BIND_STRUCT_METHOD(st, fill, MARGS("sink"));
    BIND_STRUCT_METHOD(st, changes, MARGS("since", "sink"));
    return st;
  }
};

GeometryAttribute attribute(const char *name)
{
  GeometryAttribute a;
  a.name = name;
  const int own = geometryRoleComponentCount(parseGeometryName(name).role);
  a.componentCount = own ? own : 1;
  return a;
}

/* A document with one mesh and buffers for it. The tangent is asked for first, before
 * what it is made from. */
struct MeshDoc : Doc {
  BlockHandle block;
  GeometryBuffers b;

  explicit MeshDoc(std::vector<const char *> names = {"tangent", "uv", "normal"})
  {
    addSlotType("test.Mesh");
    must(registerImpl<RenderGeometry, Mesh>(rt, "test.Mesh"));
    block = addSlot<Mesh>("test.Mesh", "M");
    std::vector<GeometryAttribute> wanted;
    for (const char *name : names) {
      wanted.push_back(attribute(name));
    }
    must(b.init(wanted));
  }
  Mesh &mesh()
  {
    return *static_cast<Mesh *>(slot(block).data);
  }
  /* An update that has to work and leave valid buffers. */
  void update()
  {
    must(b.update(*ctx, block));
    must(b.validate());
  }
  /* Another version, with this to tell. */
  void next(std::function<void(GeometryChangeSink &)> tell = nullptr)
  {
    mesh().versionValue += 1.0;
    mesh().tell = std::move(tell);
    update();
  }
  int index(const char *name) const
  {
    for (int i = 0; i < b.attributeCount(); i++) {
      if (std::string_view(b.attributeInfo(i).name.c_str()) == name) {
        return i;
      }
    }
    return -1;
  }
  /* A vertex's tangent. */
  const float *tangent(uint32_t vertex, const char *name = "tangent") const
  {
    return b.attribute(index(name)).data() + size_t(vertex) * 4;
  }
};

bool isNear(const float *t, float x, float y, float z, float w, float eps = 1e-6f)
{
  const bool ok = std::fabs(t[0] - x) < eps && std::fabs(t[1] - y) < eps &&
                  std::fabs(t[2] - z) < eps && t[3] == w;
  if (!ok) {
    fprintf(stderr, "  got %g %g %g %g, wanted %g %g %g %g\n", t[0], t[1], t[2], t[3], x, y, z, w);
  }
  return ok;
}

/* A unit square in x and y. `u` is x, or -x when mirrored; `v` is y. */
void addPlane(Mesh &m, bool mirrored = false)
{
  const float s = mirrored ? -1.0f : 1.0f;
  const uint32_t a = m.vertex(0, 0, 0, 0, 0);
  const uint32_t b = m.vertex(1, 0, 0, s, 0);
  const uint32_t c = m.vertex(1, 1, 0, s, 1);
  const uint32_t d = m.vertex(0, 1, 0, 0, 1);
  m.triangle(a, b, c);
  m.triangle(a, c, d);
}

/* Two squares side by side whose `u` is the distance from the line between them: the
 * right one's tangent is +x, the left one's -x with the other sign. The vertices on the
 * line are shared (0 and 3), or given twice. */
void addMirroredPair(Mesh &m, bool shared)
{
  addPlane(m);
  const uint32_t a = shared ? 0 : m.vertex(0, 0, 0, 0, 0);
  const uint32_t d = shared ? 3 : m.vertex(0, 1, 0, 0, 1);
  const uint32_t e = m.vertex(-1, 0, 0, 1, 0);
  const uint32_t f = m.vertex(-1, 1, 0, 1, 1);
  m.triangle(e, a, d);
  m.triangle(e, d, f);
}

/* A unit sphere of `rings` by `segments`, its seam's vertices given twice. Each pole is one
 * vertex for each triangle that touches it, or one vertex for all of them. */
void addSphere(Mesh &m, int rings, int segments, bool sharedPoles)
{
  const float pi = 3.14159265358979f;
  std::vector<std::vector<uint32_t>> grid(size_t(rings) + 1);
  for (int i = 0; i <= rings; i++) {
    const float phi = pi * float(i) / float(rings);
    const bool pole = i == 0 || i == rings;
    for (int j = 0; j <= segments; j++) {
      if (pole && sharedPoles && j > 0) {
        grid[size_t(i)].push_back(grid[size_t(i)][0]);
        continue;
      }
      const float theta = 2.0f * pi * float(j) / float(segments);
      const float u = pole && sharedPoles ? 0.5f : (float(j) + (pole ? 0.5f : 0.0f)) / float(segments);
      grid[size_t(i)].push_back(m.vertex(std::sin(phi) * std::cos(theta),
                                         std::sin(phi) * std::sin(theta),
                                         std::cos(phi),
                                         u,
                                         float(i) / float(rings)));
    }
  }
  for (int i = 0; i < rings; i++) {
    for (int j = 0; j < segments; j++) {
      const uint32_t a = grid[size_t(i)][size_t(j)], b = grid[size_t(i) + 1][size_t(j)];
      const uint32_t c = grid[size_t(i) + 1][size_t(j) + 1], d = grid[size_t(i)][size_t(j) + 1];
      if (i != rings - 1) {
        m.triangle(a, b, c);
      }
      if (i != 0) {
        m.triangle(a, c, d);
      }
    }
  }
}

/* ---- MikkTSpace called directly, for the same corners ---- */

struct Direct {
  const Mesh *mesh;
  const float *normals;
  /* Four floats for each corner. */
  std::vector<float> out;

  uint32_t vertexOf(int face, int corner) const
  {
    return mesh->indices[size_t(face) * 3 + size_t(corner)];
  }
};

Direct &directOf(const SMikkTSpaceContext *c)
{
  return *static_cast<Direct *>(c->m_pUserData);
}

std::vector<float> mikkDirect(const Mesh &mesh, const float *normals)
{
  Direct d{&mesh, normals, std::vector<float>(mesh.indices.size() * 4, 0.0f)};
  SMikkTSpaceInterface callbacks = {};
  callbacks.m_getNumFaces = [](const SMikkTSpaceContext *c) {
    return int(directOf(c).mesh->indices.size() / 3);
  };
  callbacks.m_getNumVerticesOfFace = [](const SMikkTSpaceContext *, const int) { return 3; };
  callbacks.m_getPosition = [](const SMikkTSpaceContext *c, float out[], const int f, const int k) {
    memcpy(out, directOf(c).mesh->positions.data() + size_t(directOf(c).vertexOf(f, k)) * 3, 12);
  };
  callbacks.m_getNormal = [](const SMikkTSpaceContext *c, float out[], const int f, const int k) {
    memcpy(out, directOf(c).normals + size_t(directOf(c).vertexOf(f, k)) * 3, 12);
  };
  callbacks.m_getTexCoord = [](const SMikkTSpaceContext *c, float out[], const int f, const int k) {
    const std::vector<float> &uvs = directOf(c).mesh->attributes.at("uv");
    memcpy(out, uvs.data() + size_t(directOf(c).vertexOf(f, k)) * 2, 8);
  };
  callbacks.m_setTSpaceBasic = [](const SMikkTSpaceContext *c,
                                  const float t[],
                                  const float sign,
                                  const int f,
                                  const int k) {
    float *o = directOf(c).out.data() + (size_t(f) * 3 + size_t(k)) * 4;
    o[0] = t[0];
    o[1] = t[1];
    o[2] = t[2];
    o[3] = sign;
  };
  SMikkTSpaceContext context = {};
  context.m_pInterface = &callbacks;
  context.m_pUserData = &d;
  test_assert(genTangSpaceDefault(&context));
  return d.out;
}

/* Every corner's tangent in the buffers is what MikkTSpace gives that corner. */
bool matchesDirect(const MeshDoc &d, const Mesh &mesh)
{
  const std::vector<float> direct =
      mikkDirect(mesh, d.b.attribute(d.index("normal")).data());
  for (size_t corner = 0; corner < mesh.indices.size(); corner++) {
    const float *want = direct.data() + corner * 4;
    if (!isNear(d.tangent(mesh.indices[corner]), want[0], want[1], want[2], want[3], 1e-5f)) {
      return false;
    }
  }
  return true;
}

/* ---- values ---- */

void testValues()
{
  {
    MeshDoc d;
    addPlane(d.mesh());
    d.update();
    const int t = d.index("tangent");
    test_assert(d.b.attributeSource(t) == AttributeSource::Computed && !d.b.attributeGiven(t));
    test_assert(d.b.tangentFallback(t) == TangentFallback::None && d.b.tangentConflicts(t) == 0);
    /* Normals came from the triangles; the block wrote the UVs. */
    test_assert(d.b.attributeSource(d.index("normal")) == AttributeSource::Computed);
    test_assert(d.b.attributeSource(d.index("uv")) == AttributeSource::Given);
    for (uint32_t v = 0; v < 4; v++) {
      test_assert(isNear(d.tangent(v), 1, 0, 0, 1));
    }
  }
  {
    /* `u` the other way: the tangent turns, and the sign with it, so the bitangent
     * `w * cross(normal, tangent)` still points the way `v` grows. */
    MeshDoc d;
    addPlane(d.mesh(), true);
    d.update();
    for (uint32_t v = 0; v < 4; v++) {
      test_assert(isNear(d.tangent(v), -1, 0, 0, -1));
    }
  }
}

void testAgainstMikkTSpace()
{
  {
    MeshDoc d;
    addPlane(d.mesh());
    d.update();
    test_assert(matchesDirect(d, d.mesh()));
  }
  {
    MeshDoc d;
    addSphere(d.mesh(), 6, 12, false);
    d.update();
    test_assert(d.b.attributeSource(d.index("tangent")) == AttributeSource::Computed);
    test_assert(d.b.tangentConflicts(d.index("tangent")) == 0);
    test_assert(matchesDirect(d, d.mesh()));
  }
  {
    MeshDoc d;
    addMirroredPair(d.mesh(), false);
    d.update();
    test_assert(d.b.tangentConflicts(d.index("tangent")) == 0);
    test_assert(matchesDirect(d, d.mesh()));
  }
}

/* ---- one vertex, several corners ---- */

void testConflicts()
{
  {
    /* The line's two vertices are shared: each keeps the tangent of the side that comes
     * first in the indices, and is counted. */
    MeshDoc d;
    addMirroredPair(d.mesh(), true);
    d.update();
    const int t = d.index("tangent");
    test_assert(d.b.tangentConflicts(t) == 2);
    test_assert(isNear(d.tangent(0), 1, 0, 0, 1) && isNear(d.tangent(3), 1, 0, 0, 1));
    test_assert(isNear(d.tangent(1), 1, 0, 0, 1) && isNear(d.tangent(4), -1, 0, 0, -1));

    /* The other side first: its tangent is the one kept. Only the indices changed. */
    Mesh &m = d.mesh();
    std::vector<uint32_t> swapped(m.indices.begin() + 6, m.indices.end());
    swapped.insert(swapped.end(), m.indices.begin(), m.indices.begin() + 6);
    m.indices = swapped;
    d.b.clearChanged();
    d.next([](GeometryChangeSink &sink) { must(sink.indices(0, 12)); });
    test_assert(isNear(d.tangent(0), -1, 0, 0, -1) && isNear(d.tangent(3), -1, 0, 0, -1));
    test_assert(d.b.tangentConflicts(t) == 2 && !d.b.changedAll());
    test_assert(d.b.changedAttribute(t).size() == 1 && d.b.changedAttribute(t)[0].count == 6);
  }
  {
    /* Three triangles that touch at vertex 0 and share no edge, each with `u` along
     * another direction: one vertex in conflict, counted once. */
    MeshDoc d;
    Mesh &m = d.mesh();
    const uint32_t o = m.vertex(0, 0, 0, 0, 0);
    m.triangle(o, m.vertex(1, 0, 0, 1, 0), m.vertex(1, 1, 0, 1, 1));    /* u is x */
    m.triangle(o, m.vertex(-1, 1, 0, 1, 1), m.vertex(-1, 0, 0, 0, 1));  /* u is y */
    m.triangle(o, m.vertex(0, -1, 0, 0, 1), m.vertex(1, -1, 0, -1, 1)); /* u is -x */
    d.update();
    test_assert(d.b.tangentConflicts(d.index("tangent")) == 1);
    test_assert(isNear(d.tangent(o), 1, 0, 0, 1));
  }
  {
    /* Each pole as one vertex with one UV: whatever MikkTSpace makes of the triangles
     * around it, every tangent is still unit length and at a right angle (validate). */
    MeshDoc d;
    addSphere(d.mesh(), 6, 12, true);
    d.update();
    test_assert(d.b.attributeSource(d.index("tangent")) == AttributeSource::Computed);
  }
}

/* ---- triangles that don't count ---- */

void testTrianglesThatDontCount()
{
  {
    /* The first triangle has one UV for its corners, and MikkTSpace gives such a corner a
     * made-up 1, 0, 0 with a sign of -1. Vertex 0 takes the second triangle's answer. */
    MeshDoc d;
    Mesh &m = d.mesh();
    const uint32_t o = m.vertex(0, 0, 0, 0, 0);
    m.triangle(o, m.vertex(1, 0, 0, 0, 0), m.vertex(0, 1, 0, 0, 0));
    m.triangle(o, m.vertex(-1, 0, 0, -1, 0), m.vertex(0, -1, 0, 0, -1));
    d.update();
    const int t = d.index("tangent");
    test_assert(d.b.tangentConflicts(t) == 0);
    test_assert(isNear(d.tangent(o), 1, 0, 0, 1));
    /* Vertices of that triangle alone have no answer: a vector at a right angle, w of 1. */
    test_assert(d.tangent(1)[3] == 1.0f && d.tangent(2)[3] == 1.0f);
  }
  {
    /* A vertex that no triangle uses, beside a good mesh. */
    MeshDoc d;
    addPlane(d.mesh());
    const uint32_t loose = d.mesh().vertex(5, 5, 5, 0.25f, 0.75f);
    d.update();
    test_assert(d.b.attributeSource(d.index("tangent")) == AttributeSource::Computed);
    test_assert(d.tangent(loose)[3] == 1.0f && isNear(d.tangent(0), 1, 0, 0, 1));
  }
  {
    /* Normals the block wrote along the way `u` grows: the tangent projects to nothing,
     * and a vector at a right angle stands in. */
    MeshDoc d;
    addPlane(d.mesh());
    d.mesh().all("normal", {1, 0, 0});
    d.update();
    for (uint32_t v = 0; v < 4; v++) {
      test_assert(std::fabs(d.tangent(v)[0]) < 1e-6f && d.tangent(v)[3] == 1.0f);
    }
  }
  {
    /* A triangle with two corners at one position, next to a good one: it isn't given to
     * MikkTSpace, and the good one's tangents are as without it. */
    MeshDoc d;
    addPlane(d.mesh());
    const uint32_t twin = d.mesh().vertex(0, 0, 0, 0.5f, 0.5f);
    d.mesh().triangle(0, twin, 1);
    d.update();
    test_assert(d.b.tangentConflicts(d.index("tangent")) == 0 && isNear(d.tangent(0), 1, 0, 0, 1));
    test_assert(d.tangent(twin)[3] == 1.0f);
  }
}

/* ---- when nothing is computed ---- */

/* The tangent is the default for every vertex, its source says so, and the update was ok. */
bool isFallback(const MeshDoc &d, TangentFallback why)
{
  const int t = d.index("tangent");
  bool ok = d.b.valid() && d.b.tangentFallback(t) == why &&
            d.b.attributeSource(t) == AttributeSource::Default && d.b.tangentConflicts(t) == 0;
  for (uint32_t v = 0; v < d.b.vertexCount(); v++) {
    ok = ok && isNear(d.tangent(v), 1, 0, 0, 1, 1e-12f);
  }
  return ok;
}

/* Triangles around one vertex at `x`, 0, 0: `count` corners at one position. */
void addFan(Mesh &m, uint32_t count, float x = 0.0f)
{
  const float pi = 3.14159265358979f;
  const uint32_t center = m.vertex(x, 0, 0, 0, 0);
  for (uint32_t i = 0; i <= count; i++) {
    const float angle = 2.0f * pi * float(i) / float(count + 1);
    m.vertex(x + std::cos(angle), std::sin(angle), 0, std::cos(angle), std::sin(angle));
  }
  for (uint32_t i = 0; i < count; i++) {
    m.triangle(center, center + 1 + i, center + 2 + i);
  }
}

void testFallbacks()
{
  {
    /* Vertices and no triangles. */
    MeshDoc d;
    addPlane(d.mesh());
    d.mesh().indices.clear();
    d.update();
    test_assert(isFallback(d, TangentFallback::NoUvArea));
  }
  {
    /* UVs that are all one value, as a block writes for corners it has no UV for. */
    MeshDoc d;
    addPlane(d.mesh());
    d.mesh().all("uv", {0, 0});
    d.update();
    test_assert(isFallback(d, TangentFallback::NoUvArea));
  }
  {
    /* Only a triangle with two corners at one position. */
    MeshDoc d;
    Mesh &m = d.mesh();
    m.triangle(m.vertex(0, 0, 0, 0, 0), m.vertex(0, 0, 0, 1, 0), m.vertex(1, 0, 0, 1, 1));
    d.update();
    test_assert(isFallback(d, TangentFallback::NoUvArea));
  }
  {
    /* The UV attribute isn't wanted. */
    MeshDoc d({"tangent", "normal"});
    addPlane(d.mesh());
    d.update();
    test_assert(isFallback(d, TangentFallback::NoUv));
  }
  {
    /* It is wanted, and the block doesn't have it. */
    MeshDoc d;
    addPlane(d.mesh());
    d.mesh().attributes.erase("uv");
    d.update();
    test_assert(isFallback(d, TangentFallback::NoUv));
  }
  {
    /* One corner more at a position than MikkTSpace is trusted with. */
    MeshDoc d;
    addFan(d.mesh(), kTangentMaxCornersAtPosition + 1);
    d.update();
    test_assert(isFallback(d, TangentFallback::TooDense));
  }
  {
    /* The same position reached through many vertices counts as one. */
    MeshDoc d;
    Mesh &m = d.mesh();
    for (uint32_t i = 0; i <= kTangentMaxCornersAtPosition; i++) {
      const float x = float(i + 1);
      m.triangle(m.vertex(0, 0, 0, 0, 0), m.vertex(x, 0, 0, x, 0), m.vertex(x, 1, 0, x, 1));
    }
    d.update();
    test_assert(isFallback(d, TangentFallback::TooDense));
  }
  {
    /* A mesh that is all large fans: none is past the limit, and together they would
     * take MikkTSpace many times as long as a mesh of that size should. */
    MeshDoc d;
    for (int fan = 0; fan < 40; fan++) {
      addFan(d.mesh(), 700, float(fan) * 3.0f);
    }
    d.update();
    test_assert(isFallback(d, TangentFallback::TooDense));
  }
  {
    /* At the limit it is computed. */
    MeshDoc d;
    addFan(d.mesh(), kTangentMaxCornersAtPosition);
    d.update();
    const int t = d.index("tangent");
    test_assert(d.b.attributeSource(t) == AttributeSource::Computed &&
                d.b.tangentFallback(t) == TangentFallback::None);
    test_assert(isNear(d.tangent(1), 1, 0, 0, 1, 1e-5f));
  }
}

/* ---- sources, and which inputs ---- */

void testSources()
{
  {
    /* Nothing is given and nothing is missing with no vertices. */
    MeshDoc d({"tangent", "uv", "normal", "color"});
    d.update();
    for (int i = 0; i < d.b.attributeCount(); i++) {
      test_assert(d.b.attributeSource(i) == AttributeSource::Default);
    }
  }
  {
    /* A block's own tangents are left as written, though not unit length nor at a right
     * angle; and its own normals are Given. */
    MeshDoc d;
    addPlane(d.mesh());
    d.mesh().all("tangent", {0, 3, 4, 0.5f});
    d.mesh().all("normal", {0, 0, 1});
    d.update();
    const int t = d.index("tangent");
    test_assert(d.b.attributeSource(t) == AttributeSource::Given && d.b.attributeGiven(t));
    test_assert(d.b.attributeSource(d.index("normal")) == AttributeSource::Given);
    test_assert(d.b.tangentFallback(t) == TangentFallback::None);
    test_assert(isNear(d.tangent(2), 0, 3, 4, 0.5f, 1e-12f));
  }
  {
    /* `tangent:lightmap` reads `uv:lightmap`, whose `u` is y here, and not `uv`. */
    MeshDoc d({"tangent:lightmap", "tangent", "uv", "uv:lightmap", "normal"});
    Mesh &m = d.mesh();
    addPlane(m);
    m.attributes["uv:lightmap"] = {0, 0, 0, 1, 1, 1, 1, 0};
    d.update();
    for (uint32_t v = 0; v < 4; v++) {
      test_assert(isNear(d.tangent(v), 1, 0, 0, 1));
      test_assert(isNear(d.tangent(v, "tangent:lightmap"), 0, 1, 0, -1));
    }
  }
  {
    /* Normals the block wrote at length 2 are scaled before the tangents are made. */
    MeshDoc d;
    addPlane(d.mesh());
    d.mesh().all("normal", {0, 0, 2});
    d.update();
    test_assert(isNear(d.tangent(0), 1, 0, 0, 1));
  }
  {
    /* With no `normal` wanted, the normals are computed from the triangles: for a block
     * without normals of its own, the same tangents as with it. */
    MeshDoc with, without({"tangent", "uv"});
    addSphere(with.mesh(), 6, 12, false);
    addSphere(without.mesh(), 6, 12, false);
    with.update();
    without.update();
    test_assert(without.b.attributeSource(0) == AttributeSource::Computed);
    for (uint32_t v = 0; v < with.b.vertexCount(); v++) {
      const float *t = with.tangent(v);
      test_assert(isNear(without.tangent(v), t[0], t[1], t[2], t[3]));
    }
  }
}

/* ---- computed again ---- */

void testChanges()
{
  /* The mirrored pair with shared vertices and its two conflicts, plus a `color`. */
  MeshDoc d({"tangent", "uv", "normal", "color"});
  Mesh &m = d.mesh();
  addMirroredPair(m, true);
  m.all("color", {1, 0, 0, 1});
  m.all("normal", {0, 0, 1});
  d.update();
  const int t = d.index("tangent");
  const auto whole = [&] {
    const GeometryRuns &runs = d.b.changedAttribute(t);
    return !d.b.changedAll() && runs.size() == 1 && runs[0].first == 0 && runs[0].count == 6;
  };
  test_assert(d.b.tangentConflicts(t) == 2);

  /* A `color` alone: tangents aren't made again, nor marked, and the count stays. */
  d.b.clearChanged();
  m.attributes["color"][0] = 0.5f;
  d.next([](GeometryChangeSink &sink) { must(sink.attribute("color", 0, 1)); });
  test_assert(d.b.changedAttribute(t).size() == 0 && d.b.tangentConflicts(t) == 2);
  test_assert(d.b.changedAttribute(d.index("color")).size() == 1);

  /* The UV attribute alone: `u` now grows the other way on the right square. */
  d.b.clearChanged();
  m.attributes["uv"][2] = -1.0f;
  m.attributes["uv"][4] = -1.0f;
  d.next([](GeometryChangeSink &sink) { must(sink.attribute("uv", 1, 2)); });
  test_assert(whole() && isNear(d.tangent(1), -1, 0, 0, -1));
  /* Both sides now agree at the line. */
  test_assert(d.b.tangentConflicts(t) == 0);

  /* A moved vertex. */
  d.b.clearChanged();
  m.positions[3] = 2.0f;
  d.next([](GeometryChangeSink &sink) { must(sink.vertices(1, 1)); });
  test_assert(whole());

  /* The block's own normals alone: along `u`, so the tangents become stand-ins. */
  d.b.clearChanged();
  m.all("normal", {1, 0, 0});
  d.next([](GeometryChangeSink &sink) { must(sink.attribute("normal", 0, 6)); });
  test_assert(whole() && std::fabs(d.tangent(1)[0]) < 1e-6f);
  m.all("normal", {0, 0, 1});
  d.next([](GeometryChangeSink &sink) { must(sink.attribute("normal", 0, 6)); });

  /* A block that writes everything for a `color` request: what `changes` listed is what
   * changed, so the tangents aren't made again, as nothing else is marked. */
  d.b.clearChanged();
  m.writeAll = true;
  d.next([](GeometryChangeSink &sink) { must(sink.attribute("color", 0, 1)); });
  test_assert(d.b.changedAttribute(t).size() == 0 && d.b.changedPositions().size() == 0);
  test_assert(isNear(d.tangent(1), -1, 0, 0, -1) && d.b.tangentConflicts(t) == 0);
  m.writeAll = false;

  /* A tangent that falls back and stays so marks only what is new. */
  d.b.clearChanged();
  m.all("uv", {0, 0});
  d.next([](GeometryChangeSink &sink) { must(sink.attribute("uv", 0, 6)); });
  test_assert(whole() && isFallback(d, TangentFallback::NoUvArea));
  d.b.clearChanged();
  m.vertex(3, 3, 0, 0, 0);
  m.attributes["color"].insert(m.attributes["color"].end(), {1, 1, 1, 1});
  m.attributes["normal"].insert(m.attributes["normal"].end(), {0, 0, 1});
  d.next([](GeometryChangeSink &sink) { must(sink.resize(7, 12)); });
  test_assert(d.b.changedAttribute(t).size() == 1 && d.b.changedAttribute(t)[0].first == 6);
  test_assert(isFallback(d, TangentFallback::NoUvArea));

  /* A failed update leaves no count behind. */
  MeshDoc e;
  addMirroredPair(e.mesh(), true);
  e.update();
  test_assert(e.b.tangentConflicts(e.index("tangent")) == 2);
  e.mesh().failFill = true;
  e.mesh().versionValue += 1.0;
  test_assert(!e.b.update(*e.ctx, e.block).ok());
  test_assert(e.b.tangentConflicts(e.index("tangent")) == 0);
  test_assert(e.b.attributeSource(e.index("tangent")) == AttributeSource::Default);
}

} // namespace

int main()
{
  testValues();
  testAgainstMikkTSpace();
  testConflicts();
  testTrianglesThatDontCount();
  testFallbacks();
  testSources();
  testChanges();
  return test_end();
}
