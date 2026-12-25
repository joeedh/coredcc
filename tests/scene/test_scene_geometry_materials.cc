/* Several materials in one mesh (docs/mesh-materials.md): the numbers and names a block
 * gives, what GeometryBuffers refuses, the groups, and what an uploader is told. */
#include "scene_doc.h"

#include "coredcc/scene/geometry_buffers.h"
#include "coredcc/scene/instance_buffers.h"
#include "coredcc/scene/material_groups.h"
#include "coredcc/scene/render_geometry.h"
#include "coredcc/scene/render_instances.h"

#include <algorithm>
#include <functional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

test_init;

using namespace scene_test;

namespace {

constexpr uint32_t kNone = kGeometryNoMaterial;

int g_failures = 0;
bool expect(bool ok, const char *what)
{
  if (!ok && g_failures++ < 40) {
    fprintf(stderr, "  %s\n", what);
  }
  return ok;
}

using Runs = std::vector<std::pair<uint32_t, uint32_t>>;
using Numbers = std::vector<uint32_t>;
using Tell = std::function<void(GeometryChangeSink &)>;

Runs listOf(const GeometryRuns &runs)
{
  Runs out;
  for (const GeometryRun &r : runs) {
    out.push_back({r.first, r.count});
  }
  return out;
}
Numbers listOf(const Vector<uint32_t> &values)
{
  return Numbers(values.data(), values.data() + values.size());
}
Numbers listOf(std::span<const uint32_t> values)
{
  return Numbers(values.begin(), values.end());
}

/* Triangles of any vertices, with material numbers and names: test.Painted. It has one
 * prototype too, which is the same mesh. */
struct Painted {
  std::vector<float> positions, uvs;
  Numbers indices;
  /* Empty for a mesh that gives none. */
  Numbers numbers;
  std::vector<std::string> names;
  double versionValue = 1.0;
  Tell tell;
  /* Leaves out the last number it has to write. */
  bool shortNumbers = false;
  /* Writes all numbers, whatever is asked. */
  bool writeAllNumbers = false;
  /* Raised by materialNames, when set. */
  Runtime *raise = nullptr;
  mutable int fills = 0, namesAsked = 0;
  mutable Runs askedPositions, askedIndices, askedMaterials;

  uint32_t vertices() const
  {
    return uint32_t(positions.size() / 3);
  }
  uint32_t triangles() const
  {
    return uint32_t(indices.size() / 3);
  }

