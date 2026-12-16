#pragma once

/** \file
 * UndoHistory, where finished commands go, and LinearHistory, the built-in one
 * (architecture §6, "Executor and pluggable history").
 */

#include "coredcc/command/record.h"

#include <memory>
#include <string>
#include <string_view>

namespace coredcc {

class SnapshotStore;

/**
 * What a script host follows a history by (`historyState`): faberforge keeps one undo
 * step of its own per record.
 * - `serial` moves on every push (a fold too), undo, redo, pop, clear, barrier and
 * eviction. 0 for a history that can't be followed.
 * - `undoId` and `redoId` are the ids (CommandRecord::historyId) of the records an undo
 * or a redo would act on, or 0.
 * - `oldestId` is the id of the oldest record an undo can still reach (above the last
 * barrier, not evicted), or 0 when there is none.
 * - Ids grow along the history, and a record keeps its id through folds, undo, redo and
 * a successful rerunHead. So, read after each call, the records alive are those that were
 * alive at the last read with ids from `oldestId` to `undoId` and, when `redoId` isn't 0,
 * from `redoId` on, plus a new `undoId`.
 * A new `undoId` after a command is a new record; the same one with a new serial, a fold.
 */
struct HistoryState {
  uint64_t serial = 0;
  uint64_t undoId = 0;
  uint64_t redoId = 0;
  uint64_t oldestId = 0;
};

/**
 * Where finished top-level commands go. Native hosts with their own undo (Unreal,
 * Maya) implement this as an adaptor; LinearHistory is the built-in one.
 *
 * Records call `discard` without a Context, so commands that need the Library keep a
 * pointer to it: destroy (or clear) the history before the Library.
 */
class UndoHistory {
public:
  virtual ~UndoHistory() = default;
  /** Takes a finished command, folding it into the head when they agree to. */
  virtual void push(RecordPtr rec) = 0;
  /** Nothing before this point can be undone. */
  virtual void pushBarrier() = 0;
  virtual bool canUndo() const = 0;
  virtual bool canRedo() const = 0;
  virtual Status undo(Context &ctx) = 0;
  virtual Status redo(Context &ctx) = 0;
  /** The command an undo would undo, if nothing has been undone since it was pushed
   * (the last-command panel's target); else null. */
  virtual CommandRecord *head() = 0;
  /** Removes head() without undoing or discarding it. The one before it is then head(),
   * but nothing folds into it. */
  virtual RecordPtr popHead() = 0;
  virtual void clear() = 0;
  /** All 0 unless the history gives ids (LinearHistory does). */
  virtual HistoryState state() const
  {
    return HistoryState();
  }
  /** Where block snapshots (command/block_snapshot.h) of this history's records keep
   * their bytes, so that equal bytes are stored once. Null by default: they then use one
   * store for the Runtime, and each record's byteSize counts its bytes in full. A history
   * that gives a store counts its SnapshotStore::total() itself, if it has a budget: the
   * records leave those bytes out. */
  virtual std::shared_ptr<SnapshotStore> snapshotStore(Runtime &)
  {
    return nullptr;
  }
  /** While held, the history drops no old records for its budget: CommandExecutor::rerunHead
   * holds it, since the old run and the new one both exist for a while. Released, the
   * budget applies. Calls nest. Does nothing by default. */
  virtual void holdBudget(bool)
  {
  }
  /** Why the last undo or redo did less than asked (LinearHistory: a lost history, or a
   * failed undo that rolled forward, became a barrier), and the warnings of the commands
   * it re-ran in a changed context (rerun-determinism plan §4.3), joined with "; ";
   * empty when there are none. */
  virtual std::string_view lastNotice() const
  {
    return {};
  }
};

/**
 * A cursor over a list of commands.
 * - Pushing truncates the redo side, discarding it.
 * - A push folds into the head only when the head is at the cursor, nothing has been
 *   undone or redone since it was pushed, neither record has sub-commands, and both ran
 * with the same path prefix.
 * - Past the memory budget the oldest commands are discarded; the newest always stays.
 *   A record's byteSize is read when it is pushed or folded into, and after its undo and
 * redo (what it holds changes); the budget is applied at the next push.
 * - The snapshot store counts as a whole (memoryUsed), whoever holds its chunks: also an
 *   open undo group and an open interactive command.
 * - Barriers stop undo.
 * - Undo and redo first run the record's preflight (CommandRecord::preflightUndo,
 *   preflightRedo). A refusal returns the error with nothing changed: the cursor, the
 *   redo side and state() stay as they were.
 * - A preflight answer of HistoryLost on undo: the record can never be undone, so undo
 *   stops there as at a barrier. Nothing is undone, the record and everything older are
 *   released at once, canUndo() is false, the redo side stays, and undo returns ok with
 *   the reason in lastNotice(). On redo, the record and the redo side above it are
 *   dropped, and redo returns ok with a notice too. The next undo, redo, push or clear
 *   clears the notice.
 * - A failed undo rolls forward (CommandRecord::undo): the record is applied again, the
 *   cursor and the redo side stay, and undo returns the error. Whether the record stays
 *   undoable depends on whether its failure can pass:
 *   - when the command whose undo failed has no `checkUndo` slot, nothing predicts that
 *     its undo will ever succeed: the history sets a barrier above the record, as for
 *     HistoryLost (the record and everything older are released), with a notice;
 *   - when it has one (its check passed), the record is kept, so a later undo can try
 *     again;
 *   - when the same record rolls forward again on the next undo, with no push, redo,
 *     clear, barrier or pop in between, the history sets the barrier then.
 * - A failed redo has undone its own partial work (RolledBack): the record and the redo
 *   side stay, and redo returns the error.
 * - An undo or redo that failed and couldn't put things back (Partial) drops that command
 *   and everything after it: what it left behind is unknown, so redoing over it isn't
 *   safe.
 * - Not reentrant: a slot that calls back into the history is refused (Busy) or aborts.
 */
class LinearHistory final : public UndoHistory {
public:
  LinearHistory() = default;
  ~LinearHistory() override;

