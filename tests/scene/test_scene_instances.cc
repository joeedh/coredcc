/* RenderInstances (docs/render-instances.md): what InstanceBuffers refuses and when it
 * asks a block, prototypes filled into GeometryBuffers and shared by key, the
 * owner of an object's instances, and the test app's row of boxes. */
#include "io_doc.h"

#include "coredcc/scene/active_attributes.h"
#include "coredcc/scene/geometry_buffers.h"
#include "coredcc/scene/instance_buffers.h"
#include "coredcc/scene/render_instances.h"
#include "coredcc/testapp/box_row.h"

#include <cmath>
#include <functional>
#include <limits>
#include <string>
#include <vector>

test_init;

using namespace scene_test;

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNan = std::numeric_limits<float>::quiet_NaN();

/* A block whose list the test owns: test.Placed, and test.Both, which gives triangles of
 * its own too. A prototype's mesh is one triangle, as large as its key's `lo`, with the
 * UV sets `a` (all 1) and `b` (all 2). */
struct Placed {
  InstanceList list;
  double versionValue = 1.0;
  Status readStatus;
  bool failFill = false;
  /* Raised by each slot, when set. */
  Runtime *raise = nullptr;
  mutable int versions = 0, reads = 0, fills = 0, ownFills = 0;
  /* What readInstances was given: it must be empty. */
  mutable size_t given = 0;

  void raised() const
  {
    if (raise) {
      raise->setStickyError(boom("raised"));
    }
  }
  double instancesVersion() const
  {
    versions++;
    return versionValue;
  }
  Status readInstances(InstanceList &out) const
  {
    reads++;
    given = out.prototypes.size() + out.materials.size() + out.transforms.size() +
            out.count() + out.keys.size() + out.material.size();
    out = list;
    raised();
    return readStatus;
  }
  static Status triangle(GeometrySink &sink, float size)
  {
    CDCC_TRY(sink.begin(3, 3));
    const float positions[9] = {0, 0, 0, size, 0, 0, 0, size, 0};
    const uint32_t indices[3] = {0, 1, 2};
    CDCC_TRY(sink.writePositions(0, positions));
    CDCC_TRY(sink.writeIndices(0, indices));
    for (int a = 0; a < sink.attributeCount(); a++) {
      const bool isA = sink.attributeName(a) == "uv:a";
      if (isA || sink.attributeName(a) == "uv:b") {
        const float v = isA ? 1.0f : 2.0f;
        const float uvs[6] = {v, v, v, v, v, v};
        CDCC_TRY(sink.writeAttribute(a, 0, uvs));
      }
    }
    return Status();
  }
  Status fillPrototype(int32_t prototype, GeometrySink &sink) const
  {
    fills++;
    raised();
    if (failFill) {
      return Status::error(StatusCode::Unsupported, "the mesh says no");
    }
    return triangle(sink, float(list.prototypes[prototype].key.lo));
  }
  Hash128 instanceKey(int32_t place) const
  {
    return place >= 0 && size_t(place) < list.count() ? list.keys[place] : Hash128();
  }
  double version() const
  {
    return versionValue;
  }
  Status fill(GeometrySink &sink) const
  {
    ownFills++;
    return triangle(sink, 100.0f);
  }
  static lbt::Struct<Placed> *defineBindings()
  {
    auto *st = new lbt::Struct<Placed>("test::Placed", sizeof(Placed));
    BIND_STRUCT_METHOD(st, instancesVersion, MARGS());
    BIND_STRUCT_METHOD(st, readInstances, MARGS("out"));
    BIND_STRUCT_METHOD(st, fillPrototype, MARGS("prototype", "sink"));
    BIND_STRUCT_METHOD(st, instanceKey, MARGS("place"));
    BIND_STRUCT_METHOD(st, version, MARGS());
    BIND_STRUCT_METHOD(st, fill, MARGS("sink"));
    return st;
  }

  void prototype(uint64_t key, std::initializer_list<int32_t> materials = {})
  {
    InstancePrototype p;
    p.key = Hash128{key, 7};
    p.bounds.include(0.0, 0.0, 0.0);
    p.bounds.include(double(key), double(key), 0.0);
    p.materials = materials;
    list.prototypes.append(p);
  }
  void add(uint32_t prototype, Hash128 key, float x = 0.0f)
  {
    const float m[12] = {1, 0, 0, x, 0, 1, 0, 0, 0, 0, 1, 0};
    for (float v : m) {
      list.transforms.append(v);
    }
    list.prototype.append(prototype);
    list.keys.append(key);
  }
};

