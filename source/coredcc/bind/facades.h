#pragma once

/** \file
 * What scripts call: free functions over the C++ API, in shapes the binding system can
 * carry (P1f step 4 in retired plan 2026-11-20-p1-application-spine).
 *
 * - Each facade is bound as `coredcc::<name>`. It takes `const litestl::util::string &`
 *   rather than `std::string_view`, and returns a Status, a value, or a result struct
 *   in place of a `Result<T>`.
 * - Misuse from a script (the wrong value type, an index out of range, a call that
 *   would reenter the history) is an error result. It never aborts.
 * - What is bound refuses strings with a NUL (bind/checked.h): strings, names and keys
 * can't hold one.
 * - Facades never set the Runtime's sticky error: a failure is in what they return.
 *
 * **Inside a script command's slots** the facades that change the document are
 * limited by slot, and are Busy elsewhere:
 * - `setValue` and `invoke` only in `exec`, where they run as sub-commands;
 * - `writeValue` only in `exec`, `undo` and `redo`;
 * - `willChange` only in the `exec` of a command with `snapshotUndo`;
 * - `changedNothing` only in `exec` and `finishInteractive`, and FailedPrecondition
 *   elsewhere;
 * - `undo` and `redo` never;
 * - reads anywhere but in a graph kernel (graph_facades.h), where all that takes a
 * Context is Busy.
 *
 * Outside any script slot (a script's top level) every facade is allowed.
 */

#include "coredcc/api/context.h"
#include "coredcc/base/status.h"
#include "coredcc/props/bag.h"
#include "coredcc/props/value.h"

#include "litestl/util/string.h"

#include <cstdint>

