#pragma once

/** \file
 * Block snapshot undo: the blocks a command changes, serialized before and after, and
 * restored in place (retired plan 2026-12-02-block-snapshot-undo).
 */

#include "coredcc/api/context.h"
#include "coredcc/command/history_block.h"
#include "coredcc/command/snapshot_store.h"

#include "litestl/util/function.h"
#include "litestl/util/vector.h"

#include <memory>

namespace coredcc {

/**
 * The undo of a command that changes existing blocks, by their bytes. A member of the
 * command:
 *
 * - exec calls `willChange(ctx, h)` for each block it is about to change, before its
 * first sub-command, and `end(ctx)` last. When exec fails after a willChange, an `end`
 * that failed included, it calls `rollback` and returns the error.
 * - Forward the command's undo, redo, checkUndo, checkRedo, byteSize and discard to it,
 * and putBack if the command runs sub-commands.
 * - A command that folds forwards foldFrom to it too. An interactive one calls `end`
 * again in finishInteractive, and may call it during the drag.
 * - The command lists every existing block that it changes itself. Undo code of its own
 * is for state outside blocks (`then`, below). SnapshotAudit checks this in tests.
 * - The executor may call the command's undo after an exec that returned ok but got its
 * outputs wrong (command.h). undo restores the before images, so that copes: also after
 * an `end` that wasn't reached, and also when exec called `rollback` before returning ok,
 * where the before images are restored a second time, and a third when the snapshot is
 * discarded. Each restores the same state, so this is harmless.
 * - Blocks that the command makes aren't listed: CreatedBlocks undoes those. Blocks that
 * a sub-command makes or changes are edited in a later sub-command, not by this command
 * (CommandExecutor's guidance on sub-commands): its before images are taken before any
 * sub-command, and its after images after all of them.
 *
 * A listed block's image is its data and its persistent attachments' data, as their
 * providers serialize them, with their ref tables and schemas: two images differ when a
 * schema does, also with equal bytes. Every type (and every such attachment type)
 * needs `assign` (BlockProvider::assign), which restores in place: the block's
 * record, id, handle and top-level data object stay. Record-level state (name, slots,
 * overrides, which attachments it has) isn't in an image.
 *
 * Images are stored as chunks in the history's SnapshotStore
 * (UndoHistory::snapshotStore), so the bytes one step's after image shares with the next
 * step's before image are stored once, and a small edit of a large block stores a few
 * chunks.
 *
 * A restore:
 * - undo restores before images, the newest listed block first; redo restores after
 * images, the oldest first;
 * - is all or nothing for undo, redo and rollback when the undo mode is Exact or None:
 * each block's state is serialized just before it is restored, and when a block fails,
 * the blocks this call restored get that state back. If that fails too, the slot reports
 * Context::setLeftPartial, and the error names both;
 * - is best effort when the undo mode is BestEffort (a cancel, the executor's
 * destructor): each block on its own, and the errors gathered;
 * - runs `then`, when undo or redo is given one, once the blocks are restored: the
 * command's own undo code. Its failure (its Status, or a sticky error it leaves) puts the
 * blocks back as a block's failure does. A best-effort undo runs it even when a block
 * failed;
 * - notifies each block it restored on the ChangeBus, also after a failure, and reports
 * each to the Library (noteRefsChanged(block)): its references are enumerated again,
 * and the epoch moves.
 *
 * Each image keeps the blocks its ref table names (History pins), and each listed block
 * is kept too, so a purge can't collect it while the step needs it.
 */
class BlockSnapshot {
public:
  BlockSnapshot() = default;
  ~BlockSnapshot();
  BlockSnapshot(BlockSnapshot &&b) noexcept;
  BlockSnapshot &operator=(BlockSnapshot &&b) noexcept;
  BlockSnapshot(const BlockSnapshot &) = delete;
  BlockSnapshot &operator=(const BlockSnapshot &) = delete;

