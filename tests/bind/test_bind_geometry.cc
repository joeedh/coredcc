/* Render geometry from a script's object type, through a fake foreign host: which slots a
 * type may have, a fill through the facades, the script's failures (a throw in each slot,
 * a short write, a bad version) failing the update without leaving a sticky error, a type
 * without `geometryChanges` refilling everything, and one with it filling runs (A3, stage
 * G3). Then material numbers and their names (docs/mesh-materials.md). */
#include "../scene/command_doc.h"
#include "fake_host.h"

#include "coredcc/bind/foreign_object.h"
#include "coredcc/bind/geometry_facades.h"
#include "coredcc/scene/geometry_buffers.h"
#include "coredcc/scene/render_geometry.h"

#include <cmath>
#include <cstring>
#include <map>
#include <new>
#include <vector>

using namespace scene_test;
namespace sc = coredcc::script;
using fakehost::Obj;
using litestl::util::string;

test_init;

namespace {

/* The host's side: one tetrahedron, with a `uv` and no normals. */
struct Model {
  std::vector<float> positions = {0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1};
  std::vector<uint32_t> indices = {0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3};
  std::vector<float> uvs = {0, 0, 1, 0, 0, 1, 1, 1};
  /* One for each triangle, and what they are called. Written if there are any. */
  std::vector<uint32_t> materials;
  std::vector<const char *> names;
  double version = 1;
  int versions = 0, fills = 0, changes = 0, named = 0;
  /* What `fill` saw asked of it, the last time. */
  bool sawAll = false;
  std::vector<uint32_t> sawPositionRuns, sawUvRuns, sawIndexRuns, sawMaterialRuns;
  std::string sawNames;
  Status readRunsShort;

  const char *throwIn = nullptr;
  /* Positions written one float short of whole vertices. */
  bool shortWrite = false;
  bool withBounds = false;
  double boundsMax = 1;
  /* What `changes` tells: a moved vertex, a `uv` of one vertex, the number of one
   * triangle, or everything. */
  int movedVertex = -1, uvVertex = -1, paintedTriangle = -1;
  bool tellAll = false;

  bool thrown(const char *slot, string *err) const
  {
    if (throwIn && strcmp(throwIn, slot) == 0) {
      *err = string((std::string(slot) + " boom").c_str());
      return true;
    }
    return false;
  }
  std::vector<uint32_t> runsOf(const GeometrySink &sink, int32_t array)
  {
    std::vector<uint32_t> out(size_t(sc::geometrySinkRunCount(sink, array)) * 2);
    must(sc::geometrySinkReadRuns(sink, array, out));
    return out;
  }

  Status fill(GeometrySink &sink)
  {
    fills++;
    int uv = -1;
    sawNames.clear();
    for (int i = 0; i < sink.attributeCount(); i++) {
      const string name = sc::geometrySinkAttributeName(sink, i);
      sawNames += std::string(name.c_str()) + " ";
      if (strcmp(name.c_str(), "uv") == 0) {
        uv = i;
      }
    }
    sawAll = sink.wantsAll();
    sawPositionRuns = runsOf(sink, sc::kGeometryPositions);
    sawIndexRuns = runsOf(sink, sc::kGeometryIndices);
    sawUvRuns = runsOf(sink, uv);
    sawMaterialRuns = runsOf(sink, sc::kGeometryMaterials);
    uint32_t one[1];
    readRunsShort = sc::geometrySinkReadRuns(sink, sc::kGeometryPositions, one);

    CDCC_TRY(sink.begin(uint32_t(positions.size() / 3), uint32_t(indices.size())));
    if (withBounds) {
      sc::geometrySinkSetBounds(sink, 0, 0, 0, boundsMax, boundsMax, boundsMax);
    }
    if (shortWrite) {
      /* The script ignores what the write returned. */
      sc::geometrySinkWritePositions(
          sink, 0, std::span<const float>(positions.data(), positions.size() - 1))
          .ignore();
      return Status();
    }
    if (sawAll) {
      CDCC_TRY(sc::geometrySinkWritePositions(sink, 0, positions));
      CDCC_TRY(sc::geometrySinkWriteIndices(sink, 0, indices));
      if (!materials.empty()) {
        CDCC_TRY(sc::geometrySinkWriteMaterials(sink, 0, materials));
      }
      return sc::geometrySinkWriteAttribute(sink, uv, 0, uvs);
    }
    for (size_t i = 0; i + 1 < sawPositionRuns.size(); i += 2) {
      const uint32_t first = sawPositionRuns[i], count = sawPositionRuns[i + 1];
      CDCC_TRY(sc::geometrySinkWritePositions(
          sink, first, std::span<const float>(positions.data() + first * 3, count * 3)));
    }
    for (size_t i = 0; i + 1 < sawUvRuns.size(); i += 2) {
      const uint32_t first = sawUvRuns[i], count = sawUvRuns[i + 1];
      CDCC_TRY(sc::geometrySinkWriteAttribute(
          sink, uv, first, std::span<const float>(uvs.data() + first * 2, count * 2)));
    }
    for (size_t i = 0; i + 1 < sawIndexRuns.size(); i += 2) {
      const uint32_t first = sawIndexRuns[i], count = sawIndexRuns[i + 1];
      CDCC_TRY(sc::geometrySinkWriteIndices(
          sink, first, std::span<const uint32_t>(indices.data() + first, count)));
    }
    for (size_t i = 0; i + 1 < sawMaterialRuns.size(); i += 2) {
      const uint32_t first = sawMaterialRuns[i], count = sawMaterialRuns[i + 1];
      CDCC_TRY(sc::geometrySinkWriteMaterials(
          sink, first, std::span<const uint32_t>(materials.data() + first, count)));
    }
    return Status();
  }

