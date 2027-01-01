#pragma once

/* Scene evaluation. Internal: P5's graph client replaces what run() does. */

#include "coredcc/base/signal.h"
#include "coredcc/lib/provider.h"
#include "coredcc/scene/overrides.h"
#include "coredcc/scene/scene.h"

namespace coredcc::detail {

/** The runtime owner of results by path. */
OwnerKey evaluatedOwner(Runtime &rt);

/** How an interface of a block is found. */
enum class CapMode : uint8_t {
  None,
  /** The block type's own table, with the block's data as `self`. */
  Table,
  /** Asked each time: an override, or the provider's queryInterface. */
  Dynamic,
};

/** Data that all blocks of one type share. Types and tables are never removed. */
struct SceneBlockType {
  TypeId type;
  BlockProvider provider;
  bool hasQuery = false;
  const IfaceTable *transformable = nullptr;
  const IfaceTable *spatial = nullptr;
  /** It implements Invalidation: bounds are kept. */
  bool invalidation = false;
  /** coredcc.Object: the data is an Object. */
  bool object = false;
  /** BlockTypeInfo::askOnEpoch: its kept bounds are asked again at each epoch move. */
  bool askOnEpoch = false;
};

/** What is looked up once for an object, and its place in the hierarchy. */
struct SceneMember {
  BlockHandle handle;
  /** The data block. Null unless Live. */
  BlockHandle data;
  /** As `read` gave them; every evaluation compares them. */
  BlockId parentId;
  BlockId dataId;
  /** The parent's index, or -1. */
  int parent = -1;
  /** Into types_. */
  int type = -1;
  int dataType = -1;
  bool member = false;
  /** The provider drives it (OverrideProvider::Driven), and is asked about it. */
  bool driven = false;
  /** Whether the block's data (and the data of its data block) was null; every evaluation
   * compares this again. */
  bool isNull = false;
  bool dataIsNull = false;
  CapMode transformable = CapMode::None;
  CapMode spatial = CapMode::None;
  CapMode dataSpatial = CapMode::None;
  /** Into boxes_, if the bounds of the block that has them are kept, or -1. */
  int box = -1;
  /** How many are above it; 0 on a cycle. A parent that isn't on the child's cycle is
   * always less deep than the child: the incremental pass goes by depth. */
  int parentDepth = 0;
  /** The transform type it had last. */
  TypeId transformType;
};

/** The bounds of a block, until it changes. */
struct KeptBox {
  Box3d box;
  bool valid = false;
};

/** Places by a block id they name: doubly linked lists, so that a place moves from one
 * list to another in O(1). */
struct PlaceLists {
  litestl::util::Map<BlockId, int> heads;
  litestl::util::Vector<int> next, prev;

  void reset(int n);
  /** Places up to `n`, the new ones in no list. */
  void grow(int n);
  /** `id` must be null (no list), or the one the place isn't in yet. */
  void add(const BlockId &id, int place);
  /** From the list of `id`, which it is in; nothing for a null id. */
  void remove(const BlockId &id, int place);
  int first(const BlockId &id) const
  {
    const int *h = heads.lookup_ptr(id);
    return h ? *h : -1;
  }
};

/** An object that is evaluated together with others of its type and level. */
struct BatchItem {
  bool done = false;
  ObjectInfo info;
  TransformState state;
  EvalStatus status = EvalStatus::Ok;
};

/** Where the memory of an object was in the last evaluation: its record, its data, the
 * record and data of its data block, and its channels, which are outside of an Object
 * with more than 16. Only ever prefetched: evaluating is mostly waiting for memory. */
struct PrefetchHint {
  uintptr_t at[5] = {};
};

/** What makes lookups stale. */
struct LookupKey {
  uint64_t epoch = 0;
  int tables = 0;
  uint64_t clients = 0;

  bool operator==(const LookupKey &b) const = default;
};

class SceneEvaluator {
public:
  Scene::Counters counters;
  Scene::Changes changes;
  SceneBvh bvh;
  const litestl::util::Vector<BlockHandle> none;

