#pragma once

/** \file
 * Finds the instances of one block that are near a pixel or in a region, for its Spatial
 * (docs/render-instances.md, "Picking").
 */

#include "coredcc/base/status.h"
#include "coredcc/bvh/geometry_bvh.h"
#include "coredcc/scene/pick.h"
#include "coredcc/scene/pick_order.h"
#include "coredcc/scene/render_instances.h"

#include "litestl/util/vector.h"

#include <cmath>
#include <cstdint>
#include <span>

namespace coredcc {

/**
 * The instances of a list, by position: a tree over their boxes. A block builds one at
 * the first pick, and again at the first pick after its list has changed.
 *
 * It knows the box of each prototype, and not its mesh, which the block looks in itself.
 * An instance is never found if it has no box (or a box that isn't finite).
 */
class InstanceIndex {
public:
  /** Takes `list`: move it in if it isn't needed any more. The keys and materials aren't
   * looked at. InvalidArgument for arrays of different lengths, a prototype that isn't in
   * the table, or more than kInstancesMax instances; then the index is empty. */
  Status build(InstanceList list, BvhOptions options = {});
  void clear()
  {
    *this = InstanceIndex();
  }

  /** Instances in the list. */
  int32_t count() const
  {
    return int32_t(list_.count());
  }
  /** Of the instance at `place`, which must be in the list. */
  int32_t prototype(int32_t place) const
  {
    return int32_t(list_.prototype[place]);
  }
  mat4d matrix(int32_t place) const
  {
    return instanceMatrix(list_, size_t(place));
  }

  /**
   * For Spatial::pick: finds the shapes of the instances that are near the pixel, and
   * gives them to `sink`, which must be the one for `query`.
   *
   * - `shapes(int32_t prototype, const PickQuery &placed, PickSink &found)` gives `found`
   * the shapes of a prototype, in the prototype's own space: what the block would do if
   * the prototype were its whole geometry.
   * - It is called for the nearest instances first, and no more once the others can't
   * have the block's hit. So give the block's own shapes to `sink` before this: what they
   * hide isn't asked then.
   * - The hits have the instance's place in the list as PickHit::instance.
   * - Of hits that are equal in all that ranks them, the block's own is kept, or that of
   * the first instance in the list.
   */
  template <class Shapes>
  void pick(const PickQuery &query, PickSink &sink, Shapes &&shapes) const
  {
    detail::PickSoFar best{query.options(), true};
    best.include(sink);
    for (const detail::NearPlace &n : nearest(query)) {
      const double limit = best.maxViewDistance();
      if (n.viewDistance > std::fmin(limit, query.maxViewDistance())) {
        break; /* so are those after it */
      }
      const PickQuery placed = query.placed(matrix(n.place), limit, best.nearSurfaces());
      if (outside(n.place, placed.planes())) {
        continue;
      }
      PickSink found(placed);
      shapes(prototype(n.place), placed, found);
      best.include(found);
      sink.add(found, n.place);
    }
  }

  /**
   * For Spatial::elementsInRegion with ElementDomain::Instance: the places of the
   * instances that may be in the region, in the list's order. The prototype's box is
   * tested as the instance has turned it. For an exact answer, test the prototype's
   * shapes against `query.placed(matrix(place))`.
   */
  litestl::util::Vector<int32_t> inRegion(const RegionQuery &query) const;

private:
  /* The instances whose upright boxes are near the pixel, the nearest first. */
  litestl::util::Vector<detail::NearPlace> nearest(const PickQuery &query) const;
  /* Whether the prototype's box is outside one of the planes, which are in its space. */
  bool outside(int32_t place, std::span<const BvhPlane> planes) const;

  /* Without keys and materials. */
  InstanceList list_;
  GeometryBvh<BoxSource> boxes_;
};

} // namespace coredcc