/* An object type of a host that carries its instances itself: test.PlacedHost. */
struct PlacedHost {
  Host host;
  Placed placed;

  void read(ObjectInfo &out, ChannelBlock &c) const
  {
    host.read(out, c);
  }
  Status writeChannels(const ChannelBlock &c)
  {
    return host.writeChannels(c);
  }
  double instancesVersion() const
  {
    return placed.instancesVersion();
  }
  Status readInstances(InstanceList &out) const
  {
    return placed.readInstances(out);
  }
  Status fillPrototype(int32_t prototype, GeometrySink &sink) const
  {
    return placed.fillPrototype(prototype, sink);
  }
  Hash128 instanceKey(int32_t place) const
  {
    return placed.instanceKey(place);
  }
  static lbt::Struct<PlacedHost> *defineBindings()
  {
    auto *st = new lbt::Struct<PlacedHost>("test::PlacedHost", sizeof(PlacedHost));
    BIND_STRUCT_METHOD(st, read, MARGS("info", "channels"));
    BIND_STRUCT_METHOD(st, writeChannels, MARGS("channels"));
    BIND_STRUCT_METHOD(st, instancesVersion, MARGS());
    BIND_STRUCT_METHOD(st, readInstances, MARGS("out"));
    BIND_STRUCT_METHOD(st, fillPrototype, MARGS("prototype", "sink"));
    BIND_STRUCT_METHOD(st, instanceKey, MARGS("place"));
    return st;
  }
};

struct PlacedDoc : IoDoc {
  PlacedDoc()
  {
    for (const char *type : {"test.Placed", "test.Both"}) {
      addSlotType(type);
      must(registerImpl<RenderInstances, Placed>(rt, type));
      ApiStruct st(type);
      st.parent(StructId::of(kObjectDataStruct));
      must(rt.ext<ApiRegistry>().add(std::move(st)).status());
    }
    must(registerImpl<RenderGeometry, Placed>(rt, "test.Both"));
  }
  Placed &placed(BlockHandle h)
  {
    return *static_cast<Placed *>(slot(h).data);
  }
  /* Two prototypes, with the keys 1 and 2, and three instances, with keys 11 to 13. */
  BlockHandle block(const char *type = "test.Placed")
  {
    const BlockHandle h = addSlot<Placed>(type, "P");
    Placed &p = placed(h);
    p.list.materials.append("timber");
    p.list.materials.append("stone");
    p.prototype(1, {1});
    p.prototype(2);
    p.add(0, Hash128{11, 0}, 1.0f);
    p.add(1, Hash128{12, 0}, 2.0f);
    p.add(0, Hash128{13, 0}, 3.0f);
    return h;
  }
};

GeometryAttribute wantedOf(const char *name)
{
  GeometryAttribute a;
  a.name = name;
  a.componentCount = geometryRoleComponentCount(parseGeometryName(name).role);
  return a;
}

/* Buffers that want one attribute. */
struct Mesh : GeometryBuffers {
  explicit Mesh(const char *name = "uv")
  {
    const GeometryAttribute wanted[1] = {wantedOf(name)};
    must(init(wanted));
  }
  float size() const
  {
    return positions()[3];
  }
  float uv() const
  {
    return attribute(0)[0];
  }
};

} // namespace

