/* RenderGeometry::changes and GeometryBuffers (A3, stage G2): what a block says changed,
 * the runs it is then asked for, and what is marked for an uploader. */
#include "scene_doc.h"

#include "coredcc/scene/geometry_buffers.h"
#include "coredcc/scene/render_geometry.h"

#include <cmath>
#include <functional>
#include <limits>
#include <utility>
#include <vector>

test_init;

using namespace scene_test;

namespace {

int g_failures = 0;
bool expect(bool ok, const char *what)
{
  if (!ok && g_failures++ < 40) {
    fprintf(stderr, "  %s\n", what);
  }
  return ok;
}

using Runs = std::vector<std::pair<uint32_t, uint32_t>>;

Runs listOf(const GeometryRuns &runs)
{
  Runs out;
  for (const GeometryRun &r : runs) {
    out.push_back({r.first, r.count});
  }
  return out;
}

/* A strip of quads, each with its own four vertices: test.Strip. What `changes` tells is
 * the test's to say. */
struct Strip {
  std::vector<float> positions;
  std::vector<uint32_t> indices;
  /* Empty for an attribute it doesn't have. */
  std::vector<float> uvs, normals, faces;
  double versionValue = 1.0;
  std::function<void(double, GeometryChangeSink &)> tell;
  /* Writes everything, whatever is asked. */
  bool writeAll = false;
  /* Calls begin with other sizes than it has. */
  bool beginOther = false;
  bool giveBounds = false;
  Box3d bounds;
  int skipped = -1;
  mutable int fills = 0, told = 0;
  mutable double since = 0.0;
  mutable bool askedAll = false;
  mutable Runs askedPositions, askedIndices, askedUvs, askedNormals;

  uint32_t vertices() const
  {
    return uint32_t(positions.size() / 3);
  }
  void addQuad()
  {
    const uint32_t b = vertices();
    const float x = float(b / 4);
    const float quad[12] = {x, 0, 0, x + 1, 0, 0, x + 1, 1, 0, x, 1, 0};
    positions.insert(positions.end(), quad, quad + 12);
    const uint32_t ix[6] = {b, b + 1, b + 2, b, b + 2, b + 3};
    indices.insert(indices.end(), ix, ix + 6);
    if (!uvs.empty() || b == 0) {
      const float uv[8] = {0, 0, 1, 0, 1, 1, 0, 1};
      uvs.insert(uvs.end(), uv, uv + 8);
    }
  }
  void removeQuad()
  {
    positions.resize(positions.size() - 12);
    indices.resize(indices.size() - 6);
    if (!uvs.empty()) {
      uvs.resize(uvs.size() - 8);
    }
  }

