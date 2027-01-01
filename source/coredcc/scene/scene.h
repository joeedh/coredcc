#pragma once

#include "coredcc/props/unit_settings.h"
#include "coredcc/scene/evaluated.h"
#include "coredcc/scene/object.h"
#include "coredcc/scene/scene_bvh.h"

#include "litestl/util/map.h"
#include "litestl/util/vector.h"

#include <memory>
#include <span>

namespace coredcc {

/** coredcc's own scene: a block of type kSceneType. */
inline constexpr const char *kSceneType = "coredcc.Scene";

struct EvaluateResult;

namespace detail {
class SceneEvaluator;
}

/**
 * The data of a `coredcc.Scene`: which objects are in it, in order, which one is active,
 * which are selected, and the time.
 *
 * - A block is a member once. Cells that were written behind the scene's back may name
 * one twice: it counts once, and is listed where it is first.
 * - Objects are referenced with OptStrong cells. One that isn't Live (deleted, or its
 * host took it away) stays in its place and isn't listed. A cell whose object has no
 * record any more goes with the next call of `prune`, which the membership commands make
 * when records went.
 * - A scene is a GC root (newScene sets BlockFlags::Root).
 * - The objects of a scene, not their parents, are what is evaluated for it. A parent
 * that isn't in the scene is evaluated too.
 */
class Scene {
public:
  Scene();
  ~Scene();
  Scene(const Scene &) = delete;
  Scene &operator=(const Scene &) = delete;

  /** The scene of a block, or null unless it is a Live coredcc.Scene. */
  static Scene *of(const Library &lib, BlockHandle h);

  /* ---- members ----
   *
   * The methods that change cells take `scene`, the block whose data this is, and report
   * each cell they add or remove to the Library's relations index as a delta. A handle
   * whose data isn't this scene (a scene in no block) reports nothing; the epoch moves
   * all the same. */

  /** The Live objects, in order. Valid until something changes. */
  const litestl::util::Vector<BlockHandle> &objects(const Library &lib) const;
  /** Whether a block is a member, Live or not. */
  bool contains(const Library &lib, BlockHandle h) const
  {
    return indexOf(lib, h) >= 0;
  }
  /** Its place among all members, or -1. */
  int indexOf(const Library &lib, BlockHandle h) const;
  int indexOf(const Library &lib, const BlockId &id) const;
  /** Adds a block; at the end for `index` -1. Does not check that the block is
   * Transformable: one that isn't sits at the origin. AlreadyExists for a member. (One
   * that cells written behind the scene's back name is found out after `contains`, or the
   * like, was asked since: it is in two cells then, which is the same.) */
  Status add(Library &lib, BlockHandle scene, BlockHandle h, int index = -1);
  /** Removes a member: the place it had. NotFound otherwise. */
  Result<int> remove(Library &lib, BlockHandle scene, const BlockId &id);

  /** Where a member was: the place, and the member before it, if any. */
  struct Place {
    BlockId id;
    BlockId previous;
    int index = 0;
  };
  /** Removes several in one pass: where they were, in order. All or none; NotFound if one
   * isn't a member. An id may be there twice. */
  Result<litestl::util::Vector<Place>>
  removeMany(Library &lib, BlockHandle scene, std::span<const BlockId> ids);
  /** Reverses removeMany: puts each block behind the member that preceded it. A block
   * whose predecessor is no longer a member goes to its old index. Those without a record
   * and those that are members are left out; the first one is the error. */
  Status putBack(Library &lib, BlockHandle scene, std::span<const Place> places);
  /** Adds several at the end, in one pass. All or none; fails as `add`, and for one that
   * is there twice. */
  Status addMany(Library &lib, BlockHandle scene, std::span<const BlockHandle> blocks);

