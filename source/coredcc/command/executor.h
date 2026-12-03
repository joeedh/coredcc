#pragma once

/** \file
 * Running commands: CommandRecord (one run and its sub-commands), UndoHistory and its
 * built-in LinearHistory, and CommandExecutor (architecture §6, "Executor and pluggable
 * history", "Interactive commands").
 */

#include "coredcc/command/command.h"
#include "coredcc/lib/pin.h"

#include "litestl/util/function.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace coredcc {

class LastUsedStore;

/**
 * One undo or redo preflight pass (Command::checkUndo, checkRedo), which the slots reach
 * through `ctx.preflight()`. Scratch state for checks whose answer depends on what
 * earlier steps of the same undo or redo would do, such as how many transactions of one
 * journal the steps before have taken off its top. One pass covers one record, or a span
 * of them.
 */
class UndoPreflight {
public:
  /** An integer per key, 0 until set. EditCommand keys it by its journal. */
  int64_t &counter(const void *key);

private:
  std::vector<std::pair<const void *, int64_t>> counters_;
};

/** How CommandRecord::undo or redo ended. The error itself is the sticky error (undo)
 * or the returned Status (redo). */
enum class UndoOutcome : uint8_t {
  /** It all ran. */
  Done,
  /** An undo failed, and what it had undone was redone: the record is applied, as
   * before the undo. */
  RolledForward,
  /** A redo failed, and what it had redone was undone: the record is undone, as before
   * the redo. */
  RolledBack,
  /** A failure, and putting things back failed too, or was off (RollForward::Off): what
   * is applied is unknown. */
  Partial,
};

/** What CommandRecord::undo did. */
struct UndoReport {
  UndoOutcome outcome = UndoOutcome::Done;
  /** For RolledForward: the command whose own undo failed has a `checkUndo` slot, so a
   * later undo, preflighted again, may pass. Without one nothing predicts that. */
  bool checked = false;
};

/** Whether a failed undo redoes what it undid (CommandRecord::undo). Off where the undo
 * must act whatever happens: cancelling an interactive command, the executor's
 * destructor, and the roll-back of a failed exec or redo. */
enum class RollForward : uint8_t { On, Off };

namespace detail {
class BagScope;

/* The blocks a record's exec made itself (rerun-determinism plan §4.1). Libraries tell
 * the Runtime's latch, which BagScope points here; only an exec arms it. */
class RecordLatch final : public BlockLatch {
public:
  struct Made {
    LibraryRef lib;
    BlockId id;
    /** It filled a MissingBlock (Library::adopt). */
    bool adopted = false;
  };
  void blockMade(Library &lib, BlockId id) override
  {
    if (armed) {
      made.append({lib.ref(), id, lib.adopted(lib.find(id))});
    }
  }
  bool armed = false;
  litestl::util::Vector<Made> made;
};
} // namespace detail

/**
 * One run of a command: the instance, its bags, and the sub-commands its exec ran
 * (undone in reverse before its own undo). Owned by the executor while running, then by
 * the history.
 *
 * Because the sub-commands are undone first, a command whose own work depends on a
 * sub-command's result (it sets a property on a block a sub-command created) should do
 * that work in a sub-command too.
 */
class CommandRecord {
public:
  CommandRecord(const CommandDef *def, Owned<Command> cmd, PropertyBag inputs);
  ~CommandRecord();
  CommandRecord(const CommandRecord &) = delete;
  CommandRecord &operator=(const CommandRecord &) = delete;

  const CommandDef &def() const
  {
    return *def_;
  }
  Command &command()
  {
    return cmd_.get();
  }
  const PropertyBag &inputs() const
  {
    return inputs_;
  }
  const PropertyBag &outputs() const
  {
    return outputs_;
  }
  PropertyBag &outputs()
  {
    return outputs_;
  }
  int subCount() const
  {
    return int(subs_.size());
  }
  /** Sub-command `i`, in the order they ran. */
  const CommandRecord &sub(int i) const
  {
    return *subs_[i];
  }
  /** The gesture it was run under (`runUndoable`), for cancelGesture; 0 for none. */
  uint64_t gesture() const
  {
    return gesture_;
  }

