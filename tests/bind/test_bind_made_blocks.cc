/* A script command can't undo a block it makes directly, so a run that does fails,
 * whatever its slots; one that makes blocks through sub-commands, with a redo slot, keeps
 * their ids through undo and redo (docs/plans/2026-12-02-rerun-determinism.md §4.1). */
#include "script_fixture.h"

#include <cstring>

test_init;

namespace {

/* The Live blocks' ids. */
litestl::util::Vector<BlockId> liveIds(Library &lib)
{
  litestl::util::Vector<BlockId> ids;
  lib.forEach([&](BlockHandle, const Datablock &d) {
    if (d.state() == BlockState::Live) {
      ids.append(d.id());
    }
  });
  return ids;
}

constexpr const char *kRedoSlots = "canRun exec undo redo byteSize discard";

} // namespace

/* A host binding that makes a block from a script's exec: refused with or without a redo
 * slot, with the command's own undo run and the block destroyed. */
static void test_direct_refused()
{
  Host host;
  Script k;
  {
    Setup s;
    test_assert(registerScript(s, host, &k, "js.make", kCore).ok());
    test_assert(registerScript(s, host, &k, "js.makeRedo", kRedoSlots).ok());
    BlockId made;
    k.onExec = [&](Context &ctx) {
      Result<BlockHandle> h =
          ctx.library()->create(kMeshType, "direct", litestl::alloc::New<Mesh>("Mesh"));
      test_assert(h.ok());
      made = ctx.library()->get(*h)->id();
    };
    for (const char *invocation : {"js.make(amount=3)", "js.makeRedo(amount=3)"}) {
      const int blocks = s.w.lib.size();
      const int64_t c0 = count(s.ctx);
      const int undos = k.undos;
      sc::BagResult out = sc::invoke(s.ctx, invocation);
      test_assert(out.status.code() == StatusCode::FailedPrecondition);
      test_assert(hasMsg(out.status,
                         "makes blocks directly: make them through sub-commands, and "
                         "give it a redo slot that does nothing"));
      test_assert(k.undos == undos + 1 && count(s.ctx) == c0);
      test_assert(s.w.lib.size() == blocks && !s.w.lib.find(made));
      test_assert(s.history.size() == 0 && !s.w.rt.hasStickyError());
    }
  }
  test_assert(k.discards == k.makes && host.live() == 0);
}

/* Through a sub-command with a redo slot the block is the sub-command's: undo and redo
 * bring it back with its id. */
static void test_through_sub()
{
  Host host;
  Script k;
  {
    Setup s;
    test_assert(registerScript(s, host, &k, "js.dup", kRedoSlots).ok());
    k.onExec = [&](Context &ctx) {
      sc::BagResult out = sc::invoke(ctx, "test.createMesh()");
      test_assert(out.status.ok());
    };
    const litestl::util::Vector<BlockId> before = liveIds(s.w.lib);
    test_assert(sc::invoke(s.ctx, "js.dup(amount=1)").status.ok());
    BlockId made;
    for (BlockId id : liveIds(s.w.lib)) {
      if (!before.contains(id)) {
        made = id;
      }
    }
    test_assert(!made.local.isNull());
    test_assert(sc::undo(s.ctx).ok());
    test_assert(s.w.lib.get(s.w.lib.find(made))->state() == BlockState::InHistory);
    test_assert(sc::redo(s.ctx).ok() && k.execs == 1);
    test_assert(s.w.lib.get(s.w.lib.find(made))->state() == BlockState::Live);
    test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
  }
  test_assert(k.discards == k.makes && host.live() == 0);
}

int main()
{
  test_direct_refused();
  test_through_sub();
  return test_end();
}
