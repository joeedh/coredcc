/* Patching the lookups for the blocks that a change named, instead of looking every object
 * up again after a move of the Library's epoch (docs/plans/2026-12-13-evaluator-structural-
 * changes.md, §5.4-§5.6; stages S2 and S3). A block that goes leaves a vacant place, one
 * that comes takes one (evaluator_places.cc). The rule this relies on: what a block answers
 * changes only with a notification of it, or with an epoch move that names it. */
#include "coredcc/lib/change_log.h"
#include "coredcc/scene/evaluator_util.h"

#include <algorithm>

namespace coredcc::detail {

using litestl::util::Map;
using litestl::util::Vector;
using namespace eval;

namespace {

/* A block an entry names, as it was then; or, not `refresh`, a target of the scene's
 * member-cell reports, whose membership alone is checked. */
struct Named {
  BlockHandle h;
  BlockId id;
  bool refresh;
};

/* A place whose block was named, or a block that takes a place (place -1 until it has
 * one): what a lookup finds for it now, and the block its parent resolves to. */
struct Looked {
  int place;
  BlockHandle h;
  BlockId id;
  bool member;
  SceneMember now;
  BlockHandle parent;
};

/* A place whose parent resolves to another block. */
struct Reparented {
  int place;
  BlockHandle parent;
};

} // namespace

SceneEvaluator::Patch
SceneEvaluator::patch(const Scene &scene, BlockHandle sceneBlock, const Library &lib)
{
  const int n = int(members_.size());
  const int limit = std::max(64, n / 8);
  if (vacant_ > std::max(64, n / 4)) {
    return Patch::Full; /* the full path lays the places out again: compaction */
  }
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
  const uint64_t read = lib.changeLog().newest();

  /* 2. Candidates: the blocks named, and the targets of the scene's member-cell reports. */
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
      blocks.append(Named{e.h, e.id, true});
    }
  }
  if (int(blocks.size() + memberTargets.size()) > limit) {
    return Patch::Full;
  }
  for (const BlockId &id : memberTargets) {
    const BlockHandle h = lib.find(id);
    const Datablock *b = lib.get(h);
    if (b && seenBlocks.add(h, 0)) {
      blocks.append(Named{h, b->id(), false});
    }
  }

  /* 3. What becomes of each: its place goes, it is looked up again, its membership flips,
   * or it takes a place. `keys` are the ids whose users are resolved again. */
  Vector<int> gone;
  Vector<BlockId> goneIds;
  Map<int, char> goneAt;
  Vector<Looked> looks;
  Map<BlockHandle, int> adding; /* into looks */
  Vector<int> flips;
  Vector<BlockId> keys;
  Map<BlockId, char> seenKeys;
  const auto addKey = [&](const BlockId &id) {
    const BlockId key = keyOf(clients, id);
    if (seenKeys.add(key, 0)) {
      keys.append(key);
    }
  };
  for (const Named &c : blocks) {
    const int at = index_->find(c.h);
    const Datablock *b = live(lib, c.h);
    if (!b || b->id() != c.id) {
      if (at >= 0) {
        gone.append(at); /* deleted, destroyed, or taken away by its host */
        goneIds.append(c.id);
        goneAt.add(at, 0);
      }
      addKey(c.id);
      continue;
    }
    if (c.refresh) {
      addKey(c.id);
    }
    const bool member = scene.memberCells(keyOf(clients, c.id)) > 0;
    if (at >= 0 && c.refresh) {
      looks.append(Looked{at, c.h, c.id, member, SceneMember(), BlockHandle()});
    } else if (at >= 0 && members_[at].member != member) {
      flips.append(at);
    } else if (at < 0 && member) {
      adding.add(c.h, int(looks.size()));
      looks.append(Looked{-1, c.h, c.id, true, SceneMember(), BlockHandle()});
    }
  }

  /* A parent that has no place takes one, as lookUp would give it. */
  bool full = false;
  const auto needParent = [&](BlockHandle p) {
    const int at = p ? index_->find(p) : -1;
    full = full || (at >= 0 && goneAt.lookup_ptr(at));
    if (!p || at >= 0 || adding.lookup_ptr(p)) {
      return;
    }
    const BlockId id = lib.get(p)->id();
    const bool member = scene.memberCells(keyOf(clients, id)) > 0;
    adding.add(p, int(looks.size()));
    looks.append(Looked{-1, p, id, member, SceneMember(), BlockHandle()});
  };
  Map<int, char> refreshed;
  for (const Looked &r : looks) {
    if (r.place >= 0) {
      refreshed.add(r.place, 0);
    }
  }
  /* The places that name a named block as their parent: it may resolve otherwise now. */
  Vector<Reparented> reparented;
  for (const BlockId &key : keys) {
    for (int u = parentUsers_.first(key); u >= 0; u = parentUsers_.next[u]) {
      if (refreshed.lookup_ptr(u) || goneAt.lookup_ptr(u)) {
        continue;
      }
      const SceneMember &m = members_[u];
      const BlockHandle was = m.parent >= 0 ? members_[m.parent].handle : BlockHandle();
      const BlockHandle p = liveBlock(lib, m.parentId, was);
      if (p != was) {
        reparented.append(Reparented{u, p});
        needParent(p);
      }
    }
  }

  /* 4. Look the named places up again, and the blocks that take a place, with the parents
   * they need. Foreign code in a `read` may delete and destroy any block, so each is
   * checked again just before. Nothing is changed yet. */
  for (int k = 0; k < int(looks.size()) && !full; k++) {
    if (int(looks.size()) > limit) {
      return Patch::Full;
    }
    const Looked r = looks[k]; /* looks grows */
    const Datablock *b = live(lib, r.h);
    if (!b || b->id() != r.id) {
      return Patch::Full;
    }
    const SceneMember *was = r.place >= 0 ? &members_[r.place] : nullptr;
    const SceneMember now = memberFor(lib, r.h, r.member, was);
    const BlockHandle hint =
        was && was->parent >= 0 ? members_[was->parent].handle : BlockHandle();
    const BlockHandle p = liveBlock(lib, now.parentId, hint);
    looks[k].now = now;
    looks[k].parent = p;
    needParent(p);
  }
  if (full) {
    return Patch::Full;
  }
  /* The places that name a named block as their data. */
  Vector<int> dataUsers;
  Vector<SceneMember> dataNow;
  Map<int, char> seenData;
  for (const BlockId &key : keys) {
    for (int u = dataUsers_.first(key); u >= 0; u = dataUsers_.next[u]) {
      if (!refreshed.lookup_ptr(u) && !goneAt.lookup_ptr(u) && seenData.add(u, 0)) {
        dataUsers.append(u);
        dataNow.append(members_[u]);
        lookUpData(lib, dataNow.last(), members_[u].data);
      }
    }
  }

  /* 5. Foreign code may have changed what was looked at before it ran: deleted a block,
   * or brought back one whose place goes. */
  if (lib.changeLog().newest() != read) {
    return Patch::Full;
  }
  const auto dead = [&](BlockHandle h) { return h && !live(lib, h); };
  for (const Looked &r : looks) {
    if (dead(r.h) || dead(r.now.data) || dead(r.parent)) {
      return Patch::Full;
    }
  }
  for (const SceneMember &m : dataNow) {
    if (dead(m.handle) || dead(m.data)) {
      return Patch::Full;
    }
  }
  for (const Reparented &r : reparented) {
    if (dead(r.parent)) {
      return Patch::Full;
    }
  }

  /* 6. Apply. Nothing calls foreign code from here. */
  const Vector<uint8_t> wasCyclic = cyclic_;
  Vector<int> suspects; /* places that may not be needed any more */
  bool structure = false;
  for (int k = 0; k < int(gone.size()); k++) {
    vacatePlace(lib, gone[k], goneIds[k], suspects);
  }
  for (Looked &r : looks) {
    if (r.place < 0) {
      r.place = takePlace(keyOf(clients, r.id));
    }
  }
  const auto placeOfBlock = [&](BlockHandle p) {
    if (!p) {
      return -1;
    }
    const int *k = adding.lookup_ptr(p);
    return k ? looks[*k].place : index_->find(p);
  };
  const auto reparent = [&](int i, int parent) {
    const int was = members_[i].parent;
    if (was != parent) {
      structure = true;
      if (was >= 0) {
        suspects.append(was);
      }
    }
    members_[i].parent = parent;
  };
  for (Looked &r : looks) {
    const int i = r.place;
    SceneMember &m = members_[i];
    if (m.handle) {
      parentUsers_.remove(keyOf(clients, m.parentId), i);
      dataUsers_.remove(keyOf(clients, m.dataId), i);
      r.now.driven = m.driven;
      r.now.parentDepth = m.parentDepth;
      r.now.parent = m.parent;
      if (m.member && !r.member) {
        suspects.append(i);
      }
      /* As keepBoxes would: memberFor leaves it out, and the old box has other bounds. */
      releaseBox(i);
    } else {
      r.now.driven = drivenIds_.lookup_ptr(keyOf(clients, r.id)) != nullptr;
      r.now.parent = -1;
      placeOf_.add(r.id, i);
      hints_[i] = PrefetchHint();
      if (!r.member) {
        suspects.append(i); /* a parent, while a member reaches it */
      }
    }
    parentUsers_.add(keyOf(clients, r.now.parentId), i);
    dataUsers_.add(keyOf(clients, r.now.dataId), i);
    m = r.now;
    deriveBox(lib, i);
    spatialKept_[i] = 0;
    markPlace(i);
  }
  for (const Looked &r : looks) {
    reparent(r.place, placeOfBlock(r.parent));
  }
  for (int at : flips) {
    members_[at].member = !members_[at].member;
    markPlace(at);
    if (!members_[at].member) {
      suspects.append(at);
    }
  }
  for (const Reparented &r : reparented) {
    reparent(r.place, placeOfBlock(r.parent));
    markPlace(r.place);
  }
  for (int k = 0; k < int(dataUsers.size()); k++) {
    const int u = dataUsers[k];
    const SceneMember &now = dataNow[k];
    SceneMember &m = members_[u];
    releaseBox(u);
    m.data = now.data; /* the data part only: the parent may have changed above */
    m.dataType = now.dataType;
    m.dataIsNull = now.dataIsNull;
    m.dataSpatial = now.dataSpatial;
    deriveBox(lib, u);
    spatialKept_[u] = 0;
    markPlace(u);
  }
  /* The named blocks' own bounds; other kept boxes stay. */
  for (const BlockId &key : keys) {
    if (const int *box = boxOf_.lookup_ptr(key)) {
      boxes_[*box].valid = false;
    }
  }
  vacateUnneeded(lib, suspects);
  const bool placed = reindexed_.size() > 0;
  dense_ = dense_ && !placed && flips.size() == 0;
  if (structure || placed) {
    /* A new parent may close or open a cycle: its other places are evaluated too. */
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
