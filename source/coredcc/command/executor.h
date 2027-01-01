#pragma once

/** \file
 * Running commands: CommandExecutor (architecture §6, "Executor and pluggable history",
 * "Interactive commands"). CommandRecord is in record.h, UndoHistory and LinearHistory
 * in history.h.
 */

#include "coredcc/command/history.h"

#include "litestl/util/function.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace coredcc {

class LastUsedStore;
namespace detail {
class SnapshotAuditor;
}

/**
 * Runs commands: canRun, exec with sub-command grouping, LastUsed values, and the hand
 * off to an UndoHistory (none: nothing is undoable).
 *
 * - Input bags are checked against the def: a run gets `def.newInputs()` with the
 *   caller's set values copied in. Unknown names and values that don't coerce are
 *   InvalidArgument. A required input (PropertyDef::isRequired) that wasn't given, or a
 *   required field missing from a struct value given as one, is FailedPrecondition
 *   ("'core.stroke.apply' needs input 'object'"), before the instance is made and before
 *   its canRun; so canRun answers it too, and canRun and exec may read every required
 *   input with `as*`. Sub-commands, instance runs and rerunHead are checked alike.
 * - Before that check, `start` captures each fromContext input that wasn't given and
 *   hasn't captured before (PropertyDef::fromContext; command/executor/capture.cc),
 *   under a slot scope. The bag marks it captured (PropertyBag::captured), and the
 *   record keeps the bag. `start` refuses a required input that has nothing there to
 *   capture, and names the path.
 * - When exec fails (or leaves a sticky error), the executor undoes its sub-commands in
 *   reverse and returns the error. Nothing reaches the history.
 * - After an exec returns ok, its outputs are checked (checkOutputs): a write of
 *   Undefined to an output that isn't Optional was refused, or one with no explicit
 *   default was left unset. Either fails the run: the sub-commands are rolled back and
 *   the command's own `undo` runs (command.h). A redo that runs exec again is checked
 *   the same way, and an interactive command at commit.
 * - A run that says it changed nothing (Context::setChangedNothing) succeeds and is
 *   discarded, not recorded: "A run that changed nothing" in command.h has the rules.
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
   * The re-run rule: redoing a command without a `redo` slot runs its exec again and
   * then discards its old sub-commands, so under such a command (at any depth) only
   * commands without a `redo` slot, or RerunSafe ones, may run. Any other is refused with
   * FailedPrecondition before its canRun, naming both. Not checked when nothing of the
   * run can be redone: no history, or a top-level command that is NoUndo or an
   * UndoBarrier.
   *
   * A sub-command that says it changed nothing isn't kept in the group.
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
   * Either way a record that stays has the old record's history id. If discarding the old
   * run (or a step that the budget then drops) fails, that error is returned, though the
   * new run is recorded; the message says so. The new run is recorded even if it says
   * that it changed nothing: else the next adjustment would change the step before it.
   *
   * Refused before anything is undone for Interactive commands (their values come from
   * the drag), for commands made by runInstance (setValueUndo: their state isn't in
   * the inputs), for a record that folded other runs (CommandRecord::folded: undoing the
   * step and running once would undo all its runs but one), when `newInputs` lacks a
   * required input or field (as `run` would refuse it), and when the old run's undo
   * preflight refuses (a HistoryLost answer is returned as an error, with no barrier set).
   * Also refused, with FailedPrecondition, when the command was replaced or removed since
   * it ran (CommandDef::retired), and when a sub-command was that would have to run again
   * to put the old run back.
   *
   * If undoing the old run fails and rolls forward, it stays at the head, applied, and
   * the error is returned; if it fails and can't be rolled forward, it is dropped.
   *
   * fromContext inputs (PropertyDef::fromContext) keep what the bag holds: a bag made
   * from the head's inputs keeps their captures, and a fresh one captures again. Those
   * named in `recapture` are reset first, so the run captures them from the context as
   * it is after the undo. A name that isn't a fromContext input, or one the bag gives a
   * value (or gives as unset), is InvalidArgument.
   *
   * The new run goes in the scene the old run started in, as a redo would, and the
   * Context's scene is put back after (rerun-determinism plan §4.2). It is refused,
   * before the undo, when that scene can't be put back. With names in `recapture` it
   * runs in the Context's scene instead: the caller asked for the context as it is now.
   */
  Status rerunHead(Context &ctx,
                   PropertyBag newInputs,
                   const std::vector<std::string> &recapture = {});

  /**
   * Undoes and drops the commands at the history's head that `which` is true for, the
   * newest first, until one isn't: a drag that is cancelled. They can't be redone. Each
   * one's undo preflight runs first: a refusal (or HistoryLost, with no barrier set)
   * stops there and is returned, leaving that one and those older as they were. If a
   * command's undo fails and rolls forward, that command stays where it was, still
   * applied, and the error is returned. If the undo fails and can't be rolled forward,
   * revertHead drops the command and stops there.
   */
  Status revertHead(Context &ctx,
                    litestl::util::function_ref<bool(CommandRecord &rec)> which);

  /**
   * Undo groups: the top-level commands recorded between beginGroup and the matching
   * endGroup become one undo step, a `core.group` record (kGroupCommand) with them as its
   * sub-commands. Prefer UndoGroup, which ends the group at the end of a scope.
   * - Groups nest. Only the outermost endGroup records the group, under the outermost
   *   label. A group of no commands records nothing, and commands that said they changed
   *   nothing don't count; a group of one records that command alone, so it can still
   *   fold into the history's head, and rerunHead works on it. rerunHead refuses a group
   *   record, as it refuses any record made from an instance.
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
   *   records it, but for its block snapshots, whose bytes the history's store holds.
   *   Groups are for one UI action.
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
  /** Its record; null when none is open. */
  const CommandRecord *openRecord() const
  {
    return open_.get();
  }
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
   * cancelled too, and the error returned. Then its outputs, which any phase may write,
   * are checked (checkOutputs); wrong ones cancel it as well. Only then is the record
   * pushed. */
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
  /** Busy, saying why, while a slot other than exec runs, or an interactive command or a
   * group is open. For CommandRegistry, which can't replace or remove a command then, and
   * finds a running exec by Runtime::blockLatch. `what` begins the message. */
  Status busyIfActive(const char *what) const;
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

  /** BlockSnapshot::willChange listed the block, for the audit (snapshot_audit.h). */
  void noteListed(Context &ctx, BlockHandle h);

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
   * After `rec`'s exec returned ok in `ran`, fails the run when:
   * - the exec made blocks itself (Library::addRecord or adopt) and `rec` has no redo
   *   slot or is a script command, unless neverRedone() (`exempt`; rerun-determinism
   *   plan §4.1);
   * - or its outputs fail checkOutputs, unless it is an interactive command being begun,
   *   whose outputs commit checks (plan 13 §4.3).
   *
   * One clean-up for both: the sub-commands are rolled back, the command's own undo runs
   * once (with RollForward::Off; not for the outputs of a NoUndo or UndoBarrier command),
   * and blocks the exec made directly are deleted and destroyed. The record is left to
   * the caller: a run discards it, and a redo's history keeps it.
   */
  Status checkExec(Context &ctx, CommandRecord &rec, bool exempt, Status ran);
  /** Why a command's outputs are wrong once it is done: a refused write of Undefined
   * (PropertyBag::refused), or an output that isn't Optional and has no explicit default
   * left unset. Ok when neither. */
  static Status checkOutputs(const CommandDef &def, const PropertyBag &outputs);
  Result<PropertyBag> runTop(Context &ctx,
                             const CommandDef &def,
                             Owned<Command> cmd,
                             PropertyBag inputs,
                             uint64_t gesture);
  Status execRecord(Context &ctx, CommandRecord &rec);
  /** exec with `rec` on the sub-command stack, where runSub is allowed, then checkExec.
   * The outputs are reset first, and their refused write cleared. */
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
  /** Set while rerunHead runs the command: the history id the new record takes, so a host
   * sees it as the old. 0 from a history that gives none. */
  std::optional<uint64_t> keepId_;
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
  std::unique_ptr<detail::SnapshotAuditor> auditor_;
  /** The Runtime's executors, this one among them. */
  std::shared_ptr<detail::ExecutorList> executors_;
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