  /** Bytes held for undo, sub-commands included. */
  uint64_t byteSize() const;
  /**
   * The undo preflight: asks each command of the record whether its undo would succeed
   * now (Command::checkUndo), in undo order (the sub-commands newest first, each with its
   * own sub-commands, then this one), with `ctx.preflight()` set to the pass. Stops at
   * the first answer that isn't Ok (a refusal, or HistoryLost) and returns it, naming the
   * command. Changes nothing. A sticky error a check leaves counts as its answer.
   */
  Status preflightUndo(Context &ctx);
  /** As preflightUndo, in a pass that also covers other records (`pass`). */
  Status preflightUndo(Context &ctx, UndoPreflight &pass);
  /** The redo preflight (Command::checkRedo), in redo order: the sub-commands oldest
   * first, then this one. Without a `redo` slot, only this one: its redo drops the
   * sub-commands and runs exec again. */
  Status preflightRedo(Context &ctx);
  Status preflightRedo(Context &ctx, UndoPreflight &pass);
  Status exec(Context &ctx);
  /**
   * Sub-commands in reverse, then the command. A failure is the sticky error, as from
   * any slot; a stray sticky error from before the call stays, and isn't taken as this
   * undo's.
   *
   * With RollForward::On, a failure redoes what this undo had undone, so the record ends
   * applied (RolledForward): when sub-command `i` fails, the newer ones are redone in
   * order; when the command's own undo fails, all of them are. It is recursive, since a
   * failing sub-command rolls its own sub-commands forward first. It assumes the failing
   * command left its state as it was and that the redos are exact. A redo that fails
   * while rolling forward makes it Partial, and the error names both failures.
   *
   * With RollForward::Off every command is undone even after a failure, and any failure
   * makes it Partial.
   */
  UndoReport undo(Context &ctx, RollForward rf = RollForward::On);
  /**
   * The `redo` slot after redoing the sub-commands in order; without one, the
   * sub-commands are dropped and `exec` runs again (it makes new ones). A failure undoes
   * what this redo applied before returning (RolledBack); if that undo fails too, the
   * outcome is Partial and the error names both. `outcome`, when given, says which.
   */
  Status redo(Context &ctx, UndoOutcome *outcome = nullptr);
  /** Undoes and drops the sub-commands only (a failed exec). */
  void rollBackSubs(Context &ctx);
  /** Tells the command and its sub-commands they leave the history. */
  void discard();
  /** Whether the def's factory made the command (so the inputs alone can re-run it),
   * rather than runInstance. */
  bool fromFactory() const
  {
    return fromFactory_;
  }
  /** The address of the struct that its path prefix named when it started, which is the
   * prefix of every slot, undo and redo too; null if it had none. */
  const StableRef *prefix() const
  {
    return prefix_ ? &*prefix_ : nullptr;
  }
  /** After a fold: the head shows the folded run's inputs and outputs. */
  void adoptBags(CommandRecord &from);
  /**
   * Folds `next` into this record if they agree: neither has sub-commands, both have the
   * fold slots, their fold keys are equal and not 0, they ran with the same path prefix,
   * and this record's `foldFrom` accepts. Then this record shows `next`'s bags, and
   * `next` is discarded (the caller destroys it). Whether anything was undone since this
   * record was recorded is the caller's to check: LinearHistory and undo groups fold only
   * when nothing was.
   */
  bool tryFold(CommandRecord &next);
  /** A `core.group` record (CommandExecutor::beginGroup). */
  bool isGroup() const;
  /** Given by a history at the first push (LinearHistory), and kept through folds, undo,
   * redo and a pop and push again; 0 before, or in a history that gives none. */
  uint64_t historyId() const
  {
    return historyId_;
  }

private:
  friend class CommandExecutor;
  friend class LinearHistory;
  friend class detail::BagScope;
  Status checkUndoPass(Context &ctx);
  Status checkRedoPass(Context &ctx);
  /** undo, over the sub-commands from `from` on, and the command's own undo when `self`
   * is set (CommandExecutor::rewindGroup undoes part of a group without it). */
  UndoReport undoFrom(Context &ctx, int from, RollForward rf, bool self);
  const CommandDef *def_;
  Owned<Command> cmd_;
  PropertyBag inputs_;
  PropertyBag outputs_;
  litestl::util::Vector<CommandRecord *> subs_;
  /** The executor's. */
  Runtime *rt_ = nullptr;
  bool fromFactory_ = false;
  /** It was started as another command's sub-command. */
  bool sub_ = false;
  uint64_t gesture_ = 0;
  uint64_t historyId_ = 0;
  std::optional<StableRef> prefix_;
  /** byteSize() when the history took it, for the budget's running total. */
  uint64_t cachedSize_ = 0;
  detail::RecordLatch latch_;
};

