/* RenderGeometry and GeometryBuffers (A3, stage G1): fills of everything, what update
 * checks and repairs, and what a block that misbehaves gets. */
#include "scene_doc.h"

#include "coredcc/scene/active_attributes.h"
#include "coredcc/scene/geometry_buffers.h"
#include "coredcc/scene/render_geometry.h"
#include "coredcc/testapp/boxes.h"

#include <cmath>
#include <limits>
#include <string>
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

enum class Bad {
  None,
  NoBegin,
  TwoBegins,
  ShortPositions,
  ShortIndices,
  PastEnd,
  PartAttribute,
  ErrorStatus,
  /* Fails, and passes ok on. */
  IgnoredError,
  InPlacePastEnd,
  UnknownAttribute,
  NotTriangles,
};

/* A mesh the test owns: test.Mesh. */
struct Mesh {
  std::vector<float> positions;
  std::vector<uint32_t> indices;
  /* Empty for an attribute it doesn't have. */
  std::vector<float> normals, uvs, weights, faces;
  double versionValue = 1.0;
  Bad bad = Bad::None;
  bool giveBounds = false;
  Box3d bounds;
  uint32_t skipped = 0, approximated = 0;
  mutable int fills = 0, versions = 0;

  double version() const
  {
    versions++;
    return versionValue;
  }
  Status fill(GeometrySink &sink) const
  {
    fills++;
    const uint32_t vertices = uint32_t(positions.size() / 3);
    const uint32_t count = uint32_t(indices.size());
    if (bad == Bad::NoBegin) {
      return Status();
    }
    if (bad == Bad::ErrorStatus) {
      return Status::error(StatusCode::Unsupported, "the mesh says no");
    }
    if (bad == Bad::NotTriangles) {
      return sink.begin(vertices, count + 1);
    }
    CDCC_TRY(sink.begin(vertices, count));
    if (bad == Bad::TwoBegins) {
      return sink.begin(vertices, count);
    }
    if (bad == Bad::PastEnd) {
      return sink.writePositions(1, positions);
    }
    if (bad == Bad::IgnoredError) {
      sink.writePositions(1, positions).ignore();
      return Status();
    }
    if (bad == Bad::InPlacePastEnd) {
      test_assert(sink.positionsOut(vertices, 1).empty());
      return Status();
    }
    if (bad == Bad::UnknownAttribute) {
      return sink.writeAttribute(sink.attributeCount(), 0, positions);
    }
    if (bad == Bad::ShortPositions) {
      CDCC_TRY(sink.writePositions(
          0, std::span<const float>(positions.data(), positions.size() - 3)));
    }
    else {
      /* In place, as a native block may. */
      const std::span<float> out = sink.positionsOut(0, vertices);
      for (size_t i = 0; i < out.size(); i++) {
        out[i] = positions[i];
      }
    }
    if (bad == Bad::ShortIndices) {
      CDCC_TRY(sink.writeIndices(
          0, std::span<const uint32_t>(indices.data(), indices.size() - 3)));
    }
    else {
      /* In two runs, the later first. */
      const size_t half = indices.size() / 2;
      CDCC_TRY(sink.writeIndices(
          uint32_t(half),
          std::span<const uint32_t>(indices.data() + half, indices.size() - half)));
      CDCC_TRY(sink.writeIndices(0, std::span<const uint32_t>(indices.data(), half)));
    }
    for (int a = 0; a < sink.attributeCount(); a++) {
      const std::string_view name = sink.attributeName(a);
      const std::vector<float> *values =
          name == "normal" ? &normals : name == "uv" ? &uvs
                                    : name == "weights" ? &weights
                                    : name == "face" ? &faces
                                                     : nullptr;
      if (!values || values->empty()) {
        continue;
      }
      if (bad == Bad::PartAttribute) {
        CDCC_TRY(sink.writeAttribute(
            a,
            0,
            std::span<const float>(values->data(),
                                   size_t(sink.attributeComponentCount(a)))));
        continue;
      }
      CDCC_TRY(sink.writeAttribute(a, 0, *values));
    }
    if (giveBounds) {
      sink.setBounds(bounds);
    }
    sink.setSkipped(skipped);
    sink.setApproximated(approximated);
    return Status();
  }
  static lbt::Struct<Mesh> *defineBindings()
  {
    auto *st = new lbt::Struct<Mesh>("test::Mesh", sizeof(Mesh));
    BIND_STRUCT_METHOD(st, version, MARGS());
    BIND_STRUCT_METHOD(st, fill, MARGS("sink"));
    return st;
  }
};