  void push(RecordPtr rec) override;
  void pushBarrier() override;
  bool canUndo() const override;
  bool canRedo() const override;
  Status undo(Context &ctx) override;
  Status redo(Context &ctx) override;
  CommandRecord *head() override;
  RecordPtr popHead() override;
  void clear() override;
  HistoryState state() const override;
  std::string_view lastNotice() const override
  {
    return notice_;
  }
  /** Its own, made on first use with the Runtime's secret key. */
  std::shared_ptr<SnapshotStore> snapshotStore(Runtime &rt) override;
  void holdBudget(bool hold) override;

  void setMemoryBudget(uint64_t bytes);
  /** What the records hold, and the snapshot store's total. */
  uint64_t memoryUsed() const;
  /* size, at and validate aren't for a discard slot: while the budget drops records, their
   * places are null. state(), canUndo(), canRedo() and head() are right there too. */
  int size() const
  {
    return int(entries_.size());
  }
  int cursor() const
  {
    return cursor_;
  }
  const CommandRecord &at(int i) const
  {
    return *entries_[i];
  }
  Status validate() const;

private:
  void truncateRedo();
  void enforceBudget();
  /** Drops record `i`, the oldest that is left, and leaves its place null below `floor_`:
   * a discard slot may ask the history where it is. */
  void dropAt(int i);
  /** Takes the first `n` places, all null, out of the list. */
  void shiftOut(int n);
  /** An undone command may hold more, or less. */
  void measure(CommandRecord &rec);
  void drop(CommandRecord *r);
  /** HistoryLost on undo: a barrier above the record at the cursor's left. */
  void loseBelowCursor(const Status &why);
  /** After a failed undo: what CommandRecord::undo reported, and its error. */
  Status afterFailedUndo(CommandRecord &rec, const UndoReport &report, Status failure);

  litestl::util::Vector<CommandRecord *> entries_;
  int cursor_ = 0;
  uint64_t used_ = 0;
  bool inCall_ = false;
  /** Undo stops here (a barrier). */
  int floor_ = 0;
  /** Nothing was undone or redone since the last push. */
  bool headValid_ = false;
  bool headFoldable_ = false;
  uint64_t budget_ = uint64_t(256) << 20;
  /* From 1, so that 0 means "can't follow". */
  uint64_t serial_ = 1;
  uint64_t lastId_ = 0;
  /** Joins `note` to the notice, with "; ". */
  void addNotice(const std::string &note);
  std::string notice_;
  /** The historyId of the record the last undo rolled forward, until anything else
   * changes the history; 0 for none. */
  uint64_t rolledForward_ = 0;
  std::shared_ptr<SnapshotStore> store_;
  int held_ = 0;
};

} // namespace coredcc