/** The command of an undo group's record (CommandExecutor::beginGroup). */
inline constexpr const char *kGroupCommand = "core.group";

struct RecordDeleter {
  void operator()(CommandRecord *r) const;
};
using RecordPtr = std::unique_ptr<CommandRecord, RecordDeleter>;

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
  /** Why the last undo or redo did less than asked (LinearHistory: a lost history, or a
   * failed undo that rolled forward, became a barrier); empty when it didn't. */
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

  void setMemoryBudget(uint64_t bytes);
  uint64_t memoryUsed() const;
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
  std::string notice_;
  /** The historyId of the record the last undo rolled forward, until anything else
   * changes the history; 0 for none. */
  uint64_t rolledForward_ = 0;
};

/**
 * Runs commands: canRun, exec with sub-command grouping, LastUsed values, and the hand
 * off to an UndoHistory (none: nothing is undoable).
 *
 * - Input bags are checked against the def: a run gets `def.newInputs()` with the
 *   caller's set values copied in. Unknown names and values that don't coerce are
 *   InvalidArgument.
 * - A failed exec, or a sticky error left by it, undoes its sub-commands in reverse and
 *   returns the error. Nothing reaches the history.
 * - Every instance the executor makes or takes is discarded exactly once, including
 *   one whose canRun refused.
 * - Sticky errors are collected after every slot call the executor makes and returned
 *   from that call. One pending before a top-level call came from outside the executor:
 *   the call takes it and fails with FailedPrecondition, naming it.
 * - While an interactive command is open, run is Busy, undo and redo only cancel it,
 *   and library collection is Busy.
 * - From inside a command's slots, only `runSub` is allowed, and only from `exec`. Every
 *   other call (run, undo, redo, rerunHead, the interactive calls) is refused.
 * - While a graph evaluates (Runtime::evaluating) every call is Busy, before any other
 *   check and with nothing changed: an open interactive command stays open, and a pending
 *   sticky error stays pending. LinearHistory's undo and redo are too.
 * - A Context with no executor is bound to this one for the length of each call, then
 *   unbound. One bound to another executor is FailedPrecondition. `invoke` and
 *   `setValueUndo` need `ctx.setExecutor` first.
 * - While an undo group is open (beginGroup), finished commands go into the group, and
 *   undo, redo and rerunHead are refused.
 */
class CommandExecutor {
public:
  CommandExecutor(Runtime *rt, UndoHistory *history);
  ~CommandExecutor();
  CommandExecutor(const CommandExecutor &) = delete;
  CommandExecutor &operator=(const CommandExecutor &) = delete;

  /** Runs a command with `inputs` (from def.newInputs()); returns its outputs. */
  Result<PropertyBag> run(Context &ctx, const CommandDef &def, PropertyBag inputs);
  Result<PropertyBag> run(Context &ctx, std::string_view id, PropertyBag inputs);
  /** Runs an instance made elsewhere (SetPropertyCommand), as `def`. */
  Result<PropertyBag> runInstance(Context &ctx,
                                  const CommandDef &def,
                                  Owned<Command> cmd,
                                  PropertyBag inputs);
  /**
   * Why `run`, or `beginInteractive` of an Interactive command, would refuse it now: its
   * canRun's answer, or what is wrong with its inputs or the prefix. An instance is made
   * and discarded, and nothing else changes: a stray sticky error stays. For graying out
   * a button: canRun slots should be cheap.
   */
  Status canRun(Context &ctx, const CommandDef &def, PropertyBag inputs);
  /**
   * From inside exec: runs a command into the running command's group.
   *
   * The re-run rule: redoing a command without a `redo` slot discards its sub-commands
   * and runs its exec again, so under such a command (at any depth) only commands without
   * a `redo` slot, or RerunSafe ones, may run. Any other is refused with
   * FailedPrecondition before its canRun, naming both. Not checked when nothing of the
   * run can be redone: no history, or a top-level command that is NoUndo or an
   * UndoBarrier.
   */
  Result<PropertyBag> runSub(Context &ctx, const CommandDef &def, PropertyBag inputs);
  Result<PropertyBag> runSub(Context &ctx, Owned<Command> cmd, const CommandDef &def);
  /**
   * runSub inside a command's exec, else runInstance (a null `cmd` makes one from the
   * def's factory). The record gets `gestureId` (CommandRecord::gesture), which
   * cancelGesture matches. setValueUndo and undo handlers run their commands with it.
   */
  Result<PropertyBag> runUndoable(Context &ctx,
                                  const CommandDef &def,
                                  Owned<Command> cmd,
                                  uint64_t gestureId,
                                  PropertyBag inputs);