static void test_list()
{
  PlacedDoc d;
  const BlockHandle h = d.block();
  Placed &p = d.placed(h);
  InstanceBuffers b;
  test_assert(!b.valid() && b.find(Hash128{11, 0}) == -1 && !b.changed());
  must(b.update(*d.ctx, h));
  test_assert(b.valid() && b.changed() && b.list().count() == 3 && b.version() == 1.0);
  test_assert(b.block() == h && b.library() == d.lib.get() && b.table());
  test_assert(b.find(Hash128{11, 0}) == 0 && b.find(Hash128{13, 0}) == 2);
  test_assert(b.find(Hash128{13, 1}) == -1 && b.find(Hash128()) == -1);

  /* The version is asked for, and nothing else, while it stays. */
  b.clearChanged();
  for (int i = 0; i < 5; i++) {
    must(b.update(*d.ctx, h));
  }
  test_assert(p.reads == 1 && p.versions == 6 && !b.changed());

  /* Another version: the block is given an empty list, and writes all of it. */
  p.versionValue = 2.0;
  p.list.keys[0] = Hash128{21, 0};
  must(b.update(*d.ctx, h));
  test_assert(p.reads == 2 && p.given == 0 && b.changed() && b.version() == 2.0);
  test_assert(b.list().count() == 3 && b.list().prototypes.size() == 2);
  test_assert(b.find(Hash128{11, 0}) == -1 && b.find(Hash128{21, 0}) == 0);

  /* No instances is a list too. */
  p.list = InstanceList();
  p.versionValue = 3.0;
  must(b.update(*d.ctx, h));
  test_assert(b.valid() && b.list().count() == 0 && b.find(Hash128{21, 0}) == -1);

  /* Another block: read, though the version is the same. */
  const BlockHandle other = d.block();
  d.placed(other).versionValue = 3.0;
  must(b.update(*d.ctx, other));
  test_assert(b.block() == other && b.list().count() == 3);

  /* The slot for one key agrees with the list. */
  const RenderInstances source = d.lib->query<RenderInstances>(other);
  for (int i = 0; i < 3; i++) {
    test_assert(source.instanceKey(i) == b.list().keys[i]);
  }
  test_assert(source.instanceKey(3) == Hash128() && source.instanceKey(-1) == Hash128());

  /* A block without the capability. */
  b.clearChanged();
  test_assert(isError(b.update(*d.ctx, d.shapeBlock("S", 1.0)),
                      StatusCode::NotFound,
                      "no render instances"));
  test_assert(!b.valid() && b.changed() && b.list().count() == 0 && !b.table());
}

static void test_refusals()
{
  struct Case {
    const char *text;
    std::function<void(InstanceList &)> spoil;
  };
  const Case cases[] = {
      {"different lengths", [](InstanceList &l) { l.transforms.resize(35); }},
      {"different lengths", [](InstanceList &l) { l.keys.resize(2); }},
      {"different lengths", [](InstanceList &l) { l.prototype.append(0); }},
      {"different lengths", [](InstanceList &l) { l.material.append(0); }},
      {"the instance at 1 has the prototype 2, with 2 prototypes",
       [](InstanceList &l) { l.prototype[1] = 2; }},
      {"the instance at 2 has the material 2, with 2 materials",
       [](InstanceList &l) {
         l.material.append(-1);
         l.material.append(1);
         l.material.append(2);
       }},
      {"prototype 1 has the material 5 for the number 0, with 2 materials",
       [](InstanceList &l) { l.prototypes[1].materials = {5}; }},
      {"prototype 1 has the material -2 for the number 0, with 2 materials",
       [](InstanceList &l) { l.prototypes[1].materials = {-2, 7}; }},
      {"prototype 1 has the material 2 for the number 2, with 2 materials",
       [](InstanceList &l) { l.prototypes[1].materials = {1, -1, 2, 0}; }},
      {"prototype 0 has the material 1 for the number 0, with 0 materials",
       [](InstanceList &l) { l.materials = {}; }},
      {"prototype 0 has the key 0",
       [](InstanceList &l) { l.prototypes[0].key = Hash128(); }},
      {"prototype 0 has bounds that aren't finite",
       [](InstanceList &l) { l.prototypes[0].bounds.include(double(kInf), 0.0, 0.0); }},
      {"the instance at 1 has a transform that isn't finite",
       [](InstanceList &l) { l.transforms[23] = kInf; }},
      {"the instance at 2 has a transform that isn't finite",
       [](InstanceList &l) { l.transforms[24] = kNan; }},
      {"an origin that isn't finite",
       [](InstanceList &l) { l.origin[1] = double(kInf); }},
      {"the instance at 1 has the key 0",
       [](InstanceList &l) { l.keys[1] = Hash128(); }},
      {"the instance at 2 has the key of the one at 0",
       [](InstanceList &l) { l.keys[2] = l.keys[0]; }},
      {"4194305 instances",
       [](InstanceList &l) { l.prototype.resize(size_t(kInstancesMax) + 1); }},
  };
  for (const Case &c : cases) {
    PlacedDoc d;
    const BlockHandle h = d.block();
    Placed &p = d.placed(h);
    InstanceBuffers b;
    must(b.update(*d.ctx, h));
    b.clearChanged();
    const InstanceList good = p.list;
    c.spoil(p.list);
    p.versionValue = 2.0;
    test_assert(isError(b.update(*d.ctx, h), StatusCode::InvalidArgument, c.text));
    test_assert(!b.valid() && b.changed() && b.list().count() == 0 && b.version() == 0.0);
    test_assert(b.list().prototypes.size() == 0 && b.find(Hash128{11, 0}) == -1);
    test_assert(isError(b.error(), StatusCode::InvalidArgument, c.text));
    /* The same version: the same error, and the block isn't read. */
    test_assert(isError(b.update(*d.ctx, h), StatusCode::InvalidArgument, c.text));
    test_assert(p.reads == 2);
    /* Another version: read again. */
    p.list = good;
    p.versionValue = 3.0;
    must(b.update(*d.ctx, h));
    test_assert(p.reads == 3 && b.valid() && b.find(Hash128{11, 0}) == 0);
  }
}

