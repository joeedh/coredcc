#pragma once

/* The scene evaluator's small helpers, shared by its files (evaluator.cc, the patch and
 * the audit). Internal. */

#include "coredcc/base/iface/registry.h"
#include "coredcc/lib/registry.h"
#include "coredcc/scene/evaluator.h"

namespace coredcc::detail::eval {

inline const InterfaceId kTransformableId = InterfaceId::of(Transformable::ifaceName);
inline const InterfaceId kSpatialId = InterfaceId::of(Spatial::ifaceName);
inline const InterfaceId kInvalidationId = InterfaceId::of(Invalidation::ifaceName);

/* The record, or null unless it is Live. */
inline const Datablock *live(const Library &lib, BlockHandle h)
{
  const Datablock *b = lib.get(h);
  return b && b->state() == BlockState::Live ? b : nullptr;
}

/* `hint`, if it still names that, saves looking for it. */
inline BlockHandle liveBlock(const Library &lib, const BlockId &id, BlockHandle hint)
{
  const Datablock *b = live(lib, hint);
  return b && b->id() == id ? hint : detail::liveBlock(lib, id);
}

/* Library::data, with the provider known. */
inline void *dataOf(const Library &lib, BlockHandle h, const SceneBlockType &t)
{
  const Datablock *b = live(lib, h);
  return b && t.provider ? t.provider.data(*b) : nullptr;
}

/* What Library::queryRaw would do. */
inline CapMode modeFor(const Library &lib,
                       BlockHandle h,
                       InterfaceId iface,
                       const IfaceTable *table,
                       bool hasQuery,
                       bool isNull)
{
  const Datablock *b = lib.get(h);
  if (b && b->hasFlag(BlockFlags::HasOverrides)) {
    bool overridden = false;
    lib.forEachOverride(
        h, [&](InterfaceId id, const IfaceRef &) { overridden |= id == iface; });
    if (overridden) {
      return CapMode::Dynamic;
    }
  }
  if (table && !isNull) {
    return CapMode::Table;
  }
  return hasQuery ? CapMode::Dynamic : CapMode::None;
}

/* The interface, for a block whose data is `data` now. */
template <class I>
I get(const Library &lib, CapMode mode, const IfaceTable *table, BlockHandle h, void *data)
{
  I out;
  if (mode == CapMode::Table) {
    static_cast<IfaceRef &>(out) = IfaceRef(table, data);
  } else if (mode == CapMode::Dynamic) {
    out = lib.query<I>(h);
  }
  return out;
}

/* A sticky error, as the first one of the evaluation. */
inline bool takeError(Runtime &rt, Status &foreign)
{
  if (!rt.hasStickyError()) {
    return false;
  }
  Status s = rt.takeStickyError();
  if (foreign.ok()) {
    foreign = std::move(s);
  }
  return true;
}

/* What the users lists are keyed by: `read`'s ids, canonical, resolved or not. */
inline BlockId keyOf(const ClientRegistry &clients, const BlockId &id)
{
  return id.isNull() ? id : clients.canonical(id);
}

} // namespace coredcc::detail::eval