  double version() const
  {
    return versionValue;
  }
  Status fill(GeometrySink &sink) const
  {
    fills++;
    askedAll = sink.wantsAll();
    askedPositions = listOf(sink.positionRuns());
    askedIndices = listOf(sink.indexRuns());
    askedUvs.clear();
    askedNormals.clear();
    CDCC_TRY(sink.begin(vertices() + (beginOther ? 1 : 0), uint32_t(indices.size())));
    const bool all = sink.wantsAll() || writeAll;
    const GeometryRuns whole = [&] {
      GeometryRuns w;
      w.append(GeometryRun{0, vertices()});
      return w;
    }();
    for (const GeometryRun &r : all ? whole : sink.positionRuns()) {
      CDCC_TRY(sink.writePositions(
          r.first,
          std::span<const float>(positions.data() + size_t(r.first) * 3,
                                 size_t(r.count) * 3)));
    }
    if (all) {
      CDCC_TRY(sink.writeIndices(0, indices));
    }
    else {
      for (const GeometryRun &r : sink.indexRuns()) {
        CDCC_TRY(sink.writeIndices(
            r.first, std::span<const uint32_t>(indices.data() + r.first, r.count)));
      }
    }
    for (int a = 0; a < sink.attributeCount(); a++) {
      const bool uv = sink.attributeName(a) == "uv";
      const bool face = sink.attributeName(a) == "face";
      const std::vector<float> &values = uv ? uvs : face ? faces : normals;
      if (!uv && !face && sink.attributeName(a) != "normal") {
        continue;
      }
      if (!face) {
        (uv ? askedUvs : askedNormals) = listOf(sink.attributeRuns(a));
      }
      if (values.empty()) {
        continue;
      }
      const size_t n = size_t(sink.attributeComponentCount(a));
      for (const GeometryRun &r : all ? whole : sink.attributeRuns(a)) {
        CDCC_TRY(sink.writeAttribute(
            a,
            r.first,
            std::span<const float>(values.data() + size_t(r.first) * n,
                                   size_t(r.count) * n)));
      }
    }
    if (giveBounds) {
      sink.setBounds(bounds);
    }
    if (skipped >= 0) {
      sink.setSkipped(uint32_t(skipped));
    }
    return Status();
  }
  void changes(double from, GeometryChangeSink &sink) const
  {
    told++;
    since = from;
    if (tell) {
      tell(from, sink);
    }
    else {
      sink.all();
    }
  }
  static lbt::Struct<Strip> *defineBindings()
  {
    auto *st = new lbt::Struct<Strip>("test::Strip", sizeof(Strip));
    BIND_STRUCT_METHOD(st, version, MARGS());
    BIND_STRUCT_METHOD(st, fill, MARGS("sink"));
    BIND_STRUCT_METHOD(st, changes, MARGS("since", "sink"));
    return st;
  }
};

GeometryAttribute attribute(const char *name, int count)
{
  GeometryAttribute a;
  a.name = name;
  a.componentCount = count;
  return a;
}

/* A document with a strip of four quads, and buffers that hold it. */
struct StripDoc : Doc {
  BlockHandle block;
  GeometryBuffers b;