  /** Evaluates, and makes the results the last ones if they differ, with their BVH. Opens
   * the EvaluationScope; the no-collect is the caller's. The first foreign exception goes
   * to `foreign`. `sceneBlock` is the scene's block, whose reports of its member cells
   * the Scene counts. */
  Status run(const Scene &scene,
             BlockHandle sceneBlock,
             const Library &lib,
             const OverrideProvider::Driven &driven,
             bool &changed,
             Status &foreign);
  /** The scene's members may be others (a restore): the next run looks them up again,
   * and evaluates everything. */
  void invalidate()
  {
    valid_ = false;
  }
  /** Of the last results. */
  std::span<const BlockHandle> children(BlockHandle h) const;
  const litestl::util::Vector<BlockHandle> &recorded(const Library &lib) const;

  /** The last results. */
  const EvaluatedStore &front() const
  {
    return stores_[front_];
  }

private:
  enum class Pass { Same, Changed, Stale };
  /** What patch() did: nothing (the full path may still find the lookups valid), or
   * patched them. */
  enum class Patch { Full, Patched };
  /** Writes the back store, if anything differs from the front one. `incremental`: only
   * what is dirty (`dirty`, the places notified before the pass), below what moved, or
   * has bounds that aren't kept (evaluateDirty). */
  Pass evaluateAll(const Scene &scene,
                   const Library &lib,
                   bool incremental,
                   const litestl::util::Vector<int> &dirty,
                   Status &foreign);
  /** One place of a pass, which isn't vacant; `ahead`, a place to prefetch, or -1. False:
   * Stale. */
  bool evaluatePlace(const Library &lib,
                     int ahead,
                     int i,
                     OverrideProvider *provider,
                     double time,
                     bool differs,
                     Status &foreign,
                     const TransformType *&lastType,
                     ObjectEval &e);
  EvalStatus evaluateOne(const Library &lib,
                         BlockHandle h,
                         OverrideProvider *provider,
                         const TransformType *type,
                         double time,
                         const TransformState &parent,
                         TransformState &out,
                         Status &foreign);
  Box3d boundsOf(Runtime &rt, const SceneMember &m, Spatial &sp, Status &foreign);
  void keepBoxes(const Library &lib);
  void forgetBoxes();
  /** Member i's kept box, as keepBoxes finds it, with the box's count of users. */
  void deriveBox(const Library &lib, int i);
  /** Member i no longer uses its box; a box that nobody uses goes. */
  void releaseBox(int i);
  /** The data block's part of a lookup: its handle, type, null flag and Spatial mode. */
  void lookUpData(const Library &lib, SceneMember &m, BlockHandle hint);
  /** Evaluates those of a level whose types have evaluateMany, in order_[from, to), into
   * batch_. */
  void evaluateLevel(const Library &lib,
                     int from,
                     int to,
                     OverrideProvider *provider,
                     double time,
                     const litestl::util::Vector<ObjectEval> &results,
                     Status &foreign);
  bool stillValid(const Scene &scene, const Library &lib) const;
  /** Sets SceneMember::driven, if the set or the layout moved. True if it did. */
  bool markDriven(const Library &lib, const OverrideProvider::Driven &driven);

  /* ---- patching the lookups of what a change named (evaluator_patch.cc) ---- */

  /** Reads the Library's change log since the last run, and patches the lookups of the
   * blocks it names: places are vacated, taken again, taken by others, or appended. */
  Patch patch(const Scene &scene, BlockHandle sceneBlock, const Library &lib);
  /** Whether a member reaches place `p`, a parent that isn't one, through parents. */
  bool reachedByMember(const Library &lib, int p) const;

  /* ---- stable places (evaluator_places.cc) ---- */

  /** Place i, of the block `id`, becomes vacant: out of the lists, its box released, its
   * children without a parent. Its parent and its children go to `suspects`, places that
   * may not be needed any more. */
  void vacatePlace(const Library &lib,
                   int i,
                   const BlockId &id,
                   litestl::util::Vector<int> &suspects);
  /** Vacates each of `suspects` that isn't a member and that no member reaches, and then
   * its parent the same way. */
  void vacateUnneeded(const Library &lib, litestl::util::Vector<int> &suspects);
  /** A place for the block of canonical id `key`: the one it left, if still vacant, else
   * another vacant one, else a new one at the end. */
  int takePlace(const BlockId &key);
  /** Every array by place has `n` places. */
  void growPlaces(int n);
  /** Place i holds another handle (or none) at the next swap. */
  void reindex(int i)
  {
    if (!reindex_[i]) {
      reindex_[i] = 1;
      reindexed_.append(i);
    }
  }
  /** At the swap: the index gets the handles of the places that patch() changed, vacated
   * places first. */
  void applyIndex();

