#pragma once

/** \file
 * Script commands whose undo is a BlockSnapshot (CommandDef::snapshotUndo, `snapshotUndo:
 * true` in TS): a native command around the script's instance, which keeps the snapshot
 * and adds the script's own undo code to it
 * (docs/plans/2026-12-02-block-snapshot-undo.md §11, stage S4).
 *
 * The wrapper also folds, for a def with CommandDef::folds: its key is its record's gesture,
 * and it folds a run of the same def whose snapshot continues its own
 * (BlockSnapshot::continuedBy) by BlockSnapshot::foldFrom
 * (docs/plans/2026-12-17-script-command-folding.md §3.2).
 */

#include "coredcc/api/context.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/command/block_snapshot.h"
#include "coredcc/command/command.h"

#include <string_view>

namespace coredcc::script::detail {

/** Registers the wrappers' implementations with the Runtime, once. */
Status registerSnapshotCommands(Runtime &rt);
/** The wrapper's implementation name; `writes`: for a script with `writeInteractive`. */
std::string_view snapshotCommandImpl(bool writes);
/** `inner` in a new wrapper. */
Result<Owned<Command>> wrapInSnapshot(Runtime &rt, Owned<Command> inner, bool writes);
/** The snapshot of the command whose exec runs now; null if that isn't a wrapper. */
BlockSnapshot *runningSnapshot(const Context &ctx);

} // namespace coredcc::script::detail
