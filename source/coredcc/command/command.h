#pragma once

/** \file
 * Command, an interface (§2a), and CommandDef/CommandRegistry, where commands are
 * declared (architecture §6).
 */

#include "coredcc/api/context.h"
#include "coredcc/base/flags.h"
#include "coredcc/base/iface/iface.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/props/bag.h"
#include "coredcc/props/def.h"

#include "litestl/util/function.h"
#include "litestl/util/map.h"
#include "litestl/util/vector.h"

#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace coredcc {

class CommandExecutor;
namespace detail {
/* The executors of a Runtime, which CommandRegistry asks whether anything runs. Shared,
 * so an executor that outlives the Runtime can still take itself out. */
struct ExecutorList {
  std::vector<const CommandExecutor *> all;
};
} // namespace detail

/**
 * One run of a command. The executor owns it (`Owned<Command>`) and keeps its input and
 * output bags, which the slots read through `ctx.inputs()` and `ctx.outputs()`.
 *
 * - `canRun`: ok, or why not (FailedPrecondition with a reason for the UI).
 * - `exec`: does the work and captures what undo needs. On failure the executor undoes
 *   the sub-commands it ran, and the command is dropped without its own `undo`, so exec
 *   must leave nothing half-done. It may read every required input with `as*`: a run
 *   without one is refused before canRun.
 * - Outputs: exec writes every output that isn't Optional and has no explicit default,
 *   and never writes Undefined to one (the write is refused, and the refusal kept even
 *   if exec ignores it). If an exec that returned ok got its outputs wrong, the executor
 *   rolls back its sub-commands, calls its own `undo` once (RollForward::Off) and fails
 *   the run; an interactive command's outputs are checked at commit, which cancels it.
 *   So `undo` must cope with an exec that returned ok but stopped part-way: in practice,
 *   write outputs last, after the edits they describe and the undo state for them.
 * - `undo`, and the optional `redo`. Without `redo`, redo runs `exec` again: right
 *   only for commands whose result depends on their inputs alone. Interactive
 *   commands must have `redo`. A failing `undo` (a sticky error) or `redo` must leave
 *   the command's state as it was: the executor then redoes what that undo had undone
 *   (roll-forward), or undoes what that redo had redone (CommandRecord::undo, redo). One
 *   that couldn't put its state back says so with `ctx.setLeftPartial(true)`, and the
 *   record is Partial. `ctx.undoMode()` says whether an undo must be all or nothing
 *   (Exact) or may do what it can (BestEffort).
 * - `finishInteractive` (optional): `CommandExecutor::commit` calls it on the open
 *   interactive command before the record is pushed, to finish the live edit. If it
 *   fails, or leaves a sticky error, the executor cancels the command (`undo`, then
 *   `discard`) and returns the error, and nothing is pushed. Only `commit` calls it, and
 *   only for an interactive command.
 * - `writeInteractive` (optional): a write to `path` during the open interactive
 *   command's live phase (`coredcc::writeInteractive`, a slider drag). The command writes
 *   the value so that its own undo covers it. Without the slot the write is a raw
 *   `setValue`, which the command's undo doesn't know about.
 * - `checkUndo` and `checkRedo` (optional), the preflight: whether `undo` (or `redo`)
 *   would succeed now, without changing anything. A history asks every command of a
 *   record before acting on any of them, so a refusal leaves the whole record as it was
 *   (CommandRecord::preflightUndo). Ok, a refusal (FailedPrecondition or the like, for a
 *   cause that can pass), or HistoryLost: what the command needs is gone for good, and
 *   undo stops there as at a barrier. A check must not read state an earlier step of the
 *   same undo or redo changes, such as whether a block is Live: in a group that deletes
 *   a block after setting it, the block comes back before the set is undone. Checks
 *   whose answer depends on earlier steps keep it in `ctx.preflight()`. A foreign slot
 *   may answer by setting the sticky error. Without the slot, the answer is Ok.
 * - `putBack` (optional): an undo or a redo of the record failed, and its sub-commands
 *   are back as they were. With `applied` (a failed undo) the command puts its own state
 *   as after its exec; without (a failed redo) as before it. Called only for a command
 *   that has sub-commands, whichever of them or itself failed. Undoing and redoing a
 *   sub-command puts back what that one saw, so it loses what the command wrote to the
 *   same state before or after it. A failure makes the record Partial.
 * - `byteSize`: bytes held for undo, for the history's budget.
 * - `discard`: the command leaves the history for good (redo truncation, the budget);
 *   release journal steps and the like. The object is destroyed after.
 * - `foldKey` (optional; 0 means never) and `foldFrom`: a command pushed with the same
 *   key as the head is folded into it: the head absorbs `next` (downcast with
 *   `next.as<T>()`) and returns true, and `next` is dropped.
 *
 * **A run that changed nothing.** A command can succeed with nothing to do, because its
 * result was there already. Its exec says so with `ctx.setChangedNothing(true)`, anywhere
 * in the exec; the last value set counts. The run then succeeds and returns its outputs,
 * and it is discarded instead of recorded: it adds no undo step, and what could be redone
 * still can be.
 * - The claim is about this run's own changes to anything its undo would restore. The
 *   executor believes it. After a false claim, the change can't be undone, and undoing
 *   an earlier step may fail or lose it. SnapshotAudit finds such changes in tests.
 * - Sub-commands make claims of their own. A sub-command that claims isn't kept in the
 *   record. If another one is kept, the claim of the command that ran it is ignored and
 *   the run is recorded, so nothing that a sub-command changed loses its undo.
 * - The claim is also ignored, with a warning, when the exec made blocks itself, and
 *   when a BlockSnapshot finds that a listed block changed (BlockSnapshot::end).
 * - Interactive commands claim in `finishInteractive`, about the exec and the whole
 *   drag. A claim in their exec is ignored, unless they run as a sub-command, which has
 *   no drag.
 * - The rest of the contract stays. Outputs are written and checked, and `discard` is
 *   called. `undo` must still work after a claim: it is called when the outputs are
 *   wrong, and for the runs of the next item.
 * - Two kinds of run are recorded whatever they claim: that of
 *   CommandExecutor::rerunHead, which replaces a step, and a redo that runs exec again,
 *   whose record is in the history already.
 * - An UndoBarrier command that claims sets no barrier. For a NoUndo command the claim
 *   makes no difference. The inputs are remembered as last used, as for every run.
 */
