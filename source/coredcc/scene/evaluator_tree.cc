/* The hierarchy by place (docs/plans/2026-12-13-evaluator-structural-changes.md, §5.8;
 * stage S5): each place's children in an intrusive list, its depth, and whether it is on
 * a cycle. lookUp makes them from scratch (linkTree). A patch changes one parent at a
 * time (setParent), and settleTree then walks up from each place it touched, to find the
 * cycles that closed, and down below it, to set the depths of what moved; neither looks
 * at every place. order_, which only full passes use, is sorted again by the next one. */
#include "coredcc/scene/evaluator_util.h"

namespace coredcc::detail {

using litestl::util::Vector;

namespace {

void fill(Vector<int> &v, int n, int value)
{
  v.clear();
  v.resize(n);
  for (int &x : v) {
    x = value;
  }
}

} // namespace

void SceneEvaluator::linkTree()
{
  const int n = int(members_.size());
  fill(childHead_, n, -1);
  fill(siblingNext_, n, -1);
  fill(siblingPrev_, n, -1);
  for (int i = n - 1; i >= 0; i--) {
    if (const int p = members_[i].parent; p >= 0) {
      siblingNext_[i] = childHead_[p];
      if (childHead_[p] >= 0) {
        siblingPrev_[childHead_[p]] = i;
      }
      childHead_[p] = i;
    }
  }
  for (int i : order_) {
    SceneMember &m = members_[i];
    m.parentDepth = m.parent < 0 || cyclic_[i] ? 0 : members_[m.parent].parentDepth + 1;
  }
  orderStale_ = false;
  touched_.clear();
  touchedCyclic_.clear();
  touchedFlag_.clear();
  touchedFlag_.resize(n);
  walkAt_.resize(n);
  doneAt_.resize(n);
}

void SceneEvaluator::touch(int i)
{
  if (!touchedFlag_[i]) {
    touchedFlag_[i] = 1;
    touched_.append(i);
    touchedCyclic_.append(cyclic_[i]);
  }
}

void SceneEvaluator::setParent(int i, int parent)
{
  SceneMember &m = members_[i];
  if (m.parent == parent) {
    return;
  }
  touch(i);
  if (cyclic_[i]) {
    /* The cycle breaks. Its other places' links are as they were (a change of one would
     * have cleared the flags already), so they lead back to i. */
    cyclic_[i] = 0;
    for (int q = m.parent; q >= 0 && q != i && cyclic_[q]; q = members_[q].parent) {
      touch(q);
      cyclic_[q] = 0;
    }
  }
  if (const int was = m.parent; was >= 0) {
    const int before = siblingPrev_[i], after = siblingNext_[i];
    if (before >= 0) {
      siblingNext_[before] = after;
    } else {
      childHead_[was] = after;
    }
    if (after >= 0) {
      siblingPrev_[after] = before;
    }
  }
  siblingPrev_[i] = -1;
  siblingNext_[i] = -1;
  if (parent >= 0) {
    siblingNext_[i] = childHead_[parent];
    if (childHead_[parent] >= 0) {
      siblingPrev_[childHead_[parent]] = i;
    }
    childHead_[parent] = i;
  }
  m.parent = parent;
}

void SceneEvaluator::settleTree()
{
  if (touched_.size() == 0) {
    return;
  }
  /* Up from each touched place, to the top, a place already settled, or a cycle that no
   * change broke. Coming back to the walk's own path is a cycle; then the depths of the
   * path, from the top down. Each place is walked once per settle. */
  const uint64_t session = ++walkNow_;
  Vector<int> path;
  for (int k = 0; k < int(touched_.size()); k++) { /* touched_ grows with new cycles */
    const int t = touched_[k];
    if (!members_[t].handle || walkAt_[t] >= session) {
      continue;
    }
    const uint64_t walk = ++walkNow_;
    path.clear();
    int at = t;
    while (at >= 0 && walkAt_[at] < session && !cyclic_[at]) {
      walkAt_[at] = walk;
      path.append(at);
      at = members_[at].parent;
    }
    int below = int(path.size());
    if (at >= 0 && walkAt_[at] == walk) {
      while (below > 0) {
        const int c = path[--below];
        touch(c);
        cyclic_[c] = 1;
        members_[c].parentDepth = 0;
        if (c == at) {
          break;
        }
      }
    }
    for (int j = below - 1; j >= 0; j--) {
      SceneMember &m = members_[path[j]];
      m.parentDepth = m.parent < 0 ? 0 : members_[m.parent].parentDepth + 1;
    }
  }
  /* Down from each: the depths of the places below it, but those on a cycle. */
  Vector<int> stack;
  for (int t : touched_) {
    if (!members_[t].handle || doneAt_[t] == session) {
      continue;
    }
    doneAt_[t] = session;
    stack.append(t);
    while (stack.size() > 0) {
      const int q = stack.pop_back();
      for (int c = childHead_[q]; c >= 0; c = siblingNext_[c]) {
        if (!cyclic_[c] && doneAt_[c] != session) {
          members_[c].parentDepth = members_[q].parentDepth + 1;
          doneAt_[c] = session;
          stack.append(c);
        }
      }
    }
  }
  /* A place whose cycle flag changed is evaluated again: it takes its parent's state, or
   * no longer does. */
  for (int k = 0; k < int(touched_.size()); k++) {
    const int t = touched_[k];
    touchedFlag_[t] = 0;
    if (members_[t].handle && cyclic_[t] != touchedCyclic_[k]) {
      markPlace(t);
    }
  }
  touched_.clear();
  touchedCyclic_.clear();
}

void SceneEvaluator::sortStale()
{
  Vector<uint8_t> cyclic;
  orderByParent(members_, order_, cyclic);
#ifndef NDEBUG
  for (int i = 0; i < int(members_.size()); i++) {
    CDCC_ASSERT(cyclic[i] == cyclic_[i], "evaluateScene: a cycle flag a patch got wrong");
  }
#endif
  byDepth_ = false;
  orderStale_ = false;
}

} // namespace coredcc::detail
