#pragma once

/** \file
 * Walks of the Pointers a value holds: for what keeps such a value and must know its
 * targets (a bag's cells, a file's reference rows, undo's pins).
 */

#include "coredcc/props/value.h"

#include "litestl/util/function.h"

#include <optional>

namespace coredcc {

/** Called for each Pointer of a walk. False stops the walk. */
using PointerVisit = litestl::util::function<bool(const StableRef &ref)>;
/** Maps a Pointer value to its replacement. Returning nullopt keeps the Pointer as it
 * is. */
using PointerMap = litestl::util::function<std::optional<PropValue>(const StableRef &ref)>;

/**
 * Every Pointer that `v` is or holds, at any depth, in the order a file writes them: a
 * list's items in order, a struct's fields in the value's order. Whether the walk reached
 * the end. A list is visited, not copied.
 */
bool visitPointers(const PropValue &v, const PointerVisit &f);

/**
 * `v` with each Pointer replaced by what `f` gives for it, in visitPointers' order. A list
 * item that becomes Undefined stays in its place, absent; a struct field that does is left
 * out. A value in which nothing was replaced comes back as it is, sharing its payload.
 */
PropValue mapPointers(const PropValue &v, const PointerMap &f);

/** How many Pointers into a block `v` is or holds. */
size_t countBlockPointers(const PropValue &v);

} // namespace coredcc