  /** Drops cells that are null or double, or whose block has no record. Returns how many.
   */
  int prune(Library &lib, BlockHandle scene);
  /** The same, unless no record went since the last time. */
  void pruneRemoved(Library &lib, BlockHandle scene);
  /** All cells, for reading. */
  const litestl::util::Vector<RefCell> &cells() const
  {
    return cells_;
  }

  /* ---- active and selection ---- */

  /** The active object, or null unless it is Live and a member. */
  BlockHandle active(const Library &lib) const
  {
    const BlockHandle h = lib.resolveRef(active_.cell());
    return h && contains(lib, h) ? h : BlockHandle();
  }
  /** Write it with Library::writeRef(scene, cell, id), naming the scene's block. */
  RefCell &activeCell()
  {
    return active_.cell();
  }
  /** The selected Live objects that are members, in the order they were selected. Valid
   * until something changes. */
  const litestl::util::Vector<BlockHandle> &selected(const Library &lib) const;
  /** The cells, with those that aren't Live. */
  const litestl::util::Vector<RefCell> &selection() const
  {
    return selection_;
  }
  /** Replaces the selection. Duplicates are dropped. */
  void setSelection(Library &lib,
                    BlockHandle scene,
                    const litestl::util::Vector<BlockId> &ids);

  /* ---- time ---- */

  double frame = 0.0;
  /** Display units, the frame rate and the frame at time 0. */
  UnitSettings units;
  /** In seconds. */
  double time() const
  {
    return units.timeOf(frame);
  }

  /* ---- evaluation ---- */

  /** What the last evaluateScene found for an object of this scene, or a parent of one.
   * False, with `out` unchanged, if it wasn't there: also for an object that was deleted,
   * or left the scene, before that evaluation. */
  bool evaluated(BlockHandle h, ObjectEval &out) const;
  /** Objects evaluated last time, by place: the members that were Live, and parents of
   * them that aren't members, in no particular order (not the scene's, and members aren't
   * first). An object keeps its place while it stays. A null handle is a vacant place:
   * the object there left (deleted, taken away by its host, or no longer needed) and none
   * has taken the place yet; its result is EvalStatus::Vacant. A full lookup lays the
   * places out again, without vacant ones (Changes::all). Valid until the next
   * evaluation. */
  const litestl::util::Vector<BlockHandle> &evaluatedObjects() const;
  /** Those that still have a record. Valid until something changes. */
  const litestl::util::Vector<BlockHandle> &recordedObjects(const Library &lib) const;
  /** The results themselves, by place, vacant places included. Valid until the next
   * evaluation. */
  std::span<const ObjectEval> results() const;
  /** The children of an object in the last evaluation, in the order of their places; for
   * a null handle those that have no parent there, or are on a cycle. Never a vacant
   * place. Valid until the next evaluation. */
  std::span<const BlockHandle> children(BlockHandle h) const;

  /** What evaluateScene did, counted since the scene was made. Always on, and cheap:
   * tests compare them before and after a step, to count work rather than time it. Calls
   * made by the audit (SceneSettings::auditLookups) aren't counted. */
  struct Counters {
    /** evaluateScene calls that reached the evaluator. */
    int evaluations = 0;
    /** Runs that found the Library's epoch, its interface tables or its clients moved
     * since the last one, and patched their lookups or checked whether they still hold. */
    int revalidations = 0;
    /** Full lookups: each asks `memberFor` of every Live member and its parents, and lays
     * the places out again. After a revalidation that finds them stale, and after a pass
     * that finds a `read` answer other than the lookup's (Stale). */
    int rebuilds = 0;
    /** Revalidations that patched the lookups of the blocks the Library's change log
     * named, in place of a full lookup (SceneSettings::patchLookups). */
    int patches = 0;
    /** Objects looked up: their type, interface modes, and `read`'s parent and data. */
    int64_t memberForCalls = 0;
    /** Objects a pass evaluated: `read`, the transform and the bounds. Not those an
     * incremental pass skipped, or whose bounds alone it asked for. A pass that ends
     * Stale counts what it evaluated before, and the pass after it counts again. */
    int64_t objectsEvaluated = 0;
    /** Places a pass went through, evaluated or skipped. A full pass goes through all of
     * them; an incremental one through those notified, taken or vacated, failed last
     * time, or asked for bounds, and the children of those whose state moved. */
    int64_t placesVisited = 0;
    /** Kept boxes an incremental pass looked at to see which were stale: those
     * invalidated since the pass before. */
    int64_t boxesScanned = 0;
    /** How often `objects()` made its list of Live members again: once for each move of
     * the Library's epoch or client generation, by whoever asked first (a command, or
     * the evaluator). */
    int64_t objectsRebuilds = 0;
    /** Results copied into the back store to bring it up to the front one, before an
     * incremental pass: those the last pass changed, or all of them after one that laid
     * the places out again. */
    int64_t placesCopied = 0;
  };
  const Counters &counters() const;

