#include "coredcc/scene/kept_worlds.h"

#include "coredcc/scene/children.h"
#include "coredcc/scene/solve.h"

#include <algorithm>
#include <cmath>

namespace coredcc::detail {

using litestl::util::Vector;

namespace {

bool samePlace(const mat4d &a, const mat4d &b)
{
  const double3 ta = solve::translationOf(a), tb = solve::translationOf(b), d = ta - tb;
  const double size = solve::Linear::of(b).norm() + std::hypot(tb[0], tb[1], tb[2]);
  return solve::sameLinear(a, b) && std::hypot(d[0], d[1], d[2]) <= 1e-9 * size;
}

} // namespace

bool inheritsOtherwise(const TransformState &a, const TransformState &b)
{
  const double side = a.rotation.dot(b.rotation) < 0.0 ? -1.0 : 1.0;
  bool same = true;
  for (int i = 0; i < 4; i++) {
    same = same && std::fabs(a.rotation[i] - side * b.rotation[i]) <= 1e-9;
  }
  for (int i = 0; i < 3; i++) {
    const double size = std::fmax(std::fabs(a.localScale[i]), std::fabs(b.localScale[i]));
    same = same && std::fabs(a.localScale[i] - b.localScale[i]) <= 1e-9 * size;
  }
  return !same;
}

namespace {

/* The Live blocks that may be below `changing`, by handle index: those found going down
 * from it, a level at a time (a child is among mayBeChildren of its parent), and
 * unreportedParents. Every Live block when the relations index can't answer. A superset:
 * KeptWorlds::remember's filter decides. One whose place can't be read is kept, so that
 * the filter reports it, and the walk doesn't go below it. */
Vector<BlockHandle>
below(const Library &lib, const HandleSet &changing, Ancestry &ancestry)
{
  Vector<BlockHandle> level, next, users, found;
  HandleSet seen, parents;
  for (const auto &pair : changing) {
    level.append(pair.key);
  }
  while (level.size() > 0) {
    if (!mayBeChildren(
            lib, std::span<const BlockHandle>(level.data(), size_t(level.size())), users))
    {
      return users;
    }
    parents.clear();
    for (BlockHandle h : level) {
      parents.add(h, 0);
    }
    next.clear();
    for (BlockHandle u : users) {
      if (seen.lookup_ptr(u) || changing.lookup_ptr(u) || !lib.query<Transformable>(u)) {
        continue;
      }
      Result<Ancestry::Place> p = ancestry.place(u);
      if (!p.ok() || (p->parent && parents.lookup_ptr(p->parent))) {
        seen.add(u, 0);
        found.append(u);
        if (p.ok()) {
          next.append(u);
        }
      }
    }
    std::swap(level, next);
  }
  for (BlockHandle h : unreportedParents(lib)) {
    if (!seen.lookup_ptr(h)) {
      found.append(h);
    }
  }
  std::sort(found.data(), found.data() + found.size(), [](BlockHandle a, BlockHandle b) {
    return a.index < b.index;
  });
  return found;
}

} // namespace

Status KeptWorlds::remember(const Library &lib, const HandleSet &changing, double time)
{
  time_ = time;
  StateCache states(lib, time);
  Ancestry ancestry(lib, changing);
  for (BlockHandle h : below(lib, changing, ancestry)) {
    if (!lib.query<Transformable>(h) || changing.lookup_ptr(h)) {
      continue;
    }
    Result<Ancestry::Place> place = ancestry.place(h);
    if (!place.ok()) {
      return place.status();
    }
    if (place->within) {
      Result<TransformState> s = states.state(h);
      if (!s.ok()) {
        return s.status();
      }
      places_.append(Place{h, s->world});
    }
  }
  return Status();
}

int KeptWorlds::moved(const Library &lib) const
{
  StateCache states(lib, time_);
  int n = 0;
  for (const Place &p : places_) {
    Result<TransformState> s = states.state(p.object);
    n += s.ok() && !samePlace(s->world, p.world) ? 1 : 0;
  }
  return n;
}

} // namespace coredcc::detail
