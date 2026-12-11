#include "coredcc/lib/bag_refs.h"

#include "coredcc/base/text.h"
#include "coredcc/lib/library.h"
#include "coredcc/props/pointer_walk.h"

#include <string>
#include <utility>

namespace coredcc {

using litestl::util::Vector;

namespace {

/* The value's pointer, if it is into a block. */
const StableRef *blockPointer(const PropValue &v)
{
  const StableRef *ref = v.tryPointer();
  return ref && ref->owner.kind == OwnerKey::Kind::Block ? ref : nullptr;
}

/* A List or StructValue property that holds pointers: one with cells for them. */
bool keepsCells(const PropertyDef &def)
{
  return def.kind() != PropKind::Pointer && def.holdsPointer();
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
  kept_.append(Kept{lsString(name), RefCells()});
  return kept_.last();
}

int BagRefs::cellCount(std::string_view name) const
{
  const Kept *k = findKept(name);
  return k ? k->cells.size() : 0;
}

Status BagRefs::store(PropertyBag &bag, int index, const PropValue &value, const Runtime *rt)
{
  CDCC_TRY(rt ? bag.setAt(*rt, index, value) : bag.setAt(index, value));
  const char *name = bag.def(index).apiName().c_str();
  if (keepsCells(bag.def(index)) || findKept(name)) {
    /* One cell for each pointer into a block, in the order a file writes them. */
    kept(name).cells.assign(bag.value(index), kind_);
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
    const_cast<Kept &>(*k).cells.clear();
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
    return k->cells.value(v);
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
    return k->cells.liveValue(lib, bag.value(index));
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
  return k->cells.inStep(bag.value(index));
}

void BagRefs::forEachRef(RefVisitor &visitor)
{
  for (Entry &e : entries_) {
    visitor.visit(e.cell);
  }
  for (Kept &k : kept_) {
    k.cells.forEachRef(visitor);
  }
}

} // namespace coredcc
