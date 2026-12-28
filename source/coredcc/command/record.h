#pragma once

/** \file
 * CommandRecord: one run of a command and its sub-commands, as the executor and the
 * history keep it (architecture §6).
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
  /** How many commands of the pass act before the one asked now. At 0 the state a check
   * sees is the state its undo or redo will find; after that, only what no command can
   * change is (Command's checkUndo). */
  int stepsBefore() const
  {
    return steps_;
  }
  /** The record's: a command was asked. */
  void countStep()
  {
    steps_++;
  }

private:
  int steps_ = 0;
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

/* The reads of a record's exec, hashed in order (rerun-determinism plan §4.3). BagScope
 * points the Runtime's ContextReads here for exec only. */
class DriftHash final : public ContextReads {
public:
  static constexpr uint64_t kSeed = 0x6A09E667F3BCC909ull;
  /** Steps a debug build keeps, to name the first that differs. */
  static constexpr int kTraceSteps = 256;
  struct Step {
    ReadKind kind;
    uint64_t hash;
  };
  void read(ReadKind kind, uint64_t hash) override
  {
    h = foldHash(foldHash(h, uint64_t(kind)), hash);
#ifndef NDEBUG
    if (trace.size() < kTraceSteps) {
      trace.append({kind, hash});
    }
#endif
  }
  void reset()
  {
    h = kSeed;
    subs = 0;
#ifndef NDEBUG
    trace.clear();
#endif
  }
  uint64_t h = kSeed;
  /** runSub calls of this exec, failed ones included: a sub-command's position. */
  uint32_t subs = 0;
#ifndef NDEBUG
  litestl::util::Vector<Step> trace;
#endif
};

/* The scene a record started in (rerun-determinism plan §4.2). */
struct SceneLock {
  enum class Kind : uint8_t {
    /** The Context's scene didn't resolve in its library: nothing is locked. */
    Off,
    /** There was no scene. */
    None,
    Block,
  };
  Kind kind = Kind::Off;
  /** The Context's library, whatever the kind: block ids can be the same in another. */
  LibraryRef lib;
  BlockId id;
  BlockState state = BlockState::Live;

