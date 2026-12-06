#pragma once

/** \file
 * Commands that edit a list value by path (docs/values.md): insert, remove and move an
 * item. Each writes the whole list through setValueUndo, so it is one undo step, and a
 * layout can add a stop to a ramp without a script.
 */

#include "coredcc/command/command.h"

namespace coredcc {

/** `core.list.insert(path, index, from)`: a new item at `index` (-1, the default, for the
 * end): the item def's default, or a copy of the item at `from` when that isn't -1. */
inline constexpr const char *kListInsertCommand = "core.list.insert";
/** `core.list.remove(path, index)`: -1, the default, is the last item. */
inline constexpr const char *kListRemoveCommand = "core.list.remove";
/** `core.list.move(path, from, to)`: the item at `from` goes to place `to`. */
inline constexpr const char *kListMoveCommand = "core.list.move";

/**
 * Registers the three, each once. `path` is a datapath to a List member or to a list
 * inside a value (`ramp.stops`, `layers[1].stops`), resolved with the Context's prefix.
 * The output `index` is where the item is afterwards. An index is a place, not an
 * identity: after an insert, `stops[2]` is another stop. An Optional list that is
 * Undefined is refused (FailedPrecondition): set an empty list first. Undefined items
 * move as any item does.
 */
Status registerListCommands(Runtime &rt);

} // namespace coredcc
