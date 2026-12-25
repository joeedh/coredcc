#include "coredcc/scene/pick_scene.h"

#include "coredcc/scene/capabilities.h"
#include "coredcc/scene/pick_order.h"
#include "coredcc/scene/render_instances.h"
#include "coredcc/scene/scene.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace coredcc {

using litestl::util::Vector;

namespace {

/* The keys of the instances at `places` of the block whose Spatial named them; 0 where
 * the block has none. False if something threw. */
bool keysOf(detail::SceneQuery &scope,
            BlockHandle block,
            const Vector<int32_t> &places,
            Vector<Hash128> &keys)
{
  const RenderInstances instances = scope.instances(block);
  if (scope.thrown()) {
    return false;
  }
  keys.ensure_capacity(places.size());
  for (int32_t place : places) {
    keys.append(instances ? instances.instanceKey(place) : Hash128());
    if (scope.thrown()) {
      return false;
    }
  }
  return true;
}

/* Sets PickHit::instanceKey of the candidates from `first` on. False if something
 * threw. */
bool addKeys(detail::SceneQuery &scope,
             BlockHandle block,
             Vector<detail::PickCandidate> &found,
             int first)
{
  Vector<int32_t> places;
  for (int i = first; i < int(found.size()); i++) {
    if (found[i].hit.instance >= 0) {
      places.append(found[i].hit.instance);
    }
  }
  Vector<Hash128> keys;
  if (places.size() > 0 && !keysOf(scope, block, places, keys)) {
    return false;
  }
  for (int i = first, k = 0; k < int(keys.size()); i++) {
    if (found[i].hit.instance >= 0) {
      found[i].hit.instanceKey = keys[k++];
    }
  }
  return true;
}

} // namespace

Status pickScene(Context &ctx,
                 BlockHandle h,
                 const ViewMath &view,
                 double x,
                 double y,
                 const PickOptions &options,
                 const PickFilter &filter,
                 Vector<PickHit> &hits)
{
  hits.clear();
  detail::SceneQuery scope(ctx, h, "pickScene");
  CDCC_TRY(scope.status());
  if (!view.valid() || !bvh::finite(x) || !bvh::finite(y) || !options.valid()) {
    return Status::error(StatusCode::InvalidArgument,
                         "pickScene: the view, the pixel or the options aren't valid");
  }
  const Scene &scene = scope.scene();
  const PickCursor cursor(view, x, y, options);
  const double4 &plane = view.nearPlane();
  const double4 front = plane * (1.0 / std::hypot(plane[0], plane[1], plane[2]));
  Vector<detail::NearPlace> candidates;
  CDCC_TRY(scene.bvh().boxes().region(cursor.region().planes, [&](int place) {
    ObjectEval e;
    if (scene.evaluated(scene.bvh().object(place), e)) {
      detail::NearPlace n;
      n.place = place;
      n.viewDistance = detail::leastViewDistance(front, e.bounds);
      candidates.append(n);
    }
    return true;
  }));
  detail::sortNearestFirst(candidates);

  detail::PickSoFar best{options};
  Vector<detail::PickCandidate> found;
  for (const detail::NearPlace &n : candidates) {
    if (n.viewDistance > best.maxViewDistance()) {
      break; /* so are those after it */
    }
    const BlockHandle object = scene.bvh().object(n.place);
    BlockHandle asked;
    ObjectEval e;
    const Spatial s = scope.spatial(object, filter, &asked);
    if (!s || !scene.evaluated(object, e)) {
      continue;
    }
    const PickQuery query(
        cursor, e.dataWorld(), best.maxViewDistance(), best.nearSurfaces());
    PickSink sink(query);
    if (s.hasPick()) {
      s.pick(query, sink);
      if (scope.thrown()) {
        continue;
      }
    } else {
      sink.box(e.localBounds);
    }
    const int first = int(found.size());
    for (detail::PickCandidate c : sink.kept()) {
      c.place = n.place;
      c.hit.object = object;
      found.append(std::move(c));
    }
    if (!addKeys(scope, asked, found, first)) {
      found.resize(size_t(first));
      continue;
    }
    best.include(sink);
  }
  detail::rankPicks(options, best.occluder, found);
  hits.ensure_capacity(found.size());
  for (const detail::PickCandidate &c : found) {
    hits.append(c.hit);
  }
  return scope.foreign();
}

Status pickRegion(Context &ctx,
                  BlockHandle h,
                  const ViewRegion &region,
                  ElementDomain domain,
                  const PickFilter &filter,
                  Vector<RegionHit> &hits)
{
  hits.clear();
  detail::SceneQuery scope(ctx, h, "pickRegion");
  CDCC_TRY(scope.status());
  const int32_t d = int32_t(domain);
  if (d > 31) {
    return Status::error(StatusCode::InvalidArgument, "pickRegion: no such domain");
  }
  const Scene &scene = scope.scene();
  Vector<int> places;
  CDCC_TRY(scene.bvh().boxes().region(region.planes, [&](int place) {
    places.append(place);
    return true;
  }));
  std::sort(places.data(), places.data() + places.size());
  for (int place : places) {
    RegionHit hit;
    hit.object = scene.bvh().object(place);
    BlockHandle asked;
    ObjectEval e;
    const Spatial s = scope.spatial(hit.object, filter, &asked);
    if (!s || !scene.evaluated(hit.object, e)) {
      continue;
    }
    bool take = d < 0 && !s.hasElementsInRegion();
    if (s.hasElementsInRegion()) {
      const RegionQuery query(region, e.dataWorld());
      uint32_t domains = s.domains();
      if (scope.thrown()) {
        continue;
      }
      domains &= d < 0 ? ~0u : 1u << d;
      /* One is enough if objects are asked for. */
      for (; domains != 0 && !take; domains &= domains - 1) {
        Vector<int32_t> elements =
            s.elementsInRegion(query, ElementDomain(std::countr_zero(domains)));
        if (scope.thrown()) {
          break;
        }
        take = elements.size() > 0;
        if (d >= 0) {
          hit.elements = std::move(elements);
        }
      }
    }
    if (take && domain == ElementDomain::Instance) {
      take = keysOf(scope, asked, hit.elements, hit.instanceKeys);
    }
    if (take) {
      hits.append(std::move(hit));
    }
  }
  return scope.foreign();
}

} // namespace coredcc
