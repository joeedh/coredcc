#include "coredcc/command/executor/internal.h"

/** \file
 * What a run keeps of its context so that a re-run can act where the first run did, or
 * say that it couldn't: the scene lock and the drift hash's entries for sub-commands
 * (docs/plans/2026-12-02-rerun-determinism.md §4.2, §4.3).
 */

namespace coredcc::detail {

SceneLock lockScene(const Context &ctx)
{
  SceneLock lock;
  Library *lib = ctx.library();
  if (lib) {
    lock.lib = lib->ref();
  }
  const BlockHandle h = ctx.scene();
  if (!h) {
    lock.kind = SceneLock::Kind::None;
    return lock;
  }
  const Datablock *b = lib ? lib->get(h) : nullptr;
  if (!b || b->state() == BlockState::Doomed) {
    return lock; /* Off: a handle that resolves to no block can't be put back */
  }
  lock.kind = SceneLock::Kind::Block;
  lock.id = b->id();
  lock.state = b->state();
  return lock;
}

uint64_t statusHash(const Status &s)
{
  return foldHash(0x5EEDFA11ull, uint64_t(s.code()));
}

uint64_t subStartHash(uint32_t position, const CommandDef &def, const PropertyBag &inputs)
{
  uint64_t h = foldHash(foldHash(0x5B5747ull, position), def.id().value);
  for (int i : inputs.setOrder()) {
    h = foldHash(h, detail::fnv1a64(inputs.def(i).apiName().c_str()));
    h = foldHash(h, inputs.givenUnset(i) ? 0x0E5E7ull : inputs.value(i).computeHash());
  }
  return h;
}

} // namespace coredcc::detail
