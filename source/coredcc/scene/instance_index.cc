#include "coredcc/scene/instance_index.h"

#include "coredcc/bvh/kernels.h"

#include <algorithm>
#include <string>
#include <utility>

namespace coredcc {

using litestl::util::Vector;

namespace {

Status refused(const std::string &why)
{
  return Status::error(StatusCode::InvalidArgument, ("InstanceIndex: " + why).c_str());
}

Box3d boxAt(const InstanceList &list, int place)
{
  const mat4d m = instanceMatrix(list, size_t(place));
  return transformBox(list.prototypes[int(list.prototype[place])].bounds,
                      static_cast<const double *>(m));
}

} // namespace

Status InstanceIndex::build(InstanceList list, BvhOptions options)
{
  clear();
  const size_t n = list.count();
  if (n > kInstancesMax) {
    return refused(std::to_string(n) + " instances, and at most " +
                   std::to_string(kInstancesMax) + " are allowed");
  }
  if (list.transforms.size() != n * 12) {
    return refused("the arrays have different lengths");
  }
  BoxSource boxes;
  boxes.ensureCapacity(int(n));
  for (int i = 0; i < int(n); i++) {
    const uint32_t p = list.prototype[i];
    if (p >= list.prototypes.size()) {
      return refused("the instance at " + std::to_string(i) + " has the prototype " +
                     std::to_string(p) + ", with " +
                     std::to_string(list.prototypes.size()) + " prototypes");
    }
    /* The tree leaves out those that are empty or not finite. */
    boxes.append(boxAt(list, i));
  }
  CDCC_TRY(boxes_.build(std::move(boxes), options));
  list_ = std::move(list);
  list_.keys = {};
  list_.material = {};
  list_.materials = {};
  for (InstancePrototype &p : list_.prototypes) {
    p.materials = {};
  }
  return Status();
}

bool InstanceIndex::outside(int32_t place, std::span<const BvhPlane> planes) const
{
  const Box3d &box = list_.prototypes[prototype(place)].bounds;
  return std::any_of(planes.begin(), planes.end(), [&](const BvhPlane &p) {
    return bvh::boxOutside(box.min, box.max, p);
  });
}

Vector<detail::NearPlace> InstanceIndex::nearest(const PickQuery &query) const
{
  Vector<detail::NearPlace> out;
  /* An error is a plane that isn't finite: nothing is there to be found. */
  (void)boxes_.region(query.planes(), [&](int place) {
    detail::NearPlace n;
    n.place = place;
    n.viewDistance = query.leastViewDistance(boxAt(list_, place));
    out.append(n);
    return true;
  });
  detail::sortNearestFirst(out);
  return out;
}

Vector<int32_t> InstanceIndex::inRegion(const RegionQuery &query) const
{
  Vector<int32_t> out;
  (void)boxes_.region(query.planes(), [&](int place) {
    if (!outside(place, query.placed(matrix(place)).planes())) {
      out.append(place);
    }
    return true;
  });
  std::sort(out.data(), out.data() + out.size());
  return out;
}

} // namespace coredcc