  /** What the last evaluateScene that changed a result changed. */
  struct Changes {
    /** Moves by one with each evaluation that changes a result. Who has seen the version
     * before this one needs only the places. */
    uint64_t version = 0;
    /** The places were laid out again (a full lookup): any may hold another object. */
    bool all = false;
    /** Places in evaluatedObjects, parents before children; empty with `all`. A place is
     * listed when its result changed, and also when it holds another object than before
     * or none (it was vacated, or taken), with an equal result or not. Places past the
     * end of the version before are new, and are all listed. */
    litestl::util::Vector<int32_t> places;
  };
  const Changes &lastChanges() const;
  /** Over the bounds of the last evaluation. */
  const SceneBvh &bvh() const;

  /* ---- files: what this build doesn't know is kept, and written again ---- */

  void write(BlockWriter &out) const;
  /** Fails the reader for a payload that is wrong. */
  void readFrom(BlockReader &in);
  /** BlockProvider::assign: what write() wrote, read into this scene. The members, the
   * selection, the active object, the time and the units are replaced; the evaluator and
   * its last results stay, marked stale, and pointers into the old lists don't survive.
   * On an error nothing has changed. */
  Status assign(BlockReader &in);
  /** A copy for another block, not evaluated. */
  Scene *duplicate() const;
  uint64_t byteSize() const;
  std::span<const BlockEntry> unreadFields() const
  {
    return std::span<const BlockEntry>(fields_.data(), size_t(fields_.size()));
  }

  /** Every reference, for the provider. */
  template <class Fn> void forEachCell(Fn &&fn)
  {
    for (RefCell &c : cells_) {
      fn(c);
    }
    fn(active_.cell());
    for (RefCell &c : selection_) {
      fn(c);
    }
    for (BlockEntry &e : fields_) {
      for (RefCell &c : e.refs) {
        fn(c);
      }
    }
  }

private:
  friend class detail::SceneEvaluator;
  friend Status evaluateScene(Context &ctx, BlockHandle scene, EvaluateResult *result);
  /** `scene` if it is this scene's block, or a null handle: whom to report cells for. */
  BlockHandle ownerOf(const Library &lib, BlockHandle scene) const;
  void ensureIndex(const Library &lib) const;
  /** The same, as of the Library's epoch. */
  void ensureFreshIndex(const Library &lib) const;
  /** As indexOf, but for the epoch. */
  int lookup(const Library &lib, const BlockId &id) const;

  /* Member cells by canonical id, for the evaluator (its plan's §5.3): kept from this
   * scene's own reports of them (RefDelta::members) in the Library's change log. */