  explicit StripDoc(std::vector<GeometryAttribute> attributes = {attribute("uv", 2)})
  {
    addSlotType("test.Strip");
    must(registerImpl<RenderGeometry, Strip>(rt, "test.Strip"));
    block = addSlot<Strip>("test.Strip", "S");
    for (int i = 0; i < 4; i++) {
      strip().addQuad();
    }
    must(b.init(attributes));
    must(b.update(*ctx, block));
    b.clearChanged();
  }
  Strip &strip()
  {
    return *static_cast<Strip *>(slot(block).data);
  }
  /* Another version, with this to tell. */
  Status next(std::function<void(double, GeometryChangeSink &)> tell)
  {
    strip().versionValue += 1.0;
    strip().tell = std::move(tell);
    return b.update(*ctx, block);
  }
};

/* ---- runs ---- */

void testRuns()
{
  {
    /* Two vertices far apart: two runs asked for, and two marked. */
    StripDoc d;
    Strip &s = d.strip();
    s.positions[1 * 3 + 2] = 5.0f;
    s.positions[13 * 3 + 2] = 6.0f;
    must(d.next([](double, GeometryChangeSink &sink) {
      must(sink.vertices(13, 1));
      must(sink.vertices(1, 1));
    }));
    test_assert(s.fills == 2 && s.told == 1 && s.since == 1.0 && !s.askedAll);
    test_assert(s.askedPositions == (Runs{{1, 1}, {13, 1}}) && s.askedIndices.empty());
    test_assert(s.askedUvs == (Runs{{1, 1}, {13, 1}}));
    test_assert(d.b.changed() && !d.b.changedAll() && !d.b.resized());
    test_assert(listOf(d.b.changedPositions()) == (Runs{{1, 1}, {13, 1}}));
    test_assert(listOf(d.b.changedAttribute(0)) == (Runs{{1, 1}, {13, 1}}));
    test_assert(d.b.changedIndices().size() == 0);
    test_assert(d.b.positions()[5] == 5.0f && d.b.positions()[41] == 6.0f);
    test_assert(d.b.bounds().max[2] == 6.0);
    must(d.b.validate());
    /* The version was taken. */
    must(d.b.update(*d.ctx, d.block));
    test_assert(s.fills == 2 && s.told == 1);

    /* Changes add up, joined, until they are cleared. */
    must(d.next([](double, GeometryChangeSink &sink) { must(sink.vertices(2, 2)); }));
    test_assert(listOf(d.b.changedPositions()) == (Runs{{1, 3}, {13, 1}}));
    test_assert(s.since == 2.0);
    d.b.clearChanged();
    test_assert(!d.b.changed() && d.b.changedPositions().size() == 0 &&
                d.b.changedAttribute(0).size() == 0);
  }
  {
    /* One attribute: positions aren't asked for, written or marked. */
    StripDoc d;
    Strip &s = d.strip();
    s.uvs[9] = 0.25f;
    s.positions[0] = -9.0f; /* not told, so not taken */
    must(d.next(
        [](double, GeometryChangeSink &sink) { must(sink.attribute("uv", 4, 4)); }));
    test_assert(s.askedPositions.empty() && s.askedIndices.empty());
    test_assert(s.askedUvs == (Runs{{4, 4}}));
    test_assert(d.b.changed() && d.b.changedPositions().size() == 0);
    test_assert(listOf(d.b.changedAttribute(0)) == (Runs{{4, 4}}));
    test_assert(d.b.attribute(0)[9] == 0.25f && d.b.positions()[0] == 0.0f);
    test_assert(d.b.bounds().min[0] == 0.0);
  }
  {
    /* Indices alone. */
    StripDoc d;
    Strip &s = d.strip();
    std::swap(s.indices[7], s.indices[8]);
    must(d.next([](double, GeometryChangeSink &sink) { must(sink.indices(6, 3)); }));
    test_assert(s.askedPositions.empty() && s.askedUvs.empty());
    test_assert(s.askedIndices == (Runs{{6, 3}}));
    test_assert(listOf(d.b.changedIndices()) == (Runs{{6, 3}}));
    test_assert(d.b.indices()[7] == s.indices[7]);
  }
  {
    /* An attribute nobody asked for, and nothing else: nothing changed. */
    StripDoc d;
    must(d.next([](double, GeometryChangeSink &sink) {
      must(sink.attribute("weights", 0, 4));
    }));
    test_assert(d.strip().fills == 1 && !d.b.changed());
    /* Nothing at all: the same. */
    must(d.next([](double, GeometryChangeSink &) {}));
    test_assert(d.strip().fills == 1 && d.strip().told == 2 && !d.b.changed());
    must(d.b.update(*d.ctx, d.block));
    test_assert(d.strip().told == 2);
  }
}

/* ---- sizes ---- */

void testSizes()
{
  {
    /* A quad more at the end: the tail is asked for and marked without being listed. */
    StripDoc d;
    Strip &s = d.strip();
    s.addQuad();
    must(d.next([](double, GeometryChangeSink &sink) { must(sink.resize(20, 30)); }));
    test_assert(s.askedPositions == (Runs{{16, 4}}) && s.askedIndices == (Runs{{24, 6}}));
    test_assert(s.askedUvs == (Runs{{16, 4}}));
    test_assert(d.b.vertexCount() == 20 && d.b.indexCount() == 30 && d.b.resized());
    test_assert(listOf(d.b.changedPositions()) == (Runs{{16, 4}}));
    test_assert(listOf(d.b.changedAttribute(0)) == (Runs{{16, 4}}));
    test_assert(listOf(d.b.changedIndices()) == (Runs{{24, 6}}));
    test_assert(d.b.positions()[16 * 3] == 4.0f && d.b.indices()[29] == 19);
    must(d.b.validate());
  }
  {
    /* A face that grew in the middle: from it to the end. */
    StripDoc d;
    Strip &s = d.strip();
    s.addQuad();
    must(d.next([](double, GeometryChangeSink &sink) {
      must(sink.resize(20, 30));
      must(sink.vertices(8, 12));
      must(sink.indices(12, 18));
    }));
    test_assert(s.askedPositions == (Runs{{8, 12}}) && s.askedIndices == (Runs{{12, 18}}));
    test_assert(listOf(d.b.changedPositions()) == (Runs{{8, 12}}));
  }
  {
    /* Smaller, and nothing else: the block isn't asked to fill. */
    StripDoc d;
    Strip &s = d.strip();
    s.removeQuad();
    must(d.next([](double, GeometryChangeSink &sink) { must(sink.resize(12, 18)); }));
    test_assert(s.fills == 1 && d.b.valid() && d.b.changed() && d.b.resized());
    test_assert(d.b.vertexCount() == 12 && d.b.indexCount() == 18);
    test_assert(d.b.positions().size() == 36 && d.b.attribute(0).size() == 24);
    test_assert(d.b.changedPositions().size() == 0 && d.b.bounds().max[0] == 3.0);
    must(d.b.validate());
  }
  {
    /* Fewer vertices under indices that still point at them. */
    StripDoc d;
    Status s = d.next([](double, GeometryChangeSink &sink) { must(sink.resize(12, 24)); });
    test_assert(s.code() == StatusCode::OutOfRange && !d.b.valid() && d.b.changedAll());
  }
  {
    /* A block the caller has no attribute of: its tail gets the default, and is marked. */
    StripDoc d({attribute("color", 4), attribute("normal", 3)});
    Strip &s = d.strip();
    test_assert(!d.b.attributeGiven(0) && !d.b.attributeGiven(1));
    s.addQuad();
    must(d.next([](double, GeometryChangeSink &sink) { must(sink.resize(20, 30)); }));
    test_assert(d.b.attribute(0).size() == 80 && d.b.attribute(0)[79] == 1.0f);
    test_assert(listOf(d.b.changedAttribute(0)) == (Runs{{16, 4}}));
    /* Normals are computed for every vertex again. */
    test_assert(listOf(d.b.changedAttribute(1)) == (Runs{{0, 20}}));
    test_assert(d.b.attribute(1)[19 * 3 + 2] == 1.0f);
    must(d.b.validate());
  }
}

/* ---- everything again ---- */

void testAll()
{
  StripDoc d;
  Strip &s = d.strip();
  s.positions[0] = -1.0f;
  must(d.next([](double, GeometryChangeSink &sink) { sink.all(); }));
  test_assert(s.fills == 2 && s.askedAll && d.b.changedAll() && d.b.positions()[0] == -1.0f);
  d.b.clearChanged();
  /* A block that doesn't know `since` says all too: here, with no `tell`. */
  must(d.next(nullptr));
  test_assert(s.fills == 3 && s.askedAll && d.b.changedAll());
  d.b.clearChanged();

  /* All, after runs: all. */
  must(d.next([](double, GeometryChangeSink &sink) {
    must(sink.vertices(0, 1));
    sink.all();
  }));
  test_assert(s.askedAll && d.b.changedAll());
  d.b.clearChanged();

  /* An attribute that appears has to come with all. */
  StripDoc e({attribute("normal", 3)});
  Strip &t = e.strip();
  test_assert(!e.b.attributeGiven(0));
  t.normals.assign(48, 0.0f);
  for (size_t v = 0; v < 16; v++) {
    t.normals[v * 3 + 2] = 1.0f;
  }
  t.writeAll = true;
  Status appeared = e.next([](double, GeometryChangeSink &sink) {
    must(sink.attribute("normal", 0, 16));
    must(sink.vertices(0, 1));
  });
  test_assert(appeared.code() == StatusCode::FailedPrecondition && !e.b.valid());
  must(e.next([](double, GeometryChangeSink &sink) { sink.all(); }));
  test_assert(e.b.valid() && e.b.attributeGiven(0));
}

/* ---- more than was asked, and normals ---- */

void testExtra()
{
  {
    /* A block that writes everything for a small request: taken, and only the request is
     * marked. */
    StripDoc d;
    Strip &s = d.strip();
    s.writeAll = true;
    s.positions[3] = 0.5f;
    must(d.next([](double, GeometryChangeSink &sink) { must(sink.vertices(1, 1)); }));
    test_assert(listOf(d.b.changedPositions()) == (Runs{{1, 1}}));
    test_assert(d.b.changedIndices().size() == 0 && d.b.positions()[3] == 0.5f);
    /* What it wrote outside the request is checked all the same. */
    s.positions[30] = std::numeric_limits<float>::quiet_NaN();
    Status bad = d.next([](double, GeometryChangeSink &sink) { must(sink.vertices(1, 1)); });
    test_assert(bad.code() == StatusCode::InvalidArgument && !d.b.valid());
  }
  {
    /* Normals the block gives are repaired in the runs it wrote. */
    StripDoc d({attribute("normal", 3)});
    Strip &s = d.strip();
    s.normals.assign(48, 0.0f);
    for (size_t v = 0; v < 16; v++) {
      s.normals[v * 3 + 2] = 1.0f;
    }
    must(d.next([](double, GeometryChangeSink &sink) { sink.all(); }));
    d.b.clearChanged();
    s.normals[5 * 3 + 2] = 4.0f;
    must(d.next(
        [](double, GeometryChangeSink &sink) { must(sink.attribute("normal", 5, 1)); }));
    test_assert(d.b.attribute(0)[5 * 3 + 2] == 1.0f);
    test_assert(listOf(d.b.changedAttribute(0)) == (Runs{{5, 1}}));
    must(d.b.validate());
  }
  {
    /* Normals that are computed: again when a position moves, and not for a uv. */
    StripDoc d({attribute("normal", 3), attribute("uv", 2)});
    Strip &s = d.strip();
    s.uvs[0] = 0.5f;
    must(d.next(
        [](double, GeometryChangeSink &sink) { must(sink.attribute("uv", 0, 1)); }));
    test_assert(d.b.changedAttribute(0).size() == 0);
    s.positions[2] = 1.0f; /* vertex 0 lifted: its quad's normals lean */
    must(d.next([](double, GeometryChangeSink &sink) { must(sink.vertices(0, 1)); }));
    test_assert(listOf(d.b.changedAttribute(0)) == (Runs{{0, 16}}));
    test_assert(d.b.attribute(0)[2] < 0.99f && d.b.attribute(0)[15 * 3 + 2] == 1.0f);
    must(d.b.validate());
  }
  {
    /* Bounds the block gives: the positions written with them have to lie inside. */
    StripDoc d;
    Strip &s = d.strip();
    s.giveBounds = true;
    s.bounds.include(0.0, 0.0, 0.0);
    s.bounds.include(4.0, 1.0, 0.0);
    s.skipped = 2;
    must(d.next([](double, GeometryChangeSink &sink) { must(sink.vertices(0, 1)); }));
    test_assert(d.b.bounds().max[0] == 4.0 && d.b.skipped() == 2);
    /* A count the next fill doesn't give is kept. */
    s.skipped = -1;
    s.positions[2] = 3.0f;
    Status outside =
        d.next([](double, GeometryChangeSink &sink) { must(sink.vertices(0, 1)); });
    test_assert(outside.code() == StatusCode::InvalidArgument && !d.b.valid());
    s.giveBounds = false;
    must(d.next(nullptr));
    test_assert(d.b.valid() && d.b.bounds().max[2] == 3.0);
    s.skipped = 2;
    must(d.next(nullptr));
    s.skipped = -1;
    s.positions[2] = 2.0f;
    must(d.next([](double, GeometryChangeSink &sink) { must(sink.vertices(0, 1)); }));
    test_assert(d.b.skipped() == 2 && d.b.bounds().max[2] == 2.0);
  }
}

/* ---- face numbers in the runs a block wrote ---- */

void testFaceRuns()
{
  StripDoc d({attribute("face", 1)});
  Strip &s = d.strip();
  test_assert(!d.b.attributeGiven(0) && d.b.attribute(0)[5] == -1.0f);
  for (uint32_t v = 0; v < s.vertices(); v++) {
    s.faces.push_back(float(v / 4));
  }
  must(d.next(nullptr));
  test_assert(d.b.attributeGiven(0) && d.b.attribute(0)[5] == 1.0f);
  d.b.clearChanged();

  /* One vertex's number: taken, and only it is marked. */
  s.faces[5] = 9.0f;
  must(d.next([](double, GeometryChangeSink &sink) { must(sink.attribute("face", 5, 1)); }));
  test_assert(d.b.attribute(0)[5] == 9.0f);
  test_assert(listOf(d.b.changedAttribute(0)) == (Runs{{5, 1}}));
  must(d.b.validate());

  /* A number that isn't one, in a run: refused. */
  s.faces[5] = 2.5f;
  const Status bad =
      d.next([](double, GeometryChangeSink &sink) { must(sink.attribute("face", 5, 1)); });
  test_assert(bad.code() == StatusCode::InvalidArgument && !d.b.valid());
  s.faces[5] = 1.0f;
  must(d.next(nullptr));
  test_assert(d.b.valid() && d.b.attribute(0)[5] == 1.0f);

  /* More vertices from a block that gives none: the new ones get -1. */
  StripDoc e({attribute("face", 1)});
  e.strip().addQuad();
  must(e.next([](double, GeometryChangeSink &sink) { must(sink.resize(20, 30)); }));
  test_assert(e.b.vertexCount() == 20 && e.b.attribute(0)[19] == -1.0f);
  must(e.b.validate());
}

/* ---- blocks that tell it wrong ---- */

void testWrong()
{
  struct Case {
    std::function<void(double, GeometryChangeSink &)> tell;
    bool beginOther;
    StatusCode code;
    const char *what;
  };
  const Case cases[] = {
      {[](double, GeometryChangeSink &s) { s.vertices(16, 1).ignore(); },
       false,
       StatusCode::OutOfRange,
       "a vertex run past the end"},
      {[](double, GeometryChangeSink &s) { s.indices(20, 6).ignore(); },
       false,
       StatusCode::OutOfRange,
       "an index run past the end"},
      {[](double, GeometryChangeSink &s) { s.attribute("uv", 15, 2).ignore(); },
       false,
       StatusCode::OutOfRange,
       "an attribute run past the end"},
      {[](double, GeometryChangeSink &s) {
         s.vertices(0, 1).ignore();
         s.resize(16, 24).ignore();
       },
       false,
       StatusCode::FailedPrecondition,
       "resize after a run"},
      {[](double, GeometryChangeSink &s) {
         s.resize(16, 24).ignore();
         s.resize(16, 24).ignore();
       },
       false,
       StatusCode::FailedPrecondition,
       "resize twice"},
      {[](double, GeometryChangeSink &s) { s.resize(16, 25).ignore(); },
       false,
       StatusCode::InvalidArgument,
       "indices that aren't triangles"},
      {[](double, GeometryChangeSink &s) { s.vertices(0, 1).ignore(); },
       true,
       StatusCode::FailedPrecondition,
       "begin with other sizes"},
  };
  for (const Case &c : cases) {
    StripDoc d;
    d.strip().beginOther = c.beginOther;
    const Status s = d.next(c.tell);
    expect(s.code() == c.code, c.what);
    expect(!d.b.valid() && d.b.changedAll() && d.b.vertexCount() == 0, c.what);
    /* Not asked again with that version; the next one fills everything. */
    const int told = d.strip().told;
    expect(d.b.update(*d.ctx, d.block).code() == c.code && d.strip().told == told, c.what);
    d.strip().beginOther = false;
    expect(d.next(nullptr).ok() && d.b.valid() && d.b.vertexCount() == 16, c.what);
    /* After a failure there is nothing to compare with: changes isn't called. */
    expect(d.strip().told == told, c.what);
  }
  {
    /* A block that has a vertex less than it told. */
    StripDoc d;
    Strip &s = d.strip();
    s.positions.resize(s.positions.size() - 3);
    s.versionValue = 9.0;
    s.tell = [](double, GeometryChangeSink &sink) {
      must(sink.resize(16, 24));
      must(sink.vertices(0, 16));
    };
    /* It has 15 vertices and says 16: begin disagrees. */
    test_assert(d.b.update(*d.ctx, d.block).code() == StatusCode::FailedPrecondition);
  }
}

} // namespace

