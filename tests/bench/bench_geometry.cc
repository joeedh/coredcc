/* The render-geometry capability (docs/render-geometry.md): what a renderer pays to fill
 * its buffers from a block, to ask many blocks whether they changed, to take a small
 * change, and to have tangents computed. Not a test: run it on an idle machine, with the
 * tool, which builds it first.
 *
 *   node tools/bench.mjs geometry [-- [--side N] [--blocks N] [--only PART]]
 *
 * One line per case, in ms. Parts: fill, poll, change, tangents. */
#include "coredcc/api/context.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/registry.h"
#include "coredcc/scene/geometry_buffers.h"
#include "coredcc/scene/render_geometry.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace coredcc;
namespace lbt = litestl::binding::types;

namespace {

void must(const Status &s)
{
  if (!s.ok()) {
    fprintf(stderr, "failed: %s\n", s.message());
    exit(1);
  }
}

template <class Fn> double timeOf(Fn &&fn)
{
  const auto from = std::chrono::steady_clock::now();
  fn();
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                   from)
      .count();
}

void report(const std::string &name, double ms)
{
  printf("  %-58s %10.3f\n", name.c_str(), ms);
  fflush(stdout);
}

/* Triangles with a `uv`, and normals if it has them: bench.Mesh. It says which vertex
 * moved since the version before, or everything. */
struct Mesh {
  std::vector<float> positions, uvs, normals;
  std::vector<uint32_t> indices;
  double versionValue = 1.0;
  /* The vertex that moved to make this version; -1 for everything. */
  int moved = -1;

  uint32_t vertex(float x, float y, float z, float u, float v)
  {
    positions.insert(positions.end(), {x, y, z});
    uvs.insert(uvs.end(), {u, v});
    return uint32_t(positions.size() / 3 - 1);
  }
  void giveNormals()
  {
    normals.assign(positions.size(), 0.0f);
    for (size_t i = 2; i < normals.size(); i += 3) {
      normals[i] = 1.0f;
    }
  }

  double version() const
  {
    return versionValue;
  }
  Status fill(GeometrySink &sink) const
  {
    const uint32_t vertices = uint32_t(positions.size() / 3);
    CDCC_TRY(sink.begin(vertices, uint32_t(indices.size())));
    GeometryRuns whole, wholeIndices;
    whole.append(GeometryRun{0, vertices});
    wholeIndices.append(GeometryRun{0, uint32_t(indices.size())});
    const bool all = sink.wantsAll();
    for (const GeometryRun &r : all ? whole : sink.positionRuns()) {
      CDCC_TRY(sink.writePositions(
          r.first, {positions.data() + size_t(r.first) * 3, size_t(r.count) * 3}));
    }
    for (const GeometryRun &r : all ? wholeIndices : sink.indexRuns()) {
      CDCC_TRY(sink.writeIndices(r.first, {indices.data() + r.first, r.count}));
    }
    for (int a = 0; a < sink.attributeCount(); a++) {
      const bool uv = sink.attributeName(a) == "uv";
      const std::vector<float> &values = uv ? uvs : normals;
      if ((!uv && sink.attributeName(a) != "normal") || values.empty()) {
        continue;
      }
      const size_t n = uv ? 2 : 3;
      for (const GeometryRun &r : all ? whole : sink.attributeRuns(a)) {
        CDCC_TRY(sink.writeAttribute(
            a, r.first, {values.data() + size_t(r.first) * n, size_t(r.count) * n}));
      }
    }
    return Status();
  }
  void changes(double since, GeometryChangeSink &sink) const
  {
    if (moved < 0 || since != versionValue - 1.0) {
      sink.all();
      return;
    }
    must(sink.vertices(uint32_t(moved), 1));
  }
  static lbt::Struct<Mesh> *defineBindings()
  {
    auto *st = new lbt::Struct<Mesh>("bench::Mesh", sizeof(Mesh));
    BIND_STRUCT_METHOD(st, version, MARGS());
    BIND_STRUCT_METHOD(st, fill, MARGS("sink"));
    BIND_STRUCT_METHOD(st, changes, MARGS("since", "sink"));
    return st;
  }
};

/* A square of `side` by `side` quads with shared vertices: 2 * side * side triangles. */
void addGrid(Mesh &m, int side)
{
  const float step = 1.0f / float(side);
  for (int y = 0; y <= side; y++) {
    for (int x = 0; x <= side; x++) {
      /* A little height, so that computed normals aren't all one value. */
      const float z = 0.01f * std::sin(float(x) * 0.37f) * std::cos(float(y) * 0.23f);
      m.vertex(float(x) * step, float(y) * step, z, float(x) * step, float(y) * step);
    }
  }
  const uint32_t row = uint32_t(side) + 1;
  for (uint32_t y = 0; y < uint32_t(side); y++) {
    for (uint32_t x = 0; x < uint32_t(side); x++) {
      const uint32_t a = y * row + x;
      m.indices.insert(m.indices.end(), {a, a + 1, a + row + 1, a, a + row + 1, a + row});
    }
  }
}

