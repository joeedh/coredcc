#include "coredcc/testapp/boxes.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/draw/drawlist.h"
#include "coredcc/draw/overlay.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/registry.h"
#include "coredcc/scene/capabilities.h"
#include "coredcc/scene/nearest.h"
#include "coredcc/scene/object.h"
#include "coredcc/scene/render_geometry.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <cstring>

namespace testapp {

using namespace coredcc;
namespace lbt = litestl::binding::types;

namespace {

const ClientId kClient = ClientId::of("testapp");
const TypeId kBoxType = TypeId::of("testapp.Box");
const StructId kBoxStruct = StructId::of("TestBox");

struct BoxProvider {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &, RefVisitor &) const
  {
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<Box *>(b.clientData()));
  }
  Status serialize(const Datablock &b, BlockWriter &out) const
  {
    out.bytes().f64(static_cast<const Box *>(b.clientData())->half);
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Box *box = litestl::alloc::New<Box>("testapp::Box");
    in.setData(box);
    box->half = in.bytes().f64();
    return Status();
  }
  BlockId rekey(const Datablock &imported, const RekeyContext &context) const
  {
    BlockId id{imported.id().client, LocalId{1, 1}};
    while (!context.isFree(id)) {
      id.local.lo++;
    }
    return id;
  }
  static lbt::Struct<BoxProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<BoxProvider>("testapp::BoxProvider", sizeof(BoxProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, rekey, MARGS("imported", "context"));
    return st;
  }
};

/* Spatial, OverlayDrawable and RenderGeometry of a Box: the data is the Box itself. A type
 * has one implementation struct, which answers all its interfaces. */
struct BoxShape {
  Box box;

  Box3d localBounds() const
  {
    Box3d b;
    for (int i = 0; i < 3; i++) {
      b.min[i] = -box.half;
      b.max[i] = box.half;
    }
    return b;
  }
  uint32_t domains() const
  {
    return 0;
  }
  void closestElements(const NearQuery &, NearSink &) const
  {
  }
  /* A filled cube, orange when selected (lighter when active), and its corners. */
  void drawOverlay(const ViewMath &, uint32_t state, DrawList &out) const
  {
    const bool selected = (state & uint32_t(OverlayState::Selected)) != 0;
    const bool active = (state & uint32_t(OverlayState::Active)) != 0;
    DrawStyle style;
    style.color = active ? 0xff66aaffu : selected ? 0xff2288ffu : 0xff999999u;
    mat4d m;
    m.identity();
    double *d = m;
    d[0] = d[5] = d[10] = 2.0 * box.half;
    out.shape(style, ShapeKind::Cube, m).ignore();
  }
  /* RenderGeometry. What fill gives is made from float(half), so that number's bits are
   * the content. */
  double version() const
  {
    const float half = float(box.half);
    uint32_t bits = 0;
    std::memcpy(&bits, &half, sizeof(bits));
    return double(bits) + 1.0;
  }
  Status fill(GeometrySink &sink) const
  {
    CDCC_TRY(fillBox(sink, double3(box.half, box.half, box.half)));
    return writeBoxMaterials(sink);
  }
  void materialNames(MaterialNames &out) const
  {
    CDCC_CHECK(out.add("cap").ok() && out.add("side").ok(), "testapp: box materials");
  }
  static lbt::Struct<BoxShape> *defineBindings()
  {
    auto *st = new lbt::Struct<BoxShape>("testapp::BoxShape", sizeof(BoxShape));
    BIND_STRUCT_METHOD(st, localBounds, MARGS());
    BIND_STRUCT_METHOD(st, domains, MARGS());
    BIND_STRUCT_METHOD(st, closestElements, MARGS("query", "sink"));
    BIND_STRUCT_METHOD(st, drawOverlay, MARGS("view", "state", "out"));
    BIND_STRUCT_METHOD(st, version, MARGS());
    BIND_STRUCT_METHOD(st, fill, MARGS("sink"));
    BIND_STRUCT_METHOD(st, materialNames, MARGS("out"));
    return st;
  }
};
static_assert(sizeof(BoxShape) == sizeof(Box), "the capabilities read the Box as it is");

} // namespace

static constexpr float kU[4] = {-1.0f, 1.0f, 1.0f, -1.0f};
static constexpr float kV[4] = {-1.0f, -1.0f, 1.0f, 1.0f};
/* u x v is the axis, so the order of kU and kV is counter-clockwise from its far side. */
static int cornerOf(int face, int c)
{
  return (face & 1) != 0 ? c : 3 - c;
}

double3 boxCorner(int face, int corner, const double3 &half)
{
  const int axis = face / 2, u = (axis + 1) % 3, v = (axis + 2) % 3;
  const int k = cornerOf(face, corner);
  double3 p;
  p[axis] = (face & 1) != 0 ? half[axis] : -half[axis];
  p[u] = double(kU[k]) * half[u];
  p[v] = double(kV[k]) * half[v];
  return p;
}