/* The same slots, for a second implementation under the same handle. */
struct OtherMesh : Mesh {
  static lbt::Struct<OtherMesh> *defineBindings()
  {
    auto *st = new lbt::Struct<OtherMesh>("test::OtherMesh", sizeof(OtherMesh));
    BIND_STRUCT_METHOD(st, version, MARGS());
    BIND_STRUCT_METHOD(st, fill, MARGS("sink"));
    return st;
  }
};

struct Plain {
  int nothing = 0;
};

/* Two triangles: a unit square in z = 0, facing +z, and a vertex no triangle uses. */
void square(Mesh &m)
{
  m.positions = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 5, 5, 5};
  m.indices = {0, 1, 2, 0, 2, 3};
}

struct GeoDoc : Doc {
  GeoDoc()
  {
    addSlotType("test.Mesh");
    addSlotType("test.Plain");
    must(registerImpl<RenderGeometry, Mesh>(rt, "test.Mesh"));
  }
  Mesh &mesh(BlockHandle h)
  {
    return *static_cast<Mesh *>(slot(h).data);
  }
  BlockHandle meshBlock(const char *name)
  {
    const BlockHandle h = addSlot<Mesh>("test.Mesh", name);
    square(mesh(h));
    return h;
  }
};

GeometryAttribute attribute(const char *name, int count, float fill = 0.0f)
{
  GeometryAttribute a;
  a.name = name;
  a.componentCount = count;
  for (float &f : a.fill) {
    f = fill;
  }
  return a;
}

void initWith(GeometryBuffers &b, std::vector<GeometryAttribute> attributes)
{
  must(b.init(attributes));
}

bool near(float a, float b)
{
  return std::fabs(a - b) < 1e-5f;
}

/* ---- names ---- */

void testNames()
{
  const auto is = [](const char *name, GeometryRole role, const char *set) {
    const GeometryName n = parseGeometryName(name);
    return n.role == role && n.set == set;
  };
  test_assert(is("uv", GeometryRole::Uv, ""));
  test_assert(is("uv:lightmap", GeometryRole::Uv, "lightmap"));
  test_assert(is("tangent:a:b", GeometryRole::Tangent, "a:b"));
  test_assert(is("normal", GeometryRole::Normal, ""));
  test_assert(is("color:paint", GeometryRole::Color, "paint"));
  test_assert(is("uv:", GeometryRole::None, "uv:"));
  test_assert(is("uv.a.coord", GeometryRole::None, "uv.a.coord"));
  test_assert(is("weights", GeometryRole::None, "weights"));
  test_assert(is("paint:x", GeometryRole::None, "paint:x"));
  test_assert(is("", GeometryRole::None, ""));
  /* A face number has no sets. */
  test_assert(is("face", GeometryRole::Face, ""));
  test_assert(is("face:a", GeometryRole::None, "face:a"));
  test_assert(is("face:", GeometryRole::None, "face:"));
  test_assert(is("faces", GeometryRole::None, "faces"));
  test_assert(geometryRoleComponentCount(GeometryRole::Face) == 1);
  test_assert(geometryRoleComponentCount(GeometryRole::Normal) == 3);
  test_assert(geometryRoleComponentCount(GeometryRole::Uv) == 2);
  test_assert(geometryRoleComponentCount(GeometryRole::Color) == 4);
  test_assert(geometryRoleComponentCount(GeometryRole::Tangent) == 4);
  test_assert(geometryRoleComponentCount(GeometryRole::None) == 0);

  const auto refused = [](std::vector<GeometryAttribute> attributes) {
    GeometryBuffers b;
    return b.init(attributes).code() == StatusCode::InvalidArgument;
  };
  test_assert(refused({attribute("", 1)}));
  test_assert(refused({attribute("normal", 4)}));
  test_assert(refused({attribute("uv:a", 3)}));
  test_assert(refused({attribute("face", 2)}));
  test_assert(refused({attribute("weights", 0)}));
  test_assert(refused({attribute("weights", 5)}));
  test_assert(refused({attribute("uv", 2), attribute("uv", 2)}));
  GeometryBuffers b;
  test_assert(b.init({}).ok());
  test_assert(b.init({}).code() == StatusCode::FailedPrecondition);
}