  double version() const
  {
    return versionValue;
  }
  Status fill(GeometrySink &sink) const
  {
    fills++;
    askedPositions = listOf(sink.positionRuns());
    askedIndices = listOf(sink.indexRuns());
    askedMaterials = listOf(sink.materialRuns());
    const bool all = sink.wantsAll();
    CDCC_TRY(sink.begin(vertices(), uint32_t(indices.size())));
    for (const auto &[first, count] : all ? Runs{{0, vertices()}} : askedPositions) {
      CDCC_TRY(sink.writePositions(
          first, {positions.data() + size_t(first) * 3, size_t(count) * 3}));
    }
    for (const auto &[first, count] :
         all ? Runs{{0, uint32_t(indices.size())}} : askedIndices)
    {
      CDCC_TRY(sink.writeIndices(first, {indices.data() + first, count}));
    }
    for (int a = 0; a < sink.attributeCount(); a++) {
      if (sink.attributeName(a) != "uv" || uvs.empty()) {
        continue;
      }
      for (const auto &[first, count] :
           all ? Runs{{0, vertices()}} : listOf(sink.attributeRuns(a)))
      {
        CDCC_TRY(sink.writeAttribute(
            a, first, {uvs.data() + size_t(first) * 2, size_t(count) * 2}));
      }
    }
    if (numbers.empty()) {
      return Status();
    }
    Runs runs = all || writeAllNumbers ? Runs{{0, triangles()}} : askedMaterials;
    if (shortNumbers) {
      runs.back().second--;
    }
    bool inPlace = false;
    for (const auto &[first, count] : runs) {
      /* Either way of writing. */
      if (inPlace) {
        const std::span<uint32_t> out = sink.materialsOut(first, count);
        std::copy_n(numbers.data() + first, out.size(), out.data());
      } else {
        CDCC_TRY(sink.writeMaterials(first, {numbers.data() + first, count}));
      }
      inPlace = !inPlace;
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
  void materialNames(MaterialNames &out) const
  {
    namesAsked++;
    if (raise) {
      raise->setStickyError(Status::error(StatusCode::Unsupported, "no names today"));
    }
    for (const std::string &name : names) {
      out.add(name).ignore();
    }
  }

  double instancesVersion() const
  {
    return versionValue;
  }
  Status readInstances(InstanceList &out) const
  {
    out.materials.append("timber");
    InstancePrototype p;
    p.key = Hash128{uint64_t(versionValue), 7};
    p.materials.append(0);
    out.prototypes.append(p);
    return Status();
  }
  Status fillPrototype(int32_t, GeometrySink &sink) const
  {
    return fill(sink);
  }
  Hash128 instanceKey(int32_t) const
  {
    return Hash128();
  }

  static lbt::Struct<Painted> *defineBindings()
  {
    auto *st = new lbt::Struct<Painted>("test::Painted", sizeof(Painted));
    BIND_STRUCT_METHOD(st, version, MARGS());
    BIND_STRUCT_METHOD(st, fill, MARGS("sink"));
    BIND_STRUCT_METHOD(st, changes, MARGS("since", "sink"));
    BIND_STRUCT_METHOD(st, materialNames, MARGS("out"));
    BIND_STRUCT_METHOD(st, instancesVersion, MARGS());
    BIND_STRUCT_METHOD(st, readInstances, MARGS("out"));
    BIND_STRUCT_METHOD(st, fillPrototype, MARGS("prototype", "sink"));
    BIND_STRUCT_METHOD(st, instanceKey, MARGS("place"));
    return st;
  }

  /* A strip of triangles, each with the next vertex. */
  void strip(uint32_t count)
  {
    for (uint32_t v = 0; v < count + 2; v++) {
      const float x = float(v / 2), y = float(v % 2);
      positions.insert(positions.end(), {x, y, 0.1f * x * y});
      uvs.insert(uvs.end(), {x, y});
    }
    for (uint32_t t = 0; t < count; t++) {
      const uint32_t odd = t % 2;
      indices.insert(indices.end(), {t, t + 1 + odd, t + 2 - odd});
    }
  }
};

GeometryAttribute attribute(const char *name, int count)
{
  GeometryAttribute a;
  a.name = name;
  a.componentCount = count;
  return a;
}

/* A document with a mesh of six triangles, and buffers for it that hold nothing yet. */
struct PaintedDoc : Doc {
  BlockHandle block;
  GeometryBuffers b;

  explicit PaintedDoc(Numbers numbers = {},
                      std::vector<std::string> names = {},
                      std::vector<GeometryAttribute> attributes = {})
  {
    addSlotType("test.Painted");
    must(registerImpl<RenderGeometry, Painted>(rt, "test.Painted"));
    must(registerImpl<RenderInstances, Painted>(rt, "test.Painted"));
    block = paintedBlock(std::move(numbers), std::move(names));
    must(b.init(attributes));
  }
  BlockHandle paintedBlock(Numbers numbers, std::vector<std::string> names)
  {
    const BlockHandle h = addSlot<Painted>("test.Painted", "P");
    Painted &p = *static_cast<Painted *>(slot(h).data);
    p.strip(6);
    p.numbers = std::move(numbers);
    p.names = std::move(names);
    return h;
  }
  Painted &mesh()
  {
    return *static_cast<Painted *>(slot(block).data);
  }
  Status update()
  {
    return b.update(*ctx, block);
  }
  /* Another version, with this to tell. */
  Status next(Tell tell)
  {
    mesh().versionValue += 1.0;
    mesh().tell = std::move(tell);
    return update();
  }
  RenderGeometry geometry()
  {
    return lib->query<RenderGeometry>(block);
  }
};

const Tell kNothing = [](GeometryChangeSink &) {};

/* Holds what a renderer's index buffer would, going by groupedIndices alone. */
struct Uploader {
  Numbers held;

  void upload(GeometryBuffers &b)
  {
    const GroupedIndices g = b.groupedIndices();
    if (g.changedAll) {
      expect(g.changed.empty(), "runs along with changedAll");
      held = listOf(g.indices);
    } else {
      /* What a buffer that grew holds past its old end is anything. */
      held.resize(g.indices.size(), 0xDEADu);
      for (const GeometryRun &r : g.changed) {
        std::copy_n(g.indices.data() + r.first, r.count, held.data() + r.first);
      }
    }
    b.clearChanged();
  }
};

/* ---- the sort ---- */

/* The groups as their definition says, without a counting sort. */
bool grouped(const Numbers &indices,
             const Numbers &numbers,
             std::span<const uint32_t> gotIndices,
             std::span<const MaterialGroup> gotGroups)
{
  std::vector<uint32_t> order(indices.size() / 3);
  for (size_t t = 0; t < order.size(); t++) {
    order[t] = uint32_t(t);
  }
  const auto numberOf = [&](uint32_t t) { return numbers.empty() ? 0 : numbers[t]; };
  std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
    return numberOf(a) < numberOf(b);
  });
  bool ok = gotIndices.size() == indices.size();
  size_t group = 0, first = 0;
  for (size_t i = 0; i < order.size() && ok; i++) {
    for (size_t k = 0; k < 3; k++) {
      ok = ok && gotIndices[i * 3 + k] == indices[order[i] * 3 + k];
    }
    if (i + 1 == order.size() || numberOf(order[i + 1]) != numberOf(order[i])) {
      ok = ok && group < gotGroups.size() &&
           gotGroups[group].material == numberOf(order[i]) &&
           gotGroups[group].firstIndex == first &&
           gotGroups[group].indexCount == (i + 1) * 3 - first;
      group++;
      first = (i + 1) * 3;
    }
  }
  return ok && group == gotGroups.size();
}

void testSort()
{
  std::mt19937 random(7);
  Vector<MaterialGroup> groups;
  Vector<uint32_t> sorted;
  const Numbers pools[] = {
      {0}, {3}, {kNone}, {0, 1}, {2, kNone}, {0, 1, 2, 5, 9, kNone}, {0, 65535, kNone}};
  for (int round = 0; round < 2000; round++) {
    const Numbers &pool = pools[random() % std::size(pools)];
    const uint32_t triangles = random() % (round % 4 == 0 ? 4 : 60);
    Numbers indices, numbers;
    for (uint32_t t = 0; t < triangles; t++) {
      for (int k = 0; k < 3; k++) {
        indices.push_back(uint32_t(random()));
      }
      numbers.push_back(pool[random() % pool.size()]);
    }
    if (random() % 3 == 0) {
      std::sort(numbers.begin(), numbers.end());
    }
    if (random() % 10 == 0) {
      numbers.clear();
    }
    const bool copied = groupByMaterial(indices, numbers, groups, sorted);
    const bool inOrderAlready = std::is_sorted(numbers.begin(), numbers.end());
    expect(copied == !inOrderAlready, "whether it copied");
    expect(copied || sorted.size() == 0, "a copy that isn't needed");
    const std::span<const uint32_t> got =
        copied ? std::span<const uint32_t>(sorted.data(), sorted.size()) : indices;
    expect(grouped(indices, numbers, got, {groups.data(), groups.size()}), "the groups");
  }
}

/* ---- a mesh, and a repaint ---- */

void testRepaint()
{
  PaintedDoc d({0, 0, 1, 1, 2, 2},
               {"brick", "glass", "roof"},
               {attribute("normal", 3), attribute("uv", 2), attribute("tangent", 4)});
  Painted &m = d.mesh();
  must(d.update());
  must(d.b.validate());
  test_assert(listOf(d.b.materials()) == m.numbers && d.b.changedAll());
  test_assert(d.b.materialNames().size() == 3 && d.b.materialNamesChanged());
  test_assert(d.b.materialName(1) == "glass" && d.b.materialName(3).empty() &&
              d.b.materialName(kNone).empty());
  test_assert(d.b.attributeSource(0) == AttributeSource::Computed &&
              d.b.attributeSource(2) == AttributeSource::Computed);
  /* In order already: the block's own array, and all of it to upload. */
  GroupedIndices g = d.b.groupedIndices();
  test_assert(g.indices.data() == d.b.indices().data() && g.changedAll);
  test_assert(grouped(m.indices, m.numbers, g.indices, g.groups));
  d.b.clearChanged();
  g = d.b.groupedIndices();
  test_assert(!g.changedAll && g.changed.empty() && g.groups.size() == 3);
  test_assert(!d.b.changed() && !d.b.materialNamesChanged());

  /* One triangle in another material: only its number is asked for, and nothing that is
   * made from the triangles is made again. */
  m.numbers[1] = 2;
  must(d.next([](GeometryChangeSink &sink) { must(sink.materials(1, 1)); }));
  test_assert(m.fills == 2 && m.askedPositions.empty() && m.askedIndices.empty());
  test_assert(m.askedMaterials == (Runs{{1, 1}}));
  test_assert(d.b.changed() && !d.b.changedAll() && !d.b.resized());
  test_assert(listOf(d.b.changedMaterials()) == (Runs{{1, 1}}));
  test_assert(d.b.changedIndices().size() == 0 && d.b.changedPositions().size() == 0);
  for (int a = 0; a < 3; a++) {
    test_assert(d.b.changedAttribute(a).size() == 0);
  }
  g = d.b.groupedIndices();
  test_assert(g.changedAll && g.indices.data() != d.b.indices().data());
  test_assert(grouped(m.indices, m.numbers, g.indices, g.groups));
  test_assert(listOf(d.b.indices()) == m.indices); /* the block's order stays */
  must(d.b.validate());
  d.b.clearChanged();

  /* Back: the block's order again. The uploader holds the sorted copy, so it is told to
   * take everything, though no index was listed. */
  m.numbers[1] = 0;
  must(d.next([](GeometryChangeSink &sink) { must(sink.materials(1, 1)); }));
  g = d.b.groupedIndices();
  test_assert(g.changedAll && g.indices.data() == d.b.indices().data());
  d.b.clearChanged();

  /* A repaint that keeps the order: other groups, and nothing to upload. */
  m.numbers[1] = 1;
  must(d.next([](GeometryChangeSink &sink) { must(sink.materials(1, 1)); }));
  g = d.b.groupedIndices();
  test_assert(d.b.changed() && !g.changedAll && g.changed.empty());
  test_assert(g.groups[0].indexCount == 3 && g.groups[1].indexCount == 9);
  d.b.clearChanged();

  /* A change that the uploader cleared without asking for the groups. */
  std::swap(m.indices[0], m.indices[1]);
  must(d.next([](GeometryChangeSink &sink) { must(sink.indices(0, 2)); }));
  d.b.clearChanged();
  test_assert(!d.b.changed() && d.b.groupedIndices().changedAll);
  d.b.clearChanged();
  test_assert(!d.b.groupedIndices().changedAll);
}

/* ---- which numbers are asked for ---- */

void testRuns()
{
  const auto asked = [](Tell tell) {
    PaintedDoc d({0, 1, 2, 0, 1, 2});
    must(d.update());
    d.b.clearChanged();
    must(d.next(std::move(tell)));
    must(d.b.validate());
    expect(listOf(d.b.changedMaterials()) == d.mesh().askedMaterials, "what is marked");
    return d.mesh().askedMaterials;
  };
  /* An index covers the number of its triangle. */
  test_assert(asked([](GeometryChangeSink &s) { must(s.indices(4, 1)); }) ==
              (Runs{{1, 1}}));
  /* A run from inside one triangle to inside another. */
  test_assert(asked([](GeometryChangeSink &s) { must(s.indices(5, 5)); }) ==
              (Runs{{1, 3}}));
  /* Two runs in one triangle, and one in the next: apart as indices, one run here. */
  test_assert(asked([](GeometryChangeSink &s) {
                must(s.indices(8, 1));
                must(s.indices(6, 1));
                must(s.indices(10, 1));
              }) == (Runs{{2, 2}}));
  test_assert(asked([](GeometryChangeSink &s) {
                must(s.materials(5, 1));
                must(s.indices(0, 3));
                must(s.materials(0, 2));
              }) == (Runs{{0, 2}, {5, 1}}));
  test_assert(asked([](GeometryChangeSink &s) { must(s.vertices(0, 1)); }).empty());

  {
    /* Triangles at the end count as listed. */
    PaintedDoc d({0, 1, 2, 0, 1, 2});
    must(d.update());
    d.b.clearChanged();
    Painted &m = d.mesh();
    m.indices.insert(m.indices.end(), {0, 1, 2, 1, 2, 3});
    m.numbers.insert(m.numbers.end(), {1, kNone});
    must(d.next([](GeometryChangeSink &s) { must(s.resize(8, 24)); }));
    test_assert(m.askedMaterials == (Runs{{6, 2}}) && !d.b.changedAll());
    test_assert(listOf(d.b.materials()) == m.numbers);
    /* Fewer: runs that were kept don't reach past the end. */
    m.indices.resize(21);
    m.numbers.resize(7);
    must(d.next([](GeometryChangeSink &s) { must(s.resize(8, 21)); }));
    test_assert(listOf(d.b.changedMaterials()) == (Runs{{6, 1}}));
    test_assert(listOf(d.b.materials()) == m.numbers);
    must(d.b.validate());
  }
  {
    /* More numbers than were asked for: taken, checked, and not marked. */
    PaintedDoc d({0, 1, 2, 0, 1, 2}, {"a", "b", "c"});
    must(d.update());
    d.b.clearChanged();
    d.mesh().writeAllNumbers = true;
    must(d.next([](GeometryChangeSink &s) { must(s.materials(3, 1)); }));
    test_assert(listOf(d.b.changedMaterials()) == (Runs{{3, 1}}));
    d.mesh().numbers[0] = 3;
    const Status s = d.next([](GeometryChangeSink &s) { must(s.materials(3, 1)); });
    test_assert(s.code() == StatusCode::OutOfRange && !d.b.valid());
  }
  {
    /* A run past the triangles. */
    PaintedDoc d({0, 1, 2, 0, 1, 2});
    must(d.update());
    const Status s = d.next([](GeometryChangeSink &s) { s.materials(5, 2).ignore(); });
    test_assert(s.code() == StatusCode::OutOfRange && !d.b.valid());
  }
}

/* ---- numbers that are missing, appear or go ---- */

void testNumbers()
{
  {
    /* None written: no array, and one group. */
    PaintedDoc d;
    must(d.update());
    test_assert(d.b.materials().size() == 0 && d.b.materialNames().size() == 0);
    const GroupedIndices g = d.b.groupedIndices();
    test_assert(g.groups.size() == 1 && g.groups[0].material == 0 &&
                g.groups[0].indexCount == 18 && g.indices.data() == d.b.indices().data());
    d.b.clearChanged();
    /* Told of numbers it never gave: nothing is asked for. */
    must(d.next([](GeometryChangeSink &s) { must(s.materials(0, 6)); }));
    test_assert(d.mesh().fills == 1 && !d.b.changed());

    /* They appear with a few runs: refused. With all: taken. */
    d.mesh().numbers = {1, 0, 0, 0, 0, 0};
    d.mesh().writeAllNumbers = true;
    const Status s = d.next([](GeometryChangeSink &s) { must(s.vertices(0, 1)); });
    test_assert(s.code() == StatusCode::FailedPrecondition && !d.b.valid());
    test_assert(d.b.groupedIndices().groups.empty() && d.b.materials().size() == 0);
    must(d.next(nullptr));
    test_assert(listOf(d.b.materials()) == d.mesh().numbers);
    test_assert(d.b.groupedIndices().groups.size() == 2);
    /* And go. */
    d.mesh().numbers.clear();
    must(d.next(nullptr));
    test_assert(d.b.materials().size() == 0 && d.b.groupedIndices().groups.size() == 1);
    must(d.b.validate());
  }
  {
    /* Too few, in a fill of everything and in a run. */
    PaintedDoc d({0, 1, 2, 0, 1, 2});
    d.mesh().shortNumbers = true;
    test_assert(d.update().code() == StatusCode::FailedPrecondition && !d.b.valid());
    test_assert(std::string(d.b.error().message()).find("5 of 6") != std::string::npos);
    d.mesh().shortNumbers = false;
    must(d.next(nullptr));
    d.mesh().shortNumbers = true;
    test_assert(d.next([](GeometryChangeSink &s) { must(s.materials(1, 2)); }).code() ==
                StatusCode::FailedPrecondition);
    test_assert(!d.b.valid() && d.b.materials().size() == 0);
  }
  {
    /* To no triangles and back, with the vertices there all the time: both are fills of
     * everything. */
    PaintedDoc d({0, 1, 2, 0, 1, 2});
    must(d.update());
    Painted &m = d.mesh();
    const Numbers indices = m.indices;
    m.indices.clear();
    m.numbers.clear();
    must(d.next([](GeometryChangeSink &s) { must(s.resize(8, 0)); }));
    test_assert(d.b.valid() && d.b.vertexCount() == 8 && d.b.materials().size() == 0);
    test_assert(d.b.groupedIndices().groups.empty() && d.b.changedAll());
    d.b.clearChanged();
    m.indices = indices;
    m.numbers = {2, 1, 0, 2, 1, 0};
    must(d.next([](GeometryChangeSink &s) { must(s.resize(8, 18)); }));
    test_assert(d.b.changedAll() && listOf(d.b.materials()) == m.numbers);
    test_assert(d.b.groupedIndices().groups.size() == 3);
    must(d.b.validate());
  }
  {
    /* A write before begin, and past the triangles. */
    GeometryBuffers b;
    must(b.init({}));
    GeometrySink sink(b);
    const uint32_t one[1] = {0};
    test_assert(sink.writeMaterials(0, one).code() == StatusCode::FailedPrecondition);
    must(sink.begin(3, 3));
    test_assert(sink.writeMaterials(1, one).code() == StatusCode::OutOfRange);
    test_assert(sink.materialsOut(0, 2).empty() && sink.materialsOut(0, 1).size() == 1);
    must(sink.writeMaterials(1, {}));
  }
}

/* ---- names ---- */

void testNames()
{
  {
    PaintedDoc d({0, 1, kNone, 0, 1, 2}, {"brick", "", "brick"});
    must(d.update());
    /* Two numbers with one name, and one with an empty name: a group each. */
    test_assert(d.b.groupedIndices().groups.size() == 4);
    d.b.clearChanged();
    Painted &m = d.mesh();
    const int fills = m.fills;

    /* The same version: nobody is asked. */
    const int asked = m.namesAsked;
    must(d.update());
    test_assert(m.namesAsked == asked);

    /* Names alone, with nothing listed. */
    m.names[1] = "glass";
    must(d.next(kNothing));
    test_assert(m.fills == fills && d.b.changed() && d.b.materialNamesChanged());
    test_assert(!d.b.changedAll() && d.b.changedMaterials().size() == 0);
    test_assert(d.b.materialName(1) == "glass");
    const GroupedIndices g = d.b.groupedIndices();
    test_assert(!g.changedAll && g.changed.empty() && g.groups.size() == 4);
    d.b.clearChanged();
    /* The same names again: no change. */
    must(d.next(kNothing));
    test_assert(!d.b.changed() && !d.b.materialNamesChanged());

    /* One more, and one less: a name that no number needs. */
    m.names.push_back("roof");
    must(d.next(kNothing));
    m.names.pop_back();
    must(d.next(kNothing));
    test_assert(d.b.materialNames().size() == 3);

    /* One less, and an old number that had it. No number was listed. */
    m.names.pop_back();
    const Status s = d.next(kNothing);
    test_assert(s.code() == StatusCode::OutOfRange && !d.b.valid());
    const std::string text = s.message();
    expect(text.find("triangle 5 ") != std::string::npos &&
               text.find("number 2,") != std::string::npos &&
               text.find("2 names") != std::string::npos,
           s.message());
    test_assert(d.b.materialNames().size() == 0 && d.b.materialNamesChanged());

    /* No names at all is the same as no slot: any number goes. */
    m.names.clear();
    must(d.next(nullptr));
    test_assert(d.b.valid() && d.b.materialNames().size() == 0);
    /* From none to some: every number needs one now. */
    m.names = {"a", "b"};
    test_assert(d.next(kNothing).code() == StatusCode::OutOfRange);
    m.names = {"a", "b", "c"};
    must(d.next(nullptr));
    must(d.b.validate());

    /* Fewer, along with a run that leaves the bad number out, and with one that mends
     * it. */
    m.names.pop_back();
    m.numbers[0] = 1;
    test_assert(d.next([](GeometryChangeSink &s) { must(s.materials(0, 1)); }).code() ==
                StatusCode::OutOfRange);
    m.names.push_back("c");
    must(d.next(nullptr));
    m.names.pop_back();
    m.numbers[5] = kNone;
    must(d.next([](GeometryChangeSink &s) { must(s.materials(5, 1)); }));
    test_assert(d.b.materialNames().size() == 2);
    must(d.b.validate());
  }
  {
    /* A number that is written without a name; and without names, one past the most. */
    PaintedDoc d({0, 0, 0, 0, 0, 0}, {"a"});
    must(d.update());
    d.mesh().numbers[4] = 1;
    test_assert(d.next([](GeometryChangeSink &s) { must(s.materials(4, 1)); }).code() ==
                StatusCode::OutOfRange);
    d.mesh().names.clear();
    d.mesh().numbers[4] = kGeometryMaxMaterials - 1;
    must(d.next(nullptr));
    d.mesh().numbers[4] = kGeometryMaxMaterials;
    test_assert(d.next(nullptr).code() == StatusCode::OutOfRange);
    d.mesh().numbers[4] = kNone - 1;
    test_assert(d.next(nullptr).code() == StatusCode::OutOfRange);
  }
  {
    /* More names than are allowed, though the block doesn't look at the Status. */
    PaintedDoc d;
    d.mesh().names.assign(kGeometryMaxMaterials, "x");
    must(d.update());
    d.mesh().names.push_back("x");
    test_assert(d.next(nullptr).code() == StatusCode::OutOfRange && !d.b.valid());
  }
  {
    /* A slot that throws: the update fails, and that version isn't asked again. */
    PaintedDoc d({0, 0, 0, 0, 0, 1}, {"a", "b"});
    d.mesh().raise = &d.rt;
    test_assert(d.update().code() == StatusCode::Unsupported && !d.rt.hasStickyError());
    test_assert(!d.b.valid() && d.mesh().fills == 0 && !d.b.materialNamesChanged());
    test_assert(d.update().code() == StatusCode::Unsupported);
    test_assert(d.mesh().namesAsked == 1);

    /* And the names without a mesh. */
    MaterialNames names;
    must(names.add("left over"));
    test_assert(geometryMaterialNames(d.rt, d.geometry(), names).code() ==
                StatusCode::Unsupported);
    test_assert(names.count() == 0 && !d.rt.hasStickyError());
    d.mesh().raise = nullptr;
    must(geometryMaterialNames(d.rt, d.geometry(), names));
    test_assert(names.count() == 2 && names.names()[1] == litestl::util::string("b"));
    d.rt.setStickyError(Status::error(StatusCode::Internal, "someone else's"));
    const int asked = d.mesh().namesAsked;
    test_assert(geometryMaterialNames(d.rt, d.geometry(), names).code() ==
                StatusCode::FailedPrecondition);
    test_assert(d.mesh().namesAsked == asked && d.rt.hasStickyError());
    d.rt.takeStickyError().ignore();
    must(geometryMaterialNames(d.rt, RenderGeometry(), names));
    test_assert(names.count() == 0);
  }
}

/* ---- buffers that go to something else ---- */

void testOthers()
{
  PaintedDoc d({1, 0, 1, 0, 1, 0}, {"a", "b"});
  must(d.update());
  d.b.clearChanged();
  /* Another block, without numbers and names. */
  const BlockHandle plain = d.paintedBlock({}, {});
  must(d.b.update(*d.ctx, plain));
  test_assert(d.b.materials().size() == 0 && d.b.materialNames().size() == 0);
  test_assert(d.b.materialNamesChanged() && d.b.groupedIndices().groups.size() == 1);
  must(d.update());
  test_assert(d.b.materialNames().size() == 2);
  d.b.clearChanged();

  /* The same mesh as a prototype: its numbers, and no names. */
  InstanceBuffers list;
  must(list.update(*d.ctx, d.block));
  must(d.b.update(*d.ctx, list, 0));
  test_assert(listOf(d.b.materials()) == d.mesh().numbers);
  test_assert(d.b.materialNames().size() == 0 && d.b.materialNamesChanged());
  test_assert(d.b.groupedIndices().groups.size() == 2);
  must(d.b.validate());
  must(d.update());

  /* A block without triangles. */
  const BlockHandle object = d.object("A");
  test_assert(d.b.update(*d.ctx, object).code() == StatusCode::NotFound);
  test_assert(d.b.materials().size() == 0 && d.b.materialNames().size() == 0);
  const GroupedIndices g = d.b.groupedIndices();
  test_assert(g.changedAll && g.groups.empty() && g.indices.empty());
  must(d.b.validate());
}

/* ---- random edits ---- */

/* Edits a mesh and keeps what `changes` has to list for them. */
struct Editor {
  Painted &m;
  std::mt19937 &random;
  uint32_t oldTriangles = m.triangles();
  bool wasNumbered = !m.numbers.empty();
  Runs indexRuns = {}, materialRuns = {};
  bool all = false;