/* What is odd and allowed: keys that share a half, a prototype twice, any finite matrix,
 * an empty prototype, a material that is none, and more of them than the mesh has. */
static void test_allowed()
{
  PlacedDoc d;
  const BlockHandle h = d.addSlot<Placed>("test.Placed", "P");
  Placed &p = d.placed(h);
  p.prototype(1);
  p.prototype(1);
  p.list.prototypes[1].bounds = Box3d();
  p.list.prototypes[1].materials = {-1, -1, -1, -1, -1, -1};
  for (uint64_t i = 0; i < 5000; i++) {
    p.add(uint32_t(i % 2), Hash128{1, i});
    p.add(uint32_t(i % 2), Hash128{i + 2, 1});
    p.list.material.append(-1);
    p.list.material.append(-1);
  }
  for (int i = 0; i < 12; i++) {
    p.list.transforms[i] = 0.0f;
  }
  InstanceBuffers b;
  must(b.update(*d.ctx, h));
  for (int i = 0; i < 10000; i++) {
    test_assert(b.find(p.list.keys[i]) == i);
  }
}

static void test_errors_of_the_block()
{
  PlacedDoc d;
  const BlockHandle h = d.block();
  Placed &p = d.placed(h);
  InstanceBuffers b;
  /* readInstances fails: with a status, and with an error it raised. */
  p.readStatus = Status::error(StatusCode::Unsupported, "not today");
  test_assert(isError(b.update(*d.ctx, h), StatusCode::Unsupported, "not today"));
  test_assert(isError(b.update(*d.ctx, h), StatusCode::Unsupported, "not today"));
  test_assert(p.reads == 1);
  p.readStatus = Status();
  p.raise = &d.rt;
  p.versionValue = 2.0;
  test_assert(isError(b.update(*d.ctx, h), StatusCode::Internal, "raised"));
  test_assert(!d.rt.hasStickyError() && !b.valid());
  p.raise = nullptr;
  /* A version that isn't one. */
  for (double bad : {0.0, -1.0, 1.5, 1e300, double(kInf)}) {
    p.versionValue = bad;
    test_assert(!b.update(*d.ctx, h).ok() && !b.valid());
  }
  test_assert(p.reads == 2);
  p.versionValue = 3.0;
  must(b.update(*d.ctx, h));
  /* Someone else's error: nothing is touched. */
  const int versions = p.versions;
  d.rt.setStickyError(boom());
  test_assert(isError(b.update(*d.ctx, h), StatusCode::FailedPrecondition, "sticky"));
  Mesh m;
  test_assert(isError(m.update(*d.ctx, b, 0), StatusCode::FailedPrecondition, "sticky"));
  test_assert(b.valid() && p.versions == versions && d.rt.hasStickyError());
  d.rt.takeStickyError().ignore();
}

static void test_matrix()
{
  InstanceList list;
  list.origin = double3(1e9, 2.0, 3.0);
  const float numbers[12] = {1, 2, 3, 0.25f, 5, 6, 7, 8, 9, 10, 12, 13};
  list.transforms.resize(12);
  for (float v : numbers) {
    list.transforms.append(v);
  }
  const mat4d m = instanceMatrix(list, 1);
  const double *c = m;
  /* The point (1, 10, 100), by the definition. The origin stays in doubles. */
  const double x = c[0] + c[4] * 10 + c[8] * 100 + c[12];
  const double y = c[1] + c[5] * 10 + c[9] * 100 + c[13];
  const double z = c[2] + c[6] * 10 + c[10] * 100 + c[14];
  test_assert(x == 1e9 + 1 + 20 + 300 + 0.25);
  test_assert(y == 2 + 5 + 60 + 700 + 8);
  test_assert(z == 3 + 9 + 100 + 1200 + 13);
  test_assert(c[3] == 0 && c[7] == 0 && c[11] == 0 && c[15] == 1);

}