/* ---- fills ---- */

void testFill()
{
  GeoDoc d;
  const BlockHandle h = d.meshBlock("M");
  Mesh &m = d.mesh(h);
  GeometryBuffers b;
  test_assert(b.update(*d.ctx, h).code() == StatusCode::FailedPrecondition);
  initWith(b, {attribute("normal", 3), attribute("uv", 2), attribute("color", 4),
               attribute("tangent:a", 4), attribute("weights", 2, 0.25f)});
  test_assert(!b.valid() && !b.changed());

  must(b.update(*d.ctx, h));
  test_assert(b.valid() && b.error().ok() && b.changed() && b.changedAll());
  test_assert(b.vertexCount() == 5 && b.indexCount() == 6 && m.fills == 1);
  test_assert(b.positions().size() == 15 && b.indices().size() == 6);
  for (size_t i = 0; i < 15; i++) {
    test_assert(b.positions()[int(i)] == m.positions[i]);
  }
  for (size_t i = 0; i < 6; i++) {
    test_assert(b.indices()[int(i)] == m.indices[i]);
  }
  /* None was given: normals are computed, the others get their defaults. */
  for (int a = 0; a < 5; a++) {
    test_assert(!b.attributeGiven(a));
  }
  for (int v = 0; v < 5; v++) {
    const float *n = b.attribute(0).data() + v * 3;
    /* The vertex with no triangle gets 0, 0, 1 too. */
    expect(near(n[0], 0) && near(n[1], 0) && near(n[2], 1), "a computed normal");
    expect(b.attribute(1)[v * 2] == 0.0f && b.attribute(1)[v * 2 + 1] == 0.0f, "uv");
    for (int k = 0; k < 4; k++) {
      expect(b.attribute(2)[v * 4 + k] == 1.0f, "color");
      expect(b.attribute(3)[v * 4 + k] == (k == 0 || k == 3 ? 1.0f : 0.0f), "tangent");
    }
    expect(b.attribute(4)[v * 2] == 0.25f && b.attribute(4)[v * 2 + 1] == 0.25f, "fill");
  }
  test_assert(b.bounds().min[0] == 0.0 && b.bounds().max[0] == 5.0);
  test_assert(b.bounds().min[2] == 0.0 && b.bounds().max[2] == 5.0);
  must(b.validate());

  /* The same version: the block isn't asked to fill, and nothing is marked. */
  b.clearChanged();
  must(b.update(*d.ctx, h));
  must(b.update(*d.ctx, h));
  test_assert(m.fills == 1 && m.versions == 3 && !b.changed() && !b.changedAll());

  /* Another version: everything again. What the block gives is taken, and repaired. */
  m.versionValue = 7.0;
  m.positions[14] = 9.0f;
  m.normals = {0, 0, 2, 0, 0, 1, 0, 0, 0, 0, 3, 4, 1, 0, 0};
  m.uvs = {0, 0, 1, 0, 1, 1, 0, 1, 0.5f, 0.5f};
  m.weights = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
  m.skipped = 3;
  m.approximated = 2;
  must(b.update(*d.ctx, h));
  test_assert(m.fills == 2 && b.changed() && b.changedAll());
  test_assert(b.attributeGiven(0) && b.attributeGiven(1) && !b.attributeGiven(2) &&
              !b.attributeGiven(3) && b.attributeGiven(4));
  const float *n = b.attribute(0).data();
  test_assert(near(n[2], 1.0f));                                        /* scaled */
  test_assert(n[3] == 0.0f && n[5] == 1.0f);                            /* left */
  test_assert(n[6] == 0.0f && n[7] == 0.0f && n[8] == 1.0f);            /* none: +z */
  test_assert(near(n[9], 0.0f) && near(n[10], 0.6f) && near(n[11], 0.8f));
  test_assert(b.attribute(1)[9] == 0.5f && b.attribute(4)[9] == 10.0f);
  test_assert(b.bounds().max[2] == 9.0 && b.skipped() == 3 && b.approximated() == 2);
  must(b.validate());

  /* No geometry at all is valid geometry. */
  m.versionValue = 8.0;
  m.positions.clear();
  m.indices.clear();
  m.normals.clear();
  m.uvs.clear();
  m.weights.clear();
  must(b.update(*d.ctx, h));
  test_assert(b.valid() && b.vertexCount() == 0 && b.indexCount() == 0);
  test_assert(b.bounds().empty() && b.positions().size() == 0);
  must(b.validate());
}