  Obj make()
  {
    Obj o;
    o.methods["read"] = [](void **, void *, string *) { return true; };
    o.methods["writeChannels"] = [](void **, void *ret, string *) {
      new (ret) Status();
      return true;
    };
    o.methods["geometryVersion"] = [this](void **, void *ret, string *err) {
      versions++;
      if (thrown("geometryVersion", err)) {
        return false;
      }
      *static_cast<double *>(ret) = version;
      return true;
    };
    o.methods["geometryFill"] = [this](void **args, void *ret, string *err) {
      if (thrown("geometryFill", err)) {
        fills++;
        return false;
      }
      new (ret) Status(fill(*static_cast<GeometrySink *>(args[1])));
      return true;
    };
    o.methods["geometryChanges"] = [this](void **args, void *, string *err) {
      changes++;
      if (thrown("geometryChanges", err)) {
        return false;
      }
      GeometryChangeSink &sink = *static_cast<GeometryChangeSink *>(args[2]);
      if (tellAll) {
        sink.all();
      }
      if (movedVertex >= 0) {
        must(sink.vertices(uint32_t(movedVertex), 1));
      }
      if (uvVertex >= 0) {
        must(sc::geometryChangesAttribute(sink, "uv", uint32_t(uvVertex), 1));
        /* A name the caller didn't ask for is ignored. */
        must(sc::geometryChangesAttribute(sink, "paint", 0, 1));
      }
      if (paintedTriangle >= 0) {
        must(sink.materials(uint32_t(paintedTriangle), 1));
      }
      return true;
    };
    o.methods["geometryMaterialNames"] = [this](void **args, void *, string *err) {
      named++;
      MaterialNames &out = *static_cast<MaterialNames *>(args[1]);
      for (const char *name : names) {
        must(sc::materialNamesAdd(out, name));
      }
      return !thrown("geometryMaterialNames", err);
    };
    return o;
  }
};

const char *kPlain = "read writeChannels";
const char *kFills = "read writeChannels geometryVersion geometryFill";
const char *kChanges = "read writeChannels geometryVersion geometryFill geometryChanges";
const char *kNames = "read writeChannels geometryVersion geometryFill geometryChanges "
                     "geometryMaterialNames";

/* A document with the type `js.o` registered with `slots`, one object of it, and the
 * buffers a renderer would keep: `normal`, `uv` and `color`. */
struct GeometryDoc {
  Model &model;
  CommandDoc d;
  BlockHandle object;
  GeometryBuffers g;

