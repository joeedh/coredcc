#include "coredcc/testapp/box_row.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/assert.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/base/sip_hash.h"
#include "coredcc/bvh/kernels.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/registry.h"
#include "coredcc/scene/capabilities.h"
#include "coredcc/scene/nearest.h"
#include "coredcc/scene/object.h"
#include "coredcc/scene/render_geometry.h"
#include "coredcc/scene/render_instances.h"
#include "coredcc/testapp/boxes.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace testapp {

using namespace coredcc;
namespace lbt = litestl::binding::types;

namespace {

const TypeId kRowType = TypeId::of("testapp.BoxRow");
const StructId kRowStruct = StructId::of("TestBoxRow");

struct BoxRowProvider {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &, RefVisitor &) const
  {
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<BoxRow *>(b.clientData()));
  }
  Status serialize(const Datablock &b, BlockWriter &out) const
  {
    const BoxRow &row = *static_cast<const BoxRow *>(b.clientData());
    out.bytes().f64(row.half);
    out.bytes().i32(row.count);
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    BoxRow *row = litestl::alloc::New<BoxRow>("testapp::BoxRow");
    in.setData(row);
    row->half = in.bytes().f64();
    row->count = in.bytes().i32();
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
  static lbt::Struct<BoxRowProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<BoxRowProvider>("testapp::BoxRowProvider",
                                               sizeof(BoxRowProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, rekey, MARGS("imported", "context"));
    return st;
  }
};

/* Spatial, RenderGeometry and RenderInstances of a BoxRow: the data is the BoxRow itself.
 * The row is along x. The plank's middle is the origin, and the boxes stand on it. */
struct BoxRowShape {
  BoxRow row;

  int32_t count() const
  {
    /* A file can hold any number. */
    return std::clamp(row.count, 0, BoxRow::kMost);
  }
  double step() const
  {
    return row.half * 3.0;
  }
  double3 plankHalf() const
  {
    return double3(step() * double(count()) * 0.5, row.half, row.half * 0.25);
  }
  /* The small box, and the tall one. */
  double3 boxHalf(int32_t prototype) const
  {
    return prototype == 0 ? double3(row.half, row.half, row.half)
                          : double3(row.half * 0.5, row.half, row.half * 2.0);
  }
  /* The tall box is stone, with timber across its ends (writeBoxMaterials). */
  static constexpr int32_t kTall = 1;
  /* Of all that fill and the instances are made from. */
  double contentVersion() const
  {
    const float half = float(row.half);
    uint32_t bits = 0;
    std::memcpy(&bits, &half, sizeof(bits));
    return double((uint64_t(count()) << 32) | bits) + 1.0;
  }

  /* Spatial: around the plank and the boxes. */
  Box3d localBounds() const
  {
    const double3 plank = plankHalf();
    const double tallest = count() == 0 ? 0.0 : 2.0 * boxHalf(count() == 1 ? 0 : 1)[2];
    Box3d b;
    b.include(-plank[0], -plank[1], -plank[2]);
    b.include(plank[0], plank[1], plank[2] + tallest);
    return b;
  }
  uint32_t domains() const
  {
    return domainBit(ElementDomain::Face) | domainBit(ElementDomain::Instance);
  }
  /* A side of the plank, as a flat box. */
  Box3d side(int face) const
  {
    Box3d b;
    for (int c : {0, 2}) {
      const double3 p = boxCorner(face, c, plankHalf());
      b.include(p[0], p[1], p[2]);
    }
    return b;
  }
  /* The plank's faces. */
  void closestElements(const NearQuery &query, NearSink &sink) const
  {
    for (int face = 0; face < 6 && query.domain() == ElementDomain::Face; face++) {
      sink.add(face, bvh::closestOnBox(query.point(), side(face)));
    }
  }
  const InstanceIndex &index() const
  {
    if (const double version = instancesVersion(); row.indexVersion != version) {
      InstanceList list;
      Status s = readInstances(list);
      s = s.ok() ? row.index.build(std::move(list)) : s;
      CDCC_ASSERT(s.ok(), "testapp: the index of a box row");
      row.indexVersion = version;
    }
    return row.index;
  }
  /* The plank first: what it hides isn't asked for then. */
  void pick(const PickQuery &query, PickSink &sink) const
  {
    pickBox(sink, plankHalf());
    index().pick(
        query, sink, [this](int32_t prototype, const PickQuery &, PickSink &found) {
          pickBox(found, boxHalf(prototype));
        });
  }
  litestl::util::Vector<int32_t> elementsInRegion(const RegionQuery &query,
                                                  ElementDomain domain) const
  {
    if (domain == ElementDomain::Instance) {
      return index().inRegion(query);
    }
    litestl::util::Vector<int32_t> faces;
    for (int face = 0; face < 6 && domain == ElementDomain::Face; face++) {
      const Box3d box = side(face);
      const auto planes = query.planes();
      if (std::none_of(planes.begin(), planes.end(), [&](const BvhPlane &p) {
            return bvh::boxOutside(box.min, box.max, p);
          }))
      {
        faces.append(face);
      }
    }
    return faces;
  }

  /* RenderGeometry: the plank. */
  double version() const
  {
    return contentVersion();
  }
  Status fill(GeometrySink &sink) const
  {
    return fillBox(sink, plankHalf());
  }

