/* The incremental pass, driven by what changed (docs/plans/2026-12-13-evaluator-
 * structural-changes.md, §5.8; stage S5). It visits only the places that need it, by
 * depth, so that a parent is evaluated before its children: those notified, those a patch
 * vacated or took, those whose last result failed, those whose bounds no box keeps, and
 * the users of boxes invalidated since the last pass. A place whose state moved adds its
 * children (evaluator_tree.cc keeps the child lists and the depths). Lists that a full
 * pass makes from scratch hold the places of the last three kinds; they are lazy, so a
 * place that stopped being one leaves when the pass comes to it. */
#include "coredcc/scene/evaluator_util.h"

#include <algorithm>
#include <cstring>
#include <functional>

namespace coredcc::detail {

using litestl::util::Vector;
using namespace eval;

void SceneEvaluator::queuePlace(int i)
{
  if (queued_[i]) {
    return;
  }
  queued_[i] = 1;
  queuedList_.append(i);
  heap_.append(uint64_t(uint32_t(members_[i].parentDepth)) << 32 | uint32_t(i));
  std::push_heap(heap_.data(), heap_.data() + heap_.size(), std::greater<uint64_t>());
}

void SceneEvaluator::invalidateBox(int b)
{
  boxes_[b].valid = false;
  listBox(b);
}

void SceneEvaluator::listBox(int b)
{
  if (!boxListed_[b]) {
    boxListed_[b] = 1;
    staleBoxes_.append(b);
  }
}

void SceneEvaluator::noteEachPass(int i)
{
  if (unkeptBounds(members_[i]) && !eachPassListed_[i]) {
    eachPassListed_[i] = 1;
    eachPass_.append(i);
  }
}

void SceneEvaluator::noteFailed(std::span<const int32_t> places)
{
  const EvaluatedStore &now = front();
  for (const int32_t p : places) {
    if (now.objects[p].status == EvalStatus::ModelFailed && !failedListed_[p]) {
      failedListed_[p] = 1;
      failed_.append(p);
    }
  }
}

void SceneEvaluator::resetWalk(int n)
{
  const auto reset = [n](Vector<uint8_t> &flags) {
    flags.clear();
    flags.resize(n);
    for (uint8_t &f : flags) {
      f = 0;
    }
  };
  reset(queued_);
  reset(eachPassListed_);
  reset(failedListed_);
  heap_.clear();
  queuedList_.clear();
  eachPass_.clear();
  failed_.clear();
}

void SceneEvaluator::rebuildWalkLists(const Vector<ObjectEval> &results)
{
  for (int p : eachPass_) {
    eachPassListed_[p] = 0;
  }
  for (int p : failed_) {
    failedListed_[p] = 0;
  }
  for (int b : staleBoxes_) {
    boxListed_[b] = 0;
  }
  eachPass_.clear();
  failed_.clear();
  staleBoxes_.clear();
  for (int i = 0; i < int(members_.size()); i++) {
    noteEachPass(i);
    if (members_[i].handle && results[i].status == EvalStatus::ModelFailed) {
      failedListed_[i] = 1;
      failed_.append(i);
    }
  }
  for (int b = 0; b < int(boxes_.size()); b++) {
    if (!boxes_[b].valid && boxUsers_[b] > 0) {
      listBox(b);
    }
  }
}

void SceneEvaluator::linkBoxUser(int i, int b)
{
  boxPrev_[i] = -1;
  boxNext_[i] = boxHead_[b];
  if (boxHead_[b] >= 0) {
    boxPrev_[boxHead_[b]] = i;
  }
  boxHead_[b] = i;
}

void SceneEvaluator::unlinkBoxUser(int i, int b)
{
  const int before = boxPrev_[i], after = boxNext_[i];
  if (before >= 0) {
    boxNext_[before] = after;
  } else {
    boxHead_[b] = after;
  }
  if (after >= 0) {
    boxPrev_[after] = before;
  }
  boxNext_[i] = boxPrev_[i] = -1;
}

bool SceneEvaluator::boundsOnly(const Library &lib, int i, Status &foreign)
{
  Runtime &rt = lib.runtime();
  const EvaluatedStore &old = stores_[front_];
  EvaluatedStore &out = stores_[1 - front_];
  const SceneMember &m = members_[i];
  const SceneBlockType &t = types_[m.type];
  Spatial sp = spatialKept_[i] ? spatial_[i] : Spatial();
  void *data = sp ? nullptr : dataOf(lib, m.handle, t);
  if (!sp && (data == nullptr) != m.isNull) {
    return false;
  }
  if (!sp && m.data) {
    const SceneBlockType &dt = types_[m.dataType];
    void *blockData = dataOf(lib, m.data, dt);
    if ((blockData == nullptr) != m.dataIsNull) {
      return false;
    }
    sp = get<Spatial>(lib, m.dataSpatial, dt.spatial, m.data, blockData);
  }
  if (!sp) {
    sp = get<Spatial>(lib, m.spatial, t.spatial, m.handle, data);
  }
  Box3d local;
  if (!takeError(rt, foreign) && sp) {
    local = boundsOf(rt, m, sp, foreign);
  }
  CDCC_ASSERT(i < int(old.objects.size()),
              "evaluateAll: a place past the front store's end");
  const ObjectEval &before = old.objects[i];
  if (memcmp(&local, &before.localBounds, sizeof(Box3d)) == 0) {
    return true;
  }
  ObjectEval moved = before;
  moved.localBounds = local;
  moved.bounds = transformBox(local, static_cast<const double *>(moved.dataWorld()));
  if (!moved.bounds.allFinite()) {
    moved.bounds = Box3d();
  }
  out.objects[i] = moved;
  differing_.append(i);
  return true;
}

SceneEvaluator::Pass SceneEvaluator::evaluateDirty(const Library &lib,
                                                   OverrideProvider *provider,
                                                   double time,
                                                   const Vector<int> &dirty,
                                                   Status &foreign)
{
  const EvaluatedStore &old = stores_[front_];
  EvaluatedStore &out = stores_[1 - front_];
  const int oldN = int(old.objects.size());
  const auto was = [&](int i) -> const ObjectEval & {
    CDCC_ASSERT(i < oldN, "evaluateAll: a place past the front store's end");
    return old.objects[i];
  };
  /* Where the walk starts. The lazy lists drop who no longer belongs. */
  for (int p : dirty) {
    queuePlace(p);
  }
  for (int p : reindexed_) {
    queuePlace(p);
  }
  const auto keep = [&](Vector<int> &list, Vector<uint8_t> &listed, auto &&belongs) {
    int kept = 0;
    for (int p : list) {
      if (belongs(p)) {
        list[kept++] = p;
        queuePlace(p);
      } else {
        listed[p] = 0;
      }
    }
    list.resize(kept);
  };
  keep(eachPass_, eachPassListed_, [&](int p) { return unkeptBounds(members_[p]); });
  keep(failed_, failedListed_, [&](int p) {
    return members_[p].handle && p < oldN &&
           old.objects[p].status == EvalStatus::ModelFailed;
  });
  /* A box invalid when the pass begins is asked again by all of its users (boxStale_). */
  const Vector<int> stale = std::move(staleBoxes_);
  staleBoxes_ = Vector<int>();
  for (int b : stale) {
    boxListed_[b] = 0;
    counters.boxesScanned++;
    if (!boxes_[b].valid && boxUsers_[b] > 0) {
      boxStale_[b] = 1;
      for (int u = boxHead_[b]; u >= 0; u = boxNext_[u]) {
        queuePlace(u);
      }
    }
  }

  const auto walk = [&]() {
    const TransformType *lastType = nullptr;
    ObjectEval e;
    while (heap_.size() > 0) {
      std::pop_heap(heap_.data(), heap_.data() + heap_.size(), std::greater<uint64_t>());
      const int i = int(uint32_t(heap_.pop_back()));
      const SceneMember &m = members_[i];
      counters.placesVisited++;
      CDCC_ASSERT(m.parent < 0 || cyclic_[i] ||
                      members_[m.parent].parentDepth < m.parentDepth,
                  "evaluateScene: a place no deeper than its parent");
      /* A place whose handle changes at the swap differs, even with an equal result. */
      const bool placed = reindex_[i] != 0;
      if (!m.handle) {
        if (!placed) {
          continue; /* vacant, as it was */
        }
        e = ObjectEval::vacant();
      } else if (!placed && !dirty_[i] && was(i).status != EvalStatus::ModelFailed &&
                 (m.parent < 0 || cyclic_[i] || !moved_[m.parent]))
      {
        if (boundsEachPass(m) && !boundsOnly(lib, i, foreign)) {
          return Pass::Stale;
        }
        continue;
      } else if (!evaluatePlace(lib, -1, i, provider, time, true, foreign, lastType, e)) {
        return Pass::Stale;
      }
      if (placed || memcmp(&e.state, &was(i).state, sizeof(e.state)) != 0) {
        moved_[i] = 1; /* its children are evaluated again */
        movedList_.append(i);
        for (int c = childHead_[i]; c >= 0; c = siblingNext_[c]) {
          if (!cyclic_[c]) {
            queuePlace(c);
          }
        }
      }
      if (placed || i >= oldN || !e.same(was(i))) {
        differing_.append(i);
      }
      out.objects[i] = e;
    }
    return differing_.size() > 0 ? Pass::Changed : Pass::Same;
  };
  const Pass pass = walk();

  heap_.clear();
  for (int p : queuedList_) {
    queued_[p] = 0;
  }
  queuedList_.clear();
  for (int b : stale) {
    boxStale_[b] = 0;
    if (!boxes_[b].valid && boxUsers_[b] > 0) {
      listBox(b); /* its ask failed, or the pass ended early */
    }
  }
  return pass;
}

} // namespace coredcc::detail
