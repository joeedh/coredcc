#pragma once

#include "coredcc/base/status.h"
#include "coredcc/lib/library.h"
#include "coredcc/props/def.h"
#include "coredcc/props/value.h"

#include "litestl/util/vector.h"

#include <span>
#include <string_view>

namespace coredcc {

/**
 * A set of blocks as a value: a List of Pointers, one to each block, for a command's
 * `objects` or `blocks` input.
 *
 * The refs are untyped, which a def whose items point to any block takes as they are.
 * A null id gives an absent item (Undefined) in its place, which the commands refuse.
 */
PropValue blockList(std::span<const BlockId> ids);
/** The same, of the blocks that the handles name. A handle that names none gives an
 * absent item. */
PropValue blockList(const Library &lib, std::span<const BlockHandle> blocks);

/** The def of such a list: its items are Pointers to any block, Optional as an item
 * Pointer is. What a command's `objects` and `blocks` are. */
PropertyDef blockListProp(std::string_view name);

/**
 * The ids of the blocks that a List of Pointers is to, in its order, and twice for a
 * block given twice. A ref to a place inside a block gives that block. InvalidArgument,
 * with the place after `name` ("objects[2]: no block is given"), for an absent item and
 * for a ref that isn't into a block; and for a `list` that isn't a List.
 */
Result<litestl::util::Vector<BlockId>>
blockIdsOf(const PropValue &list, std::string_view name);

} // namespace coredcc