/* Fans of `corners` triangles around one vertex each, as many as make `triangles`. */
void addFans(Mesh &m, uint32_t corners, uint32_t triangles)
{
  const float pi = 3.14159265358979f;
  for (uint32_t fan = 0; fan * corners < triangles; fan++) {
    const float cx = float(fan % 32) * 3.0f, cy = float(fan / 32) * 3.0f;
    const uint32_t center = m.vertex(cx, cy, 0, 0.5f, 0.5f);
    for (uint32_t i = 0; i <= corners; i++) {
      const float angle = 2.0f * pi * float(i) / float(corners + 1);
      m.vertex(cx + std::cos(angle),
               cy + std::sin(angle),
               0,
               0.5f + 0.5f * std::cos(angle),
               0.5f + 0.5f * std::sin(angle));
    }
    for (uint32_t i = 0; i < corners; i++) {
      m.indices.insert(m.indices.end(), {center, center + 1 + i, center + 2 + i});
    }
  }
}

struct MeshProvider {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &, RefVisitor &) const
  {
  }
  void destroy(const Datablock &b)
  {
    delete static_cast<Mesh *>(b.clientData());
  }
  static lbt::Struct<MeshProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<MeshProvider>("bench::MeshProvider", sizeof(MeshProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    return st;
  }
};

struct Doc {
  Runtime rt;
  std::unique_ptr<Library> lib;
  std::unique_ptr<Context> ctx;

  Doc()
  {
    must(registerImpl<BlockProvider, MeshProvider>(rt, "bench.Mesh#provider"));
    MeshProvider *p = litestl::alloc::New<MeshProvider>("provider");
    Result<Owned<BlockProvider>> owned = own<BlockProvider>(rt, "bench.Mesh#provider", p);
    must(owned.status());
    Result<ClientId> client = rt.ext<ClientRegistry>().add("bench");
    must(client.status());
    BlockTypeInfo info;
    info.name = "bench.Mesh";
    info.client = *client;
    info.storage = BlockStorage::Transient;
    must(rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).status());
    must(registerImpl<RenderGeometry, Mesh>(rt, "bench.Mesh"));
    lib = std::make_unique<Library>(&rt);
    lib->setQuarantine(false);
    lib->setAuditRelations(false);
    ctx = std::make_unique<Context>(&rt, lib.get(), PointerRef());
  }
  BlockHandle add(Mesh *&mesh)
  {
    mesh = new Mesh();
    Result<BlockHandle> h = lib->create(TypeId::of("bench.Mesh"), "m", mesh);
    must(h.status());
    return *h;
  }
};

void init(GeometryBuffers &b, std::vector<const char *> names)
{
  std::vector<GeometryAttribute> wanted;
  for (const char *name : names) {
    GeometryAttribute a;
    a.name = name;
    a.componentCount = geometryRoleComponentCount(parseGeometryName(name).role);
    wanted.push_back(a);
  }
  must(b.init(wanted));
}

std::string count(size_t triangles)
{
  char text[64];
  snprintf(text, sizeof(text), "%.2fM triangles", double(triangles) / 1e6);
  return text;
}

/* ---- fill: everything, once ---- */

void fills(int side)
{
  struct Case {
    const char *what;
    bool normals;
    std::vector<const char *> names;
  };
  const Case cases[] = {
      {"positions and indices", true, {}},
      {"with uv and the block's normals", true, {"uv", "normal"}},
      {"with uv, normals computed", false, {"uv", "normal"}},
      {"with uv, normals and tangents computed", false, {"uv", "normal", "tangent"}},
  };
  for (const Case &c : cases) {
    Doc d;
    Mesh *m = nullptr;
    const BlockHandle h = d.add(m);
    addGrid(*m, side);
    if (c.normals) {
      m->giveNormals();
    }
    GeometryBuffers b;
    init(b, c.names);
    report(std::string("fill, ") + count(m->indices.size() / 3) + ", " + c.what,
           timeOf([&] { must(b.update(*d.ctx, h)); }));
    if (!b.valid()) {
      exit(1);
    }
  }
}

/* ---- poll: many blocks, none changed ---- */

void polls(int blocks)
{
  Doc d;
  std::vector<BlockHandle> handles;
  std::vector<std::unique_ptr<GeometryBuffers>> buffers;
  for (int i = 0; i < blocks; i++) {
    Mesh *m = nullptr;
    handles.push_back(d.add(m));
    addGrid(*m, 1);
    buffers.push_back(std::make_unique<GeometryBuffers>());
    init(*buffers.back(), {"uv", "normal"});
  }
  const auto frame = [&] {
    for (int i = 0; i < blocks; i++) {
      must(buffers[size_t(i)]->update(*d.ctx, handles[size_t(i)]));
    }
  };
  report("first frame, " + std::to_string(blocks) + " blocks of 2 triangles", timeOf(frame));
  const int frames = 200;
  const double ms = timeOf([&] {
    for (int f = 0; f < frames; f++) {
      frame();
    }
  });
  report("a frame, " + std::to_string(blocks) + " blocks, none changed", ms / frames);
  report("  that is, for each block, in microseconds", ms / frames / blocks * 1000.0);
}

