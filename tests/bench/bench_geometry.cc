/* The render-geometry capability (docs/render-geometry.md): what a renderer pays to fill
 * its buffers from a block, to ask many blocks whether they changed, to take a small
 * change, to have tangents computed, to sort triangles by material, to keep a list of
 * instances, and to pick one. Not a test: run it on an idle machine, with the tool, which
 * builds it first.
 *
 *   node tools/bench.mjs geometry [-- [--side N] [--blocks N] [--instances N]
 *       [--only PART]]
 *
 * One line per case, in ms. Parts: fill, poll, change, tangents, materials,
 * instances, picks. */
#include "coredcc/api/context.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/base/sip_hash.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/registry.h"
#include "coredcc/scene/geometry_buffers.h"
#include "coredcc/scene/instance_buffers.h"
#include "coredcc/scene/instance_index.h"
#include "coredcc/scene/render_geometry.h"
#include "coredcc/scene/render_instances.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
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
  static constexpr const char *kProvider = "bench::MeshProvider";
  std::vector<float> positions, uvs, normals;
  std::vector<uint32_t> indices;
  /* One material number for each triangle, or none. */
  std::vector<uint32_t> numbers;
  double versionValue = 1.0;
  /* The vertex that moved to make this version; -1 for everything. */
  int moved = -1;
  /* The triangle whose material changed instead. */
  int repainted = -1;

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
    if (!numbers.empty()) {
      GeometryRuns every;
      every.append(GeometryRun{0, uint32_t(numbers.size())});
      for (const GeometryRun &r : all ? every : sink.materialRuns()) {
        CDCC_TRY(sink.writeMaterials(r.first, {numbers.data() + r.first, r.count}));
      }
    }
    return Status();
  }
  void changes(double since, GeometryChangeSink &sink) const
  {
    if ((moved < 0 && repainted < 0) || since != versionValue - 1.0) {
      sink.all();
      return;
    }
    if (repainted >= 0) {
      must(sink.materials(uint32_t(repainted), 1));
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

/* Instances of four prototypes with no triangles, with hashed keys: bench.Crowd. For
 * picking, each is a box of 0.6 in a grid with a step of 1. */
constexpr double kCrowdHalf = 0.3;
struct Crowd {
  static constexpr const char *kProvider = "bench::CrowdProvider";
  InstanceList list;
  double versionValue = 1.0;

  explicit Crowd(uint32_t many)
  {
    for (uint64_t p = 0; p < 4; p++) {
      InstancePrototype prototype;
      prototype.key = Hash128{p + 1, 0};
      prototype.bounds.include(-kCrowdHalf, -kCrowdHalf, -kCrowdHalf);
      prototype.bounds.include(kCrowdHalf, kCrowdHalf, kCrowdHalf);
      list.prototypes.append(prototype);
    }
    for (uint32_t i = 0; i < many; i++) {
      const float x = float(i % 316), y = float(i / 316);
      for (float v : {1.0f, 0.0f, 0.0f, x, 0.0f, 1.0f, 0.0f, y, 0.0f, 0.0f, 1.0f, 0.0f}) {
        list.transforms.append(v);
      }
      list.prototype.append(i % 4);
      list.keys.append(sipHash128(
          LocalId{1, 2}, {reinterpret_cast<const uint8_t *>(&i), sizeof(i)}));
    }
  }
  double instancesVersion() const
  {
    return versionValue;
  }
  /* As a block with arrays of its own would write them. */
  Status readInstances(InstanceList &out) const
  {
    const size_t n = list.count();
    for (const InstancePrototype &p : list.prototypes) {
      out.prototypes.append(p);
    }
    out.transforms.reserve_exact(n * 12);
    out.transforms.resize(n * 12);
    std::memcpy(out.transforms.data(), list.transforms.data(), n * 12 * sizeof(float));
    out.prototype.reserve_exact(n);
    out.prototype.resize(n);
    std::memcpy(out.prototype.data(), list.prototype.data(), n * sizeof(uint32_t));
    out.keys.reserve_exact(n);
    out.keys.resize(n);
    std::memcpy(out.keys.data(), list.keys.data(), n * sizeof(Hash128));
    return Status();
  }
  Status fillPrototype(int32_t, GeometrySink &sink) const
  {
    return sink.begin(0, 0);
  }
  Hash128 instanceKey(int32_t place) const
  {
    return list.keys[place];
  }
  static lbt::Struct<Crowd> *defineBindings()
  {
    auto *st = new lbt::Struct<Crowd>("bench::Crowd", sizeof(Crowd));
    BIND_STRUCT_METHOD(st, instancesVersion, MARGS());
    BIND_STRUCT_METHOD(st, readInstances, MARGS("out"));
    BIND_STRUCT_METHOD(st, fillPrototype, MARGS("prototype", "sink"));
    BIND_STRUCT_METHOD(st, instanceKey, MARGS("place"));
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

template <class T> struct ProviderOf {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &, RefVisitor &) const
  {
  }
  void destroy(const Datablock &b)
  {
    delete static_cast<T *>(b.clientData());
  }
  static lbt::Struct<ProviderOf> *defineBindings()
  {
    auto *st = new lbt::Struct<ProviderOf>(T::kProvider, sizeof(ProviderOf));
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
    must(rt.ext<ClientRegistry>().add("bench").status());
    addType<RenderGeometry, Mesh>("bench.Mesh");
    addType<RenderInstances, Crowd>("bench.Crowd");
    lib = std::make_unique<Library>(&rt);
    lib->setQuarantine(false);
    lib->setAuditRelations(false);
    ctx = std::make_unique<Context>(&rt, lib.get(), PointerRef());
  }
  /** A block type whose data is a T, which is its implementation of I too. */
  template <class I, class T> void addType(const std::string &name)
  {
    const std::string impl = name + "#provider";
    must(registerImpl<BlockProvider, ProviderOf<T>>(rt, impl));
    Result<Owned<BlockProvider>> owned = own<BlockProvider>(
        rt, impl, litestl::alloc::New<ProviderOf<T>>("provider"));
    must(owned.status());
    BlockTypeInfo info;
    info.name = name.c_str();
    info.client = ClientId::of("bench");
    info.storage = BlockStorage::Transient;
    must(rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).status());
    must(registerImpl<I, T>(rt, name));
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

/* ---- materials: numbers, and the triangles sorted by them ---- */

void materials(int side)
{
  Doc d;
  Mesh *m = nullptr;
  const BlockHandle h = d.add(m);
  addGrid(*m, side);
  m->giveNormals();
  const size_t triangles = m->indices.size() / 3;
  const std::string what = count(triangles) + ", ";
  std::vector<uint32_t> mixed(triangles), inOrder(triangles);
  for (size_t t = 0; t < triangles; t++) {
    /* Eight materials, so that a triangle says nothing about the next one. */
    mixed[t] = uint32_t((t * 2654435761u >> 13) % 8);
    inOrder[t] = uint32_t(t * 8 / triangles);
  }

  /* Best of 9 of an update to a new version, and of asking for the groups after it. The
   * buffers are there already. */
  const auto best = [&](GeometryBuffers &b, double &fill, double &group) {
    fill = group = 1e30;
    for (int i = 0; i < 9; i++) {
      m->versionValue += 1.0;
      b.clearChanged();
      fill = std::min(fill, timeOf([&] { must(b.update(*d.ctx, h)); }));
      group = std::min(group, timeOf([&] { b.groupedIndices(); }));
    }
  };
  double without = 0, with = 0, group = 0;
  GeometryBuffers b;
  init(b, {"uv", "normal"});
  best(b, without, group);
  report(what + "a fill without numbers, best of 9", without);
  size_t before = litestl::alloc::getMemorySize();
  m->numbers = inOrder;
  best(b, with, group);
  report("  with numbers, more", with - without);
  report("  groups, 8 materials in order", group);
  const auto held = [&](const char *name) {
    const size_t now = litestl::alloc::getMemorySize();
    printf("  %-58s %10.1f\n", name, double(now - before) / double(triangles));
    before = now;
  };
  held("  bytes held more, for each triangle");
  m->numbers = mixed;
  best(b, with, group);
  report("  groups, 8 materials mixed", group);
  held("  bytes held more than in order, for each triangle");
  b.clearChanged();
  const int polls = 1000000;
  size_t groups = 0;
  const double ms = timeOf([&] {
    for (int i = 0; i < polls; i++) {
      groups += b.groupedIndices().groups.size();
    }
  });
  if (groups != size_t(polls) * 8) {
    exit(1);
  }
  report("  groups, nothing changed, in nanoseconds", ms / polls * 1e6);

  /* One triangle in another material. Computed normals and tangents are kept. */
  m->normals.clear();
  GeometryBuffers computed;
  init(computed, {"uv", "normal", "tangent"});
  must(computed.update(*d.ctx, h));
  computed.groupedIndices();
  double update = 1e30;
  group = 1e30;
  for (int i = 0; i < 9; i++) {
    computed.clearChanged();
    m->versionValue += 1.0;
    m->repainted = int(triangles / 2);
    m->numbers[size_t(m->repainted)] = uint32_t(i % 8);
    update = std::min(update, timeOf([&] { must(computed.update(*d.ctx, h)); }));
    group = std::min(group, timeOf([&] { computed.groupedIndices(); }));
  }
  if (computed.changedAll() || computed.attributeSource(2) != AttributeSource::Computed) {
    exit(1);
  }
  report("  one repainted, normals and tangents computed, best of 9", update);
  report("  groups after it, 8 materials mixed", group);
}

/* ---- instances: a list read, and one that hasn't changed ---- */

void instances(uint32_t many)
{
  Doc d;
  Crowd *crowd = new Crowd(many);
  Result<BlockHandle> made = d.lib->create(TypeId::of("bench.Crowd"), "c", crowd);
  must(made.status());
  const BlockHandle h = *made;
  const std::string what = std::to_string(many) + " instances of 4 prototypes, ";
  InstanceBuffers b;
  const size_t before = litestl::alloc::getMemorySize();
  report(what + "first list", timeOf([&] { must(b.update(*d.ctx, h)); }));
  const size_t held = litestl::alloc::getMemorySize() - before;
  printf("  %-58s %10.1f\n", "  bytes held, for each instance", double(held) / many);
  double best = 1e30;
  for (int i = 0; i < 9; i++) {
    crowd->versionValue += 1.0;
    best = std::min(best, timeOf([&] { must(b.update(*d.ctx, h)); }));
  }
  report(what + "another list, best of 9", best);
  InstanceList copy;
  best = 1e30;
  for (int i = 0; i < 9; i++) {
    /* Empty, with its memory kept, as InstanceBuffers gives it. */
    copy.prototypes.clear();
    copy.transforms.clear();
    copy.prototype.clear();
    copy.keys.clear();
    best = std::min(best, timeOf([&] { must(crowd->readInstances(copy)); }));
  }
  report("  of it, the block writing the list", best);
  const int polls = 1000000;
  const double ms = timeOf([&] {
    for (int i = 0; i < polls; i++) {
      must(b.update(*d.ctx, h));
    }
  });
  report("the list not changed, in nanoseconds", ms / polls * 1e6);
  GeometryBuffers mesh;
  init(mesh, {"uv", "normal"});
  must(mesh.update(*d.ctx, b, 0));
  const double held2 = timeOf([&] {
    for (int i = 0; i < polls; i++) {
      must(mesh.update(*d.ctx, b, 0));
    }
  });
  report("a prototype held already, in nanoseconds", held2 / polls * 1e6);
}

/* ---- picking an instance ---- */

/* The twelve triangles of a box. */
void pickCrowdBox(PickSink &sink)
{
  for (int face = 0; face < 6; face++) {
    const int axis = face / 2;
    double3 n, u, v;
    n[axis] = face % 2 != 0 ? kCrowdHalf : -kCrowdHalf;
    u[(axis + 1) % 3] = kCrowdHalf;
    v[(axis + 2) % 3] = kCrowdHalf;
    sink.element(ElementDomain::Face, face);
    sink.triangle(n - u - v, n + u - v, n + u + v);
    sink.triangle(n - u - v, n + u + v, n - u + v);
  }
}

void picks(uint32_t many)
{
  const Crowd crowd(many);
  InstanceIndex index;
  double best = 1e30;
  for (int i = 0; i < 9; i++) {
    InstanceList list = crowd.list;
    best = std::min(best, timeOf([&] { must(index.build(std::move(list))); }));
  }
  report(std::to_string(many) + " instances, InstanceIndex built, best of 9", best);

  /* Along a row of boxes. A flat view has many of them near the pixel and in front of
   * what it hits. */
  struct Case {
    const char *what;
    double y, height, reach;
  };
  for (const Case &c : {Case{"along a row, from 5 above", 150.0, 5.0, 50.0},
                        Case{"along a row, from 1.5 above", 150.0, 1.5, 300.0},
                        Case{"between two rows, from 1.5 above", 150.5, 1.5, 300.0}})
  {
    View v;
    v.viewport[2] = 1920.0;
    v.viewport[3] = 1080.0;
    v.view = litestl::math::lookAt(
        double3(-5.0, c.y, c.height), double3(c.reach, c.y, 0.0), double3(0.0, 0.0, 1.0));
    v.proj =
        litestl::math::perspective(1.0, 16.0 / 9.0, 0.1, 10000.0, v.depthRange, false);
    ViewMath view;
    must(view.set(v));
    PickOptions options;
    options.radius = 10.0;
    const PickCursor cursor(view, 960.0, 540.0, options);
    mat4d world;
    world.identity();
    const PickQuery query(cursor, world, std::numeric_limits<double>::infinity(), true);
    int visited = 0;
    const auto click = [&] {
      PickSink sink(query);
      visited = 0;
      index.pick(query, sink, [&](int32_t, const PickQuery &, PickSink &found) {
        visited++;
        pickCrowdBox(found);
      });
      if (sink.kept().size() != 1) {
        exit(1);
      }
    };
    /* What the index itself costs. Nothing is found, so it visits all that are near. */
    int near = 0;
    const auto empty = [&] {
      PickSink sink(query);
      near = 0;
      index.pick(query, sink, [&](int32_t, const PickQuery &, PickSink &) { near++; });
    };
    best = 1e30;
    double none = 1e30;
    for (int i = 0; i < 99; i++) {
      best = std::min(best, timeOf(click));
      none = std::min(none, timeOf(empty));
    }
    report(std::string("a click ") + c.what + ", best of 99", best);
    report("  with nothing in the prototypes, all near ones visited", none);
    printf("    %d instances visited of %d near the pixel\n", visited, near);
  }
}

} // namespace

int main(int argc, char **argv)
{
  int side = 707, blocks = 10000, crowd = 100000;
  const char *only = nullptr;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!strcmp(argv[i], "--side")) {
      side = atoi(argv[i + 1]);
    } else if (!strcmp(argv[i], "--blocks")) {
      blocks = atoi(argv[i + 1]);
    } else if (!strcmp(argv[i], "--instances")) {
      crowd = atoi(argv[i + 1]);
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
  if (want("materials")) {
    materials(side);
  }
  if (want("instances")) {
    instances(uint32_t(crowd));
  }
  if (want("picks")) {
    picks(uint32_t(crowd));
  }
  return 0;
}