void testBounds()
{
  GeoDoc d;
  const BlockHandle h = d.meshBlock("M");
  Mesh &m = d.mesh(h);
  GeometryBuffers b;
  initWith(b, {});
  /* The block's box is taken, widened to what a float holds. */
  m.giveBounds = true;
  m.bounds.include(-0.1, -1.0, -2.0);
  m.bounds.include(6.0, 7.0, 8.0);
  must(b.update(*d.ctx, h));
  test_assert(b.bounds().min[0] <= -0.1 && b.bounds().min[0] == double(float(-0.1)) &&
              b.bounds().min[0] > -0.1001);
  test_assert(b.bounds().max[1] == 7.0 && b.bounds().min[2] == -2.0);
  must(b.validate());

  /* A position outside it fails the update. */
  m.versionValue = 2.0;
  m.bounds = Box3d();
  m.bounds.include(0.0, 0.0, 0.0);
  m.bounds.include(4.0, 9.0, 9.0);
  Status s = b.update(*d.ctx, h);
  test_assert(s.code() == StatusCode::InvalidArgument && !b.valid());

  /* So does a box that isn't a box. */
  m.versionValue = 3.0;
  m.bounds = Box3d();
  m.bounds.include(0.0, 0.0, 0.0);
  m.bounds.include(9.0, 9.0, 9.0);
  m.bounds.max[1] = std::numeric_limits<double>::quiet_NaN();
  test_assert(b.update(*d.ctx, h).code() == StatusCode::InvalidArgument);
}

/* ---- blocks that misbehave ---- */

void testHostile()
{
  struct Case {
    Bad bad;
    StatusCode code;
    const char *what;
  };
  const Case cases[] = {
      {Bad::NoBegin, StatusCode::FailedPrecondition, "no begin"},
      {Bad::TwoBegins, StatusCode::FailedPrecondition, "two begins"},
      {Bad::ShortPositions, StatusCode::FailedPrecondition, "short positions"},
      {Bad::ShortIndices, StatusCode::FailedPrecondition, "short indices"},
      {Bad::PastEnd, StatusCode::OutOfRange, "a run past the end"},
      {Bad::PartAttribute, StatusCode::FailedPrecondition, "a part of an attribute"},
      {Bad::ErrorStatus, StatusCode::Unsupported, "an error Status"},
      {Bad::IgnoredError, StatusCode::OutOfRange, "an error it didn't pass on"},
      {Bad::InPlacePastEnd, StatusCode::OutOfRange, "in place, past the end"},
      {Bad::UnknownAttribute, StatusCode::InvalidArgument, "an unknown attribute"},
      {Bad::NotTriangles, StatusCode::InvalidArgument, "indices that aren't triangles"},
  };
  for (const Case &c : cases) {
    GeoDoc d;
    const BlockHandle h = d.meshBlock("M");
    Mesh &m = d.mesh(h);
    m.uvs = {0, 0, 1, 0, 1, 1, 0, 1, 0, 0};
    GeometryBuffers b;
    initWith(b, {attribute("uv", 2)});
    must(b.update(*d.ctx, h));
    b.clearChanged();

    m.bad = c.bad;
    m.versionValue = 2.0;
    const Status s = b.update(*d.ctx, h);
    expect(s.code() == c.code, c.what);
    /* Emptied, and marked so that an uploader drops what it has. */
    expect(!b.valid() && b.error().code() == c.code, c.what);
    expect(b.vertexCount() == 0 && b.indexCount() == 0 && b.positions().size() == 0 &&
               b.indices().size() == 0 && b.attribute(0).size() == 0,
           c.what);
    expect(b.changed() && b.changedAll(), c.what);
    expect(b.validate().ok(), c.what);

    /* Not asked to fill again while it has that version. */
    b.clearChanged();
    const int fills = m.fills;
    expect(b.update(*d.ctx, h).code() == c.code, c.what);
    expect(b.update(*d.ctx, h).code() == c.code, c.what);
    expect(m.fills == fills && !b.changed(), c.what);

    /* The next version recovers. */
    m.bad = Bad::None;
    m.versionValue = 3.0;
    expect(b.update(*d.ctx, h).ok() && b.valid() && b.vertexCount() == 5, c.what);
    expect(b.changed() && b.changedAll() && b.validate().ok(), c.what);
  }
}

