#pragma once

/** \file
 * Command implementations written in a script (JS): the foreign dispatcher, the
 * factory protocol, and registration (P1f step 4 in
 * docs/plans/2026-11-20-p1-application-spine.md).
 *
 * A script command reaches C++ as handles (litestl/binding/foreign.h): one for its
 * factory, and one per instance the factory makes. C++ holds one count of each and
 * releases it exactly once.
 *
 * **Teardown:** destroy the executor and the history before the Runtime. Their records
 * hold instances whose tables and dispatcher belong to the Runtime. A script's
 * `discard` or `undo` that fails while the host clears the history leaves a sticky
 * error, which the host takes (`rt.takeStickyError()`).
 */

#include "coredcc/base/iface/iface.h"
#include "coredcc/command/command.h"

#include "litestl/binding/foreign.h"
#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <cstdint>
#include <initializer_list>
#include <span>

namespace coredcc::script {

using litestl::util::string;

/**
 * Makes the instances of one script command class. Implemented in TS (the generated
 * `ForeignFactoryImpl`); C++ only calls it through litestl::binding::foreign::call.
 * `make` returns a new instance's handle, carrying a count for C++.
 */
struct ForeignFactory {
  uint32_t make()
  {
    return 0;
  }
  static const litestl::binding::types::Struct<ForeignFactory> *defineBindings();
};

/**
 * The Runtime extension behind script commands: the dispatcher every foreign table
 * shares, the foreign calls in progress, and the handles it owns.
 *
 * It counts the live script command instances. Destroying it (with the Runtime) while
 * any is alive aborts, naming the cause: a history or executor outlived the Runtime.
 */
class ForeignBindings {
public:
  static constexpr const char *kExtName = "coredcc.script.ForeignBindings";

  explicit ForeignBindings(Runtime *rt);
  /** Releases the handles it keeps. Aborts if script command instances are alive. */
  ~ForeignBindings();
  ForeignBindings(const ForeignBindings &) = delete;
  ForeignBindings &operator=(const ForeignBindings &) = delete;