  /**
   * Takes the before image of a Live block. Again for a listed block, it does nothing.
   * - FailedPrecondition after the first sub-command of the running record, or of the
   *   open interactive one ("call willChange for every block before running
   *   sub-commands"), for a block that isn't Live, or in another Library than the first;
   * - Unsupported for a type, or a persistent attachment's type, without `assign`;
   * - OutOfRange for a payload larger than an lz4 chunk can hold.
   */
  Status willChange(Context &ctx, BlockHandle h);
  /**
   * Takes each listed block's after image. Unsupported when a sub-command gave one a
   * persistent attachment whose type has no `assign`: a redo couldn't restore it. A block
   * whose two images are the same is left out of undo and redo (its before image stays,
   * for a later `end`), unless the record ran sub-commands: undoing those may change the
   * block. Cancelling an interactive command restores such a block too, since it may have
   * moved since the last `end`.
   *
   * After it, `size() == 0` says that no listed block changed: a command that changes
   * nothing else can pass that to Context::setChangedNothing. A claim made before `end`
   * is taken back, with a warning, when a listed block did change.
   */
  Status end(Context &ctx);
  using ThenFn = litestl::util::function_ref<Status()>;
  /** Restores the before images. An error becomes the sticky error. */
  void undo(Context &ctx);
  void undo(Context &ctx, ThenFn then);
  /** Restores the after images. FailedPrecondition before `end`. */
  Status redo(Context &ctx);
  Status redo(Context &ctx, ThenFn then);
  /** For the command's putBack: restores the after images (`applied`) or the before ones,
   * best effort. What changed a listed block outside the history since is lost. */
  Status putBack(Context &ctx, bool applied);
  /** Restores the before images best effort, now and once more at the discard, when the
   * sub-commands that ran have been undone. With sub-commands, only the second restore's
   * failure is reported (as a sticky error): the first may fail for what they did. A
   * pending sticky error stays pending. */
  Status rollback(Context &ctx);
  /**
   * The preflight, for the command's checkUndo and checkRedo. Over the blocks that undo
   * or redo would restore:
   * - HistoryLost when the Library is gone, a type has no `assign` any more or an older
   *   version than its image, or a block is gone;
   * - FailedPrecondition for a Context of another Library, a block without data
   * (Detached, a Placeholder), and checkRedo before `end`.
   *
   * What an earlier step of the same undo or redo can change (a block that is gone or has
   * no data) counts only when this command acts first (UndoPreflight::stepsBefore). The
   * restore itself finds out otherwise, and for a set of attachments that differs.
   */
  Status checkUndo(Context &ctx) const;
  Status checkRedo(Context &ctx) const;
  /**
   * Folds a later command's snapshot into this one: each block keeps the first before
   * image and takes the last after image. False, with neither changed, when one of them
   * had no `end` or was rolled back, when their Libraries or stores differ, or when the
   * attachments of a block they share do.
   */
  bool foldFrom(BlockSnapshot &next);
  /**
   * Whether `next` started each block that both list as this snapshot left it: its before
   * image is this one's after image, or this one's before image for a block that `end`
   * found unchanged. When it isn't, something outside the history changed the block in
   * between, and a fold would make one undo take that change back too. Blocks only one of
   * them lists aren't checked. False when either had no `end`, or their stores differ.
   * Changes nothing; a command that folds asks it before foldFrom.
   */
  bool continuedBy(const BlockSnapshot &next) const;
  /** What the images take. The chunks are left out when the history gave the store
   * (UndoHistory::snapshotStore), since it counts the store itself; otherwise each counts
   * at its full size. */
  uint64_t byteSize() const;
  /** Lets go of the images and the blocks. */
  void discard();

  /** The blocks undo and redo restore: those listed, less those `end` found unchanged. */
  int size() const;
  /** The blocks listed. */
  int listed() const
  {
    return int(entries_.size());
  }

private:
  /** The block's data (a null `attachment`), or one persistent attachment's. */
  struct Part {
    TypeId attachment;
    uint32_t version = 0;
    ChunkKeys chunks;
    litestl::util::Vector<RefCell> refs;
    /** The payload's schema, shared with it; null for none. */
    std::shared_ptr<const PayloadSchema> schema;
  };
  struct Image {
    litestl::util::Vector<Part, 1> parts;
    litestl::util::Vector<HistoryBlock> pins;
    bool taken() const
    {
      return parts.size() > 0;
    }
  };
  struct Entry {
    HistoryBlock block;
    Image before, after;
    /** `end` found its images the same. */
    bool unchanged = false;
  };
  /** A part with its bytes, ready to assign. */
  struct Loaded;
  using Parts = litestl::util::Vector<Loaded>;

  Status capture(Library &lib, BlockHandle h, Image &out);
  void release(Image &image);
  bool same(const Image &a, const Image &b) const;
  Status load(const Image &image, Parts &out) const;
  /** Restores every entry that undo or redo restores, then runs `then`, if any. */
  Status restore(Context &ctx, bool after, bool bestEffort, const ThenFn *then = nullptr);
  void undoWith(Context &ctx, const ThenFn *then);
  Status redoWith(Context &ctx, const ThenFn *then);
  Status check(Context &ctx) const;
  Status sameLibrary(Context &ctx) const;
  void releaseAll();

  litestl::util::Vector<Entry> entries_;
  std::shared_ptr<SnapshotStore> store_;
  /** The history gave the store, and counts what it holds. */
  bool counted_ = false;
  Runtime *rt_ = nullptr;
  LibraryRef lib_;
  PointerRef root_;
  bool ended_ = false;
  bool restoreAtDiscard_ = false;
  /** `end` ran in an interactive command that isn't done: a best-effort undo restores the
   * blocks found unchanged too. Until a redo, an exact undo or a fold. */
  bool live_ = false;
};

} // namespace coredcc