void testBadData()
{
  GeoDoc d;
  const BlockHandle h = d.meshBlock("M");
  Mesh &m = d.mesh(h);
  GeometryBuffers b;
  initWith(b, {attribute("uv", 2)});

  m.indices[4] = 5; /* one past the last vertex */
  test_assert(b.update(*d.ctx, h).code() == StatusCode::OutOfRange && !b.valid());

  square(m);
  m.versionValue = 2.0;
  m.positions[7] = std::numeric_limits<float>::quiet_NaN();
  test_assert(b.update(*d.ctx, h).code() == StatusCode::InvalidArgument);
  m.versionValue = 3.0;
  m.positions[7] = std::numeric_limits<float>::infinity();
  test_assert(b.update(*d.ctx, h).code() == StatusCode::InvalidArgument);

  square(m);
  m.versionValue = 4.0;
  m.uvs = {0, 0, 1, 0, 1, 1, 0, 1, 0, std::numeric_limits<float>::quiet_NaN()};
  test_assert(b.update(*d.ctx, h).code() == StatusCode::InvalidArgument);

  /* Versions that aren't whole numbers from 1: asked again each time, never filled. */
  m.uvs.clear();
  const int fills = m.fills;
  const double bad[] = {0.0, -1.0, 1.5, 9007199254740994.0,
                        std::numeric_limits<double>::quiet_NaN(),
                        std::numeric_limits<double>::infinity()};
  for (double v : bad) {
    m.versionValue = v;
    test_assert(b.update(*d.ctx, h).code() == StatusCode::InvalidArgument);
    test_assert(b.update(*d.ctx, h).code() == StatusCode::InvalidArgument);
    test_assert(!b.valid() && m.fills == fills);
  }
  m.versionValue = 9007199254740992.0;
  must(b.update(*d.ctx, h));
  test_assert(b.valid() && m.fills == fills + 1);
}

/* ---- the face a vertex belongs to ---- */

void testFaces()
{
  GeoDoc d;
  const BlockHandle h = d.meshBlock("M");
  Mesh &m = d.mesh(h);
  GeometryBuffers b;
  /* The role's fill is its own, whatever the caller states. */
  initWith(b, {attribute("face", 1, 7.0f), attribute("face:a", 1, 7.0f)});
  must(b.update(*d.ctx, h));
  test_assert(!b.attributeGiven(0) && b.attribute(0).size() == 5);
  for (int v = 0; v < 5; v++) {
    test_assert(b.attribute(0)[v] == -1.0f && b.attribute(1)[v] == 7.0f);
  }
  must(b.validate());

  /* Given: taken as it is, the largest number and "no face" among them. */
  m.versionValue = 2.0;
  m.faces = {0, 0, 0, 0, -1};
  must(b.update(*d.ctx, h));
  test_assert(b.attributeGiven(0) && b.attribute(0)[3] == 0.0f && b.attribute(0)[4] == -1.0f);
  m.versionValue = 3.0;
  m.faces = {3, 3, 3, 3, kGeometryMaxFace};
  must(b.update(*d.ctx, h));
  test_assert(b.attribute(0)[0] == 3.0f && b.attribute(0)[4] == 16777215.0f);
  must(b.validate());

  /* Not a face number: refused, and the next good fill is taken. */
  double version = 3.0;
  for (const float bad : {0.5f, -2.0f, -0.5f, 16777216.0f, 1e9f}) {
    m.versionValue = ++version;
    m.faces = {0, 0, bad, 0, 0};
    const Status s = b.update(*d.ctx, h);
    test_assert(s.code() == StatusCode::InvalidArgument && !b.valid());
    test_assert(std::string(s.message()).find("face number") != std::string::npos);
  }
  m.versionValue = ++version;
  m.faces = {1, 1, 1, 1, 2};
  must(b.update(*d.ctx, h));
  test_assert(b.valid() && b.attribute(0)[4] == 2.0f);

  /* It has no sets, so no active one, and it isn't a role to make active. */
  test_assert(activeAttribute(*d.lib, h, GeometryRole::Face).empty());
  test_assert(setActiveAttribute(*d.lib, h, GeometryRole::Face, "x").code() ==
              StatusCode::InvalidArgument);
}

/* ---- which block, and which implementation ---- */

