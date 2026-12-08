#pragma once

#include "coredcc/lib/block.h"
#include "coredcc/props/bag.h"

#include "litestl/util/vector.h"

#include <string_view>

namespace coredcc {

class Library;
class Runtime;

/**
 * The RefCells of a PropertyBag's pointers into blocks. A provider keeps one beside each
 * bag in its data, and reports its cells from forEachRef.
 *
 * The cell is the truth for which block a pointer is into: remapping, unlinking and undo
 * write it, not the bag. The bag's value has the rest of the pointer, and a copy of the
 * id that can be out of date, so read and set Pointer properties through this class, and
 * List and StructValue properties that hold pointers too.
 *
 * A Pointer property has one cell. A List or StructValue property has one for each pointer
 * into a block that its value holds, in visitPointers' order. Writing such a bag entry
 * without this class (PropertyBag::setAt, copyEntry) leaves the cells out of step: the
 * collector then doesn't see what the value names, and BlockWriter::bag fails.
 */
class BagRefs {
public:
  explicit BagRefs(RefKind kind = RefKind::OptStrong) : kind_(kind)
  {
  }

  /** What new cells are. */
  RefKind kind() const
  {
    return kind_;
  }
  /** PropertyBag::setAt, and the cells. A pointer to a block that isn't Live is kept as
   * any other: liveValue leaves it out until the block is back. */
  Status setAt(PropertyBag &bag, int index, const PropValue &value);
  /** The same with the Runtime's narrowing: a pointer typed as a struct that inherits from
   * its def's target is taken. */
  Status setAt(const Runtime &rt, PropertyBag &bag, int index, const PropValue &value);
  /** PropertyBag::set, and the cells. */
  Status set(PropertyBag &bag, std::string_view name, const PropValue &value);
  /** PropertyBag::reset, and the cells. */
  Status reset(PropertyBag &bag, std::string_view name);

  /**
   * The stored view: the bag's value, with the block each cell names. A pointer whose cell
   * is null is Undefined (absent, inside a list; left out, as a struct's field). It has
   * every link, also to a block that isn't Live: what a file is written from, and what
   * undo keeps (ValueAccessor::getStored).
   *
   * Shares the bag's payload unless a cell differs from it; what is rebuilt then is kept
   * until a cell changes again.
   */
  PropValue value(const PropertyBag &bag, int index) const;
  /** The live view: value(), with each pointer whose block isn't Live made absent. What a
   * member's `get` gives. Built at each call while a target isn't Live. */
  PropValue liveValue(const Library &lib, const PropertyBag &bag, int index) const;
  /** Whether the bag's entry was set, or its cell has a target. */
  bool isSet(const PropertyBag &bag, int index) const;
  /** False when a List or StructValue entry holds another number of pointers into blocks
   * than it has cells: it was written without this class. */
  bool inStep(const PropertyBag &bag, int index) const;

  /** The cell of a Pointer property, for PointerAccessor::cell: made (null) if there is
   * none. Not for a List or StructValue property, which has no one cell. */
  RefCell &cell(std::string_view name);
  /** Null if there is none; always for a List or StructValue property. */
  const RefCell *find(std::string_view name) const;
  /** How many cells a List or StructValue property has. */
  int cellCount(std::string_view name) const;
  /** Visits every cell. */
  void forEachRef(RefVisitor &visitor);

private:
  struct Entry {
    litestl::util::string name;
    RefCell cell;
  };
  /* A List or StructValue property's cells, and its stored view when the cells have
   * other ids than the bag's value, with the ids it was built for. */
  struct Kept {
    litestl::util::string name;
    litestl::util::Vector<RefCell> cells;
    mutable litestl::util::Vector<BlockId> builtFor;
    mutable PropValue built;
  };

  Status store(PropertyBag &bag, int index, const PropValue &value, const Runtime *rt);
  const Kept *findKept(std::string_view name) const;
  Kept &kept(std::string_view name);

  RefKind kind_;
  litestl::util::Vector<Entry, 1> entries_;
  litestl::util::Vector<Kept, 1> kept_;
};

} // namespace coredcc