  bool operator==(const SceneLock &b) const
  {
    return kind == b.kind && lib.get() == b.lib.get() && id == b.id;
  }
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
  const Command &command() const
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
  /** It was started as another command's sub-command. */
  bool isSub() const
  {
    return sub_;
  }
  /** The blocks its exec made itself. While the exec runs, and until the executor has
   * checked them. */
  const litestl::util::Vector<detail::RecordLatch::Made> &madeBlocks() const
  {
    return latch_.made;
  }
  /** Sub-command `i`, in the order they ran. */
  const CommandRecord &sub(int i) const
  {
    return *subs_[i];
  }
  /**
   * The run said that it changed nothing (Context::setChangedNothing), and that counts
   * ("A run that changed nothing", command.h): it made no blocks itself, and none of its
   * sub-commands is recorded. The executor discards such a run instead of recording it.
   */
  bool changedNothing() const
  {
    return saidNothing_ && !madeBlocks_ && subs_.size() == 0;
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
   * sub-commands and runs exec again. That is refused (FailedPrecondition) when one of
   * them, at any depth, was replaced or removed since: a new version would give another
   * result. So is it if the exec tried one that failed or changed nothing. */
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
  /** Command::putBack, after a failed undo (`applied`) or redo. Ok without the slot. */
  Status putBackOwn(Context &ctx, bool applied);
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
  /** After a fold: the head shows the folded run's inputs and outputs, and is marked
   * folded. Its next re-run sets the reads that later ones compare with. Every history
   * that folds calls it (LinearHistory through tryFold, the Unreal spike's own). */
  void adoptBags(CommandRecord &from);
  /** Another run was folded into it (adoptBags). CommandExecutor::rerunHead refuses it:
   * undoing the step and running the last inputs once would undo all its runs but one. */
  bool folded() const
  {
    return folded_;
  }
  /** The warnings of this record's re-runs and its sub-commands', oldest first, joined
   * with "; ", and clears them; empty for none (rerun-determinism plan §4.3). */
  std::string takeWarnings();
  /**
   * Folds `next` into this record if they agree: neither has sub-commands, both have the
   * fold slots, they ran under the same gesture (`gesture()`, 0 for both counts), their
   * fold keys are equal and not 0, they ran with the same path prefix, neither ran an old
   * version of the other's command (retiredFold), and this record's `foldFrom` accepts.
   * Then this record shows `next`'s bags, and `next` is discarded (the caller destroys it). Whether anything was undone since this
   * record was recorded is the caller's to check: LinearHistory and undo groups fold only
   * when nothing was.
   */
  bool tryFold(CommandRecord &next);
  /** The defs differ, and one was replaced or removed. Then `foldFrom` must not be called:
   * two versions of a command can have a class with one name and two layouts. A history
   * that folds without tryFold checks this too. */
  bool retiredFold(const CommandRecord &next) const
  {
    return def_ != next.def_ && (def_->retired() || next.def_->retired());
  }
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
  /** A def that was replaced or removed, among those of the commands that a run of this
   * record's exec started, at any depth; null if there is none. */
  const CommandDef *retiredBelow() const;
  /** As retiredBelow, for what a redo of this record would run again. */
  const CommandDef *retiredInRedo() const;
  /** Whether the exec can run again: checkScene, then retiredBelow. */
  Status checkRerun(Context &ctx) const;
  /** A sub-command of `def` isn't kept: it was refused (null `rec`), it failed, this
   * record rolled it back, or it changed nothing. A re-run may start it again, so its def
   * and those of its own sub-commands are noted. */
  void noteDroppedSub(const Runtime &rt, const CommandDef &def, const CommandRecord *rec);
  /** Reads the claim of the slot that just ran, inside its BagScope. */
  void noteClaim(Context &ctx);
  /** Whether the locked scene can be put back in `ctx` now; HistoryLost if it never can.
   */
  Status checkScene(Context &ctx) const;
  /** The re-run branch of redo: the sub-commands dropped and exec run again, in the
   * locked scene. */
  Status rerun(Context &ctx);
  void gatherWarnings(std::string &out);
  /** undo, over the sub-commands from `from` on, and the command's own undo when `self`
   * is set (CommandExecutor::rewindGroup undoes part of a group without it). */
  UndoReport undoFrom(Context &ctx, int from, RollForward rf, bool self);
  const CommandDef *def_;
  Owned<Command> cmd_;
  PropertyBag inputs_;
  PropertyBag outputs_;
  litestl::util::Vector<CommandRecord *> subs_;
  /** The defs that noteDroppedSub noted; each once. */
  std::vector<const CommandDef *> droppedDefs_;
  /** The executor's. */
  Runtime *rt_ = nullptr;
  bool fromFactory_ = false;
  bool folded_ = false;
  /** It was started as another command's sub-command. */
  bool sub_ = false;
  /** changedNothing()'s, of the last exec or finishInteractive. */
  bool saidNothing_ = false;
  bool madeBlocks_ = false;
  uint64_t gesture_ = 0;
  uint64_t historyId_ = 0;
  std::optional<StableRef> prefix_;
  /** byteSize() when the history took it, for the budget's running total. */
  uint64_t cachedSize_ = 0;
  detail::RecordLatch latch_;
  detail::SceneLock scene_;
  /** The reads of the exec running now, and of the first run once it returned. */
  detail::DriftHash reads_;
  uint64_t firstReads_ = 0;
  bool ranOnce_ = false;
#ifndef NDEBUG
  litestl::util::Vector<detail::DriftHash::Step> firstTrace_;
#endif
  /** Warnings of re-runs not yet collected. */
  std::string warnings_;
};

/** The command of an undo group's record (CommandExecutor::beginGroup). */
inline constexpr const char *kGroupCommand = "core.group";

struct RecordDeleter {
  void operator()(CommandRecord *r) const;
};
using RecordPtr = std::unique_ptr<CommandRecord, RecordDeleter>;

} // namespace coredcc