/* ---- what the feature review found (docs/reports/feature-report-render-geometry) ---- */

void testEmptyAndBack()
{
  /* To no vertices and back, through `changes`: both are fills of everything, since what a
   * block gives can't be told from an empty fill. */
  StripDoc d;
  Strip &s = d.strip();
  for (int i = 0; i < 4; i++) {
    s.removeQuad();
  }
  s.uvs.clear();
  must(d.next([](double, GeometryChangeSink &sink) { must(sink.resize(0, 0)); }));
  test_assert(d.b.valid() && d.b.vertexCount() == 0 && s.askedAll);
  test_assert(!d.b.attributeGiven(0) && d.b.attributeSource(0) == AttributeSource::Default);
  s.addQuad();
  s.uvs[2] = 0.75f;
  const int told = s.told;
  must(d.next([](double, GeometryChangeSink &sink) { must(sink.resize(4, 6)); }));
  /* Not asked what changed, and asked for everything: so the `uv` it has now is given. */
  test_assert(s.told == told && s.askedAll && d.b.changedAll());
  test_assert(d.b.attributeGiven(0) && d.b.attribute(0)[2] == 0.75f);
  must(d.b.validate());
}

void testRunsAfterShrink()
{
  /* Runs kept from an earlier update never reach past the sizes now. */
  StripDoc d;
  Strip &s = d.strip();
  must(d.next([](double, GeometryChangeSink &sink) {
    must(sink.vertices(10, 4));
    must(sink.vertices(13, 1));
    must(sink.indices(18, 6));
  }));
  test_assert(listOf(d.b.changedPositions()) == (Runs{{10, 4}}));
  s.removeQuad();
  must(d.next([](double, GeometryChangeSink &sink) { must(sink.resize(12, 18)); }));
  test_assert(d.b.vertexCount() == 12 && d.b.resized());
  test_assert(listOf(d.b.changedPositions()) == (Runs{{10, 2}}));
  test_assert(listOf(d.b.changedAttribute(0)) == (Runs{{10, 2}}));
  test_assert(listOf(d.b.changedIndices()).empty());
}