namespace coredcc::script {

using litestl::util::string;

/* ---- result structs: a Status, and a value that is meaningful only when it is ok ----
 */

struct BoolResult {
  Status status;
  bool value = false;
  static const litestl::binding::types::Struct<BoolResult> *defineBindings();
};
struct IntResult {
  Status status;
  int64_t value = 0;
  static const litestl::binding::types::Struct<IntResult> *defineBindings();
};
struct FloatResult {
  Status status;
  double value = 0;
  static const litestl::binding::types::Struct<FloatResult> *defineBindings();
};
struct StringResult {
  Status status;
  string value;
  static const litestl::binding::types::Struct<StringResult> *defineBindings();
};
struct ValueResult {
  Status status;
  PropValue value;
  static const litestl::binding::types::Struct<ValueResult> *defineBindings();
};
struct BagResult {
  Status status;
  PropertyBag value;
  static const litestl::binding::types::Struct<BagResult> *defineBindings();
};

/* ---- Status ---- */

/** An error Status. `Ok`, and a number that is no StatusCode, become InvalidArgument. */
Status newErrorStatus(StatusCode code, const string &message);
/** "Code: message (did you mean: a, b?)", or "Ok": the message with the suggestions. */
string statusText(const Status &s);

/* ---- PropValue: makers and checked readers ---- */

PropValue makeBool(bool v);
PropValue makeInt(int64_t v);
PropValue makeFloat(double v);
ValueResult makeString(const string &v);
PropValue makeVec2(double x, double y);
PropValue makeVec3(double x, double y, double z);
PropValue makeVec4(double x, double y, double z, double w);
/** A rotation, xyzw. */
PropValue makeQuat(double x, double y, double z, double w);
/** A matrix of four Vec4 columns. */
ValueResult
makeMat4(const PropValue &a, const PropValue &b, const PropValue &c, const PropValue &d);
/** Flags by their bits. */
PropValue makeFlags(int64_t bits);
/** The absent value: no pointer, an unset Optional property. */
PropValue makeUndefined();
/** A Pointer from its text (api/ref_text.h). */
ValueResult makePointer(Context &ctx, const string &text);

/** The value, or InvalidArgument when `v` holds another type. */
BoolResult readBool(const PropValue &v);
IntResult readInt(const PropValue &v);
FloatResult readFloat(const PropValue &v);
/** units::format and units::parse. `family` is a name, as in a meta's `unit`; "" is None.
 */
StringResult
formatUnit(double value, const string &family, const string &unit, int32_t precision);
FloatResult parseUnit(const string &text, const string &family, const string &unit);
StringResult readString(const PropValue &v);
/** Component `i` of a Float, vector, Mat4 or Quat; OutOfRange past componentCount(). */
FloatResult readComponent(const PropValue &v, int32_t i);
/** An Enum value's number. Write enums with makeString and the item's key. */
IntResult readEnum(const PropValue &v);
/** A Flags value's bits, as an int64 with the same bits. */
IntResult readFlags(const PropValue &v);
/** The text form of a Pointer (api/ref_text.h), or an empty string for a null Pointer. */
StringResult pointerText(Context &ctx, const PropValue &v);
/** A readable form for display and debugging (PropValue::toString): not an invocation
 * literal. */
string valueText(const PropValue &v);

/* ---- PropertyBag: read-only ---- */

/** NotFound, with suggestions, for an unknown name. */
ValueResult bagGet(const PropertyBag &bag, const string &name);
int32_t bagSize(const PropertyBag &bag);
/** The name of entry `i`; OutOfRange past bagSize(). */
StringResult bagName(const PropertyBag &bag, int32_t i);

/* ---- the running command's bags: FailedPrecondition outside a command slot ---- */

ValueResult commandInput(Context &ctx, const string &name);
Status setCommandOutput(Context &ctx, const string &name, const PropValue &value);
ValueResult commandOutput(Context &ctx, const string &name);

/* ---- datapaths and commands ---- */

/** What `path` is (bind/meta.h's pathKindName), or the resolver's error, with
 * suggestions. */
StringResult resolvePath(Context &ctx, const string &path);
/** pathMeta's JSON (bind/meta.h). */
StringResult pathMeta(Context &ctx, const string &path);
/** `v`, read from `path`, by name: an Enum's key, or a Flags' keys joined by '|'.
 * NotFound for a number without an item, InvalidArgument for another kind of value. */
StringResult valueKeys(Context &ctx, const string &path, const PropValue &v);
ValueResult getValue(Context &ctx, const string &path);
/** The value at `path` as text, in the active scene's units (api/format.h). */
StringResult formatValue(Context &ctx, const string &path);
/** As formatValue, for `value` as if it were stored at `path`; nothing is written
 * (api/format.h's formatValueAs). */
StringResult formatValueAs(Context &ctx, const string &path, const PropValue &value);
/** What to set `path` to for text that a user typed. Nothing is written. */
ValueResult parseValue(Context &ctx, const string &path, const string &text);
/**
 * An undoable set (setValueUndo): a command in the history, or a sub-command when
 * called from a command's exec. Needs an executor on `ctx`. Busy from any other slot of
 * a script command (undo, discard...): use writeValue there.
 */
Status setValue(Context &ctx, const string &path, const PropValue &value);
/** A new gesture, for setValueGesture and for a run's gesture (runInputsGesture,
 * run_facades.h). Not from a kernel. */
IntResult beginGesture(Context &ctx);
/** Takes back what the gesture's sets and runs did, folded or not, as far as they are the
 * last commands. A run of a NoUndo or UndoBarrier command leaves no record to take back,
 * and a rerunLast has no gesture. Not from a slot. */
Status cancelGesture(Context &ctx, int64_t gesture);
/** As setValue; calls with one `gesture`, from beginGesture, on one member fold into one
 * undo step. */
Status setValueGesture(Context &ctx,
                       const string &path,
                       const PropValue &value,
                       int64_t gesture);
/** The raw write, not recorded: for a command's exec and undo, on state they capture
 * themselves. Don't set one member through both setValue and writeValue in a command,
 * unless it has CommandDef::snapshotUndo. */
Status writeValue(Context &ctx, const string &path, const PropValue &value);
/**
 * Names the block that `path` is in, before the running command changes it: its bytes are
 * kept, and undo and redo put them back (BlockSnapshot::willChange). For a path to a struct
 * that is a block, that block; for a member, the block it belongs to, also when the member
 * points to another block.
 * - Only in the `exec` of a script command with CommandDef::snapshotUndo, before its first
 *   sub-command. FailedPrecondition from another command's exec, also one that it runs,
 *   and outside any slot; Busy in other slots.
 * - InvalidArgument for a path that is in no block.
 */
Status willChange(Context &ctx, const string &path);
/**
 * Says that the running command changed nothing, so its run adds no undo step
 * (Context::setChangedNothing, whose rules are in command/command.h).
 * - Only from the `exec` or `finishInteractive` of a script command; FailedPrecondition
 *   anywhere else.
 * - An interactive command's claim in its `exec` is ignored: the drag comes after it.
 */
Status changedNothing(Context &ctx);
/** Runs an invocation, `mesh.extrude(distance=2)`, returning its outputs. From a script
 * command's exec it runs as a sub-command. */
BagResult invoke(Context &ctx, const string &invocation);
Status undo(Context &ctx);
Status redo(Context &ctx);
/**
 * Undo groups (CommandExecutor::beginGroup): the top-level commands run until the matching
 * endGroup are one undo step, a `core.group` record under the outermost `label`. Groups
 * nest. Refused inside a command (its exec too) and from a slot; Busy while an interactive
 * command is open or a graph evaluates. While one is open, undo and redo are refused.
 */
Status beginGroup(Context &ctx, const string &label);
/** Ends the innermost group; the outermost one records it. FailedPrecondition when none is
 * open. */
Status endGroup(Context &ctx);
/** Undoes the innermost group level's commands, newest first, and drops them, so they can't
 * be redone; the group stays open. FailedPrecondition when none is open. */
Status rewindGroup(Context &ctx);
/** How many groups are open, nested; 0 when none is (or the context has no executor). */
int32_t groupDepth(Context &ctx);
/** Whether undo or redo would do something. FailedPrecondition without an executor. */
BoolResult canUndo(Context &ctx);
BoolResult canRedo(Context &ctx);

/** HistoryState (command/executor.h), as numbers: they stay below 2^53. */
struct HistoryIds {
  double serial = 0;
  double undoId = 0;
  double redoId = 0;
  double oldestId = 0;
  static const litestl::binding::types::Struct<HistoryIds> *defineBindings();
};
struct HistoryStateResult {
  Status status;
  HistoryIds value;
  static const litestl::binding::types::Struct<HistoryStateResult> *defineBindings();
};
/** The history's state, for a host that follows it. All 0 without a history, or for one
 * that gives no ids. FailedPrecondition without an executor. */
HistoryStateResult historyState(Context &ctx);
/** UndoHistory::lastNotice: empty when there is none. */
StringResult historyNotice(Context &ctx);

} // namespace coredcc::script
