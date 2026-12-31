#pragma once

/** \file
 * Undoable property sets (architecture §5, "Undoable set").
 */

#include "coredcc/api/context.h"
#include "coredcc/base/flags.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/props/bag.h"
#include "coredcc/props/value.h"

#include <string_view>

namespace coredcc {

struct Path;
class CommandDef;
struct Command;

/**
 * Sets a datapath value through `ctx`'s executor, as a command that undo can reverse.
 *
 * The undo mode is chosen after the path is resolved for writing, the most specific
 * first:
 * 1. the member: with the NoUndo flag it is set directly, without a command; with an
 *    `ApiMember::undoHandler`, the handler makes the write (a graph node's params and
 *    inputs have one, graph/set_value.h);
 * 2. a path through a block's `attachments` (api/attachments.h): a `core.property.set`
 *    command with SetPropertyFlags::MemberMayBeMissing, never the block type's handler;
 * 3. the block type of the path's canonical owner, if it has a `BlockTypeInfo::setUndo`
 *    (any member under such a block, through nested structs);
 * 4. otherwise a `core.property.set` command:
 *    - it keeps the canonical path and the whole member's old and new values, so undo
 *      writes to the same member whatever `active` is by then;
 *    - calls with the same non-zero `gestureId`, from beginGesture, on the same
 *      member fold into one undo step (a slider drag); 0 never folds.
 *
 * Handlers get the path as given and `gestureId`, and normally run their own command
 * through runUndoable.
 */
Status setValueUndo(Context &ctx,
                    std::string_view path,
                    const PropValue &value,
                    uint64_t gestureId = 0);
Status setValueUndo(Context &ctx,
                    const Path &path,
                    const PropValue &value,
                    uint64_t gestureId = 0);

/** How runSetProperty's step is checked. */
enum class SetPropertyFlags : uint8_t {
  None = 0,
  /**
   * The member may not exist when the step's undo or redo is checked: a path that isn't
   * found on a live block passes, where it would otherwise answer HistoryLost. The step
   * then fails when it acts, if the member still isn't there. For a member that an
   * earlier step of the same undo or redo may bring back: a custom property that a group
   * also adds, renames or removes, or an attachment that a group also attaches or
   * detaches (setValueUndo passes it for every path through `attachments`). A record
   * checks every step before any acts.
   */
  MemberMayBeMissing = 1 << 0,
};
CDCC_FLAG_OPERATORS(SetPropertyFlags)

/**
 * Sets `path` with a `core.property.set` command, as step 4 of setValueUndo does,
 * without asking the member or the block type for a handler: for a member's undo
 * handler that wants the generic step. Errors as setValueUndo's.
 */
Status runSetProperty(Context &ctx,
                      const Path &path,
                      const PropValue &value,
                      uint64_t gestureId = 0,
                      SetPropertyFlags flags = SetPropertyFlags::None);

/**
 * Runs a command the way setValueUndo runs `core.property.set`: as a sub-command of the
 * running command inside its exec (so the re-run rule of CommandExecutor::runSub
 * applies), else as a top-level command. The record gets `gestureId`, which cancelGesture
 * matches. A null `cmd` makes one from the def's factory. For undo handlers.
 */
Result<PropertyBag> runUndoable(Context &ctx,
                                const CommandDef &def,
                                Owned<Command> cmd,
                                uint64_t gestureId,
                                PropertyBag inputs = PropertyBag());

/**
 * Writes `path` during the open interactive command's live phase (a slider drag), inside
 * CommandExecutor::updateInteractive: through the command's `writeInteractive` slot when
 * it has one, so its undo covers the write, else as a raw setValue. Errors as
 * updateInteractive's; a sticky error the slot leaves stays for commit, which cancels.
 */
Status writeInteractive(Context &ctx, std::string_view path, const PropValue &value);

/** A gesture's id, which no other gesture of `rt` has: one for each drag. */
uint64_t beginGesture(Runtime &rt);
/** Whether beginGesture gave it. */
bool isGesture(const Runtime &rt, uint64_t gestureId);
/**
 * Undoes what the gesture's sets did, and drops them, so that they can't be redone
 * (Escape): the records at the history's head run with that gesture (runUndoable gives
 * it, so a handler's commands count too), the newest first, until one without it. Not
 * those under another command run, or one undone, since. While an undo group is open,
 * the group's newest records come first (CommandExecutor::revertHead). Members with the
 * NoUndo flag stay as they are.
 *
 * FailedPrecondition, with nothing changed, when the head record wasn't run with the
 * gesture but has a sub-command (at any depth) that was: the gesture's sets are inside
 * it, and cancelling would undo more than the gesture. After endGroup that is the group's
 * record ("inside a group").
 */
Status cancelGesture(Context &ctx, uint64_t gestureId);

/** The id of the command setValueUndo runs. */
inline constexpr const char *kSetPropertyCommand = "core.property.set";

} // namespace coredcc