  uint32_t below(uint32_t n)
  {
    return uint32_t(random() % n);
  }
  uint32_t number()
  {
    static constexpr uint32_t kPool[] = {0, 1, 2, 5, kNone};
    return kPool[below(uint32_t(std::size(kPool)))];
  }
  void repaint(uint32_t first, uint32_t count)
  {
    for (uint32_t t = first; t < first + count && !m.numbers.empty(); t++) {
      m.numbers[t] = number();
    }
  }
  void addTriangle()
  {
    for (int k = 0; k < 3; k++) {
      m.indices.push_back(below(m.vertices()));
    }
  }

  void edit()
  {
    const uint32_t triangles = m.triangles();
    /* From none a block without numbers would get some without saying so, which is
     * allowed: that is a fill of everything. */
    const bool numbered = triangles != 0 ? !m.numbers.empty() : below(4) != 0;
    const uint32_t what = triangles == 0 ? 3 : below(9);
    if (what == 0 || what == 1) {
      const uint32_t first = below(triangles), count = 1 + below(triangles - first);
      repaint(first, count);
      materialRuns.push_back({first, count});
    } else if (what == 2) {
      /* One index or two of a triangle, each with a run of its own. */
      const uint32_t t = below(triangles);
      for (uint32_t k = 0; k <= below(2); k++) {
        const uint32_t i = t * 3 + below(3);
        m.indices[i] = below(m.vertices());
        indexRuns.push_back({i, 1});
      }
    } else if (what == 3) {
      const uint32_t more = 1 + below(8);
      for (uint32_t i = 0; i < more; i++) {
        addTriangle();
      }
      if (numbered) {
        m.numbers.resize(m.triangles());
        repaint(triangles, more);
      }
      /* The mesh may have been larger than now, before an edit of this same version. */
      indexRuns.push_back({triangles * 3, more * 3});
    } else if (what == 4) {
      const uint32_t left = below(8) == 0 ? 0 : triangles - below(triangles);
      m.indices.resize(size_t(left) * 3);
      m.numbers.resize(m.numbers.empty() ? 0 : left);
    } else if (what == 5) {
      /* The order becomes right. */
      std::sort(m.numbers.begin(), m.numbers.end());
      materialRuns.push_back({0, triangles});
    } else if (what == 6) {
      /* Indices from inside one triangle to inside another, with those triangles'
       * numbers, which aren't listed. */
      const uint32_t first = below(triangles * 3);
      const uint32_t count = 1 + below(triangles * 3 - first);
      for (uint32_t i = first; i < first + count; i++) {
        m.indices[i] = below(m.vertices());
      }
      repaint(first / 3, (first + count - 1) / 3 - first / 3 + 1);
      indexRuns.push_back({first, count});
    } else if (what == 7 && below(4) == 0) {
      /* Numbers appear or go. */
      const bool had = !m.numbers.empty();
      m.numbers.assign(had ? 0 : triangles, 0);
      repaint(0, triangles);
      all = true;
    }
    /* Down to no triangles and up again in one version, now with numbers or without. */
    all = all ||
          (oldTriangles != 0 && m.triangles() != 0 && wasNumbered == m.numbers.empty());
  }

