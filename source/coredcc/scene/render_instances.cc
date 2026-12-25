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

int32_t instanceMaterial(const InstanceList &list, size_t place)
{
  if (list.material.size() != 0 && list.material[int(place)] >= 0) {
    return list.material[int(place)];
  }
  return list.prototypes[int(list.prototype[int(place)])].material;
}

InstanceOwner instanceOwner(const Library &lib, BlockHandle object)
{
  const detail::Carrier<RenderInstances> c =
      detail::carrierOf<RenderInstances>(lib, object);
  return {c.block, c.iface};
}

} // namespace coredcc
