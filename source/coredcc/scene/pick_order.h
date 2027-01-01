#pragma once

/** \file
 * The order in which picking asks things, and when it can stop: pickScene for objects,
 * and InstanceIndex for the instances of one block.
 */

#include "coredcc/bvh/box.h"
#include "coredcc/scene/pick.h"

#include "litestl/util/vector.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace coredcc::detail {

/** Something whose bounds are near the pixel. */
struct NearPlace {
  int32_t place = 0;
  /** No part of it is closer to the near plane than this. */
  double viewDistance = 0.0;
};

/** The view distance that nothing in `box` is below. `front` is the near plane,
 * normalized; `size` is that of the terms its numbers are the sums of, for rounding. */
inline double leastViewDistance(const double4 &front, const Box3d &box, double size = 0.0)
{
  double sum = front[3];
  size += std::fabs(front[3]);
  for (int i = 0; i < 3; i++) {
    const double a = front[i] * box.min[i], b = front[i] * box.max[i];
    sum += std::fmin(a, b);
    size += std::fmax(std::fabs(a), std::fabs(b));
  }
  return sum - size * 1e-12;
}

/** The nearest first, then by place. */
inline void sortNearestFirst(litestl::util::Vector<NearPlace> &places)
{
  std::sort(places.data(),
            places.data() + places.size(),
            [](const NearPlace &a, const NearPlace &b) {
              return a.viewDistance != b.viewDistance ? a.viewDistance < b.viewDistance
                                                      : a.place < b.place;
            });
}

/**
 * The hits found so far, and what the search still has to look for. The search is limited
 * in two cases:
 *
 * - Only the first hit is wanted (PickOptions::maxHits is 1).
 * - Everything asked belongs to one object, and one hit of it is wanted (not
 * everyDomain).
 *
 * The search only skips things that can't be the object's hit, whatever the other objects
 * have.
 */
struct PickSoFar {
  const PickOptions &options;
  bool oneObject = false;
  Occluder occluder = {};
  /** The frontmost hit that covers the cursor. Something else may be in front of it. */
  double covered = (std::numeric_limits<double>::infinity)();
  bool thin = false;

  bool limited() const
  {
    return options.maxHits == 1 || (oneObject && !options.everyDomain);
  }
  /**
   * Behind this is nothing that comes first: a thin shape is behind the occluder there,
   * and what covers comes after the frontmost that does. Without an occluder there is no
   * such view distance.
   *
   * It holds for one object too: a surface of another object can only be an occluder that
   * is nearer, and hide more.
   */
  double maxViewDistance() const
  {
    return limited() ? std::fmax(occluder.behind, covered)
                     : (std::numeric_limits<double>::infinity)();
  }
  /**
   * Whether surfaces that only are near the cursor are wanted. They come after a hit that
   * covers it, and after a thin shape that isn't hidden.
   *
   * What hides a thin shape is a hit that covers, if all domains are wanted. So the first
   * hit of all is never a surface that only is near. But one object's hit is, if another
   * object hides the thin shape. So that shape counts here only if one hit is wanted in
   * all, or if nothing is hidden.
   */
  bool nearSurfaces() const
  {
    const bool thinIsFirst =
        thin && (!options.occlusion || (options.maxHits == 1 && options.domains == ~0u));
    return !limited() ||
           !(covered < (std::numeric_limits<double>::infinity)() || thinIsFirst);
  }
  void include(const PickSink &sink)
  {
    occluder.include(sink.occluder());
    for (const PickCandidate &c : sink.kept()) {
      thin = thin || c.hit.thin;
      if (c.hit.covers()) {
        covered = std::fmin(covered, c.hit.viewDistance);
      }
    }
  }
};

} // namespace coredcc::detail