struct Command : IfaceRef {
  Status canRun(Context &ctx) const
  {
    return CDCC_CALL(canRun, ctx);
  }
  Status exec(Context &ctx)
  {
    return CDCC_CALL(exec, ctx);
  }
  void undo(Context &ctx)
  {
    CDCC_CALL(undo, ctx);
  }
  bool hasRedo() const
  {
    return CDCC_HAS(redo);
  }
  Status redo(Context &ctx)
  {
    return CDCC_CALL(redo, ctx);
  }
  bool hasCheckUndo() const
  {
    return CDCC_HAS(checkUndo);
  }
  Status checkUndo(Context &ctx) const
  {
    return CDCC_CALL(checkUndo, ctx);
  }
  bool hasCheckRedo() const
  {
    return CDCC_HAS(checkRedo);
  }
  Status checkRedo(Context &ctx) const
  {
    return CDCC_CALL(checkRedo, ctx);
  }
  bool hasPutBack() const
  {
    return CDCC_HAS(putBack);
  }
  Status putBack(Context &ctx, bool applied)
  {
    return CDCC_CALL(putBack, ctx, applied);
  }
  bool hasFinishInteractive() const
  {
    return CDCC_HAS(finishInteractive);
  }
  Status finishInteractive(Context &ctx)
  {
    return CDCC_CALL(finishInteractive, ctx);
  }
  bool hasWriteInteractive() const
  {
    return CDCC_HAS(writeInteractive);
  }
  Status writeInteractive(Context &ctx,
                          const litestl::util::string &path,
                          const PropValue &value)
  {
    return CDCC_CALL(writeInteractive, ctx, path, value);
  }
  uint64_t byteSize() const
  {
    return CDCC_CALL(byteSize);
  }
  void discard()
  {
    CDCC_CALL(discard);
  }
  bool hasFold() const
  {
    return CDCC_HAS(foldKey);
  }
  uint64_t foldKey() const
  {
    return CDCC_CALL(foldKey);
  }
  bool foldFrom(Command next)
  {
    return CDCC_CALL(foldFrom, next);
  }

