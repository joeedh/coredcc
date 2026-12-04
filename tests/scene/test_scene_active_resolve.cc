/* Active attributes for a renderer (A3b, stage B2): a bare role resolved to the active
 * set's name, and buffers given that name (GeometryBuffers::retarget). */
#include "scene_doc.h"

#include "coredcc/scene/active_attributes.h"
#include "coredcc/scene/geometry_buffers.h"
#include "coredcc/scene/render_geometry.h"

#include <map>
#include <string>
#include <vector>

test_init;

using namespace scene_test;

namespace {

/* One triangle with attributes by name: test.Named. */
struct Named {
  std::map<std::string, std::vector<float>> attributes;
  double versionValue = 1.0;
  bool failFill = false;
  /* What `changes` says: everything, or nothing. */
  bool tellAll = false;
  mutable int fills = 0, told = 0;

  double version() const
  {
    return versionValue;
  }
  Status fill(GeometrySink &sink) const
  {
    fills++;
    if (failFill) {
      return Status::error(StatusCode::Internal, "refused");
    }
    CDCC_TRY(sink.begin(3, 3));
    const float positions[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    const uint32_t indices[3] = {0, 1, 2};
    CDCC_TRY(sink.writePositions(0, positions));
    CDCC_TRY(sink.writeIndices(0, indices));
    for (int a = 0; a < sink.attributeCount(); a++) {
      const auto found = attributes.find(std::string(sink.attributeName(a)));
      if (found != attributes.end()) {
        CDCC_TRY(sink.writeAttribute(a, 0, found->second));
      }
    }
    return Status();
  }
  /* Nothing changed, it says, unless told otherwise: so a fill of everything is the
   * buffers' own doing. */
  void changes(double, GeometryChangeSink &sink) const
  {
    told++;
    if (tellAll) {
      sink.all();
    }
  }
  static lbt::Struct<Named> *defineBindings()
  {
    auto *st = new lbt::Struct<Named>("test::Named", sizeof(Named));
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
  a.componentCount = geometryRoleComponentCount(parseGeometryName(name).role);
  return a;
}

/* A block with the UV sets `lightmap` and `detail`, and a `color:paint`. */
struct NamedDoc : Doc {
  BlockHandle block;

  NamedDoc()
  {
    addSlotType("test.Named");
    must(registerImpl<RenderGeometry, Named>(rt, "test.Named"));
    block = addSlot<Named>("test.Named", "N");
    named().attributes["uv:lightmap"] = {1, 1, 1, 1, 1, 1};
    named().attributes["uv:detail"] = {2, 2, 2, 2, 2, 2};
    named().attributes["color:paint"] = {0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1};
  }
  Named &named()
  {
    return *static_cast<Named *>(slot(block).data);
  }
  std::string resolve(const char *name)
  {
    std::string out = "stale";
    resolveGeometryName(*lib, block, name, out);
    return out;
  }
};

/* What a renderer does each frame: the names its materials asked for, resolved, given to
 * the buffers when they differ, then an update. */
struct Renderer {
  std::vector<std::string> asked;
  GeometryBuffers b;

  Renderer(NamedDoc &d, std::vector<std::string> names) : asked(std::move(names))
  {
    std::vector<GeometryAttribute> wanted;
    std::string name;
    for (const std::string &a : asked) {
      resolveGeometryName(*d.lib, d.block, a, name);
      wanted.push_back(attribute(name.c_str()));
    }
    must(b.init(wanted));
  }
  Status frame(NamedDoc &d)
  {
    std::string name;
    for (size_t i = 0; i < asked.size(); i++) {
      resolveGeometryName(*d.lib, d.block, asked[i], name);
      CDCC_TRY(b.retarget(int(i), name));
    }
    return b.update(*d.ctx, d.block);
  }
};

} // namespace

static void test_resolve()
{
  NamedDoc d;
  /* Without an active set a bare role stays bare. */
  test_assert(d.resolve("uv") == "uv" && d.resolve("tangent") == "tangent");
  must(setActiveAttribute(*d.lib, d.block, GeometryRole::Uv, "lightmap"));
  must(setActiveAttribute(*d.lib, d.block, GeometryRole::Color, "paint"));
  test_assert(d.resolve("uv") == "uv:lightmap" && d.resolve("color") == "color:paint");
  /* The tangents are those of the active UV set. */
  test_assert(d.resolve("tangent") == "tangent:lightmap");
  test_assert(d.resolve("normal") == "normal");
  /* A name with a set, or of the block's own, is what it is. */
  test_assert(d.resolve("uv:detail") == "uv:detail" && d.resolve("tangent:detail") == "tangent:detail");
  test_assert(d.resolve("weights") == "weights" && d.resolve("paint:x") == "paint:x");
  /* A block without the attachment, and no block. */
  std::string out;
  resolveGeometryName(*d.lib, BlockHandle(), "uv", out);
  test_assert(out == "uv");
}

static void test_renderer()
{
  NamedDoc d;
  Renderer r(d, {"uv", "color"});
  Named &n = d.named();

  /* No active set: the block has no bare `uv`, so it is the default. */
  must(r.frame(d));
  test_assert(n.fills == 1 && !r.b.attributeGiven(0) && r.b.attribute(0)[0] == 0.0f);

  /* Nothing changed: no fill, and the block isn't asked what changed either. */
  r.b.clearChanged();
  must(r.frame(d));
  test_assert(n.fills == 1 && n.told == 0 && !r.b.changed());

  /* An active set: the same version, and everything is filled again. A block that can
   * say what changed isn't asked: it would say nothing did. */
  must(setActiveAttribute(*d.lib, d.block, GeometryRole::Uv, "lightmap"));
  must(r.frame(d));
  test_assert(n.fills == 2 && n.told == 0 && r.b.changedAll());
  test_assert(r.b.attributeGiven(0) && r.b.attribute(0)[0] == 1.0f);
  test_assert(std::string(r.b.attributeInfo(0).name.c_str()) == "uv:lightmap");

  /* Another set; and one the block doesn't have, which is the default and not given. */
  must(setActiveAttribute(*d.lib, d.block, GeometryRole::Uv, "detail"));
  must(r.frame(d));
  test_assert(n.fills == 3 && r.b.attribute(0)[0] == 2.0f);
  must(setActiveAttribute(*d.lib, d.block, GeometryRole::Uv, "gone"));
  must(r.frame(d));
  test_assert(n.fills == 4 && !r.b.attributeGiven(0) && r.b.attribute(0)[0] == 0.0f);
  test_assert(r.b.attributeSource(0) == AttributeSource::Default);

  /* A name given and taken back before the next frame costs no fill. */
  {
    const int fills = n.fills;
    must(r.b.retarget(0, "uv:detail"));
    must(r.b.retarget(0, "uv:gone"));
    must(r.b.update(*d.ctx, d.block));
    test_assert(n.fills == fills);
  }

  /* Back to none: the bare name again. */
  must(setActiveAttribute(*d.lib, d.block, GeometryRole::Uv, ""));
  must(r.frame(d));
  test_assert(std::string(r.b.attributeInfo(0).name.c_str()) == "uv" && n.fills == 5);

  /* The other attribute follows its own role. */
  must(setActiveAttribute(*d.lib, d.block, GeometryRole::Color, "paint"));
  must(r.frame(d));
  test_assert(r.b.attributeGiven(1) && r.b.attribute(1)[3] == 1.0f && r.b.attribute(1)[0] == 0.0f);
}

static void test_after_a_failure()
{
  NamedDoc d;
  Renderer r(d, {"uv"});
  Named &n = d.named();
  must(r.frame(d));
  n.versionValue = 2.0;
  n.failFill = true;
  n.tellAll = true;
  test_assert(!r.frame(d).ok() && !r.b.valid());
  /* The same version would not be asked again; a retarget asks. */
  const int fills = n.fills;
  test_assert(!r.frame(d).ok() && n.fills == fills);
  n.failFill = false;
  must(setActiveAttribute(*d.lib, d.block, GeometryRole::Uv, "detail"));
  must(r.frame(d));
  test_assert(r.b.valid() && n.fills == fills + 1 && r.b.attribute(0)[0] == 2.0f);
}

static void test_refusals()
{
  GeometryBuffers b;
  test_assert(b.retarget(0, "uv").code() == StatusCode::FailedPrecondition);
  const GeometryAttribute wanted[] = {attribute("uv"), attribute("uv:detail"), attribute("color")};
  must(b.init(wanted));
  test_assert(b.retarget(3, "uv").code() == StatusCode::InvalidArgument);
  test_assert(b.retarget(-1, "uv").code() == StatusCode::InvalidArgument);
  /* Another role, and so another count. */
  test_assert(b.retarget(0, "color").code() == StatusCode::InvalidArgument);
  test_assert(b.retarget(0, "normal:x").code() == StatusCode::InvalidArgument);
  test_assert(b.retarget(0, "weights").code() == StatusCode::InvalidArgument);
  test_assert(b.retarget(0, "").code() == StatusCode::InvalidArgument);
  /* A name another attribute has. */
  test_assert(b.retarget(0, "uv:detail").code() == StatusCode::InvalidArgument);
  /* An attribute of the block's own takes another name of the block's own, and no role's. */
  {
    GeometryBuffers own;
    GeometryAttribute weights = attribute("weights");
    weights.componentCount = 1;
    must(own.init(std::span<const GeometryAttribute>(&weights, 1)));
    must(own.retarget(0, "bones"));
    test_assert(own.retarget(0, "uv").code() == StatusCode::InvalidArgument);
  }
  /* Its own name is fine, and so is another set. */
  must(b.retarget(0, "uv"));
  must(b.retarget(0, "uv:lightmap"));
  test_assert(std::string(b.attributeInfo(0).name.c_str()) == "uv:lightmap");
  must(b.retarget(2, "color:paint"));
}

int main()
{
  test_resolve();
  test_renderer();
  test_after_a_failure();
  test_refusals();
  return test_end();
}