/* Which material an instance's triangles have. */
static void test_materials()
{
  InstanceList list;
  InstancePrototype p;
  p.materials = {1, -1, 2};
  list.prototypes.append(p);
  p.materials = {};
  list.prototypes.append(p);
  for (uint32_t prototype : {0, 0, 1, 1}) {
    list.prototype.append(prototype);
  }
  const uint32_t numbers[5] = {0, 1, 2, 3, kGeometryNoMaterial};
  const auto are = [&](size_t place, std::initializer_list<int32_t> want) {
    const uint32_t *number = numbers;
    for (int32_t material : want) {
      if (instanceMaterial(list, place, *number++) != material) {
        return false;
      }
    }
    return true;
  };
  /* The prototype's. A number it has nothing for leaves the object's own. */
  for (size_t place : {0, 1}) {
    test_assert(are(place, {1, -1, 2, -1, -1}));
    test_assert(are(place + 2, {-1, -1, -1, -1, -1}));
  }
  /* An instance's own is for all of its triangles; -1 leaves the prototype's. */
  for (int32_t material : {-1, 0, -1, 3}) {
    list.material.append(material);
  }
  test_assert(are(0, {1, -1, 2, -1, -1}) && are(1, {0, 0, 0, 0, 0}));
  test_assert(are(2, {-1, -1, -1, -1, -1}) && are(3, {3, 3, 3, 3, 3}));
}

/* A key stands for the mesh and not for its materials: one mesh, twice in the list with
 * different materials, is filled once. */
static void test_one_mesh_two_materials()
{
  PlacedDoc d;
  const BlockHandle h = d.block();
  Placed &p = d.placed(h);
  p.prototype(1, {0});
  p.add(2, Hash128{14, 0});
  InstanceBuffers b;
  must(b.update(*d.ctx, h));
  test_assert(b.list().prototypes[0].key == b.list().prototypes[2].key);
  Mesh m;
  must(m.update(*d.ctx, b, 0));
  m.clearChanged();
  must(m.update(*d.ctx, b, 2));
  test_assert(p.fills == 1 && !m.changed());
  test_assert(instanceMaterial(b.list(), 0, 0) == 1);
  test_assert(instanceMaterial(b.list(), 3, 0) == 0);

  /* Other materials are another list, and the mesh stays. */
  p.list.prototypes[2].materials = {};
  p.versionValue = 2.0;
  must(b.update(*d.ctx, h));
  must(m.update(*d.ctx, b, 2));
  test_assert(instanceMaterial(b.list(), 3, 0) == -1 && p.fills == 1);
}

static void test_prototypes()
{
  PlacedDoc d;
  const BlockHandle h1 = d.block(), h2 = d.block();
  Placed &p1 = d.placed(h1), &p2 = d.placed(h2);
  InstanceBuffers b1, b2;
  must(b1.update(*d.ctx, h1));
  must(b2.update(*d.ctx, h2));

  /* One mesh for two blocks, filled once. */
  Mesh one, two;
  must(one.update(*d.ctx, b1, 0));
  test_assert(one.valid() && one.vertexCount() == 3 && one.size() == 1.0f);
  must(one.validate());
  one.clearChanged();
  const int versions = p1.versions + p2.versions;
  must(one.update(*d.ctx, b2, 0));
  must(one.update(*d.ctx, b1, 0));
  test_assert(p1.fills == 1 && p2.fills == 0 && !one.changed());
  test_assert(p1.versions + p2.versions == versions);
  must(two.update(*d.ctx, b2, 1));
  test_assert(p2.fills == 1 && two.size() == 2.0f);

  /* The list has another version, and the same keys: still nothing to fill. */
  p1.versionValue = 2.0;
  must(b1.update(*d.ctx, h1));
  must(one.update(*d.ctx, b1, 0));
  test_assert(p1.fills == 1);

  /* A changed key fills again. */
  p1.list.prototypes[0].key = Hash128{5, 7};
  p1.versionValue = 3.0;
  must(b1.update(*d.ctx, h1));
  must(one.update(*d.ctx, b1, 0));
  test_assert(p1.fills == 2 && one.size() == 5.0f && one.changedAll());

  /* A place in a list the block no longer has could be another mesh: refused, and what
   * the buffers hold stays. */
  one.clearChanged();
  p1.versionValue = 4.0;
  test_assert(isError(
      one.update(*d.ctx, b1, 1), StatusCode::FailedPrecondition, "update them first"));
  test_assert(one.valid() && one.size() == 5.0f && !one.changed() && p1.fills == 2);
  /* What it holds already needs no list. */
  must(one.update(*d.ctx, b1, 0));

  /* No such prototype, no list, another library, and buffers without init. */
  must(b1.update(*d.ctx, h1));
  for (int32_t bad : {-1, 2}) {
    test_assert(
        isError(one.update(*d.ctx, b1, bad), StatusCode::InvalidArgument, "prototype"));
  }
  InstanceBuffers none;
  test_assert(
      isError(one.update(*d.ctx, none, 0), StatusCode::FailedPrecondition, "no list"));
  Library elsewhere(&d.rt);
  Context other(&d.rt, &elsewhere, d.ctx->root());
  test_assert(!one.update(other, b1, 1).ok());
  GeometryBuffers bare;
  test_assert(
      isError(bare.update(*d.ctx, b1, 0), StatusCode::FailedPrecondition, "init"));
  test_assert(one.valid() && one.size() == 5.0f && p1.fills == 2);

  /* The block is gone. */
  d.placed(h2).versionValue = 9.0;
  must(d.lib->markDeleted(h2));
  must(d.lib->destroyFromHistory(h2));
  test_assert(!two.update(*d.ctx, b2, 0).ok() && two.valid() && two.size() == 2.0f);
}