  /** Undo or redo; while an interactive command is open, only cancels it. */
  Status undo(Context &ctx);
  Status redo(Context &ctx);

  /**
   * Re-runs the last command with new inputs (the last-command panel): undo it, run it
   * again. If the new run fails, the old run is redone and put back, and the error is
   * returned; if that fails too, the command is dropped and both errors are reported.
   * Either way a record that stays has the old record's history id.
   *
   * Refused before anything is undone for Interactive commands (their values come from
   * the drag) and for commands made by runInstance (setValueUndo: their state isn't in
   * the inputs), and when the old run's undo preflight refuses (a HistoryLost answer is
   * returned as an error, with no barrier set).
   *
   * If undoing the old run fails and rolls forward, it stays at the head, applied, and
   * the error is returned; if it fails and can't be rolled forward, it is dropped.
   */
  Status rerunHead(Context &ctx, PropertyBag newInputs);

  /**
   * Undoes and drops the commands at the history's head that `which` is true for, the
   * newest first, until one isn't: a drag that is cancelled. They can't be redone. Each
   * one's undo preflight runs first: a refusal (or HistoryLost, with no barrier set)
   * stops there and is returned, leaving that one and those older as they were. If
   * undoing one fails and rolls forward, it stays where it was, applied, and the error
   * is returned; if it fails and can't be rolled forward, it is dropped, and that is the
   * end.
   */
  Status revertHead(Context &ctx,
                    litestl::util::function_ref<bool(CommandRecord &rec)> which);

  /**
   * Undo groups: the top-level commands recorded between beginGroup and the matching
   * endGroup become one undo step, a `core.group` record (kGroupCommand) with them as its
   * sub-commands. Prefer UndoGroup, which ends the group at the end of a scope.
   * - Groups nest. Only the outermost endGroup records the group, under the outermost
   *   label. A group of no commands records nothing; a group of one records that command
   *   alone, so it can still fold into the history's head, and rerunHead works on it.
   *   rerunHead refuses a group record, as it refuses any record made from an instance.
   * - While a group is open, undo, redo and rerunHead refuse with FailedPrecondition ("a
   *   group is open") and change nothing, except that undo and redo still cancel an open
   *   interactive command first. Running an UndoBarrier command is refused before its
   *   canRun. revertHead (and so cancelGesture) works on the group's newest commands
   *   first.
   * - A command recorded while a group is open folds into the group's newest command
   *   under the history's rules (CommandRecord::tryFold), but never into one recorded
   *   before the innermost level began, nor into one older than a command revertHead
   *   took out.
   * - An interactive command may begin inside a group; its commit lands in the group.
   * - beginGroup and endGroup are Busy while a graph evaluates or an interactive command
   *   is open, and refused from inside a command's slots. endGroup with no group open is
   *   FailedPrecondition.
   * - An open group isn't counted against the history's memory budget until endGroup
   *   records it. Groups are for one UI action.
   * - Destroying the executor discards an open group, as clearHistory does, so destroy
   *   it (or call clearHistory) before the Library, as the history.
   */
  Status beginGroup(Context &ctx, std::string_view label);
  Status endGroup(Context &ctx);
  /** How many groups are open, nested; 0 when none is. */
  int groupDepth() const
  {
    return int(groupMarks_.size());
  }
  /** The open group's record, whose sub-commands are the commands recorded in it so far;
   * null when no group is open. */
  const CommandRecord *openGroup() const
  {
    return group_.get();
  }
  /**
   * Discards an open group, then clears the history. The group's commands leave without
   * being undone: their edits stay applied. Busy while a graph evaluates or an
   * interactive command is open. Hosts clear through this: UndoHistory::clear can't see
   * the group, which would be recorded later, holding state the clear released.
   */
  Status clearHistory(Context &ctx);
  /**
   * Undoes the commands recorded in the innermost open group level (all of the group's at
   * depth 1), newest first, and drops them, leaving the group open for more: for a tool
   * that restarts an operation mid-flight. They can't be redone.
   * - One undo preflight pass covers them all, in undo order. A refusal, or HistoryLost,
   *   is returned with nothing changed.
   * - If one fails while acting, the ones already undone are redone (as
   *   CommandRecord::undo rolls forward), and the error is returned with the group as it
   *   was. If that roll-forward fails too, they are dropped and the error is returned.
   * - FailedPrecondition when no group is open. Busy while a graph evaluates or an
   *   interactive command is open, and refused from inside a command's slots.
   */
  Status rewindGroup(Context &ctx);
  /** The record revertHead would undo next: the open group's newest command if it has
   * one, else the history's head(). Null when there is none. */
  CommandRecord *revertTarget();
  /** For tests: called with the message, in place of the debug assertion or the release
   * build's warning, when an UndoGroup can't end its group (UndoGroup). */
  void setGroupMisuseHook(litestl::util::function<void(const char *msg)> hook)
  {
    groupMisuseHook_ = std::move(hook);
  }