void testBoundsOfAll()
{
  {
    /* A box given with a few runs has to hold the positions that weren't written too. */
    StripDoc d;
    Strip &s = d.strip();
    s.giveBounds = true;
    s.bounds.include(0.0, 0.0, 0.0);
    s.bounds.include(1.0, 1.0, 0.0);
    Status small =
        d.next([](double, GeometryChangeSink &sink) { must(sink.vertices(0, 1)); });
    test_assert(small.code() == StatusCode::InvalidArgument && !d.b.valid());
  }
  {
    /* A box given with no position asked for is taken, and checked the same. */
    StripDoc d;
    Strip &s = d.strip();
    s.giveBounds = true;
    s.bounds.include(-1.0, 0.0, 0.0);
    s.bounds.include(5.0, 1.0, 0.0);
    must(d.next([](double, GeometryChangeSink &sink) { must(sink.attribute("uv", 0, 1)); }));
    test_assert(d.b.bounds().min[0] == -1.0 && d.b.bounds().max[0] == 5.0);
    must(d.b.validate());
  }
}

void testLargeValues()
{
  /* Finite values too large for their squares still give unit normals. */
  StripDoc d({attribute("uv", 2), attribute("normal", 3)});
  Strip &s = d.strip();
  s.normals.assign(s.positions.size(), 0.0f);
  for (size_t i = 0; i < s.normals.size(); i += 3) {
    s.normals[i] = 3e19f;
  }
  must(d.next(nullptr));
  must(d.b.validate());
  test_assert(d.b.attribute(1)[0] == 1.0f && d.b.attribute(1)[1] == 0.0f);

  s.normals.clear();
  for (const float scale : {1e10f, 1e10f, 1e9f}) {
    /* Computed normals of a strip 1e10, 1e20 and 1e29 across. */
    for (float &p : s.positions) {
      p = p * scale;
    }
    must(d.next(nullptr));
    must(d.b.validate());
    test_assert(!d.b.attributeGiven(1) && std::fabs(d.b.attribute(1)[2] - 1.0f) < 1e-4f);
  }
}