  Tell tell() const
  {
    return [this](GeometryChangeSink &sink) {
      if (all) {
        sink.all();
        return;
      }
      const uint32_t count = uint32_t(m.indices.size());
      must(sink.resize(m.vertices(), count));
      const auto inside = [](std::pair<uint32_t, uint32_t> r, uint32_t size) {
        return r.first < size ? (std::min)(r.second, size - r.first) : 0u;
      };
      for (const auto &r : indexRuns) {
        must(sink.indices((std::min)(r.first, count), inside(r, count)));
      }
      for (const auto &r : materialRuns) {
        must(sink.materials((std::min)(r.first, count / 3), inside(r, count / 3)));
      }
    };
  }
};

void testRandomEdits()
{
  std::mt19937 random(20261224);
  int asRuns = 0, asAll = 0, sorted = 0;
  for (int round = 0; round < 60; round++) {
    PaintedDoc d({}, {}, {attribute("normal", 3)});
    Painted &m = d.mesh();
    if (round % 3 != 0) {
      m.numbers = {0, 0, 1, 1, 2, kNone};
    }
    if (round % 2 == 0) {
      m.names = {"a", "b", "c", "d", "e", "f"};
    }
    Uploader uploader;
    /* The mesh when its groups were asked for and not uploaded. */
    Numbers askedIndices, askedNumbers;
    for (int step = 0; step < 60; step++) {
      Editor editor{m, random};
      for (uint32_t i = 0, n = 1 + editor.below(3); i < n; i++) {
        editor.edit();
      }
      must(d.next(editor.tell()));
      m.tell = nullptr;
      must(d.b.validate());

      /* The same as a fill of everything. */
      GeometryBuffers fresh;
      must(fresh.init(std::vector{attribute("normal", 3)}));
      must(fresh.update(*d.ctx, d.block));
      expect(listOf(d.b.indices()) == m.indices, "the indices");
      expect(listOf(d.b.materials()) == m.numbers, "the numbers");
      const Vector<float> &normals = d.b.attribute(0), &others = fresh.attribute(0);
      expect(std::equal(normals.data(),
                        normals.data() + normals.size(),
                        others.data(),
                        others.data() + others.size()),
             "the normals");

      /* A renderer that uploads now, later, or clears without looking at the groups. One
       * that looks, doesn't upload and then clears breaks the rules: that isn't tried. */
      const uint32_t what = editor.below(8);
      if (what == 0) {
        if (m.indices != askedIndices || m.numbers != askedNumbers) {
          d.b.clearChanged();
        }
      } else if (what == 1) {
        d.b.groupedIndices();
        askedIndices = m.indices;
        askedNumbers = m.numbers;
      } else if (what > 2) {
        const GroupedIndices g = d.b.groupedIndices();
        expect(grouped(m.indices, m.numbers, g.indices, g.groups), "the groups");
        asRuns += !g.changedAll && !g.changed.empty();
        asAll += g.changedAll && !d.b.changedAll();
        sorted += g.indices.data() != d.b.indices().data();
        const Numbers right = listOf(g.indices);
        uploader.upload(d.b);
        expect(uploader.held == right, "what the renderer holds");
      }
    }
  }
  /* The interesting cases happened. */
  test_assert(asRuns > 50 && asAll > 50 && sorted > 50);
}

} // namespace

int main()
{
  testSort();
  testRepaint();
  testRuns();
  testNumbers();
  testNames();
  testOthers();
  testRandomEdits();
  if (g_failures > 0) {
    fprintf(stderr, "%d failures\n", g_failures);
  }
  test_assert(g_failures == 0);
  return test_end();
}