static void test_failed_fill()
{
  PlacedDoc d;
  const BlockHandle h = d.block();
  Placed &p = d.placed(h);
  InstanceBuffers b;
  must(b.update(*d.ctx, h));
  Mesh m("uv:a");
  p.failFill = true;
  for (int i = 0; i < 3; i++) {
    test_assert(isError(m.update(*d.ctx, b, 0), StatusCode::Unsupported, "says no"));
  }
  test_assert(p.fills == 1 && !m.valid() && isError(m.error(), StatusCode::Unsupported));
  /* Also with another version of the list: the key says that the mesh is the same. */
  p.versionValue = 2.0;
  must(b.update(*d.ctx, h));
  test_assert(!m.update(*d.ctx, b, 0).ok() && p.fills == 1);
  /* Another name is another question, and so is another key. */
  must(m.retarget(0, "uv:b"));
  test_assert(!m.update(*d.ctx, b, 0).ok() && p.fills == 2);
  p.failFill = false;
  test_assert(!m.update(*d.ctx, b, 0).ok() && p.fills == 2);
  must(m.update(*d.ctx, b, 1));
  test_assert(p.fills == 3 && m.size() == 2.0f && m.uv() == 2.0f);
  /* An error the block raised. */
  p.raise = &d.rt;
  test_assert(isError(m.update(*d.ctx, b, 0), StatusCode::Internal, "raised"));
  test_assert(!d.rt.hasStickyError() && !m.valid());
}

/* Two blocks with one mesh, whose active UV sets differ. */
static void test_names()
{
  PlacedDoc d;
  const BlockHandle h1 = d.block(), h2 = d.block();
  must(setActiveAttribute(*d.lib, h1, GeometryRole::Uv, "a"));
  must(setActiveAttribute(*d.lib, h2, GeometryRole::Uv, "b"));
  InstanceBuffers b1, b2;
  must(b1.update(*d.ctx, h1));
  must(b2.update(*d.ctx, h2));
  std::string n1, n2;
  resolveGeometryName(*d.lib, h1, "uv", n1);
  resolveGeometryName(*d.lib, h2, "uv", n2);
  test_assert(n1 == "uv:a" && n2 == "uv:b");

  /* The names belong to what a host looks its buffers up by. */
  Mesh m1(n1.c_str()), m2(n2.c_str());
  must(m1.update(*d.ctx, b1, 0));
  must(m2.update(*d.ctx, b2, 0));
  test_assert(m1.uv() == 1.0f && m2.uv() == 2.0f);

  /* The same prototype asked for again with another set: filled again, once. */
  must(m1.retarget(0, "uv:b"));
  must(m1.update(*d.ctx, b1, 0));
  must(m1.update(*d.ctx, b1, 0));
  test_assert(d.placed(h1).fills == 2 && m1.uv() == 2.0f && m1.changedAll());
  /* A name given and taken back costs nothing. */
  must(m1.retarget(0, "uv:a"));
  must(m1.retarget(0, "uv:b"));
  must(m1.update(*d.ctx, b1, 0));
  test_assert(d.placed(h1).fills == 2);
}