  ForeignDispatcher *dispatcher();
  /** foreign::call with method `m` of `iface` on the slot stack; Internal with the host's
   * message on failure.
   *
   * With a stack floor (litestl's foreign::stackFloor(); none under WASM), a call from a
   * frame less than kScriptStackReserve above it is refused with OutOfRange, without calling
   * (stack_guard.h). A cleanup slot (isCleanupSlot: `discard`, `byteSize`, ...) is called
   * down to the floor, and below it is skipped with ok and a neutral result, so that a
   * command that worked doesn't report failure. */
  Status call(litestl::binding::foreign::Handle h,
              const lbt::_StructBase *iface,
              const lbt::Method *m,
              void **args,
              void *ret);
  /** Foreign calls in progress. While it is above 0, facades that would reenter the
   * executor or the history are Busy, per slot (see facades.h). */
  int callDepth() const
  {
    return int(frames_.size());
  }
  /** A foreign call: a method of an interface, or of ForeignFactory. */
  struct Frame {
    const lbt::_StructBase *iface = nullptr;
    const lbt::Method *method = nullptr;
  };
  /** Every foreign call in progress, the outermost first. */
  std::span<const Frame> frames() const
  {
    return std::span<const Frame>(frames_.data(), size_t(frames_.size()));
  }
  /** The innermost foreign call; null when none is in progress. */
  const Frame *currentFrame() const
  {
    return frames_.size() > 0 ? &frames_[int(frames_.size()) - 1] : nullptr;
  }
  /** Live script command instances, made by a factory and not yet destroyed. */
  int liveInstances() const
  {
    return live_;
  }
  void instanceMade()
  {
    live_++;
  }
  void instanceGone()
  {
    live_--;
  }
  /** Takes the count of a handle (a factory's, a kernel's), released when the Runtime
   * goes. */
  void keepHandle(litestl::binding::foreign::Handle h);
  /** Releases a kept handle now. */
  void dropHandle(litestl::binding::foreign::Handle h);

private:
  class Dispatcher;
  Dispatcher *dispatcher_;
  litestl::util::Vector<Frame> frames_;
  int live_ = 0;
  litestl::util::Vector<litestl::binding::foreign::Handle> handles_;
};

/** Whether a foreign call is in progress on `rt`. */
bool inForeignCall(const Runtime &rt);
/** Whether the innermost foreign call on `rt` is one of `iface`'s methods; with `slots`,
 * one of those. False when none is in progress. */
bool inForeignSlot(const Runtime &rt,
                   const lbt::_StructBase *iface,
                   std::initializer_list<const char *> slots = {});

/** What a host's facade does, for hostGate. */
enum class HostGate {
  /** Reads: a render, a query. It may call into scripts (a fill), and changes nothing. */
  Read,
  /** Runs a command or changes the document. */
  Write
};

/**
 * The gate for a host's own facades that a script can call: a render, or a command of the
 * host's. It looks at every script call in progress, not only the innermost, so that a
 * chain such as `fill` -> an ungated facade -> a tool's slot -> this facade is caught.
 * - **Busy, for both kinds, while any frame is a model slot:** any slot of ObjectModel,
 *   TransformModel or GraphKernel. They run in the middle of an evaluation or a read.
 * - **Read passes otherwise,** in any other slot. A render from a slot that runs during
 *   another render is not caught here: the host counts its renders for that.
 * - **Write is Busy also while any frame is a StrokeBrush slot, or a Command slot other
 *   than `exec`;** otherwise it passes outside every slot, in a tool's event slots
 *   (Tool.activate, onEvent and settingsChanged, Modal.onEvent, Gizmo.beginDrag) and in a
 *   command's `exec`, where a command runs as a sub-command.
 * - **The message** starts with `what`, and names the frame that refused as
 *   `Interface.slot`: the outermost such frame.
 * - **Per Runtime:** calls into scripts on behalf of another Runtime are not seen.
 */
Status hostGate(Context &ctx, const char *what, HostGate kind);

/**
 * Ok if every slot of `iface` can be implemented by a script. Else Unsupported, naming
 * the slots and why:
 * - a `void *` or a QueryAnswer, taken or returned;
 * - a reference returned, or ownership of a returned pointer;
 * - a struct returned by value without bound default and copy constructors (the script
 * makes one, litestl copies it);
 * - a Vector returned whose elements aren't numbers, booleans or enums.
 */
Status foreignImplementable(const lbt::_StructBase *iface);

/* ---- CommandDef builder facades ---- */

/** A new def for command `id` (dotted). Owned by the caller, who disposes of it:
 * registration copies it. */
CommandDef *newCommandDef(const string &id);
Status commandDefUiName(CommandDef &def, const string &s);
Status commandDefDescription(CommandDef &def, const string &s);
Status commandDefIcon(CommandDef &def, const string &s);
Status commandDefFlags(CommandDef &def, uint32_t flags);
/** CommandDef::snapshotUndo: coredcc keeps the bytes of the blocks that the command's exec
 * names with willChange (facades.h), and undo and redo put them back. */
Status commandDefSnapshotUndo(CommandDef &def, bool on);
/**
 * CommandDef::folds: runs of the command under one gesture (runInputsGesture,
 * run_facades.h) are one undo step, if nothing else was recorded between them. Only with
 * snapshotUndo, and not with NoUndo, UndoBarrier or Interactive: registerForeignCommand
 * refuses those (InvalidArgument).
 * - The native wrapper folds: its slots `foldKey` (the run's gesture, or 0) and
 *   `foldFrom` (the same def, and BlockSnapshot::continuedBy, then
 *   BlockSnapshot::foldFrom). The script writes no key and no fold code.
 * - The step undoes to the first run's before images and redoes to the last run's after
 *   images, so the script's own `undo`, `redo`, `checkUndo` and `checkRedo` would act on
 *   the first run's state. TS refuses a class with them; a host of its own must not call
 *   them for such a command.
 * - A run that had sub-commands doesn't fold, nor does one that changed a block that the
 *   host changed outside the history since the step's last run.
 */
Status commandDefFolds(CommandDef &def, bool on);
/** An input whose kind and default come from `defaultValue`: Bool, Int, Float, String
 * or Vec2-4. Other types are InvalidArgument, and so is a name that isn't an
 * identifier. A name the def's inputs already have is AlreadyExists. */
Status
commandDefInput(CommandDef &def, const string &name, const PropValue &defaultValue);
/** An output, typed and checked as for commandDefInput. */
Status
commandDefOutput(CommandDef &def, const string &name, const PropValue &defaultValue);

/**
 * Registers a copy of `def` as a script command, made by the factory `factory`, whose
 * instances implement the space-separated Command slots in `slots`.
 *
 * - Each call takes one count of `factory`, whatever the outcome, and releases it on
 *   failure. Registering two commands with one factory needs two counts (two
 *   `foreignHandle` calls in TS).
 * - The fold slots (`foldKey`, `foldFrom`) are refused (Unsupported): a script command
 *   folds with commandDefFolds, through the snapshot's wrapper.
 * - The `core.` namespace is reserved for coredcc's own commands.
 * - A refused registration leaves no table and no def behind.
 * - With CommandDef::snapshotUndo, each instance runs inside a native command that keeps a
 *   BlockSnapshot. The script's `undo` and `redo` then run after the blocks are restored,
 *   for state outside them, and `redo` may be missing also for an Interactive command.
 */
Status registerForeignCommand(Context &ctx,
                              const CommandDef &def,
                              uint32_t factory,
                              const string &slots);

} // namespace coredcc::script
