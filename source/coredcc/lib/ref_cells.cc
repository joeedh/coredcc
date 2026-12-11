#include "coredcc/lib/ref_cells.h"

#include "coredcc/lib/library.h"
#include "coredcc/props/pointer_walk.h"

#include <optional>

namespace coredcc {

using litestl::util::Vector;

namespace {

bool intoBlock(const StableRef &ref)
{
  return ref.owner.kind == OwnerKey::Kind::Block;
}

/* How `cells` stand to the pointers into blocks that `v` holds. */
enum class Step { Same, OtherIds, OutOfStep };

Step compare(const PropValue &v, const Vector<RefCell> &cells)
{
  int i = 0;
  bool same = true;
  const bool whole = visitPointers(v, [&](const StableRef &ref) {
    if (!intoBlock(ref)) {
      return true;
    }
    if (i >= int(cells.size())) {
      return false;
    }
    same = same && cells[i].target == ref.owner.block;
    i++;
    return true;
  });
  if (!whole || i != int(cells.size())) {
    return Step::OutOfStep;
  }
  return same ? Step::Same : Step::OtherIds;
}

/* `v` with the block each cell names; a null cell's pointer is absent, and with a Library
 * so is one whose block isn't Live. The cells are in step with `v`. */
PropValue withCells(const PropValue &v, const Vector<RefCell> &cells, const Library *live)
{
  int i = 0;
  return mapPointers(v, [&](const StableRef &ref) -> std::optional<PropValue> {
    if (!intoBlock(ref)) {
      return std::nullopt;
    }
    const RefCell &c = cells[i++];
    if (c.isNull() || (live && !live->resolveRef(c))) {
      return PropValue();
    }
    if (c.target == ref.owner.block) {
      return std::nullopt;
    }
    StableRef out = ref;
    out.owner = OwnerKey::ofBlock(c.target);
    return PropValue::ofPointer(std::move(out));
  });
}

} // namespace

void RefCells::assign(const PropValue &v, RefKind kind)
{
  clear();
  visitPointers(v, [&](const StableRef &ref) {
    if (intoBlock(ref)) {
      RefCell c(kind);
      c.target = ref.owner.block;
      cells_.append(c);
    }
    return true;
  });
}

void RefCells::clear()
{
  cells_.clear();
  builtFor_.clear();
  built_ = PropValue();
}

PropValue RefCells::value(const PropValue &v) const
{
  if (compare(v, cells_) != Step::OtherIds) {
    return v; /* also when out of step: the value is all there is */
  }
  bool current = builtFor_.size() == cells_.size();
  for (int i = 0; current && i < int(cells_.size()); i++) {
    current = builtFor_[i] == cells_[i].target;
  }
  if (!current) {
    built_ = withCells(v, cells_, nullptr);
    builtFor_.clear();
    for (const RefCell &c : cells_) {
      builtFor_.append(c.target);
    }
  }
  return built_;
}

PropValue RefCells::liveValue(const Library &lib, const PropValue &v) const
{
  bool gone = false;
  for (const RefCell &c : cells_) {
    gone = gone || (!c.isNull() && !lib.resolveRef(c));
  }
  if (!gone || compare(v, cells_) == Step::OutOfStep) {
    return value(v);
  }
  return withCells(v, cells_, &lib);
}

bool RefCells::inStep(const PropValue &v) const
{
  return compare(v, cells_) != Step::OutOfStep;
}

void RefCells::forEachRef(RefVisitor &visitor)
{
  for (RefCell &c : cells_) {
    visitor.visit(c);
  }
}

} // namespace coredcc