  GeometryDoc(fakehost::Host &host, Model &m, const char *slots) : model(m)
  {
    must(sc::registerForeignObjectType(*d.ctx, "js.o", kTrsTransform, host.add(m.make()), slots, 1));
    sc::ValueResult made = sc::newForeignObject(*d.ctx, "js.o", 1, "o");
    must(made.status);
    object = d.lib->find(made.value.tryPointer()->owner.block);
    GeometryAttribute wanted[3];
    const char *names[3] = {"normal", "uv", "color"};
    const int counts[3] = {3, 2, 4};
    for (int i = 0; i < 3; i++) {
      wanted[i].name = names[i];
      wanted[i].componentCount = counts[i];
    }
    must(g.init(wanted));
  }
  Status update()
  {
    const GeometryOwner owner = geometryOwner(*d.lib, object);
    Status s = g.update(*d.ctx, owner ? owner.block : object);
    /* A script's failure is the update's, and nothing stays behind for a later call. */
    test_assert(!d.rt.hasStickyError());
    must(g.validate());
    return s;
  }
  /* An update that fails with `code` and `text`, and empties the buffers. */
  void fails(StatusCode code, const char *text)
  {
    const Status s = update();
    if (s.code() != code || !strstr(s.message(), text)) {
      fprintf(stderr, "expected '%s', got: %s\n", text, s.message());
    }
    test_assert(s.code() == code && strstr(s.message(), text));
    test_assert(!g.valid() && g.vertexCount() == 0 && g.changedAll());
  }
};

bool same(const litestl::util::Vector<float> &a, const std::vector<float> &b)
{
  return a.size() == b.size() && memcmp(a.data(), b.data(), b.size() * sizeof(float)) == 0;
}

} // namespace

static void test_registration()
{
  fakehost::Host host;
  Model model;
  {
    CommandDoc d;
    for (const char *slots : {"read writeChannels geometryVersion",
                              "read writeChannels geometryFill",
                              "read writeChannels geometryChanges",
                              "read writeChannels geometryVersion geometryChanges",
                              "read writeChannels geometryMaterialNames",
                              "read writeChannels geometryVersion geometryMaterialNames"})
    {
      const fakehost::lf::Handle h = host.add(model.make());
      const Status s = sc::registerForeignObjectType(*d.ctx, "js.o", kTrsTransform, h, slots, 1);
      test_assert(s.code() == StatusCode::InvalidArgument && host.releasesOf(h) == 1);
      test_assert(strstr(s.message(), "registerForeignObjectType: ") == s.message() &&
                  strstr(s.message(), "geometryFill"));
    }
    /* The refusals left nothing of the type's. */
    must(sc::registerForeignObjectType(
        *d.ctx, "js.o", kTrsTransform, host.add(model.make()), kChanges, 1));
    must(d.rt.validateAll());
  }
  test_assert(host.live() == 0);
}

/* A type whose script gave no geometry slots has no capability. */
static void test_without()
{
  fakehost::Host host;
  Model model;
  GeometryDoc o(host, model, kPlain);
  test_assert(!o.d.lib->query<RenderGeometry>(o.object));
  test_assert(!geometryOwner(*o.d.lib, o.object));
  test_assert(o.update().code() == StatusCode::NotFound && model.versions == 0);
}

static void test_fill()
{
  fakehost::Host host;
  Model model;
  GeometryDoc o(host, model, kFills);
  const GeometryOwner owner = geometryOwner(*o.d.lib, o.object);
  test_assert(owner && owner.block == o.object);

  must(o.update());
  GeometryBuffers &g = o.g;
  test_assert(g.valid() && g.vertexCount() == 4 && g.indexCount() == 12 && g.changedAll());
  test_assert(same(g.positions(), model.positions) && same(g.attribute(1), model.uvs));
  test_assert(memcmp(g.indices().data(), model.indices.data(), 12 * sizeof(uint32_t)) == 0);
  /* The script gave `uv`; normals are computed and `color` is its default. */
  test_assert(!g.attributeGiven(0) && g.attributeGiven(1) && !g.attributeGiven(2));
  test_assert(g.attribute(2)[0] == 1.0f && g.attribute(0).size() == 12);
  test_assert(model.sawAll && model.sawNames == "normal uv color ");
  test_assert(model.sawPositionRuns.empty() && !model.readRunsShort.ok());
  test_assert(g.bounds().min[0] == 0 && g.bounds().max[2] == 1);

  /* The same version: the script isn't asked to fill. */
  g.clearChanged();
  must(o.update());
  test_assert(model.fills == 1 && model.versions == 2 && !g.changed());

  /* Without `geometryChanges` another version is a fill of everything. */
  model.version = 2;
  model.positions[3] = 2;
  must(o.update());
  test_assert(model.fills == 2 && model.changes == 0 && g.changedAll());
  test_assert(g.positions()[3] == 2.0f);

  /* The box the script gives is kept, and has to hold the positions. */
  model.version = 3;
  model.withBounds = true;
  model.boundsMax = 4;
  must(o.update());
  test_assert(g.bounds().max[1] == 4);
  model.version = 4;
  model.boundsMax = 1;
  o.fails(StatusCode::InvalidArgument, "outside the bounds");
}