void testSinkLimits()
{
  GeometryBuffers b;
  const GeometryAttribute wanted[] = {attribute("uv", 2)};
  must(b.init(wanted));
  {
    GeometrySink sink(b);
    test_assert(sink.begin(kGeometryMaxVertices + 1, 0).code() == StatusCode::OutOfRange);
  }
  {
    GeometrySink sink(b);
    test_assert(sink.begin(0, kGeometryMaxIndices + 3).code() == StatusCode::OutOfRange);
  }
  {
    /* A write returns its own failure, also one of no values. */
    GeometrySink sink(b);
    test_assert(sink.writePositions(0, {}).code() == StatusCode::FailedPrecondition);
    test_assert(sink.writeIndices(0, {}).code() == StatusCode::FailedPrecondition);
  }
  {
    GeometrySink sink(b);
    must(sink.begin(1, 0));
    const float three[3] = {0, 0, 0};
    test_assert(sink.writeAttribute(7, 0, three).code() == StatusCode::InvalidArgument);
    test_assert(sink.writePositions(1, three).code() == StatusCode::OutOfRange);
    test_assert(sink.writePositions(2, {}).code() == StatusCode::OutOfRange);
    must(sink.writePositions(1, {}));
  }
  {
    GeometryChangeSink told(b);
    test_assert(told.resize(kGeometryMaxVertices + 1, 0).code() == StatusCode::OutOfRange);
  }
}