  /* RenderInstances. */
  double instancesVersion() const
  {
    return contentVersion();
  }
  Status readInstances(InstanceList &out) const
  {
    out.materials.append("timber");
    out.materials.append("stone");
    for (int32_t p = 0; p < 2; p++) {
      const double3 half = boxHalf(p);
      InstancePrototype prototype;
      prototype.key = meshKey(half, p == kTall);
      prototype.bounds.include(-half[0], -half[1], -half[2]);
      prototype.bounds.include(half[0], half[1], half[2]);
      prototype.materials.append(0);
      if (p == kTall) {
        prototype.materials.append(1);
      }
      out.prototypes.append(prototype);
    }
    out.origin = double3(0.0, 0.0, plankHalf()[2]);
    const size_t n = size_t(count());
    out.transforms.reserve_exact(n * 12);
    out.prototype.reserve_exact(n);
    out.keys.reserve_exact(n);
    for (int32_t i = 0; i < count(); i++) {
      const int32_t p = i % 2;
      const float x = float((double(i) - double(count() - 1) * 0.5) * step());
      const float z = float(boxHalf(p)[2]);
      const float side = i % 4 < 2 ? 1.0f : -1.0f;
      const float m[12] = {side, 0, 0, x, 0, 1, 0, 0, 0, 0, 1, z};
      for (float v : m) {
        out.transforms.append(v);
      }
      out.prototype.append(uint32_t(p));
      out.keys.append(instanceKey(i));
    }
    return Status();
  }
  Status fillPrototype(int32_t prototype, GeometrySink &sink) const
  {
    CDCC_TRY(fillBox(sink, boxHalf(prototype)));
    return prototype == kTall ? writeBoxMaterials(sink) : Status();
  }
  /* The number of the box, from 1. */
  Hash128 instanceKey(int32_t place) const
  {
    return place >= 0 && place < count() ? Hash128{uint64_t(place) + 1, 0} : Hash128();
  }

  /* A box's mesh is made from its half-size, and from whether it has material numbers. So
   * rows of one size share meshes. */
  static Hash128 meshKey(const double3 &half, bool numbers)
  {
    const float of[4] = {
        float(half[0]), float(half[1]), float(half[2]), numbers ? 1.0f : 0.0f};
    return sipHash128(LocalId{0x6f78, 0x726f77},
                      {reinterpret_cast<const uint8_t *>(of), sizeof(of)});
  }

  static lbt::Struct<BoxRowShape> *defineBindings()
  {
    auto *st = new lbt::Struct<BoxRowShape>("testapp::BoxRowShape", sizeof(BoxRowShape));
    BIND_STRUCT_METHOD(st, localBounds, MARGS());
    BIND_STRUCT_METHOD(st, domains, MARGS());
    BIND_STRUCT_METHOD(st, closestElements, MARGS("query", "sink"));
    BIND_STRUCT_METHOD(st, pick, MARGS("query", "sink"));
    BIND_STRUCT_METHOD(st, elementsInRegion, MARGS("query", "domain"));
    BIND_STRUCT_METHOD(st, version, MARGS());
    BIND_STRUCT_METHOD(st, fill, MARGS("sink"));
    BIND_STRUCT_METHOD(st, instancesVersion, MARGS());
    BIND_STRUCT_METHOD(st, readInstances, MARGS("out"));
    BIND_STRUCT_METHOD(st, fillPrototype, MARGS("prototype", "sink"));
    BIND_STRUCT_METHOD(st, instanceKey, MARGS("place"));
    return st;
  }
};
static_assert(sizeof(BoxRowShape) == sizeof(BoxRow),
              "the capabilities read the BoxRow as it is");

} // namespace

void registerBoxRow(Runtime &rt)
{
  const char *impl = "testapp.BoxRow#provider", *shape = "testapp.BoxRow";
  CDCC_CHECK((registerImpl<BlockProvider, BoxRowProvider>(rt, impl).ok()),
             "testapp: BoxRowProvider");
  Result<Owned<BlockProvider>> p = own<BlockProvider>(
      rt, impl, litestl::alloc::New<BoxRowProvider>("testapp::BoxRowProvider"));
  BlockTypeInfo info;
  info.name = "testapp.BoxRow";
  info.client = ClientId::of("testapp");
  info.dataStruct = kRowStruct;
  info.payloadVersion = 1;
  CDCC_CHECK(p.ok() && rt.ext<BlockTypeRegistry>().add(info, std::move(p).value()).ok(),
             "testapp: registering the box row type");
  CDCC_CHECK((registerImpl<Spatial, BoxRowShape>(rt, shape).ok()),
             "testapp: box row Spatial");
  CDCC_CHECK((registerImpl<RenderGeometry, BoxRowShape>(rt, shape).ok()),
             "testapp: box row RenderGeometry");
  CDCC_CHECK((registerImpl<RenderInstances, BoxRowShape>(rt, shape).ok()),
             "testapp: box row RenderInstances");

  ApiStruct s("TestBoxRow");
  s.parent(StructId::of(kObjectDataStruct));
  s.addField(PropertyDef::floatProp("half").range(0, 100), &BoxRow::half);
  s.addField(PropertyDef::intProp("count").range(0, BoxRow::kMost), &BoxRow::count);
  CDCC_CHECK(rt.ext<ApiRegistry>().add(std::move(s)).ok(),
             "testapp: registering TestBoxRow");
}

std::string createBoxRow(Context &ctx, double half, int32_t count)
{
  Library *lib = ctx.library();
  Result<BlockHandle> h =
      lib->create(kRowType, "BoxRow", litestl::alloc::New<BoxRow>("testapp::BoxRow"));
  if (!h.ok()) {
    return "";
  }
  BoxRow &row = *static_cast<BoxRow *>(lib->data(*h));
  row.half = half;
  row.count = count;
  lib->setFlag(*h, BlockFlags::Root, true);
  StableRef ref;
  ref.owner = OwnerKey::ofBlock(lib->get(*h)->id());
  ref.type = kRowStruct;
  return formatRef(ctx.runtime(), ref);
}

} // namespace testapp