void testOwner()
{
  GeoDoc d;
  const BlockHandle data = d.meshBlock("M");
  const BlockHandle plain = d.addSlot<Plain>("test.Plain", "P");
  const BlockHandle withData = d.object("A");
  const BlockHandle withPlain = d.object("B");
  const BlockHandle bare = d.object("C");
  d.setData(withData, data);
  d.setData(withPlain, plain);

  GeometryOwner owner = geometryOwner(*d.lib, withData);
  test_assert(bool(owner) && owner.block == data);
  test_assert(!geometryOwner(*d.lib, withPlain) && !geometryOwner(*d.lib, bare));
  test_assert(!geometryOwner(*d.lib, BlockHandle()));
  /* A block that carries it itself: the data block, asked as if it were an object. */
  owner = geometryOwner(*d.lib, data);
  test_assert(bool(owner) && owner.block == data);

  GeometryBuffers b;
  initWith(b, {});
  /* Without the capability: NotFound, and nothing to drop. */
  test_assert(b.update(*d.ctx, plain).code() == StatusCode::NotFound);
  test_assert(!b.valid() && !b.changed());
  test_assert(b.update(*d.ctx, BlockHandle()).code() == StatusCode::NotFound);
  must(b.update(*d.ctx, data));
  b.clearChanged();
  /* It had geometry: emptied, and marked. */
  test_assert(b.update(*d.ctx, plain).code() == StatusCode::NotFound);
  test_assert(!b.valid() && b.changed() && b.changedAll() && b.vertexCount() == 0);
  b.clearChanged();
  test_assert(b.update(*d.ctx, plain).code() == StatusCode::NotFound && !b.changed());

  /* Another block with the same version is another block. */
  const BlockHandle second = d.meshBlock("N");
  d.mesh(second).positions[0] = -3.0f;
  must(b.update(*d.ctx, data));
  b.clearChanged();
  must(b.update(*d.ctx, second));
  test_assert(b.changedAll() && b.positions()[0] == -3.0f && d.mesh(second).fills == 1);

  /* Another implementation under the same handle, with the same version, refills. */
  must(registerImpl<RenderGeometry, OtherMesh>(d.rt, "test.OtherMesh"));
  OtherMesh alt;
  square(alt);
  alt.positions[0] = -4.0f;
  const RenderGeometry other =
      query<RenderGeometry>(d.rt, TypeId::of("test.OtherMesh"), &alt);
  test_assert(bool(other) && alt.versionValue == d.mesh(second).versionValue);
  const InterfaceId iface = InterfaceId::of(RenderGeometry::ifaceName);
  must(d.lib->setOverride(second, iface, other));
  b.clearChanged();
  must(b.update(*d.ctx, second));
  test_assert(b.changedAll() && alt.fills == 1 && b.positions()[0] == -4.0f);
  /* And back. */
  d.lib->clearOverride(second, iface);
  b.clearChanged();
  must(b.update(*d.ctx, second));
  test_assert(b.changedAll() && d.mesh(second).fills == 2 && b.positions()[0] == -3.0f);
}

void testSticky()
{
  GeoDoc d;
  const BlockHandle h = d.meshBlock("M");
  GeometryBuffers b;
  initWith(b, {});
  must(b.update(*d.ctx, h));
  b.clearChanged();
  d.mesh(h).versionValue = 2.0;
  d.rt.setStickyError(Status::error(StatusCode::Internal, "someone else's"));
  /* Refused, and nothing is touched: not the block, not the buffers. */
  const int versions = d.mesh(h).versions;
  test_assert(b.update(*d.ctx, h).code() == StatusCode::FailedPrecondition);
  test_assert(b.valid() && !b.changed() && b.vertexCount() == 5);
  test_assert(d.mesh(h).versions == versions && d.rt.hasStickyError());
  d.rt.takeStickyError().ignore();
  must(b.update(*d.ctx, h));
  test_assert(b.changedAll() && d.mesh(h).fills == 2);
}

/* ---- the test app's box ---- */

