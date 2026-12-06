#include "coredcc/lib/block_list.h"

#include <string>

namespace coredcc {

using litestl::util::Vector;

PropValue blockList(std::span<const BlockId> ids)
{
  Vector<PropValue> items;
  items.ensure_capacity(ids.size());
  for (const BlockId &id : ids) {
    StableRef ref;
    ref.owner = OwnerKey::ofBlock(id);
    items.append(PropValue::ofPointer(std::move(ref)));
  }
  return PropValue::ofList(std::move(items));
}

PropValue blockList(const Library &lib, std::span<const BlockHandle> blocks)
{
  Vector<PropValue> items;
  items.ensure_capacity(blocks.size());
  for (BlockHandle h : blocks) {
    const Datablock *b = lib.get(h);
    StableRef ref;
    ref.owner = OwnerKey::ofBlock(b ? b->id() : BlockId());
    items.append(PropValue::ofPointer(std::move(ref)));
  }
  return PropValue::ofList(std::move(items));
}

PropertyDef blockListProp(std::string_view name)
{
  return PropertyDef::listProp(
      name, PropertyDef::pointerProp("block", StructId()).access(PropAccess::Optional));
}

Result<Vector<BlockId>> blockIdsOf(const PropValue &list, std::string_view name)
{
  if (list.type() != PropValue::Type::List) {
    return Status::error(StatusCode::InvalidArgument,
                         (std::string(name) + ": not a list of blocks").c_str());
  }
  Vector<BlockId> out;
  out.ensure_capacity(list.listSize());
  Status bad;
  list.listEach([&](size_t i, const PropValue &item) {
    const StableRef *ref = item.tryPointer();
    if (ref && ref->owner.kind == OwnerKey::Kind::Block) {
      out.append(ref->owner.block);
      return true;
    }
    const std::string place = std::string(name) + "[" + std::to_string(i) + "]: ";
    bad = Status::error(StatusCode::InvalidArgument,
                        (place + (ref ? "not a block" : "no block is given")).c_str());
    return false;
  });
  if (!bad.ok()) {
    return bad;
  }
  return out;
}

} // namespace coredcc