  /* ---- the hierarchy by place (evaluator_tree.cc) ---- */

  /** After lookUp: the child lists and the depths, from order_ and cyclic_. */
  void linkTree();
  /** Place i's parent becomes `parent`, the one way a patch changes a parent: i moves
   * from one child list to another. A cycle it was on breaks, and its places lose their
   * cycle flags until settleTree. */
  void setParent(int i, int parent);
  /** After a patch's setParent calls: finds the cycles they closed by walking up from
   * each place they touched, sets the depths of what is below those places, and marks
   * the places whose cycle flag changed. */
  void settleTree();
  /** Place i's cycle flag may change in this patch: remembers what it was. */
  void touch(int i);
  /** A full pass after a patch that changed parents or places sorts order_ again. */
  void sortStale();

  /* ---- the incremental pass (evaluator_walk.cc) ---- */

  /** The pass over what changed, places by depth, starting from the places that are
   * dirty, being taken or vacated, failed last time, asked for bounds each pass, or use
   * a box invalidated since the last pass. A place whose state moved adds its
   * children. */
  Pass evaluateDirty(const Library &lib,
                     OverrideProvider *provider,
                     double time,
                     const litestl::util::Vector<int> &dirty,
                     Status &foreign);
  /** Place i is visited in the walk that runs, once, in order of depth. */
  void queuePlace(int i);
  /** The bounds alone, of a place that is otherwise as it was. False: Stale. */
  bool boundsOnly(const Library &lib, int i, Status &foreign);
  /** Box b isn't valid: the users of it ask again in the next pass. */
  void invalidateBox(int b);
  /** Box b is in staleBoxes_, if it isn't already. */
  void listBox(int b);
  /** Place i's bounds may now be asked for in every pass: it goes on eachPass_. */
  void noteEachPass(int i);
  /** After a pass that changed these places: those that failed go on failed_. */
  void noteFailed(std::span<const int32_t> places);
  /** After a full pass, whose results are `results`: the lists of the next walk, from
   * scratch. */
  void rebuildWalkLists(const litestl::util::Vector<ObjectEval> &results);
  /** Every list of the walk empty, for `n` places (a full lookup). */
  void resetWalk(int n);
  /** Place i uses box b: into the box's list of users, or out of it. */
  void linkBoxUser(int i, int b);
  void unlinkBoxUser(int i, int b);
  /** The audit's: the child lists against the parents, and the walk's lists. */
  Status auditTree() const;
  Status auditWalkLists() const;
  /** SceneSettings::auditLookups: compares the lookups with a fresh lookup. Internal if
   * they differ, naming the block and what differs. Its calls aren't counted. */
  Status audit(const Scene &scene, const Library &lib);
  Status auditPlaces(const Scene &scene, const Library &lib);
  Status auditVacant() const;

  /* ---- part B: what changed since the last pass (evaluator_dirty.cc) ---- */

  /** The listener's: a notification of a block. */
  void markDirty(const BlockId &id);
  /** After lookUp: the places by block id, nothing dirty, and a full pass next. */
  void indexPlaces(const Library &lib);
  /** Place i is evaluated in the next pass. */
  void markPlace(int i)
  {
    if (dirty_[i] != 1) {
      dirty_[i] = 1;
      dirtyList_.append(i);
    }
  }
  /** Whether the bounds of member i are asked for in every pass. */
  bool boundsEachPass(const SceneMember &m) const
  {
    return m.box >= 0 ? boxStale_[m.box] != 0 : unkeptBounds(m);
  }
  /** Whether it has bounds that no box keeps: they are asked for in every pass. */
  static bool unkeptBounds(const SceneMember &m)
  {
    return m.handle && m.box < 0 && (m.data || m.spatial != CapMode::None);
  }
  /** Brings the back store up to the front one, at the places where they differ. */
  void syncBack();
  /** After a pass: what is dirty now is what was notified during it. */
  void clearDirty(const litestl::util::Vector<int> &before);
  /** The provider for member i, or null if it doesn't drive it. */
  OverrideProvider *providerFor(int i, OverrideProvider *provider) const
  {
    return provider && (drivenAll_ || members_[i].driven) ? provider : nullptr;
  }
  void lookUp(const Scene &scene, const Library &lib);
  /** `before` is what was found for it last time, if anything. */
  SceneMember
  memberFor(const Library &lib, BlockHandle h, bool inScene, const SceneMember *before);
  int typeFor(const Library &lib, TypeId type);
  void sortByParent();
  /** Parents before children, and which are on a cycle. */
  static void orderByParent(const litestl::util::Vector<SceneMember> &members,
                            litestl::util::Vector<int> &order,
                            litestl::util::Vector<uint8_t> &cyclic);
  void sortByDepth();

