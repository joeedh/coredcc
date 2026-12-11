#pragma once

/** \file
 * Block snapshot undo: the blocks a command changes, serialized before and after, and
 * restored in place (docs/plans/2026-12-02-block-snapshot-undo.md).
 */

#include "coredcc/api/context.h"
#include "coredcc/command/history_block.h"
#include "coredcc/command/snapshot_store.h"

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
 * - Forward the command's undo, redo, byteSize and discard to it.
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
 * schema does, also with equal bytes. Each type, and each such attachment
 * type, needs `assign` (BlockProvider::assign), which restores in place: the block's
 * record, id, handle and top-level data object stay. Record-level state (name, slots,
 * overrides, which attachments it has) isn't in an image.
 *
 * Images are stored as chunks in the history's SnapshotStore
 * (UndoHistory::snapshotStore), so the bytes one step's after image shares with the next
 * step's before image are stored once.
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
   * - FailedPrecondition after the running record's first sub-command ("call willChange
   *   for every block before running sub-commands"), for a block that isn't Live, or in
   *   another Library than the first;
   * - Unsupported for a type, or a persistent attachment's type, without `assign`;
   * - OutOfRange for a payload larger than an lz4 chunk can hold.
   */
  Status willChange(Context &ctx, BlockHandle h);
  /** Takes each listed block's after image. A block whose two images are the same is left
   * out of undo and redo (its before image stays, for a later `end`). */
  Status end(Context &ctx);
  /** Restores the before images. An error becomes the sticky error. */
  void undo(Context &ctx);
  /** Restores the after images. FailedPrecondition before `end`. */
  Status redo(Context &ctx);
  /** Restores the before images best effort, now and once more at the discard, when the
   * sub-commands that ran have been undone. */
  Status rollback(Context &ctx);
  /** What the images take, chunks counted at their full size. */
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
    ChunkKey chunk;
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
  /** Restores every entry that undo or redo restores. */
  Status restore(Context &ctx, bool after, bool bestEffort);
  Status sameLibrary(Context &ctx) const;
  void releaseAll();

  litestl::util::Vector<Entry> entries_;
  std::shared_ptr<SnapshotStore> store_;
  Runtime *rt_ = nullptr;
  LibraryRef lib_;
  PointerRef root_;
  bool ended_ = false;
  bool restoreAtDiscard_ = false;
};

} // namespace coredcc
