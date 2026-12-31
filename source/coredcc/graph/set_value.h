#pragma once

/** \file
 * Undo of writes to a node's params and inputs through a path (`nodes[#1].params.x`):
 * what setValueUndo runs for them in place of `core.property.set`
 * (ApiMember::undoHandler).
 *
 * `core.property.set` finds the member by its path again when it is undone. A node whose
 * type was removed, or replaced by one without the member, has no such path, and that
 * loses the step with everything older. The step here goes by the node's id and the
 * member's name, as GraphEditRecord does, so it needs no type. A value that the node's
 * present type has no place for goes back into the node all the same, and waits there.
 */

#include "coredcc/api/context.h"
#include "coredcc/props/value.h"

#include <cstdint>
#include <string>

namespace coredcc {

struct Path;
struct ResolvedPath;

/** The id of the command that sets a param or an input of a node by path. */
inline constexpr const char *kSetGraphNodeValueCommand = "core.graph.node.setValue";

namespace detail {
/**
 * The undo handler of the member `name` of a node's `params` or (not `param`) `inputs`.
 * It writes as setValue does: also a component or an item below the member, with the
 * member's checks and the same notifications. Steps of one gesture fold.
 *
 * The step's undo and redo pass their check whether or not the node is there, because an
 * earlier step of the same group may bring it back. They fail when they act if it isn't.
 *
 * A def that isn't the data of a graph block of the Context's Library has no id to find
 * it by, so that write is a `core.property.set` (runSetProperty).
 */
Status setNodeValueUndo(Context &ctx,
                        const ResolvedPath &rp,
                        const Path &path,
                        bool param,
                        const std::string &name,
                        const PropValue &value,
                        uint64_t gestureId);
} // namespace detail

} // namespace coredcc
