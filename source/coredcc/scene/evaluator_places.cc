/* Stable places (docs/plans/2026-12-13-evaluator-structural-changes.md, §5.5 and §5.6;
 * stage S3). A block that leaves the scene leaves a vacant place, and a block that comes
 * takes back the place it left, else another vacant one, else a new one at the end. The
 * front store and the shared index keep the old layout while a pass runs; the index gets
 * the new handles when the new results become the front ones (applyIndex). */
#include "coredcc/scene/evaluator_util.h"

namespace coredcc::detail {

using litestl::util::Map;
using litestl::util::Vector;
using namespace eval;

void PlaceLists::grow(int n)
{
  while (int(next.size()) < n) {
    next.append(-1);
    prev.append(-1);
  }
}

void SceneEvaluator::growPlaces(int n)
{
  while (int(members_.size()) < n) {
    members_.append(SceneMember());
    hints_.append(PrefetchHint());
    cyclic_.append(0);
    childHead_.append(-1);
    siblingNext_.append(-1);
    siblingPrev_.append(-1);
    touchedFlag_.append(0);
    walkAt_.append(0);
    doneAt_.append(0);
    boxNext_.append(-1);
    boxPrev_.append(-1);
    queued_.append(0);
    eachPassListed_.append(0);
    failedListed_.append(0);
    dirty_.append(0);
    moved_.append(0);
    spatial_.append(Spatial());
    spatialKept_.append(0);
    onFree_.append(0);
    leftBy_.append(BlockId());
    reindex_.append(0);
  }
  dataUsers_.grow(n);
  parentUsers_.grow(n);
}

bool SceneEvaluator::reachedByMember(const Library &lib, int p) const
{
  /* Down through the children: a member below `p` reaches it. A cycle of places that
   * aren't members ends with nothing found. */
  (void)lib;
  Vector<int> todo;
  Map<int, char> seen;
  todo.append(p);
  seen.add(p, 0);
  while (todo.size() > 0) {
    const int q = todo.pop_back();
    for (int u = childHead_[q]; u >= 0; u = siblingNext_[u]) {
      if (members_[u].member) {
        return true;
      }
      if (seen.add(u, 0)) {
        todo.append(u);
      }
    }
  }
  return false;
}

void SceneEvaluator::vacatePlace(const Library &lib,
                                 int i,
                                 const BlockId &id,
                                 Vector<int> &suspects)
{
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();
  SceneMember &m = members_[i];
  CDCC_ASSERT(bool(m.handle), "vacatePlace of a vacant place");
  if (m.parent >= 0) {
    suspects.append(m.parent);
  }
  /* Its children, which still name it: they have no parent now, and may not be needed. A
   * place taken later starts with no links. */
  while (childHead_[i] >= 0) {
    const int u = childHead_[i];
    setParent(u, -1);
    markPlace(u);
    suspects.append(u);
  }
  setParent(i, -1);
  const BlockId key = keyOf(clients, id);
  parentUsers_.remove(keyOf(clients, m.parentId), i);
  dataUsers_.remove(keyOf(clients, m.dataId), i);
  releaseBox(i);
  if (const int *at = placeOf_.lookup_ptr(id); at && *at == i) {
    placeOf_.remove(id);
  }
  /* Where it was, for its undo. takePlace forgets it when the place is taken. */
  int *left = nullptr;
  if (!leftPlace_.add_uninitialized(key, &left) && leftBy_[*left] == key) {
    leftBy_[*left] =
        BlockId(); /* not expected: it took no place since it left that one */
  }
  *left = i;
  leftBy_[i] = key;
  m = SceneMember();
  spatial_[i] = Spatial();
  spatialKept_[i] = 0;
  markPlace(i);
  reindex(i);
  if (!onFree_[i]) {
    onFree_[i] = 1;
    freePlaces_.append(i);
  }
  vacant_++;
}

void SceneEvaluator::vacateUnneeded(const Library &lib, Vector<int> &suspects)
{
  while (suspects.size() > 0) {
    const int q = suspects.pop_back();
    const SceneMember &m = members_[q];
    if (!m.handle || m.member || reachedByMember(lib, q)) {
      continue;
    }
    vacatePlace(lib, q, lib.get(m.handle)->id(), suspects);
  }
}

int SceneEvaluator::takePlace(const BlockId &key)
{
  int at = -1;
  if (const int *left = leftPlace_.lookup_ptr(key)) {
    at = *left;
    leftPlace_.remove(key);
    at = members_[at].handle ? -1 : at; /* another took it */
  }
  while (at < 0 && freePlaces_.size() > 0) {
    const int p = freePlaces_.pop_back();
    onFree_[p] = 0;
    at = members_[p].handle ? -1 : p;
  }
  if (at < 0) {
    at = int(members_.size());
    growPlaces(at + 1);
    reindex(at);
    return at;
  }
  /* A vacant place: whoever left it last doesn't find it there any more. */
  if (!leftBy_[at].isNull()) {
    if (const int *was = leftPlace_.lookup_ptr(leftBy_[at]); was && *was == at) {
      leftPlace_.remove(leftBy_[at]);
    }
    leftBy_[at] = BlockId();
  }
  vacant_--;
  reindex(at);
  return at;
}

void SceneEvaluator::applyIndex()
{
  HandleIndex &index = *index_;
  index.grow(int(members_.size()));
  /* Vacates first: a block destroyed in this patch and one made since may share a handle
   * index. vacate() clears the index's entry only if it still names the place. */
  for (int p : reindexed_) {
    index.vacate(p);
  }
  for (int p : reindexed_) {
    index.put(p, members_[p].handle);
    reindex_[p] = 0;
  }
  reindexed_.clear();
}

} // namespace coredcc::detail