  /** Brings memberCount_ up to the change log. It is made again from the cells, which
   * moves membersRebuilt_, when the log doesn't say each change: entries were dropped or
   * one is unnamed, a members rescan, a report of an OptStrong cell of `self` that isn't
   * a member's, a rescan of any kind, or a new client generation. Not while the Library
   * is busy: deferred reports would be counted twice. `self` is this scene's block. */
  void syncMemberCounts(const Library &lib, BlockHandle self) const;
  void rebuildMemberCounts(const Library &lib) const;
  /** Cells of a canonical id, as of the last sync. */
  int memberCells(const BlockId &id) const
  {
    const int *n = memberCount_.lookup_ptr(id);
    return n ? *n : 0;
  }
  /** Internal, naming an id, if memberCount_ isn't what the cells say. */
  Status auditMemberCounts(const Library &lib) const;

  litestl::util::Vector<RefCell> cells_;
  litestl::util::Vector<RefCell> selection_;
  WeakRef<Object> active_;
  litestl::util::Vector<BlockEntry> fields_;

  /* Canonical id to its first place. Remapping, sweeps, a host's undo and whoever calls
   * writeRef write cells behind its back. So it is made again when the number of cells is
   * another one, when a place isn't of the id it is for, and when an id isn't there and
   * the Library's epoch moved. */
  mutable litestl::util::Map<BlockId, int> index_;
  mutable bool indexValid_ = false;
  mutable bool indexDoubles_ = false;
  mutable int indexCount_ = 0;
  mutable uint64_t indexEpoch_ = 0;
  mutable uint64_t indexGeneration_ = 0;
  /** Library::removedCount at the last prune. */
  uint64_t prunedAt_ = ~uint64_t(0);

  mutable litestl::util::Vector<BlockHandle> live_;
  mutable uint64_t liveEpoch_ = 0;
  mutable uint64_t liveGeneration_ = 0;

  mutable litestl::util::Vector<BlockHandle> selected_;
  mutable uint64_t selectedEpoch_ = 0;
  mutable uint64_t selectedGeneration_ = 0;

  mutable litestl::util::Map<BlockId, int> memberCount_;
  mutable bool countsValid_ = false;
  mutable uint64_t countCursor_ = 0;
  mutable uint64_t countGeneration_ = 0;
  mutable uint64_t membersRebuilt_ = 0;

  std::unique_ptr<detail::SceneEvaluator> evaluator_;
};

/** A new, empty Scene. A GC root. */
Result<BlockHandle> newScene(Library &lib, std::string_view name);

/** What evaluateScene did, besides its Status. */
struct EvaluateResult {
  /** It ran to the end: the results are new, or the same. With `done`, its error is an
   * exception of a foreign capability, model or driver, and everything else was computed.
   * Without, the results are the last ones. */
  bool done = false;
  /** A result differs: Scene::lastChanges says which. */
  bool changed = false;
};

/** The Context's scene, or null unless it is a Live coredcc.Scene. */
Scene *activeScene(const Context &ctx);

/**
 * Computes the states and bounds of a scene's objects, from scratch; Scene::evaluated
 * gives them. Hosts call it once a frame, before drawing.
 *
 * - Nothing in the document changes. setValue, commands, graph edits, computeState and
 * this are Busy until it ends; capabilities that read results see the previous ones,
 * complete.
 * - A transform that fails has a status (ObjectEval), and its parent's state stands in.
 * An exception of a foreign capability or model is returned, the first one, with
 * everything else computed.
 * - FailedPrecondition, with the last results kept, when a sticky error is pending, or
 * when an object's `read` answers otherwise each time it is asked.
 * - After it, watchers of `evaluated` hear of it if any result differs.
 * - The bounds of a block whose type implements Invalidation are asked for again after a
 * change of its positions or its topology (invalidateData), another notification of it, a
 * move of the Library's epoch that names it or names nothing, and not otherwise; for a
 * type with BlockTypeInfo::askOnEpoch, after any move of the epoch.
 */
Status evaluateScene(Context &ctx, BlockHandle scene, EvaluateResult *result = nullptr);
/** The Context's scene. */
Status evaluateScene(Context &ctx, EvaluateResult *result = nullptr);

} // namespace coredcc