static void test_failures()
{
  fakehost::Host host;
  Model model;
  GeometryDoc o(host, model, kChanges);
  must(o.update());

  /* A throw in `geometryFill`: the script's message, and no fill again for the version. */
  model.version = 2;
  model.tellAll = true;
  model.throwIn = "geometryFill";
  o.fails(StatusCode::Internal, "geometryFill boom");
  const int fills = model.fills;
  o.fails(StatusCode::Internal, "geometryFill boom");
  test_assert(model.fills == fills);
  /* The next version recovers. */
  model.throwIn = nullptr;
  model.version = 3;
  must(o.update());
  test_assert(o.g.valid() && o.g.vertexCount() == 4);

  /* A throw in `geometryVersion` is asked again each time. */
  model.throwIn = "geometryVersion";
  o.fails(StatusCode::Internal, "geometryVersion boom");
  const int versions = model.versions;
  o.fails(StatusCode::Internal, "geometryVersion boom");
  test_assert(model.versions == versions + 1);
  model.throwIn = nullptr;
  must(o.update());

  /* A throw in `geometryChanges`. */
  model.version = 4;
  model.throwIn = "geometryChanges";
  o.fails(StatusCode::Internal, "geometryChanges boom");
  model.throwIn = nullptr;
  model.version = 5;
  must(o.update());

  /* A version that isn't a whole number above 0. */
  for (double bad : {0.0, -1.0, 2.5}) {
    model.version = bad;
    o.fails(StatusCode::InvalidArgument, "whole number");
  }
  model.version = 6;
  must(o.update());

  /* A write of the wrong length fails the update though the script returned ok. */
  model.version = 7;
  model.shortWrite = true;
  o.fails(StatusCode::InvalidArgument, "whole vertices");
  model.shortWrite = false;
  model.version = 8;
  must(o.update());
  test_assert(o.g.valid() && same(o.g.positions(), model.positions));
}

/* geometryVersion, for a host that probes versions itself (forgedcc's read_mesh). */
static void test_version_probe()
{
  fakehost::Host host;
  Model model;
  GeometryDoc o(host, model, kFills);
  const RenderGeometry geometry = geometryOwner(*o.d.lib, o.object).geometry;
  test_assert(bool(geometry));
  Runtime &rt = o.d.rt;

  Result<double> v = geometryVersion(rt, geometry);
  test_assert(v.ok() && *v == 1);

  /* A throw is the block's: returned, and no sticky error is left. */
  model.throwIn = "geometryVersion";
  v = geometryVersion(rt, geometry);
  test_assert(!v.ok() && strstr(v.status().message(), "geometryVersion boom"));
  test_assert(!rt.hasStickyError());
  model.throwIn = nullptr;

  for (double bad : {0.0, -1.0, 2.5, 9007199254740994.0, std::nan("")}) {
    model.version = bad;
    v = geometryVersion(rt, geometry);
    test_assert(v.status().code() == StatusCode::InvalidArgument &&
                strstr(v.status().message(), "geometryVersion: a version must be"));
  }
  model.version = 9007199254740992.0;
  test_assert(geometryVersion(rt, geometry).ok());

  /* An error already pending isn't this block's: refused, the block not asked, and the
   * error left for its owner. */
  rt.setStickyError(Status::error(StatusCode::Internal, "someone else's"));
  const int versions = model.versions;
  v = geometryVersion(rt, geometry);
  test_assert(v.status().code() == StatusCode::FailedPrecondition);
  test_assert(model.versions == versions);
  test_assert(rt.hasStickyError() &&
              strstr(rt.takeStickyError().message(), "someone else's"));
}