  /** Starts an Interactive command: exec captures state, then the tool edits live.
   * `ctx` must outlive the open command: destroying the executor cancels through it. */
  Status beginInteractive(Context &ctx, const CommandDef &def, PropertyBag inputs);
  bool interactiveOpen() const
  {
    return open_ != nullptr;
  }
  /** The open command, for the tool driving it; null when none is open. */
  Command *interactiveCommand();
  /** Its def. */
  const CommandDef *interactiveDef() const;
  /** Moves whenever an interactive command begins, is committed or is cancelled, so a
   * tool can tell whether the one it began is still the open one. Never 0 for an open
   * command. */
  uint64_t interactiveSerial() const
  {
    return interactiveSerial_;
  }
  /** Runs `fn` on the open command with its bags and its path prefix in `ctx`, as in its
   * slots, and returns what it returns. For live edits; commands can't be run from it. A
   * sticky error that it leaves stays for commit. */
  Status
  updateInteractive(Context &ctx,
                    litestl::util::function_ref<Status(Context &ctx, Command &cmd)> fn);
  /** Records the open command. A sticky error left by the live phase cancels it
   * instead, and is returned. Then the command's `finishInteractive` slot, if it has
   * one, finishes the live edit; if that fails or leaves a sticky error, the command is
   * cancelled too, and the error returned. Only then is the record pushed. */
  Status commit(Context &ctx);
  Status cancel(Context &ctx);

  UndoHistory *history() const
  {
    return history_;
  }
  bool running() const
  {
    return int(stack_.size()) > 0;
  }
  /**
   * The record whose exec runs now: the innermost when sub-commands nest, and the record
   * itself during a redo that runs its exec again. Null when no exec runs (also in the
   * other slots of a record, unless an exec runs around them). For code that must know
   * which command a write comes from, such as an undo handler.
   */
  const CommandRecord *innermost() const
  {
    return running() ? stack_[int(stack_.size()) - 1] : nullptr;
  }

  /** How deep commands may nest through runSub: a command that runs itself (directly or
   * through others) fails with OutOfRange here instead of overflowing the stack. Debug
   * builds on Windows' 1 MB main-thread stack overflowed at 52 levels (2026-11-23). */
  static constexpr int kMaxNesting = 32;

private:
  Result<RecordPtr> start(Context &ctx,
                          const CommandDef &def,
                          Owned<Command> cmd,
                          PropertyBag inputs,
                          uint64_t gesture = 0);
  /** The re-run rule (runSub) for a command about to run under the stack. */
  Status checkRerun(const CommandDef &def, Command &cmd) const;
  /** Nothing of the run on the stack is ever redone: no history, or a top-level
   * NoUndo or UndoBarrier command. */
  bool neverRedone() const;
  /**
   * After `rec`'s exec returned `ran`: fails the run if the exec made blocks itself
   * (Library::addRecord or adopt) and `rec` has no redo slot or is a script command,
   * unless neverRedone(). The sub-commands are rolled back, the command's own undo runs,
   * and the blocks are deleted and destroyed (rerun-determinism plan §4.1).
   */
  Status checkMadeBlocks(Context &ctx, CommandRecord &rec, bool exempt, Status ran);
  Result<PropertyBag> runTop(Context &ctx,
                             const CommandDef &def,
                             Owned<Command> cmd,
                             PropertyBag inputs,
                             uint64_t gesture);
  Status execRecord(Context &ctx, CommandRecord &rec);
  /** exec with `rec` on the sub-command stack, where runSub is allowed. */
  Status execFrame(Context &ctx, CommandRecord &rec);
  Result<PropertyBag> finish(Context &ctx, RecordPtr rec);
  Status busy(const char *what) const;
  /** Refuses a top-level call from inside a slot, or with a stray sticky error. */
  Status refuseNested(const char *what);
  /** `s`, with a pending sticky error taken and folded in. */
  Status collect(Status s);
  void discardRecord(CommandRecord &rec);
  Result<PropertyBag> subRun(Context &ctx,
                             const CommandDef &def,
                             Owned<Command> cmd,
                             PropertyBag inputs,
                             uint64_t gesture = 0);