  litestl::util::Vector<SceneBlockType, 4> types_;
  /** By place. A vacant place has a null handle (the evaluator plan's §5.5). */
  litestl::util::Vector<SceneMember> members_;
  litestl::util::Vector<PrefetchHint> hints_;
  /** How many members lookUp found: the first places, in the scene's order, while
   * dense_. */
  int inScene_ = 0;
  /** The places are as lookUp laid them out: no patch vacated, took or appended one, or
   * made a member of a parent. stillValid needs it. */
  bool dense_ = true;
  /** Vacant places. Above max(64, places / 4), the next revalidation looks up and lays
   * the places out again (compaction). */
  int vacant_ = 0;
  /** Vacant places to take, a stack; a flag per place for whether it is on it (one that
   * was taken again since is skipped). */
  litestl::util::Vector<int> freePlaces_;
  litestl::util::Vector<uint8_t> onFree_;
  /** The place each block left, by canonical id, and the id that left each place: undo
   * takes the same place again. */
  litestl::util::Map<BlockId, int> leftPlace_;
  litestl::util::Vector<BlockId> leftBy_;
  /** Places whose handle in the index changes at the next swap, and a flag per place. A
   * pass evaluates them, and lists them as changed even if their result is the same. */
  litestl::util::Vector<int> reindexed_;
  litestl::util::Vector<uint8_t> reindex_;
  /** Parents before children, for full passes. With batches, in the order of their
   * depths. A patch that changes parents or places leaves it to the next full pass to
   * sort again (orderStale_). */
  litestl::util::Vector<int> order_;
  bool byDepth_ = false;
  bool orderStale_ = false;
  /** Children by place: each place's first child, and the next and previous sibling of
   * each. Every place with a parent is in its parent's list, on a cycle or not; a vacant
   * place is in none, and has none. */
  litestl::util::Vector<int> childHead_;
  litestl::util::Vector<int> siblingNext_;
  litestl::util::Vector<int> siblingPrev_;
  /** The places a patch's setParent calls touched, with the cycle flag each had before,
   * and a flag per place. */
  litestl::util::Vector<int> touched_;
  litestl::util::Vector<uint8_t> touchedCyclic_;
  litestl::util::Vector<uint8_t> touchedFlag_;
  /** settleTree's marks: the walk up that last reached a place, and the session whose
   * walk down set its depth. Counted up, never cleared. */
  litestl::util::Vector<uint64_t> walkAt_;
  litestl::util::Vector<uint64_t> doneAt_;
  uint64_t walkNow_ = 0;
  litestl::util::Vector<BatchItem> batch_;
  /** Blocks whose bounds are kept, by id: a change of one makes its box invalid. */
  litestl::util::Map<BlockId, int> boxOf_;
  litestl::util::Vector<KeptBox> boxes_;
  /** Each box's block, and how many places use it; boxes that none use, to reuse. */
  litestl::util::Vector<BlockId> boxBlock_;
  litestl::util::Vector<int> boxUsers_;
  litestl::util::Vector<int> freeBoxes_;
  /** Boxes of askOnEpoch types, forgotten at each move of the epoch; a flag per box. */
  litestl::util::Vector<int> askBoxes_;
  litestl::util::Vector<uint8_t> boxAsks_;
  /** Each box's places: the first, and by place the next and previous user. */
  litestl::util::Vector<int> boxHead_;
  litestl::util::Vector<int> boxNext_;
  litestl::util::Vector<int> boxPrev_;
  /** Boxes invalidated since the last pass, and a flag per box: every box in use that
   * isn't valid is on it. The incremental pass asks their users again. */
  litestl::util::Vector<int> staleBoxes_;
  litestl::util::Vector<uint8_t> boxListed_;
  ScopedConnection changeListener_;
  /** Moves when a full lookup lays the places out again. */
  uint64_t layout_ = 0;
  /** Moves when parents may be others: a full lookup, or a patch that changed one. And
   * what it was for the last results, which children() keys its lists on. */
  uint64_t structure_ = 0;
  uint64_t frontStructure_ = 0;
  /** children(): the handles, and where those of each place begin; the roots are the
   * last. */
  mutable litestl::util::Vector<BlockHandle> children_;
  mutable litestl::util::Vector<int> firstChild_;
  mutable uint64_t childrenOf_ = ~uint64_t(0);
  /** recorded(), at an epoch and a version. A loop over the paths asks for it at each
   * step. */
  mutable litestl::util::Vector<BlockHandle> recorded_;
  mutable uint64_t recordedEpoch_ = 0;
  mutable uint64_t recordedVersion_ = 0;
  /** 1 for the members of a cycle. */
  litestl::util::Vector<uint8_t> cyclic_;
  /** The front store's; patched at the swap (applyIndex). */
  std::shared_ptr<HandleIndex> index_;
  LookupKey key_;
  bool valid_ = false;
  /* What markDriven last saw, and the driven ids, canonical: a new place is driven if its
   * block's id is one. */
  litestl::util::Map<BlockId, char> drivenIds_;
  bool drivenAll_ = true;
  uint64_t drivenVersion_ = 0;
  uint64_t drivenLayout_ = ~uint64_t(0);
  /** Where the last run began to read the Library's change log. */
  uint64_t cursor_ = 0;
  /** Scene::membersRebuilt_ as the last run saw it: a rebuild since means the counts
   * may say otherwise than the reports did, so nothing is patched. */
  uint64_t countsSeen_ = ~uint64_t(0);
  ChannelBlock scratch_;
  ChannelOverrides overrides_;
  /** The places that differ, of the pass that runs. */
  litestl::util::Vector<int32_t> differing_;
  EvaluatedStore stores_[2];
  int front_ = 0;

