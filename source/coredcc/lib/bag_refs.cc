#include "coredcc/lib/bag_refs.h"

#include "coredcc/base/text.h"
#include "coredcc/lib/library.h"
#include "coredcc/props/pointer_walk.h"

#include <optional>
#include <string>
#include <utility>

namespace coredcc {

using litestl::util::Vector;

namespace {

bool intoBlock(const StableRef &ref)
{
  return ref.owner.kind == OwnerKey::Kind::Block;
}

/* The value's pointer, if it is into a block. */
const StableRef *blockPointer(const PropValue &v)
{
  const StableRef *ref = v.tryPointer();
  return ref && intoBlock(*ref) ? ref : nullptr;
}

/* A List or StructValue property that holds pointers: one with cells for them. */
bool keepsCells(const PropertyDef &def)
{
  return def.kind() != PropKind::Pointer && def.holdsPointer();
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

const RefCell *BagRefs::find(std::string_view name) const
{
  for (const Entry &e : entries_) {
    if (name == e.name.c_str()) {
      return &e.cell;
    }
  }
  return nullptr;
}

RefCell &BagRefs::cell(std::string_view name)
{
  CDCC_CHECK(!findKept(name), "BagRefs::cell of a List or StructValue property");
  if (const RefCell *c = find(name)) {
    return const_cast<RefCell &>(*c);
  }
  entries_.append(Entry{lsString(name), RefCell(kind_)});
  return entries_.last().cell;
}

const BagRefs::Kept *BagRefs::findKept(std::string_view name) const
{
  for (const Kept &k : kept_) {
    if (name == k.name.c_str()) {
      return &k;
    }
  }
  return nullptr;
}

BagRefs::Kept &BagRefs::kept(std::string_view name)
{
  if (const Kept *k = findKept(name)) {
    return const_cast<Kept &>(*k);
  }
  kept_.append(Kept{lsString(name), {}, {}, PropValue()});
  return kept_.last();
}

int BagRefs::cellCount(std::string_view name) const
{
  const Kept *k = findKept(name);
  return k ? int(k->cells.size()) : 0;
}

Status BagRefs::store(PropertyBag &bag, int index, const PropValue &value, const Runtime *rt)
{
  CDCC_TRY(rt ? bag.setAt(*rt, index, value) : bag.setAt(index, value));
  const char *name = bag.def(index).apiName().c_str();
  if (keepsCells(bag.def(index)) || findKept(name)) {
    /* One cell for each pointer into a block, in the order a file writes them. */
    Kept &k = kept(name);
    k.cells.clear();
    k.builtFor.clear();
    k.built = PropValue();
    visitPointers(bag.value(index), [&](const StableRef &ref) {
      if (intoBlock(ref)) {
        RefCell c(kind_);
        c.target = ref.owner.block;
        k.cells.append(c);
      }
      return true;
    });
    return Status();
  }
  const StableRef *ref = blockPointer(bag.value(index));
  if (ref || find(name)) {
    RefCell &c = cell(name);
    c.target = ref ? ref->owner.block : BlockId();
    c.cache = BlockHandle();
  }
  return Status();
}

Status BagRefs::setAt(PropertyBag &bag, int index, const PropValue &value)
{
  return store(bag, index, value, nullptr);
}

Status
BagRefs::setAt(const Runtime &rt, PropertyBag &bag, int index, const PropValue &value)
{
  return store(bag, index, value, &rt);
}

Status BagRefs::set(PropertyBag &bag, std::string_view name, const PropValue &value)
{
  const int index = bag.indexOf(name);
  return index < 0 ? bag.set(name, value) /* says so */ : setAt(bag, index, value);
}

Status BagRefs::reset(PropertyBag &bag, std::string_view name)
{
  CDCC_TRY(bag.reset(name));
  if (const Kept *k = findKept(name)) {
    Kept &mine = const_cast<Kept &>(*k);
    mine.cells.clear();
    mine.builtFor.clear();
    mine.built = PropValue();
  } else if (find(name)) {
    RefCell &c = cell(name);
    c.target = BlockId();
    c.cache = BlockHandle();
  }
  return Status();
}

PropValue BagRefs::value(const PropertyBag &bag, int index) const
{
  const PropValue &v = bag.value(index);
  const char *name = bag.def(index).apiName().c_str();
  if (const Kept *k = findKept(name)) {
    if (compare(v, k->cells) != Step::OtherIds) {
      return v; /* also when out of step: the bag's own value is all there is */
    }
    bool current = k->builtFor.size() == k->cells.size();
    for (int i = 0; current && i < int(k->cells.size()); i++) {
      current = k->builtFor[i] == k->cells[i].target;
    }
    if (!current) {
      k->built = withCells(v, k->cells, nullptr);
      k->builtFor.clear();
      for (const RefCell &c : k->cells) {
        k->builtFor.append(c.target);
      }
    }
    return k->built;
  }
  const RefCell *c = find(name);
  if (!c) {
    return v;
  }
  const StableRef *ref = blockPointer(v);
  if (c->isNull()) {
    return ref ? PropValue() : v;
  }
  StableRef out;
  if (ref) {
    out = *ref;
  } else if (const TargetMeta *meta = bag.def(index).target()) {
    out.type = meta->target;
  }
  out.owner = OwnerKey::ofBlock(c->target);
  return PropValue::ofPointer(std::move(out));
}

PropValue BagRefs::liveValue(const Library &lib, const PropertyBag &bag, int index) const
{
  const char *name = bag.def(index).apiName().c_str();
  if (const Kept *k = findKept(name)) {
    bool gone = false;
    for (const RefCell &c : k->cells) {
      gone = gone || (!c.isNull() && !lib.resolveRef(c));
    }
    const PropValue &v = bag.value(index);
    if (!gone || compare(v, k->cells) == Step::OutOfStep) {
      return value(bag, index);
    }
    return withCells(v, k->cells, &lib);
  }
  const RefCell *c = find(name);
  if (c && !c->isNull() && !lib.resolveRef(*c)) {
    return PropValue();
  }
  return value(bag, index);
}

bool BagRefs::isSet(const PropertyBag &bag, int index) const
{
  const RefCell *c = find(bag.def(index).apiName().c_str());
  return bag.wasSet(index) || (c && !c->isNull());
}

bool BagRefs::inStep(const PropertyBag &bag, int index) const
{
  const Kept *k = findKept(bag.def(index).apiName().c_str());
  if (!k) {
    return !keepsCells(bag.def(index)) || countBlockPointers(bag.value(index)) == 0;
  }
  return compare(bag.value(index), k->cells) != Step::OutOfStep;
}

void BagRefs::forEachRef(RefVisitor &visitor)
{
  for (Entry &e : entries_) {
    visitor.visit(e.cell);
  }
  for (Kept &k : kept_) {
    for (RefCell &c : k.cells) {
      visitor.visit(c);
    }
  }
}

} // namespace coredcc
