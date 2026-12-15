/* Patching the lookups for the blocks that a change named, instead of looking every object
 * up again after a move of the Library's epoch (docs/plans/2026-12-13-evaluator-structural-
 * changes.md, §5.4; stage S2). The places stay the same ones: whatever would give a block a
 * place or take one away goes the full way. The rule this relies on: what a block answers
 * changes only with a notification of it, or with an epoch move that names it. */
#include "coredcc/lib/change_log.h"
#include "coredcc/scene/evaluator_util.h"

#include <algorithm>

namespace coredcc::detail {

using litestl::util::Map;
using litestl::util::Vector;
using namespace eval;

namespace {

/* A block an entry names, as it was then. */
struct Named {
  BlockHandle h;
  BlockId id;
};

/* A place whose block was named, and what a lookup finds for it now. */
struct Refreshed {
  int place;
  BlockHandle h;
  BlockId id;
  SceneMember now;
};

} // namespace

bool SceneEvaluator::reachedByMember(const Library &lib, int p) const
{
  /* Down through the children: a member below `p` reaches it. A cycle of places that
   * aren't members ends with nothing found. */
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();
  Vector<int> todo;
  Map<int, char> seen;
  todo.append(p);
  seen.add(p, 0);
  while (todo.size() > 0) {
    const int q = todo.pop_back();
    const Datablock *b = lib.get(members_[q].handle);
    const BlockId key = b ? keyOf(clients, b->id()) : BlockId();
    for (int u = parentUsers_.first(key); u >= 0; u = parentUsers_.next[u]) {
      if (members_[u].parent != q) {
        continue;
      }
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

SceneEvaluator::Patch
SceneEvaluator::patch(const Scene &scene, BlockHandle sceneBlock, const Library &lib)
{
  const int n = int(members_.size());
  const int limit = std::max(64, n / 8);
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();

  /* 1. The entries since the last run, copied: a visitor may not call into the Library. */
  Vector<ChangeEntry> entries;
  bool over = false;
  const bool named = lib.changeLog().changesSince(cursor_, [&](const ChangeEntry &e) {
    if (int(entries.size()) < limit) {
      entries.append(e);
    } else {
      over = true;
    }
  });
  /* Unnamed, dropped, too many, or the scene's member counts were made again (a rescan of
   * its cells, which says no targets). */
  if (!named || over || scene.membersRebuilt_ != countsSeen_) {
    return Patch::Full;
  }

  /* 2. Candidates: the blocks named, and the targets of the scene's member-cell reports,
   * whose membership alone is checked. */
  Vector<Named> blocks;
  Vector<BlockId> memberTargets;
  Map<BlockHandle, char> seenBlocks;
  Map<BlockId, char> seenTargets;
  for (const ChangeEntry &e : entries) {
    if (e.delta.members && e.h == sceneBlock) {
      for (const BlockId &t : {e.delta.from, e.delta.to}) {
        if (!t.isNull() && seenTargets.add(t, 0)) {
          memberTargets.append(t);
        }
      }
    }
    if (e.kinds != ChangeKinds::Renamed && seenBlocks.add(e.h, 0)) {
      blocks.append(Named{e.h, e.id});
    }
  }
  if (int(blocks.size() + memberTargets.size()) > limit) {
    return Patch::Full;
  }
  for (const BlockId &id : memberTargets) {
    const BlockHandle h = lib.find(id);
    if (h && index_->find(h) >= 0) {
      return Patch::Full; /* a place that may go, or move in the scene's order */
    }
    if (live(lib, h) && scene.memberCells(keyOf(clients, id)) > 0) {
      return Patch::Full; /* a member that needs a place */
    }
  }

  /* 3. Which named blocks have places, and whether any would gain or lose one. */
  Vector<Refreshed> atPlaces;
  Vector<BlockId> keys;
  for (const Named &c : blocks) {
    const BlockId key = keyOf(clients, c.id);
    keys.append(key);
    const int at = index_->find(c.h);
    const Datablock *b = live(lib, c.h);
    if (!b || b->id() != c.id) {
      if (at >= 0) {
        return Patch::Full; /* deleted, or taken away: its place goes */
      }
      continue;
    }
    if (at >= 0) {
      atPlaces.append(Refreshed{at, c.h, c.id, SceneMember()});
    } else if (scene.memberCells(key) > 0 || parentUsers_.first(key) >= 0) {
      return Patch::Full; /* a member, or a parent of a place, that comes back */
    }
  }

  /* 4. Look the named places up again. Foreign code in a `read` may delete and destroy
   * a later one, so each is checked again just before. Nothing is changed yet. */
  Map<int, char> refreshed;
  for (Refreshed &r : atPlaces) {
    const Datablock *b = live(lib, r.h);
    if (!b || b->id() != r.id) {
      return Patch::Full;
    }
    const SceneMember &was = members_[r.place];
    r.now = memberFor(lib, r.h, was.member, &was);
    const BlockHandle hint = was.parent >= 0 ? members_[was.parent].handle : BlockHandle();
    const BlockHandle p = liveBlock(lib, r.now.parentId, hint);
    r.now.parent = p ? index_->find(p) : -1;
    if (p && r.now.parent < 0) {
      return Patch::Full; /* a parent that has no place */
    }
    refreshed.add(r.place, 0);
  }
  /* The places that name a named block as their data or their parent. */
  Vector<int> dataUsers;
  Vector<SceneMember> dataNow;
  Vector<int> parentUsers, newParents;
  Map<int, char> seenData;
  for (const BlockId &key : keys) {
    for (int u = dataUsers_.first(key); u >= 0; u = dataUsers_.next[u]) {
      if (!refreshed.lookup_ptr(u) && seenData.add(u, 0)) {
        dataUsers.append(u);
        dataNow.append(members_[u]);
        lookUpData(lib, dataNow.last(), members_[u].data);
      }
    }
    for (int u = parentUsers_.first(key); u >= 0; u = parentUsers_.next[u]) {
      if (refreshed.lookup_ptr(u)) {
        continue;
      }
      const SceneMember &m = members_[u];
      const BlockHandle hint = m.parent >= 0 ? members_[m.parent].handle : BlockHandle();
      const BlockHandle p = liveBlock(lib, m.parentId, hint);
      const int parent = p ? index_->find(p) : -1;
      if (p && parent < 0) {
        return Patch::Full;
      }
      if (parent != m.parent) {
        parentUsers.append(u);
        newParents.append(parent);
      }
    }
  }

  /* Foreign code may have deleted a block looked at before it ran. */
  const auto gone = [&](const SceneMember &m) {
    return !live(lib, m.handle) || (m.data && !live(lib, m.data));
  };
  for (const Refreshed &r : atPlaces) {
    if (gone(r.now)) {
      return Patch::Full;
    }
  }
  for (const SceneMember &m : dataNow) {
    if (gone(m)) {
      return Patch::Full;
    }
  }

  /* 5. Apply. From here a place that would go makes the full path look up again. */
  bool structure = false;
  Vector<int> left; /* parents that aren't members, which a place left */
  const auto reparent = [&](int i, int parent) {
    const int was = members_[i].parent;
    if (was == parent) {
      return;
    }
    structure = true;
    if (was >= 0 && !members_[was].member) {
      left.append(was);
    }
  };
  for (Refreshed &r : atPlaces) {
    const int i = r.place;
    const SceneMember &was = members_[i];
    reparent(i, r.now.parent);
    parentUsers_.remove(keyOf(clients, was.parentId), i);
    parentUsers_.add(keyOf(clients, r.now.parentId), i);
    dataUsers_.remove(keyOf(clients, was.dataId), i);
    dataUsers_.add(keyOf(clients, r.now.dataId), i);
    r.now.driven = was.driven;
    r.now.parentDepth = was.parentDepth;
    releaseBox(i);
    members_[i] = r.now;
    /* As keepBoxes would: memberFor leaves it out, and the old box has other bounds. */
    deriveBox(lib, i);
    spatialKept_[i] = 0;
    markPlace(i);
  }
  for (int k = 0; k < int(dataUsers.size()); k++) {
    const int u = dataUsers[k];
    releaseBox(u);
    members_[u] = dataNow[k];
    deriveBox(lib, u);
    spatialKept_[u] = 0;
    markPlace(u);
  }
  for (int k = 0; k < int(parentUsers.size()); k++) {
    reparent(parentUsers[k], newParents[k]);
    members_[parentUsers[k]].parent = newParents[k];
    markPlace(parentUsers[k]);
  }
  /* The named blocks' own bounds; other kept boxes stay. */
  for (const BlockId &key : keys) {
    if (const int *box = boxOf_.lookup_ptr(key)) {
      boxes_[*box].valid = false;
    }
  }
  for (int p : left) {
    if (!reachedByMember(lib, p)) {
      return Patch::Rebuild; /* its place would go (stage S3 vacates it) */
    }
  }
  if (structure) {
    /* A new parent may close or open a cycle: its other places are evaluated too. */
    const Vector<uint8_t> wasCyclic = cyclic_;
    sortByParent();
    for (int i = 0; i < n; i++) {
      if (cyclic_[i] != wasCyclic[i]) {
        markPlace(i);
      }
    }
    structure_++;
  }
  counters.patches++;
  return Patch::Patched;
}

} // namespace coredcc::detail