static void test_changes()
{
  fakehost::Host host;
  Model model;
  GeometryDoc o(host, model, kChanges);
  GeometryBuffers &g = o.g;
  must(o.update());
  g.clearChanged();

  /* A moved vertex: its position and its `uv` are asked for, and nothing else. */
  model.version = 2;
  model.movedVertex = 2;
  model.positions[7] = 3;
  must(o.update());
  test_assert(model.changes == 1 && !model.sawAll && model.readRunsShort.code() == StatusCode::InvalidArgument);
  test_assert((model.sawPositionRuns == std::vector<uint32_t>{2, 1}));
  test_assert((model.sawUvRuns == std::vector<uint32_t>{2, 1}) && model.sawIndexRuns.empty());
  test_assert(g.changed() && !g.changedAll() && !g.resized());
  test_assert(g.changedPositions().size() == 1 && g.changedPositions()[0].first == 2);
  test_assert(g.changedIndices().size() == 0 && g.positions()[7] == 3.0f);
  /* Normals are computed here, so all of them are made again. */
  test_assert(g.changedAttribute(0).size() == 1 && g.changedAttribute(0)[0].count == 4);
  test_assert(g.changedAttribute(1).size() == 1 && g.changedAttribute(1)[0].first == 2);
  g.clearChanged();

  /* One attribute of one vertex. */
  model.version = 3;
  model.movedVertex = -1;
  model.uvVertex = 3;
  model.uvs[6] = 0.25f;
  must(o.update());
  test_assert(model.sawPositionRuns.empty() && (model.sawUvRuns == std::vector<uint32_t>{3, 1}));
  test_assert(g.changedPositions().size() == 0 && g.changedAttribute(0).size() == 0);
  test_assert(g.changedAttribute(1).size() == 1 && g.attribute(1)[6] == 0.25f);
  g.clearChanged();

  /* Everything. */
  model.version = 4;
  model.uvVertex = -1;
  model.tellAll = true;
  must(o.update());
  test_assert(model.sawAll && g.changedAll());
}

/* A mesh of two materials, whose numbers and names the script gives. */
static void test_materials()
{
  fakehost::Host host;
  Model model;
  model.materials = {0, 1, 0, 0};
  model.names = {"brick", "glass"};
  GeometryDoc o(host, model, kNames);
  GeometryBuffers &g = o.g;
  must(o.update());
  test_assert(g.materialNames().size() == 2 && g.materialName(1) == "glass");
  test_assert(g.materials().size() == 4 && g.materials()[1] == 1 && model.named == 1);
  test_assert(g.groupedIndices().groups.size() == 2);
  test_assert(g.groupedIndices().groups[0].indexCount == 9);
  g.clearChanged();
  must(o.update());
  test_assert(!g.changed() && model.named == 1);

  /* One triangle painted: its number is asked for, and nothing else. */
  model.version = 2;
  model.materials[3] = 1;
  model.paintedTriangle = 3;
  must(o.update());
  test_assert(!model.sawAll && (model.sawMaterialRuns == std::vector<uint32_t>{3, 1}));
  test_assert(model.sawPositionRuns.empty() && model.sawIndexRuns.empty());
  test_assert(g.changedMaterials().size() == 1 && g.changedMaterials()[0].first == 3);
  test_assert(!g.changedAll() && !g.materialNamesChanged() && g.materials()[3] == 1);

  /* A throw fails the update, also after some names, and isn't asked for again. */
  model.version = 3;
  model.throwIn = "geometryMaterialNames";
  const int fills = model.fills, named = model.named;
  o.fails(StatusCode::Internal, "geometryMaterialNames boom");
  test_assert(g.materialNames().size() == 0 && g.materials().size() == 0);
  o.fails(StatusCode::Internal, "geometryMaterialNames boom");
  test_assert(model.fills == fills && model.named == named + 1);
  model.throwIn = nullptr;
  model.version = 4;
  must(o.update());
  test_assert(g.materialNames().size() == 2);
}

/* A type whose script has no such slot draws, with numbers that have no names. */
static void test_without_names()
{
  fakehost::Host host;
  Model model;
  GeometryDoc o(host, model, kChanges);
  must(o.update());
  test_assert(o.g.valid() && o.g.materials().size() == 0);
  test_assert(o.g.groupedIndices().groups.size() == 1);
  model.version = 2;
  model.tellAll = true;
  model.materials = {5, 0, 5, 0};
  must(o.update());
  test_assert(o.g.valid() && o.g.materialNames().size() == 0 && model.named == 0);
  test_assert(o.g.materials().size() == 4 && o.g.materials()[2] == 5);
  test_assert(o.g.groupedIndices().groups.size() == 2);
}

int main()
{
  test_registration();
  test_without();
  test_fill();
  test_failures();
  test_version_probe();
  test_changes();
  test_materials();
  test_without_names();
  return test_end();
}