void testBox()
{
  GeoDoc d;
  must(d.rt.ext<ClientRegistry>().add("testapp").status());
  testapp::registerBoxes(d.rt);
  testapp::Box *box = litestl::alloc::New<testapp::Box>("testapp::Box");
  box->half = 0.75;
  Result<BlockHandle> made = d.lib->create(TypeId::of("testapp.Box"), "Box", box);
  must(made.status());
  const BlockHandle h = *made;
  const BlockHandle object = d.object("A");
  d.setData(object, h);
  const GeometryOwner owner = geometryOwner(*d.lib, object);
  test_assert(bool(owner) && owner.block == h);

  GeometryBuffers b;
  initWith(b, {attribute("normal", 3), attribute("uv", 2), attribute("uv:other", 2)});
  must(b.update(*d.ctx, h));
  must(b.validate());
  test_assert(b.vertexCount() == 24 && b.indexCount() == 36);
  test_assert(b.attributeGiven(0) && b.attributeGiven(1) && !b.attributeGiven(2));
  const Box3d spatial = d.lib->query<Spatial>(h).localBounds();
  for (int k = 0; k < 3; k++) {
    test_assert(b.bounds().min[k] == spatial.min[k] && b.bounds().max[k] == spatial.max[k]);
  }
  /* Each triangle faces out, with the normal its vertices have. */
  const float *p = b.positions().data();
  const float *n = b.attribute(0).data();
  for (uint32_t t = 0; t < 36; t += 3) {
    const uint32_t i0 = b.indices()[int(t)], i1 = b.indices()[int(t + 1)],
                   i2 = b.indices()[int(t + 2)];
    const float *q0 = p + i0 * 3, *q1 = p + i1 * 3, *q2 = p + i2 * 3;
    const float e1[3] = {q1[0] - q0[0], q1[1] - q0[1], q1[2] - q0[2]};
    const float e2[3] = {q2[0] - q0[0], q2[1] - q0[1], q2[2] - q0[2]};
    const float c[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
                        e1[0] * e2[1] - e1[1] * e2[0]};
    const float *normal = n + i0 * 3;
    const float out = c[0] * normal[0] + c[1] * normal[1] + c[2] * normal[2];
    const float away = q0[0] * normal[0] + q0[1] * normal[1] + q0[2] * normal[2];
    expect(near(out, 2.0f * 1.5f * 1.5f * 0.5f) && near(away, 0.75f), "a box triangle");
  }
  for (int v = 0; v < 24; v++) {
    const float u = b.attribute(1)[v * 2], w = b.attribute(1)[v * 2 + 1];
    expect((u == 0.0f || u == 1.0f) && (w == 0.0f || w == 1.0f), "a box uv");
    expect(b.attribute(2)[v * 2] == 0.0f, "a set the box doesn't have");
  }

  /* Two materials. The caps are its last triangles and the first group. */
  test_assert(b.materialNames().size() == 2 && b.materialName(0) == "cap" &&
              b.materialName(1) == "side" && b.materialName(2).empty());
  const GroupedIndices grouped = b.groupedIndices();
  test_assert(grouped.changedAll && grouped.groups.size() == 2);
  test_assert(grouped.groups[0].material == 0 && grouped.groups[0].firstIndex == 0 &&
              grouped.groups[0].indexCount == 12);
  test_assert(grouped.groups[1].material == 1 && grouped.groups[1].firstIndex == 12 &&
              grouped.groups[1].indexCount == 24);
  for (uint32_t i = 0; i < 36; i++) {
    expect(grouped.indices[i] == b.indices()[int((i + 24) % 36)], "a box's sorted index");
  }

  /* Normals computed from the box's triangles are the box's own. */
  GeometryBuffers plain;
  initWith(plain, {attribute("normal:mine", 3)});
  must(plain.update(*d.ctx, h));
  test_assert(!plain.attributeGiven(0));
  for (size_t i = 0; i < 72; i++) {
    expect(near(plain.attribute(0)[int(i)], n[i]), "a computed box normal");
  }

  /* The version follows the size. */
  b.clearChanged();
  must(b.update(*d.ctx, h));
  test_assert(!b.changed());
  box->half = 2.0;
  must(b.update(*d.ctx, h));
  test_assert(b.changedAll() && b.bounds().max[0] == 2.0);
  box->half = 0.75;
  must(b.update(*d.ctx, h));
  test_assert(b.bounds().max[0] == 0.75);
  must(b.validate());
}

} // namespace

int main()
{
  testNames();
  testFill();
  testBounds();
  testHostile();
  testBadData();
  testFaces();
  testOwner();
  testSticky();
  testBox();
  if (g_failures > 0) {
    fprintf(stderr, "%d failures\n", g_failures);
  }
  test_assert(g_failures == 0);
  return test_end();
}