  CDCC_INTERFACE(Command, "coredcc::Command")
  {
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_OPTIONAL_METHOD(st, redo, MARGS("ctx"));
    BIND_OPTIONAL_METHOD(st, checkUndo, MARGS("ctx"));
    BIND_OPTIONAL_METHOD(st, checkRedo, MARGS("ctx"));
    BIND_OPTIONAL_METHOD(st, putBack, MARGS("ctx", "applied"));
    BIND_OPTIONAL_METHOD(st, finishInteractive, MARGS("ctx"));
    BIND_OPTIONAL_METHOD(st, writeInteractive, MARGS("ctx", "path", "value"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    BIND_OPTIONAL_METHOD(st, foldKey, MARGS());
    BIND_OPTIONAL_METHOD(st, foldFrom, MARGS("next"));
  }
};

enum class CommandFlags : uint32_t {
  None = 0,
  /** Hidden from menus, search and bindings listings. */
  Private = 1 << 0,
  /** Runs without entering the history. */
  NoUndo = 1 << 1,
  /** Pushes a barrier: nothing before it can be undone. */
  UndoBarrier = 1 << 2,
  /** Runs through beginInteractive/commit/cancel; needs a `redo` slot. */
  Interactive = 1 << 3,
  /**
   * Safe to discard and run again. Redoing a command without a `redo` slot runs its exec
   * again, which makes its sub-commands anew, and then discards the old ones (their pins
   * last through the exec). So under such a command, at any depth, runSub allows only
   * commands without a `redo` slot and RerunSafe ones (CommandExecutor::runSub;
   * retired plan 2026-12-02-rerun-determinism §4.5).
   *
   * The contract. Undone, made again by its parent's exec from the same inputs and
   * document, then the old run discarded, a RerunSafe command gives the same state with
   * the same identities. That holds when:
   * - its exec reads only its inputs, the document, and the context that a re-run
   *   locks or checks: the scene (locked), `.active` items, runtime owners' members,
   *   dynamic defs and fromContext captures (hashed, and a change warns);
   * - it makes no blocks and no ids: a re-run would make them with new ids, and
   *   re-runs don't make ids repeat;
   * - its discard of an undone run doesn't change the document, nor what the new run
   *   keeps: it runs after the new run's exec. A BlockSnapshot whose exec called
   *   `rollback` and still returned ok restores at discard, so that command doesn't
   *   qualify. A discard's sticky error becomes a warning of the redo.
   *
   * Nothing checks the contract. An Interactive command never qualifies. A script
   * command may set the flag; the drift check sees its reads of the context, but not
   * its own JS state.
   */
  RerunSafe = 1 << 4,
};
CDCC_FLAG_OPERATORS(CommandFlags)

/** Makes the command instance for one run. */
using CommandFactory = litestl::util::function<Result<Owned<Command>>(Runtime &rt)>;

/** A declared command. Register it with CommandRegistry, which makes it immutable. */
class CommandDef {
public:
  /** `id` is dotted, e.g. "mesh.extrude". */
  explicit CommandDef(std::string_view id);

  /** The Command implementation and the factory making its instances. */
  CommandDef &impl(std::string_view implName, CommandFactory factory);
  CommandDef &uiName(std::string_view s);
  CommandDef &description(std::string_view s);
  CommandDef &icon(std::string_view s);
  CommandDef &flags(CommandFlags f);
  /** Marks a command written in a script (bind/'s registerForeignCommand sets it). A
   * script can't undo a block it makes directly, so the executor fails a run of one that
   * does (retired plan 2026-12-02-rerun-determinism §4.1). */
  CommandDef &script(bool on = true);
  /** Marks a script command whose undo and redo are a BlockSnapshot's
   * (bind/foreign_command.h). */
  CommandDef &snapshotUndo(bool on);
  /** Marks a script command with snapshotUndo whose runs under one gesture fold into one
   * undo step (bind/foreign_command.h, commandDefFolds). */
  CommandDef &folds(bool on);
  CommandDef &input(PropertyDef def);
  CommandDef &output(PropertyDef def);

  CommandId id() const
  {
    return id_;
  }
  const litestl::util::string &name() const
  {
    return name_;
  }
  const litestl::util::string &uiNameText() const
  {
    return uiName_;
  }
  const litestl::util::string &descriptionText() const
  {
    return description_;
  }
  const litestl::util::string &iconText() const
  {
    return icon_;
  }
  CommandFlags flagSet() const
  {
    return flags_;
  }
  bool has(CommandFlags f) const
  {
    return (flags_ & f) != CommandFlags::None;
  }
  bool isScript() const
  {
    return script_;
  }
  bool snapshotUndo() const
  {
    return snapshotUndo_;
  }
  bool folds() const
  {
    return folds_;
  }
  /** Which def of its id it is: 1 for the first that was registered, and one more for
   * each later one, also after a removal. 0 until it is registered. */
  int generation() const
  {
    return generation_;
  }
  /** It was replaced or removed (CommandRegistry::replace, remove). It can't be run, and is
   * kept for the history's records of it. */
  bool retired() const
  {
    return retired_;
  }
  TypeId implType() const
  {
    return implType_;
  }
  int inputCount() const
  {
    return int(inputs_.size());
  }
  const PropertyDef &inputDef(int i) const
  {
    return inputs_[i];
  }
  int outputCount() const
  {
    return int(outputs_.size());
  }
  const PropertyDef &outputDef(int i) const
  {
    return outputs_[i];
  }
  const PropertyDef *findInput(std::string_view name) const;
  /** A bag of the inputs at their defaults, and one of the outputs. */
  PropertyBag newInputs() const;
  PropertyBag newOutputs() const;
  bool hasImpl() const
  {
    return bool(factory_);
  }
  Result<Owned<Command>> instantiate(Runtime &rt) const
  {
    return factory_(rt);
  }

  /** Bound opaque, for bind/'s builder facades (newCommandDef and the def* calls). */
  static const litestl::binding::types::Struct<CommandDef> *defineBindings();

private:
  friend class CommandRegistry;
  CommandId id_;
  litestl::util::string name_;
  litestl::util::string uiName_;
  litestl::util::string description_;
  litestl::util::string icon_;
  CommandFlags flags_ = CommandFlags::None;
  bool script_ = false;
  bool snapshotUndo_ = false;
  bool folds_ = false;
  bool retired_ = false;
  int generation_ = 0;
  TypeId implType_;
  litestl::util::Vector<PropertyDef, 1> inputs_;
  litestl::util::Vector<PropertyDef, 1> outputs_;
  CommandFactory factory_;
};

/**
 * Registered commands. A Runtime extension.
 *
 * Commands can be replaced and removed while the host runs. What a retired def (one that
 * was replaced or removed) still does:
 * - Pointers to it stay valid until the Runtime ends, so the history's records show it.
 * - The retired def's own code undoes a step of it, and redoes it through its `redo`
 *   slot. That code (and the code of its inputs' callbacks) must stay loaded.
 * - The executor refuses a redo that would run a retired sub-command again (record.h). It
 *   also refuses `rerunHead` of a retired def's step, folding a newer step into that
 *   step, and running the retired def.
 */
class CommandRegistry {
public:
  static constexpr const char *kExtName = "coredcc.CommandRegistry";

  explicit CommandRegistry(Runtime *rt)
      : rt_(*rt), executors_(std::make_shared<detail::ExecutorList>())
  {
  }
  ~CommandRegistry();
  CommandRegistry(const CommandRegistry &) = delete;
  CommandRegistry &operator=(const CommandRegistry &) = delete;

  /**
   * Registers `def` after checking it: a unique id, valid and uniquely named inputs and
   * outputs, a factory, and an implementation registered for Command. An Interactive
   * def whose implementation has no `redo` slot is rejected, and so is one with only
   * one of `foldKey` and `foldFrom`.
   */
  Result<const CommandDef *> add(CommandDef def);
  /** add's checks on the def alone (id, bags), without its implementation: for callers
   * that register the implementation first and must not leave it behind on failure. */
  Status checkDef(const CommandDef &def) const;
  /** add's checks on the implementation's slots, from which of them it has: an
   * Interactive command needs `redo`, and `foldKey` comes with `foldFrom`. */
  static Status
  checkSlots(const CommandDef &def, bool hasRedo, bool hasFoldKey, bool hasFoldFrom);
  /**
   * Puts `def` in the place of the command registered under its id, which is retired.
   * - The checks are `add`'s, and that the id is registered (NotFound), under its own
   *   name rather than an alias (InvalidArgument).
   * - FailedPrecondition unless the kit in scope owns the command. A command that no kit
   *   owns is replaced with no kit in scope.
   * - Busy while a command runs, a group or an interactive command is open in any of the
   *   Runtime's executors, or a graph evaluates.
   * - The implementation needs a name that wasn't used (`nextImplName`).
   * - Last-used values are carried over by name (LastUsedStore). Aliases stay.
   * A refusal changes nothing.
   */
  Result<const CommandDef *> replace(CommandDef def);
  /** replace's checks but for the implementation, as checkDef is for `add`. */
  Status checkReplace(const CommandDef &def) const;
  /** Takes the command `id` out of the lists and retires its def, under replace's
   * conditions. Its owner gives it up, so any kit may register the id again. Last-used
   * values are kept as text until then. */
  Status remove(std::string_view id);
  /** Ok if commands can be replaced and removed now, else `replace`'s Busy. `what` names the
   * caller in the message. */
  Status checkIdle(const char *what) const;
  /** The name to register the implementation of `id`'s next def under: `<id>#impl`, and
   * from generation 2 on `<id>#impl@<generation>`. */
  std::string nextImplName(std::string_view id) const;
  /** For messages about a retired def: "'mesh.extrude' was replaced", or "was removed" if
   * nothing is registered under its id now. */
  std::string whatBecameOf(const CommandDef &def) const;
  /** Used by CommandExecutor. */
  const std::shared_ptr<detail::ExecutorList> &executors() const
  {
    return executors_;
  }
  /** By id, or by an old id (addAlias). */
  const CommandDef *find(CommandId id) const;
  const CommandDef *find(std::string_view id) const;
  /** NotFound for `id`, with suggestions. */
  Status unknown(std::string_view id) const;
  /**
   * `old` is a former id of the command `current`, which may be registered later: find,
   * and so invocations, layouts and last-used lines, take `old` for `current`, and what
   * is saved again has `current`. InvalidArgument for an empty or equal pair;
   * AlreadyExists if `old` is registered or an alias already, or if either id is the
   * other side of an alias (aliases don't chain).
   */
  Status addAlias(std::string_view old, std::string_view current);
  int size() const
  {
    return int(defs_.size());
  }
  const CommandDef &at(int i) const
  {
    return *defs_[i];
  }

  Status validate() const;

private:
  struct Alias {
    std::string old, current;
  };
  const Alias *aliasOf(uint64_t id) const;
  /* The checks that `add` and `replace` share. */
  Status checkImpl(const CommandDef &def) const;
  static Status checkBags(const CommandDef &def);
  /* That `id` is registered and may be replaced or removed now. */
  Status checkChange(std::string_view id, const char *what) const;
  /* A registered copy of `def`, of the id's next generation. */
  CommandDef *store(CommandDef def);
  int generationsOf(CommandId id) const;

  Runtime &rt_;
  litestl::util::Vector<CommandDef *> defs_;
  litestl::util::Map<uint64_t, CommandDef *> byId_;
  /* How many defs each id has had. */
  litestl::util::Map<uint64_t, int> generations_;
  /* Replaced and removed, oldest first: records and accessors point to them. */
  std::vector<CommandDef *> retired_;
  std::vector<Alias> aliases_;
  std::shared_ptr<detail::ExecutorList> executors_;
};

struct InvocationArg;

namespace detail {
/** NotFound for an argument that `def` has no input for, with suggestions. */
Status unknownInput(const CommandDef &def, const InvocationArg &arg);
} // namespace detail

/**
 * Registers Impl as a Command implementation and a def whose factory makes a
 * default-constructed Impl. For native commands; foreign ones pass their own factory.
 */
template <class Impl>
Result<const CommandDef *> addNativeCommand(Runtime &rt, CommandDef def);

/**
 * As addNativeCommand, for a def that replaces the command registered under its id
 * (CommandRegistry::replace). `Impl` may be the class of an earlier version. A changed
 * class needs another C++ name (its own namespace, say): coredcc tells types apart by
 * their names.
 */
template <class Impl>
Result<const CommandDef *> replaceNativeCommand(Runtime &rt, CommandDef def);

} // namespace coredcc

#include "coredcc/base/iface/registry.h"

namespace coredcc {

namespace detail {

/** What setNativeImpl would refuse, without registering anything: whether the class of
 * descriptor `impl` has Command's slots, and those that `def` needs. */
Status checkNativeImpl(const CommandDef &def, const lbt::_StructBase *impl);

/** CommandRegistry::checkSlots of a class. */
Status checkNativeSlots(const CommandDef &def, const lbt::_StructBase *impl);

/* Registers Impl under the id's next implementation name, and gives `def` that and the
 * factory. The def is checked already: a failure after registerImpl would leave the name
 * taken. */
template <class Impl> Status setNativeImpl(Runtime &rt, CommandDef &def)
{
  const std::string impl =
      rt.ext<CommandRegistry>().nextImplName(def.name().c_str());
  const lbt::_StructBase *desc = nullptr;
  {
    litestl::alloc::PermanentGuard guard; /* as registerImpl does */
    desc = Impl::defineBindings();
  }
  CDCC_TRY(checkNativeSlots(def, desc));
  CDCC_TRY((registerImpl<Command, Impl>(rt, impl)));
  def.impl(impl, [impl](Runtime &r) {
    return own<Command>(r, impl, litestl::alloc::New<Impl>("coredcc::Command"));
  });
  return Status();
}

} // namespace detail

template <class Impl>
Result<const CommandDef *> addNativeCommand(Runtime &rt, CommandDef def)
{
  CDCC_TRY(rt.ext<CommandRegistry>().checkDef(def));
  CDCC_TRY(detail::setNativeImpl<Impl>(rt, def));
  return rt.ext<CommandRegistry>().add(std::move(def));
}

template <class Impl>
Result<const CommandDef *> replaceNativeCommand(Runtime &rt, CommandDef def)
{
  CDCC_TRY(rt.ext<CommandRegistry>().checkReplace(def));
  CDCC_TRY(detail::setNativeImpl<Impl>(rt, def));
  return rt.ext<CommandRegistry>().replace(std::move(def));
}

} // namespace coredcc

namespace litestl::binding {
/** CommandFlags, bound as an enum (command/bindings.cc). */
template <> struct Binder<coredcc::CommandFlags> {
  static const BindingBase *bind();
};
} // namespace litestl::binding