/* One type with triangles of its own and instances. */
static void test_both()
{
  PlacedDoc d;
  const BlockHandle h = d.block("test.Both");
  Placed &p = d.placed(h);
  test_assert(d.lib->query<RenderGeometry>(h) && d.lib->query<RenderInstances>(h));
  InstanceBuffers b;
  must(b.update(*d.ctx, h));
  Mesh whole, m;
  must(whole.update(*d.ctx, h));
  must(m.update(*d.ctx, b, 0));
  test_assert(whole.size() == 100.0f && m.size() == 1.0f);
  test_assert(p.ownFills == 1 && p.fills == 1);
  /* The same buffers for one and then the other: never taken for each other. */
  must(whole.update(*d.ctx, b, 0));
  test_assert(whole.size() == 1.0f && p.fills == 2);
  must(whole.update(*d.ctx, h));
  test_assert(whole.size() == 100.0f && p.ownFills == 2);
  must(whole.update(*d.ctx, b, 0));
  test_assert(whole.size() == 1.0f && p.fills == 3);

  /* test.Placed has the same C++ struct and equal keys, and is another type. */
  const BlockHandle other = d.block();
  InstanceBuffers b2;
  must(b2.update(*d.ctx, other));
  must(m.update(*d.ctx, b2, 0));
  test_assert(d.placed(other).fills == 1);
}

static void test_owner()
{
  PlacedDoc d;
  const BlockHandle data = d.block(), both = d.block("test.Both"), o = d.object("O");
  test_assert(!instanceOwner(*d.lib, o) && !instanceOwner(*d.lib, BlockHandle()));
  d.setData(o, data);
  test_assert(instanceOwner(*d.lib, o).block == data && !geometryOwner(*d.lib, o));
  d.setData(o, both);
  test_assert(instanceOwner(*d.lib, o).block == both &&
              geometryOwner(*d.lib, o).block == both);
  d.setData(o, d.shapeBlock("S", 1.0));
  test_assert(!instanceOwner(*d.lib, o));

  /* An object that carries instances itself: its data block comes first, and each
   * capability is found on its own. */
  d.addSlotType("test.PlacedHost");
  must(registerImpl<Transformable, PlacedHost>(d.rt, "test.PlacedHost"));
  must(registerImpl<RenderInstances, PlacedHost>(d.rt, "test.PlacedHost"));
  const BlockHandle host = d.addSlot<PlacedHost>("test.PlacedHost", "H");
  test_assert(instanceOwner(*d.lib, host).block == host);
  static_cast<PlacedHost *>(d.slot(host).data)->host.info.data = d.idOf(data);
  test_assert(instanceOwner(*d.lib, host).block == data);
}

/* core.attribute.setActive on a block with instances and no triangles of its own. */
static void test_set_active()
{
  PlacedDoc d;
  const BlockHandle h = d.block();
  const auto set = [&](BlockHandle block) {
    return d
        .run(kSetActiveAttributeCommand,
             {{"block", d.ptr(block)},
              {"role", PropValue::ofEnum(0)},
              {"set", PropValue::ofString("a")}})
        .status();
  };
  must(set(h));
  test_assert(activeAttribute(*d.lib, h, GeometryRole::Uv) == "a");
  d.undo();
  test_assert(activeAttribute(*d.lib, h, GeometryRole::Uv).empty());
  test_assert(isError(set(d.shapeBlock("S", 1.0)),
                      StatusCode::FailedPrecondition,
                      "no render geometry"));
}

/* How far a box reaches past another; not above 0 if it is inside. */
static double past(const Box3d &inner, const Box3d &outer)
{
  double most = -1e30;
  for (int i = 0; i < 3; i++) {
    most = std::fmax(most, outer.min[i] - inner.min[i]);
    most = std::fmax(most, inner.max[i] - outer.max[i]);
  }
  return most;
}