void pickBox(PickSink &sink, const double3 &half)
{
  for (int face = 0; face < 6; face++) {
    const double3 a = boxCorner(face, 0, half), c = boxCorner(face, 2, half);
    sink.element(ElementDomain::Face, face);
    sink.triangle(a, boxCorner(face, 1, half), c);
    sink.triangle(a, c, boxCorner(face, 3, half));
  }
}

Status writeBoxMaterials(GeometrySink &sink)
{
  /* Two triangles for each face: x, y, z. So the caps come last, though they are 0. */
  const uint32_t numbers[12] = {1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0};
  return sink.writeMaterials(0, numbers);
}

Status fillBox(GeometrySink &sink, const double3 &half)
{
  float positions[72], normals[72], uvs[48];
  uint32_t indices[36];
  for (int face = 0; face < 6; face++) {
    const int axis = face / 2;
    const float sign = (face & 1) != 0 ? 1.0f : -1.0f;
    for (int c = 0; c < 4; c++) {
      const int k = cornerOf(face, c);
      const double3 corner = boxCorner(face, c, half);
      float *p = positions + (face * 4 + c) * 3;
      for (int i = 0; i < 3; i++) {
        p[i] = float(corner[i]);
      }
      float *n = normals + (face * 4 + c) * 3;
      n[0] = n[1] = n[2] = 0.0f;
      n[axis] = sign;
      uvs[(face * 4 + c) * 2] = kU[k] * 0.5f + 0.5f;
      uvs[(face * 4 + c) * 2 + 1] = kV[k] * 0.5f + 0.5f;
    }
    const uint32_t b = uint32_t(face) * 4;
    const uint32_t quad[6] = {b, b + 1, b + 2, b, b + 2, b + 3};
    std::memcpy(indices + face * 6, quad, sizeof(quad));
  }
  CDCC_TRY(sink.begin(24, 36));
  CDCC_TRY(sink.writePositions(0, positions));
  CDCC_TRY(sink.writeIndices(0, indices));
  for (int a = 0; a < sink.attributeCount(); a++) {
    const GeometryName name = parseGeometryName(sink.attributeName(a));
    if (name.role == GeometryRole::Normal && name.set.empty()) {
      CDCC_TRY(sink.writeAttribute(a, 0, normals));
    }
    else if (name.role == GeometryRole::Uv && name.set.empty()) {
      CDCC_TRY(sink.writeAttribute(a, 0, uvs));
    }
  }
  Box3d bounds;
  bounds.include(-half[0], -half[1], -half[2]);
  bounds.include(half[0], half[1], half[2]);
  sink.setBounds(bounds);
  return Status();
}

void registerBoxes(Runtime &rt)
{
  const char *impl = "testapp.Box#provider";
  CDCC_CHECK((registerImpl<BlockProvider, BoxProvider>(rt, impl).ok()),
             "testapp: BoxProvider");
  Result<Owned<BlockProvider>> p = own<BlockProvider>(
      rt, impl, litestl::alloc::New<BoxProvider>("testapp::BoxProvider"));
  BlockTypeInfo info;
  info.name = "testapp.Box";
  info.client = kClient;
  info.dataStruct = kBoxStruct;
  info.payloadVersion = 1;
  CDCC_CHECK(p.ok() && rt.ext<BlockTypeRegistry>().add(info, std::move(p).value()).ok(),
             "testapp: registering the box type");
  CDCC_CHECK((registerImpl<Spatial, BoxShape>(rt, "testapp.Box").ok()),
             "testapp: box Spatial");
  CDCC_CHECK((registerImpl<OverlayDrawable, BoxShape>(rt, "testapp.Box").ok()),
             "testapp: box OverlayDrawable");
  CDCC_CHECK((registerImpl<RenderGeometry, BoxShape>(rt, "testapp.Box").ok()),
             "testapp: box RenderGeometry");

  ApiStruct s("TestBox");
  s.parent(StructId::of(kObjectDataStruct));
  s.addField(PropertyDef::floatProp("half").range(0, 100), &Box::half); /* half the edge */
  CDCC_CHECK(rt.ext<ApiRegistry>().add(std::move(s)).ok(),
             "testapp: registering TestBox");
}

std::string createBox(Context &ctx, double half)
{
  Library *lib = ctx.library();
  Result<BlockHandle> h =
      lib->create(kBoxType, "Box", litestl::alloc::New<Box>("testapp::Box"));
  if (!h.ok()) {
    return "";
  }
  static_cast<Box *>(lib->data(*h))->half = half;
  lib->setFlag(*h, BlockFlags::Root, true);
  StableRef ref;
  ref.owner = OwnerKey::ofBlock(lib->get(*h)->id());
  ref.type = kBoxStruct;
  return formatRef(ctx.runtime(), ref);
}

} // namespace testapp
