#include "coredcc/scene/children.h"

#include "coredcc/lib/registry.h"

#include <algorithm>

namespace coredcc {

using litestl::util::Vector;

void declareParentReported(Runtime &rt, TypeId blockType)
{
  rt.ext<detail::ReportedParents>().add(blockType);
}

namespace detail {

namespace {

/* Sorted by handle index, each once, Live ones only. */
void liveByIndex(const Library &lib, Vector<BlockHandle> &v)
{
  std::sort(v.data(), v.data() + v.size(), [](BlockHandle a, BlockHandle b) {
    return a.index < b.index;
  });
  int kept = 0;
  for (int i = 0; i < int(v.size()); i++) {
    const Datablock *b = lib.get(v[i]);
    if (b && b->state() == BlockState::Live && (kept == 0 || !(v[kept - 1] == v[i]))) {
      v[kept++] = v[i];
    }
  }
  v.resize(kept);
}

} // namespace

Vector<BlockHandle> unreportedParents(const Library &lib)
{
  Runtime &rt = lib.runtime();
  const ReportedParents &reported = rt.ext<ReportedParents>();
  const BlockTypeRegistry &types = rt.ext<BlockTypeRegistry>();
  const InterfaceId iface = InterfaceId::of(Transformable::ifaceName);
  Vector<BlockHandle> out;
  const auto add = [&out](BlockHandle h) { out.append(h); };
  lib.forEachTypeInUse([&](TypeId type) {
    const BlockProvider p = types.provider(type);
    if ((p && p.hasQueryInterface()) ||
        (rt.ifaces().find(type, iface) && !reported.contains(type)))
    {
      lib.forEachOfType(type, add);
    }
  });
  lib.forEachOverridden([&](BlockHandle h) {
    bool transformable = false;
    lib.forEachOverride(h, [&](InterfaceId i, const IfaceRef &) {
      transformable = transformable || i == iface;
    });
    if (transformable) {
      out.append(h);
    }
  });
  liveByIndex(lib, out);
  return out;
}

bool mayBeChildren(const Library &lib,
                   std::span<const BlockHandle> parents,
                   Vector<BlockHandle> &out)
{
  Vector<BlockId> ids;
  for (BlockHandle h : parents) {
    if (const Datablock *b = lib.get(h)) {
      ids.append(b->id());
    }
  }
  if (!lib.mayReference(std::span<const BlockId>(ids.data(), size_t(ids.size())), out)) {
    lib.forEach([&](BlockHandle h, const Datablock &b) {
      if (b.state() == BlockState::Live) {
        out.append(h);
      }
    });
    return false;
  }
  for (BlockHandle h : unreportedParents(lib)) {
    out.append(h);
  }
  liveByIndex(lib, out);
  return true;
}

Status deletedChildren(const Library &lib,
                       const HandleSet &gone,
                       double time,
                       Vector<DeletedChild> &out)
{
  Vector<BlockHandle> parents, all;
  for (const auto &pair : gone) {
    parents.append(pair.key);
  }
  mayBeChildren(
      lib, std::span<const BlockHandle>(parents.data(), size_t(parents.size())), all);
  StateCache states(lib, time);
  Ancestry ancestry(lib, gone);
  for (BlockHandle h : all) {
    if (gone.lookup_ptr(h)) {
      continue;
    }
    const Transformable t = lib.query<Transformable>(h);
    if (!t || !t.hasSetParentId()) {
      continue;
    }
    Result<ObjectRead> r = readObject(lib, h);
    if (!r.ok()) {
      return r.status();
    }
    const BlockHandle p = liveParent(lib, r->info.parent);
    if (!p || !gone.lookup_ptr(p)) {
      continue;
    }
    Result<Ancestry::Place> place = ancestry.place(h);
    Result<Ancestry::Place> above = ancestry.place(p);
    Result<TransformState> world = states.state(h);
    if (!place.ok() || !above.ok() || !world.ok()) {
      return !place.ok() ? place.status() : !above.ok() ? above.status() : world.status();
    }
    DeletedChild c;
    c.object = h;
    c.parent = place->cycle ? BlockHandle() : above->outside;
    c.world = *world;
    c.depth = place->parentDepth;
    out.append(c);
  }
  std::stable_sort(
      out.data(),
      out.data() + out.size(),
      [](const DeletedChild &a, const DeletedChild &b) { return a.depth < b.depth; });
  return Status();
}

} // namespace detail
} // namespace coredcc