  /* A record's redo-by-exec pushes itself so the exec's runSub calls land in it. */
  friend class CommandRecord;
  friend class UndoGroup;

  /** Adds a finished top-level record to the open group, folding it if it can. */
  void addToGroup(RecordPtr rec);
  /** Ends the innermost level; the outermost records the group. */
  Status popGroupLevel();
  /** Destroys an open group without undoing it. */
  void discardGroup();
  /** Ends the levels UndoGroup left pending, after an interactive command ended; `s` is
   * its result, with any failure added. */
  Status runPendingEnds(Status s);
  /** An UndoGroup couldn't end its level: asserts, warns, or calls the hook. */
  void groupMisuse(const char *msg);

  Runtime &rt_;
  UndoHistory *history_;
  litestl::util::Vector<CommandRecord *> stack_;
  /** Slot calls other than exec in progress (exec frames reset it to 0). */
  int slotDepth_ = 0;
  RecordPtr open_;
  uint64_t interactiveSerial_ = 0;
  /** rerunHead's: the history id the new record takes, so a host sees it as the old. */
  uint64_t keepId_ = 0;
  Context *openCtx_ = nullptr;
  class Library *openLib_ = nullptr;
  /** The open group's record; null when no group is open. */
  RecordPtr group_;
  /** Per open level, outermost first: the group's sub-command count when it began. */
  litestl::util::Vector<int> groupMarks_;
  /** The group's newest command may take a fold: nothing was taken out since. */
  bool groupFoldable_ = false;
  /** Levels an UndoGroup ended during an interactive command: they end when it does. */
  int pendingEnds_ = 0;
  litestl::util::function<void(const char *msg)> groupMisuseHook_;
};

/**
 * An undo group for the length of a scope (CommandExecutor::beginGroup on `ctx`'s
 * executor); the destructor ends it.
 *
 * endGroup is Busy while an interactive command is open, so a destructor that runs during
 * a drag can't end the group. Debug builds then assert, release builds print a warning,
 * and the executor ends the level when the interactive command is committed or cancelled.
 * Until then the group is open, and undo and redo refuse without cancelling the drag (as
 * they otherwise would): the user cancels the drag first, which ends the group. Any other
 * failure to end the group asserts or warns the same way, and leaves the group open.
 */
class UndoGroup {
public:
  UndoGroup(Context &ctx, std::string_view label);
  ~UndoGroup();
  UndoGroup(const UndoGroup &) = delete;
  UndoGroup &operator=(const UndoGroup &) = delete;

  /** beginGroup's result: when it failed, there is no group and the destructor does
   * nothing. */
  const Status &status() const
  {
    return began_;
  }
  /** Ends the group now (endGroup) and returns its result. Once it succeeds, the
   * destructor does nothing. */
  Status end();

private:
  Context &ctx_;
  CommandExecutor *ex_;
  Status began_;
  bool open_ = false;
};

/**
 * Runs `ctx`'s executor on an invocation string, `mesh.extrude(dist=1.0 mode='X')`:
 * arguments are parsed against the inputs' defs, and inputs not given take their
 * LastUsed values, then their defaults.
 */
Result<PropertyBag> invoke(Context &ctx, std::string_view invocation);
/** As invoke, with `prefix` as the Context's path prefix: a Layout's Tool runs with its
 * effectivePath. An empty one is none. */
Result<PropertyBag>
invokeAt(Context &ctx, const Path &prefix, std::string_view invocation);
/** Why invoke (or beginInteractive) would refuse it: CommandExecutor::canRun's answer, or
 * what is wrong with the invocation. */
Status canInvoke(Context &ctx, std::string_view invocation);
Status canInvoke(Context &ctx, const struct Invocation &invocation);
Status canInvokeAt(Context &ctx, const Path &prefix, std::string_view invocation);

/** Builds the input bag for `def` from an invocation's arguments (unknown names are
 * NotFound with suggestions). A Pointer's datapath is resolved now, in `ctx`. */
Result<PropertyBag>
inputsFromInvocation(Context &ctx, const CommandDef &def, const struct Invocation &inv);

} // namespace coredcc