/* ---- change: one vertex moved ---- */

void changes(int side)
{
  struct Case {
    const char *what;
    bool normals;
    std::vector<const char *> names;
  };
  const Case cases[] = {
      {"the block's normals", true, {"uv", "normal"}},
      {"normals computed", false, {"uv", "normal"}},
      {"normals and tangents computed", false, {"uv", "normal", "tangent"}},
  };
  for (const Case &c : cases) {
    Doc d;
    Mesh *m = nullptr;
    const BlockHandle h = d.add(m);
    addGrid(*m, side);
    if (c.normals) {
      m->giveNormals();
    }
    GeometryBuffers b;
    init(b, c.names);
    must(b.update(*d.ctx, h));
    const int rounds = 5;
    double best = 1e30;
    for (int i = 0; i < rounds; i++) {
      b.clearChanged();
      m->moved = int(m->positions.size() / 6) + i;
      m->positions[size_t(m->moved) * 3 + 2] += 0.001f;
      m->versionValue += 1.0;
      best = std::min(best, timeOf([&] { must(b.update(*d.ctx, h)); }));
      if (b.changedAll()) {
        exit(1);
      }
    }
    report(std::string("one vertex moved, ") + count(m->indices.size() / 3) + ", " + c.what,
           best);
  }
}

/* ---- tangents: what MikkTSpace costs ---- */

void tangents(int side)
{
  {
    Doc d;
    Mesh *m = nullptr;
    const BlockHandle h = d.add(m);
    /* About the most crowded a whole mesh may be and still have tangents computed
     * (kTangentMaxMeanCorners): the worst case that is let through. */
    const uint32_t fan = 2 * kTangentMaxMeanCorners;
    addFans(*m, fan, uint32_t(side) * uint32_t(side) * 2);
    m->giveNormals();
    GeometryBuffers b;
    init(b, {"uv", "normal", "tangent"});
    report("fill, " + count(m->indices.size() / 3) + " in fans of " + std::to_string(fan) +
               ", tangents computed",
           timeOf([&] { must(b.update(*d.ctx, h)); }));
    if (b.attributeSource(2) != AttributeSource::Computed) {
      fprintf(stderr, "the fans' tangents weren't computed\n");
      exit(1);
    }
  }
  {
    /* The same in fans at the limit for one position: refused, and what refusing costs. */
    Doc d;
    Mesh *m = nullptr;
    const BlockHandle h = d.add(m);
    addFans(*m, kTangentMaxCornersAtPosition, uint32_t(side) * uint32_t(side) * 2);
    m->giveNormals();
    GeometryBuffers b;
    init(b, {"uv", "normal", "tangent"});
    report("fill, " + count(m->indices.size() / 3) + " in fans of " +
               std::to_string(kTangentMaxCornersAtPosition) + ", tangents refused",
           timeOf([&] { must(b.update(*d.ctx, h)); }));
    if (b.tangentFallback(2) != TangentFallback::TooDense) {
      fprintf(stderr, "the large fans' tangents weren't refused\n");
      exit(1);
    }
  }
  {
    Doc d;
    Mesh *m = nullptr;
    const BlockHandle h = d.add(m);
    addGrid(*m, side);
    m->giveNormals();
    GeometryBuffers with, without;
    init(with, {"uv", "normal", "tangent"});
    init(without, {"uv", "normal"});
    const double a = timeOf([&] { must(with.update(*d.ctx, h)); });
    const double base = timeOf([&] { must(without.update(*d.ctx, h)); });
    report("tangents alone, a grid of " + count(m->indices.size() / 3), a - base);
  }
}

} // namespace

int main(int argc, char **argv)
{
  int side = 707, blocks = 10000;
  const char *only = nullptr;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!strcmp(argv[i], "--side")) {
      side = atoi(argv[i + 1]);
    } else if (!strcmp(argv[i], "--blocks")) {
      blocks = atoi(argv[i + 1]);
    } else if (!strcmp(argv[i], "--only")) {
      only = argv[i + 1];
    }
  }
  const auto want = [&](const char *part) { return !only || !strcmp(only, part); };
  printf("render geometry, ms\n");
  if (want("fill")) {
    fills(side);
  }
  if (want("poll")) {
    polls(blocks);
  }
  if (want("change")) {
    changes(side);
  }
  if (want("tangents")) {
    tangents(side);
  }
  return 0;
}