  /* Part B. */
  litestl::util::Map<BlockId, int> placeOf_;
  litestl::util::Vector<uint8_t> dirty_;
  litestl::util::Vector<int> dirtyList_;
  /** The places whose state differs in this pass, for their children. */
  litestl::util::Vector<uint8_t> moved_;
  litestl::util::Vector<int> movedList_;
  /** The next pass evaluates everything. */
  bool full_ = true;
  double lastTime_ = 0.0;
  /** Where the back store differs from the front one; all of it if backAll_. */
  litestl::util::Vector<int32_t> backDiff_;
  bool backAll_ = true;
  /** Kept boxes that weren't valid when the pass began: all who share one ask again. */
  litestl::util::Vector<uint8_t> boxStale_;
  /** The incremental pass's places to visit: a heap by depth, then place; a flag per
   * place, and the places flagged. */
  litestl::util::Vector<uint64_t> heap_;
  litestl::util::Vector<uint8_t> queued_;
  litestl::util::Vector<int> queuedList_;
  /** Places whose bounds no box keeps (unkeptBounds), and places whose last result is
   * ModelFailed: the incremental pass visits them each time. A flag per place. Lazy:
   * a place that no longer is one leaves when the pass comes to it. */
  litestl::util::Vector<int> eachPass_;
  litestl::util::Vector<uint8_t> eachPassListed_;
  litestl::util::Vector<int> failed_;
  litestl::util::Vector<uint8_t> failedListed_;
  /** Each member's Spatial, when it is a table's: it is kept until the lookups move. */
  litestl::util::Vector<Spatial> spatial_;
  litestl::util::Vector<uint8_t> spatialKept_;
  /** The places by the data and the parent that `read` gave: canonical ids, whether they
   * resolve or not, so a block that comes back reaches the places that name it. */
  PlaceLists dataUsers_;
  PlaceLists parentUsers_;
};

} // namespace coredcc::detail