void testAnotherLibrary()
{
  /* The same handle in another Library is another block: everything is filled again,
   * though the version is the one the buffers have. */
  StripDoc d;
  Library other(&d.rt);
  Context ctx(&d.rt, &other, PointerRef());
  BlockHandle twin;
  Strip *strip = nullptr;
  for (int i = 0; i < 8 && twin != d.block; i++) {
    Slot *slot = litestl::alloc::New<Slot>("Slot");
    strip = new Strip();
    slot->data = strip;
    slot->free = [](void *p) { delete static_cast<Strip *>(p); };
    Result<BlockHandle> made = other.create(TypeId::of("test.Strip"), "S", slot);
    must(made.status());
    twin = *made;
  }
  test_assert(twin == d.block);
  strip->addQuad();
  test_assert(strip->versionValue == d.strip().versionValue);
  must(d.b.update(ctx, twin));
  test_assert(strip->fills == 1 && d.b.vertexCount() == 4 && d.b.changedAll());
  /* And back. */
  const int fills = d.strip().fills;
  must(d.b.update(*d.ctx, d.block));
  test_assert(d.strip().fills == fills + 1 && d.b.vertexCount() == 16);
}

int main()
{
  testEmptyAndBack();
  testRunsAfterShrink();
  testBoundsOfAll();
  testLargeValues();
  testSinkLimits();
  testAnotherLibrary();
  testRuns();
  testSizes();
  testAll();
  testExtra();
  testFaceRuns();
  testWrong();
  if (g_failures > 0) {
    fprintf(stderr, "%d failures\n", g_failures);
  }
  test_assert(g_failures == 0);
  return test_end();
}
