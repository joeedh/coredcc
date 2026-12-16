#pragma once

/* Two scene documents made alike, one patching its lookups and auditing each patch, the
 * other looking every object up again; steps run on both and are compared by handle
 * (the evaluator plan's S3 and S5 tests). */

#include "command_doc.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <span>
#include <vector>

namespace scene_test {

/* Two documents made alike, so their handles are the same: `a` patches its lookups and
 * audits each patch, `b` looks every object up again. */
struct Pair {
  CommandDoc a, b;

  Pair()
  {
    a.rt.ext<SceneSettings>().auditLookups = true;
    b.rt.ext<SceneSettings>().patchLookups = false;
    a.fullBuildsAllowed = b.fullBuildsAllowed = true;
  }
  BlockHandle make(const std::function<BlockHandle(CommandDoc &)> &fn)
  {
    const BlockHandle x = fn(a), y = fn(b);
    test_assert(x == y);
    return x;
  }
  void each(const std::function<void(CommandDoc &)> &fn)
  {
    fn(a);
    fn(b);
  }
};

inline uint64_t key(BlockHandle h)
{
  return uint64_t(h.generation) << 32 | h.index;
}

inline bool sameSet(std::span<const BlockHandle> x, std::span<const BlockHandle> y)
{
  std::vector<uint64_t> a, b;
  for (BlockHandle h : x) {
    a.push_back(key(h));
  }
  for (BlockHandle h : y) {
    b.push_back(key(h));
  }
  std::sort(a.begin(), a.end());
  std::sort(b.begin(), b.end());
  return a == b;
}

inline std::span<const BlockHandle> span(const Vector<BlockHandle> &v)
{
  return {v.data(), size_t(v.size())};
}

inline BlockHandle placeHandle(const Scene &s, int32_t place)
{
  return place >= 0 ? s.evaluatedObjects()[place] : BlockHandle();
}

inline int placed(const Scene &s)
{
  int n = 0;
  for (BlockHandle h : s.evaluatedObjects()) {
    n += h ? 1 : 0;
  }
  return n;
}

/* What a brute force finds near a point: members with bounds that aren't Invalid. */
inline Vector<BlockHandle> nearByHand(const Scene &s, const double3 &p, double radius)
{
  Vector<BlockHandle> out;
  for (int i = 0; i < int(s.results().size()); i++) {
    const ObjectEval &e = s.results()[size_t(i)];
    if (!e.member || e.status == EvalStatus::Invalid || e.bounds.empty()) {
      continue;
    }
    double d2 = 0.0;
    for (int k = 0; k < 3; k++) {
      const double d = std::max({e.bounds.min[k] - p[k], 0.0, p[k] - e.bounds.max[k]});
      d2 += d * d;
    }
    if (d2 <= radius * radius) {
      out.append(s.evaluatedObjects()[i]);
    }
  }
  return out;
}

/* By handle: `a` has vacant places that `b`, which lays them out each time, doesn't. */
inline bool sameByHandle(Pair &p, const char *what)
{
  const Scene &sa = p.a.sc(), &sb = p.b.sc();
  const auto fail = [&](const char *why, BlockHandle h) {
    fprintf(stderr, "%s: %s (block %u)\n", what, why, h.index);
    return false;
  };
  if (placed(sa) != placed(sb) || placed(sb) != int(sb.evaluatedObjects().size())) {
    return fail("the number of objects differs", BlockHandle());
  }
  for (int i = 0; i < int(sa.results().size()); i++) {
    const ObjectEval &e = sa.results()[size_t(i)];
    if (!sa.evaluatedObjects()[i] && !e.same(ObjectEval::vacant())) {
      return fail("a vacant place's result isn't Vacant", BlockHandle());
    }
    if (sa.evaluatedObjects()[i] && e.status == EvalStatus::Vacant) {
      return fail("an object's status is Vacant", sa.evaluatedObjects()[i]);
    }
  }
  for (BlockHandle h : sb.evaluatedObjects()) {
    ObjectEval x, y;
    if (!sa.evaluated(h, x)) {
      return fail("it has no place", h);
    }
    test_assert(sb.evaluated(h, y));
    const bool same = memcmp(&x.state, &y.state, sizeof(x.state)) == 0 &&
                      memcmp(&x.localBounds, &y.localBounds, sizeof(Box3d)) == 0 &&
                      memcmp(&x.bounds, &y.bounds, sizeof(Box3d)) == 0 &&
                      x.status == y.status && x.flags == y.flags && x.data == y.data &&
                      x.member == y.member &&
                      placeHandle(sa, x.parent) == placeHandle(sb, y.parent);
    if (!same) {
      return fail("a result differs", h);
    }
    if (!sameSet(sa.children(h), sb.children(h))) {
      return fail("the children differ", h);
    }
  }
  const std::span<const BlockHandle> roots = sa.children(BlockHandle());
  if (!sameSet(roots, sb.children(BlockHandle()))) {
    return fail("the roots differ", BlockHandle());
  }
  for (BlockHandle h : roots) {
    test_assert(bool(h)); /* no vacant place */
  }
  /* The tree holds no box for a vacant place (a region without planes is everything). */
  bool vacantBox = false;
  must(sa.bvh().boxes().region({}, [&](int place) {
    vacantBox = vacantBox || !sa.bvh().object(place);
    return true;
  }));
  if (vacantBox) {
    return fail("the BVH has a box at a vacant place", BlockHandle());
  }
  for (int k = -6; k <= 30; k += 3) {
    const double3 at(k, 0, 0);
    Vector<BlockHandle> na, nb;
    must(sa.bvh().objectsNear(at, 2.5, na));
    must(sb.bvh().objectsNear(at, 2.5, nb));
    if (!sameSet(span(na), span(nb)) || !sameSet(span(na), span(nearByHand(sa, at, 2.5))))
    {
      return fail("what the BVH finds differs", BlockHandle());
    }
  }
  return true;
}

enum class Expect { Patch, Full, Either };

/* `fn` on both, both evaluated and compared. `a` must have patched, or looked up; every
 * place of `a` whose handle or result differs must be listed as changed. */
inline void step(Pair &p,
          const char *what,
          Expect expect,
          const std::function<void(CommandDoc &)> &fn)
{
  const Scene &sa = p.a.sc();
  const Vector<BlockHandle> handles = sa.evaluatedObjects();
  const std::vector<ObjectEval> results(sa.results().begin(), sa.results().end());
  const uint64_t version = sa.lastChanges().version;
  const Scene::Counters before = sa.counters();
  p.each(fn);
  const Status s = evaluateScene(*p.a.ctx);
  if (!s.ok()) {
    fprintf(stderr, "%s: %s\n", what, s.message());
  }
  test_assert(s.ok());
  p.b.evaluate();
  const Scene::Counters &after = sa.counters();
  const bool patched =
      after.patches > before.patches && after.rebuilds == before.rebuilds;
  const bool full = after.revalidations > before.revalidations && !patched;
  if ((expect == Expect::Patch && !patched) || (expect == Expect::Full && !full)) {
    fprintf(stderr, "%s: %s\n", what, patched ? "patched" : "not patched");
    test_assert(false);
  }
  const Scene::Changes &c = sa.lastChanges();
  const int n = int(sa.results().size());
  for (int i = 0; i < n; i++) {
    const bool differs = i >= int(handles.size()) ||
                         handles[i] != sa.evaluatedObjects()[i] ||
                         !results[size_t(i)].same(sa.results()[size_t(i)]);
    if (!differs) {
      continue;
    }
    const bool listed =
        c.version != version &&
        (c.all || std::find(c.places.begin(), c.places.end(), i) != c.places.end());
    if (!listed) {
      fprintf(stderr, "%s: place %d differs and isn't listed\n", what, i);
      test_assert(false);
    }
  }
  test_assert(c.version != version || n == int(handles.size()));
  test_assert(sameByHandle(p, what));
}

inline int placeOf(const Scene &s, BlockHandle h)
{
  const Vector<BlockHandle> &all = s.evaluatedObjects();
  for (int i = 0; i < int(all.size()); i++) {
    if (all[i] == h) {
      return i;
    }
  }
  return -1;
}

} // namespace scene_test
