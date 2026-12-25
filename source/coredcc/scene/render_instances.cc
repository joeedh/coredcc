#include "coredcc/scene/render_instances.h"

#include "coredcc/scene/carrier.h"

#include "litestl/util/alloc.h"

namespace coredcc {

namespace lbt = litestl::binding::types;

lbt::Struct<InstanceList> *InstanceList::defineBindings()
{
  static lbt::Struct<InstanceList> *st = nullptr;
  if (!st) {
    litestl::alloc::PermanentGuard guard;
    st = new lbt::Struct<InstanceList>("coredcc::InstanceList", sizeof(InstanceList));
  }
  return st;
}

mat4d instanceMatrix(const InstanceList &list, size_t place)
{
  const float *m = list.transforms.data() + place * 12;
  mat4d out;
  out.identity();
  double *d = out;
  for (int row = 0; row < 3; row++) {
    for (int column = 0; column < 3; column++) {
      d[column * 4 + row] = double(m[row * 4 + column]);
    }
    d[12 + row] = list.origin[row] + double(m[row * 4 + 3]);
  }
  return out;
}

int32_t instanceMaterial(const InstanceList &list, size_t place, uint32_t number)
{
  if (list.material.size() != 0 && list.material[int(place)] >= 0) {
    return list.material[int(place)];
  }
  const litestl::util::Vector<int32_t> &materials =
      list.prototypes[int(list.prototype[int(place)])].materials;
  return number < materials.size() ? materials[int(number)] : -1;
}

Box3d instanceBounds(const InstanceList &list)
{
  Box3d out;
  const size_t n = list.count();
  if (list.transforms.size() != n * 12) {
    return out;
  }
  for (size_t i = 0; i < n; i++) {
    const uint32_t p = list.prototype[int(i)];
    if (p >= list.prototypes.size()) {
      continue;
    }
    const mat4d m = instanceMatrix(list, i);
    const Box3d box =
        transformBox(list.prototypes[int(p)].bounds, static_cast<const double *>(m));
    if (box.allFinite() && !box.empty()) {
      out.include(box);
    }
  }
  return out;
}

InstanceOwner instanceOwner(const Library &lib, BlockHandle object)
{
  const detail::Carrier<RenderInstances> c =
      detail::carrierOf<RenderInstances>(lib, object);
  return {c.block, c.iface};
}

} // namespace coredcc