static void test_box_row()
{
  PlacedDoc d;
  must(d.rt.ext<ClientRegistry>().add("testapp").status());
  testapp::registerBoxRow(d.rt);
  test_assert(!testapp::createBoxRow(*d.ctx, 0.5, 5).empty());
  const BlockHandle h = d.byName("BoxRow");
  InstanceBuffers b;
  must(b.update(*d.ctx, h));
  const InstanceList &list = b.list();
  test_assert(list.count() == 5 && list.prototypes.size() == 2);

  Mesh plank;
  must(plank.update(*d.ctx, h));
  Box3d around = plank.bounds();
  Mesh meshes[2];
  int mirrored = 0;
  const RenderInstances source = d.lib->query<RenderInstances>(h);
  for (int i = 0; i < 5; i++) {
    const int32_t prototype = int32_t(list.prototype[i]);
    Mesh &m = meshes[prototype];
    must(m.update(*d.ctx, b, prototype));
    must(m.validate());
    test_assert(past(m.bounds(), list.prototypes[prototype].bounds) <= 0.0);
    test_assert(source.instanceKey(i) == list.keys[i] && b.find(list.keys[i]) == i);
    const mat4d matrix = instanceMatrix(list, size_t(i));
    const double *c = matrix;
    const double det = c[0] * (c[5] * c[10] - c[9] * c[6]) -
                       c[4] * (c[1] * c[10] - c[9] * c[2]) +
                       c[8] * (c[1] * c[6] - c[5] * c[2]);
    mirrored += det < 0.0;
    Box3d box;
    for (uint32_t v = 0; v < m.vertexCount(); v++) {
      const float *q = m.positions().data() + v * 3;
      double w[3];
      for (int k = 0; k < 3; k++) {
        w[k] = c[k] * double(q[0]) + c[4 + k] * double(q[1]) + c[8 + k] * double(q[2]) +
               c[12 + k];
      }
      box.include(w[0], w[1], w[2]);
    }
    /* It stands on the plank. */
    test_assert(box.min[2] == plank.bounds().max[2]);
    around.include(box.min[0], box.min[1], box.min[2]);
    around.include(box.max[0], box.max[1], box.max[2]);
  }
  test_assert(mirrored == 2);

  /* The small box is timber. The tall one is stone, with timber across its ends. */
  const GroupedIndices small = meshes[0].groupedIndices();
  const GroupedIndices tall = meshes[1].groupedIndices();
  test_assert(small.groups.size() == 1 && small.groups[0].material == 0);
  test_assert(tall.groups.size() == 2 && tall.groups[0].indexCount == 12 &&
              tall.groups[1].indexCount == 24);
  test_assert(meshes[1].materialNames().size() == 0);
  const auto named = [&](size_t place, const MaterialGroup &group) {
    const int32_t material = instanceMaterial(list, place, group.material);
    return std::string(material < 0 ? "" : list.materials[material].c_str());
  };
  test_assert(named(0, small.groups[0]) == "timber");
  test_assert(named(1, tall.groups[0]) == "timber");
  test_assert(named(1, tall.groups[1]) == "stone");
  for (uint32_t i = 0; i < 12; i++) {
    const uint32_t corner = tall.indices[tall.groups[0].firstIndex + i];
    const float z = meshes[1].positions()[int(corner) * 3 + 2];
    test_assert(double(z) == meshes[1].bounds().min[2] ||
                double(z) == meshes[1].bounds().max[2]);
  }
  test_assert(past(around, d.lib->query<Spatial>(h).localBounds()) <= 1e-6);

  /* A row of another length has the same meshes; one of another size hasn't. */
  const int32_t kSmall = 0;
  static_cast<testapp::BoxRow *>(d.lib->data(h))->count = 9;
  const Hash128 before = list.prototypes[kSmall].key;
  must(b.update(*d.ctx, h));
  test_assert(list.count() == 9 && list.prototypes[kSmall].key == before);
  static_cast<testapp::BoxRow *>(d.lib->data(h))->half = 0.25;
  must(b.update(*d.ctx, h));
  test_assert(!(list.prototypes[kSmall].key == before));

  /* Saved and loaded, it is the same row. */
  Loaded l(d, save(*d.lib));
  InstanceBuffers loaded;
  must(loaded.update(l.ctx, l.byName("BoxRow")));
  test_assert(loaded.list().count() == 9 && loaded.version() == b.version());
  test_assert(loaded.list().prototypes[kSmall].key == list.prototypes[kSmall].key);
}

int main()
{
  test_list();
  test_refusals();
  test_allowed();
  test_errors_of_the_block();
  test_matrix();
  test_materials();
  test_one_mesh_two_materials();
  test_prototypes();
  test_failed_fill();
  test_names();
  test_both();
  test_owner();
  test_set_active();
  test_box_row();
  return test_end();
}
