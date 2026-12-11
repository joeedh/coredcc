#pragma once

/** \file
 * The cells of the pointers into blocks that one value holds: a List or StructValue of a
 * bag (BagRefs), or a custom property's list of pointers (scene/custom). Both keep them
 * here, the same way.
 */

#include "coredcc/lib/block.h"
#include "coredcc/props/value.h"

#include "litestl/util/vector.h"

#include <span>

namespace coredcc {

class Library;

/**
 * One RefCell for each pointer into a block that a value holds, in visitPointers' order
 * (the order a file writes them). The cells are the truth for which block each pointer is
 * into: remapping, unlinking and undo write them, not the value. The value keeps the rest of
 * each pointer, and a copy of the id that can be out of date.
 *
 * The value isn't kept here: each call takes the value the cells were made for.
 */
class RefCells {
public:
  /** One cell of `kind` for each pointer into a block that `v` holds, with its block. */
  void assign(const PropValue &v, RefKind kind);
  /** No cells. */
  void clear();
  /** One null cell of `kind`, for a single pointer whose cell is the whole truth (a custom
   * property's pointer): value() and liveValue() aren't for such cells. */
  void single(RefKind kind)
  {
    clear();
    cells_.append(RefCell(kind));
  }

  int size() const
  {
    return int(cells_.size());
  }
  std::span<RefCell> cells()
  {
    return {cells_.data(), size_t(cells_.size())};
  }
  std::span<const RefCell> cells() const
  {
    return {cells_.data(), size_t(cells_.size())};
  }

  /**
   * The stored view of `v`: with the block each cell names, and a pointer whose cell is null
   * Undefined (absent, inside a list; left out, as a struct's field). Every link, also to a
   * block that isn't Live. `v` itself when the cells name what it names, or when they are
   * out of step with it (then `v` is all there is).
   *
   * What is rebuilt is kept until a cell changes again.
   */
  PropValue value(const PropValue &v) const;
  /** The live view: value(), with each pointer whose block isn't Live made absent. Built at
   * each call while a target isn't Live. */
  PropValue liveValue(const Library &lib, const PropValue &v) const;
  /** False when `v` holds another number of pointers into blocks than there are cells. */
  bool inStep(const PropValue &v) const;
  /** Visits every cell. */
  void forEachRef(RefVisitor &visitor);

private:
  litestl::util::Vector<RefCell> cells_;
  /* The stored view, when the cells have other ids than the value, and the ids it was
   * built for. */
  mutable litestl::util::Vector<BlockId> builtFor_;
  mutable PropValue built_;
};

} // namespace coredcc
