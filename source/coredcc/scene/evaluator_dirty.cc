/* Part B of P5c: what has changed since the last pass, so that a pass evaluates only that
 * (docs/plans/2026-11-25-p5c-scene-evaluator.md, "Design, part B"). It relies on the
 * notification rule: what a block answers changes only with a notification of the block,
 * or a move of the Library's epoch that names it (evaluator_patch.cc). */
#include "coredcc/scene/evaluator_util.h"

namespace coredcc::detail {

using litestl::util::Vector;

void PlaceLists::reset(int n)
{
  heads.clear();
  next.clear();
  prev.clear();
  next.resize(n);
  prev.resize(n);
  for (int i = 0; i < n; i++) {
    next[i] = prev[i] = -1;
  }
}

void PlaceLists::add(const BlockId &id, int place)
{
  if (id.isNull()) {
    return;
  }
  int *head = nullptr;
  const bool fresh = heads.add_uninitialized(id, &head);
  next[place] = fresh ? -1 : *head;
  prev[place] = -1;
  if (!fresh) {
    prev[*head] = place;
  }
  *head = place;
}

void PlaceLists::remove(const BlockId &id, int place)
{
  if (id.isNull()) {
    return;
  }
  const int before = prev[place], after = next[place];
  if (before >= 0) {
    next[before] = after;
  } else if (after >= 0) {
    *heads.lookup_ptr(id) = after;
  } else {
    heads.remove(id);
  }
  if (after >= 0) {
    prev[after] = before;
  }
  next[place] = prev[place] = -1;
}

void SceneEvaluator::markDirty(const BlockId &id)
{
  /* 1: notified; 2: notified before the pass that runs, which evaluates it. */
  if (const int *p = placeOf_.lookup_ptr(id)) {
    markPlace(*p);
  }
  /* A data block: its users' Spatial is looked up again (its data may be other data). */
  for (int u = dataUsers_.first(id); u >= 0; u = dataUsers_.next[u]) {
    spatialKept_[u] = 0;
  }
}

void SceneEvaluator::indexPlaces(const Library &lib)
{
  const int n = int(members_.size());
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();
  placeOf_.clear();
  dataUsers_.reset(n);
  parentUsers_.reset(n);
  for (int i = 0; i < n; i++) {
    placeOf_.add(lib.get(members_[i].handle)->id(), i);
    dataUsers_.add(eval::keyOf(clients, members_[i].dataId), i);
    parentUsers_.add(eval::keyOf(clients, members_[i].parentId), i);
  }
  dirty_.clear();
  dirty_.resize(n);
  dirtyList_.clear();
  moved_.clear();
  moved_.resize(n);
  movedList_.clear();
  spatial_.clear();
  spatial_.resize(n);
  spatialKept_.clear();
  spatialKept_.resize(n);
  /* Stable places: none vacant, and nothing waits for the swap. */
  dense_ = true;
  vacant_ = 0;
  freePlaces_.clear();
  onFree_.clear();
  onFree_.resize(n);
  leftPlace_.clear();
  leftBy_.clear();
  leftBy_.resize(n);
  reindexed_.clear();
  reindex_.clear();
  reindex_.resize(n);
  resetWalk(n);
  full_ = true;
}

void SceneEvaluator::syncBack()
{
  const EvaluatedStore &front = stores_[front_];
  EvaluatedStore &back = stores_[1 - front_];
  if (backAll_) {
    back.objects = front.objects;
    counters.placesCopied += int64_t(front.objects.size());
  } else {
    /* Places appended since are among those that differ: the pass that appended them
     * listed them. */
    back.objects.resize(front.objects.size());
    counters.placesCopied += int64_t(backDiff_.size());
    for (int32_t p : backDiff_) {
      back.objects[p] = front.objects[p];
    }
  }
  back.index = front.index;
  backDiff_.clear();
  backAll_ = false;
}

void SceneEvaluator::clearDirty(const Vector<int> &before)
{
  for (int p : before) {
    if (dirty_[p] == 2) {
      dirty_[p] = 0; /* else notified again while the pass ran: still dirty */
    }
  }
  for (int p : movedList_) {
    moved_[p] = 0;
  }
  movedList_.clear();
}

} // namespace coredcc::detail
