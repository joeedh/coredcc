/* The re-run rule of runSub: under a command without a redo slot, which redo runs again,
 * only commands without one, or RerunSafe ones, may run (ubertopo plan
 * 2026-11-30-datapath-undo §3.2.7). */
#include "command_fixture.h"

#include <cstring>

test_init;

/* Body parents: `plain` has no redo slot, `withRedo` has one, `safe` has one and is
 * RerunSafe, `quiet` has none and is NoUndo. */
struct Parents : Setup {
  const CommandDef *plain = nullptr;
  const CommandDef *withRedo = nullptr;
  const CommandDef *safe = nullptr;
  const CommandDef *quiet = nullptr;
  const CommandDef *createMesh = nullptr;

  Parents()
  {
    Runtime &rt = w.rt;
    plain = addBodyCommand(rt, "test.body", false);
    withRedo = addBodyCommand(rt, "test.bodyRedo", true);
    safe = addBodyCommand(rt, "test.bodySafe", true, CommandFlags::RerunSafe);
    quiet = addBodyCommand(rt, "test.bodyQuiet", false, CommandFlags::NoUndo);
    createMesh = rt.ext<CommandRegistry>().find("test.createMesh");
  }
  Result<PropertyBag> run(const CommandDef *def, int64_t body)
  {
    PropertyBag in = def->newInputs();
    test_assert(in.set("body", PropValue::ofInt(body)).ok());
    return ex.run(ctx, *def, std::move(in));
  }
};

/* A sub-command with a redo slot that isn't RerunSafe, under a parent or a grandparent
 * without one: refused before it runs, naming both, with nothing left behind. */
static void test_refused()
{
  Parents s;
  const int blocks = s.w.lib.size();
  g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *s.createMesh); };
  Result<PropertyBag> r = s.run(s.plain, 0);
  test_assert(r.status().code() == StatusCode::FailedPrecondition);
  test_assert(
      hasMsg(r.status(), "runSub(test.createMesh): 'test.body' has no redo slot"));
  test_assert(hasMsg(r.status(), "isn't RerunSafe"));
  test_assert(s.history.size() == 0 && s.w.lib.size() == blocks &&
              !s.w.rt.hasStickyError());

  /* Under a RerunSafe parent that is under one without redo: the grandparent counts. */
  g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *s.safe, 1); };
  g_bodies[1] = [&](Context &ctx) { return runSubOf(ctx, *s.createMesh); };
  r = s.run(s.plain, 0);
  test_assert(r.status().code() == StatusCode::FailedPrecondition &&
              hasMsg(r.status(), "'test.body' has no redo slot"));
  test_assert(s.history.size() == 0 && s.w.lib.size() == blocks);
  /* With redo all the way up, the same tree runs. */
  test_assert(s.run(s.withRedo, 0).ok() && s.w.lib.size() == blocks + 1);
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.redo(s.ctx).ok());
}

/* What may run under a parent without redo, and what anything may run under one with it.
 */
static void test_allowed()
{
  Parents s;
  /* A re-run command (test.add has no redo slot). */
  g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *s.add); };
  test_assert(s.run(s.plain, 0).ok() && s.w.tool.count == 5);
  /* A RerunSafe one: core.property.set. */
  g_bodies[0] = [](Context &ctx) {
    return setValueUndo(ctx, "tool.strength", PropValue::ofFloat(0.25));
  };
  test_assert(s.run(s.plain, 0).ok() && s.w.tool.strength == 0.25);
  test_assert(s.history.head()->subCount() == 1);
  /* Anything under a parent with redo, or one that nothing can redo: a NoUndo parent, or
   * an executor without a history. */
  const int blocks = s.w.lib.size();
  g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *s.createMesh); };
  test_assert(s.run(s.withRedo, 0).ok() && s.w.lib.size() == blocks + 1);
  test_assert(s.run(s.quiet, 0).ok() && s.w.lib.size() == blocks + 2);
  CommandExecutor none(&s.w.rt, nullptr);
  Context other = s.w.context();
  other.setExecutor(&none);
  PropertyBag in = s.plain->newInputs();
  test_assert(in.set("body", PropValue::ofInt(0)).ok());
  test_assert(none.run(other, *s.plain, std::move(in)).ok() &&
              s.w.lib.size() == blocks + 3);
  /* But a NoUndo command run as a sub-command doesn't exempt what is under it. */
  g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *s.quiet, 1); };
  g_bodies[1] = [&](Context &ctx) { return runSubOf(ctx, *s.createMesh); };
  test_assert(s.run(s.plain, 0).status().code() == StatusCode::FailedPrecondition);
}

/* Redo of a parent without redo whose exec sets values: exec runs again, and the values
 * are the same. */
static void test_redo_sets_again()
{
  Parents s;
  g_bodies[0] = [](Context &ctx) {
    CDCC_TRY(setValueUndo(ctx, "tool.strength", PropValue::ofFloat(0.75)));
    CDCC_TRY(setValueUndo(ctx, "tool.free", PropValue::ofFloat(2)));
    return setValueUndo(ctx, "objects[0].location[1]", PropValue::ofFloat(3));
  };
  test_assert(s.run(s.plain, 0).ok() && g_bodyExecs[0] == 1);
  const auto applied = [&] {
    return s.w.tool.strength == 0.75 && s.w.tool.free == 2 &&
           s.w.object(0).location[1] == 3;
  };
  const auto unapplied = [&] {
    return s.w.tool.strength == 0.5 && s.w.tool.free == 0 &&
           s.w.object(0).location[1] == 0;
  };
  test_assert(applied() && s.history.head()->subCount() == 3);
  for (int i = 0; i < 2; i++) {
    test_assert(s.ex.undo(s.ctx).ok() && unapplied());
    test_assert(s.ex.redo(s.ctx).ok() && applied() && g_bodyExecs[0] == 2 + i);
    test_assert(s.history.at(0).subCount() == 3);
  }
  test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
}

/* The rule holds when redo runs exec again too: a redo that now takes another branch is
 * refused, and fails as a redo does. */
static void test_checked_on_redo()
{
  Parents s;
  bool make = false;
  g_bodies[0] = [&](Context &ctx) {
    return make ? runSubOf(ctx, *s.createMesh) : runSubOf(ctx, *s.add);
  };
  test_assert(s.run(s.plain, 0).ok() && s.w.tool.count == 5);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
  make = true;
  const int blocks = s.w.lib.size();
  const Status r = s.ex.redo(s.ctx);
  test_assert(r.code() == StatusCode::FailedPrecondition && hasMsg(r, "isn't RerunSafe"));
  test_assert(s.w.lib.size() == blocks && s.w.tool.count == 4 && s.history.canRedo());
  /* Rolled back and kept: once exec takes the allowed branch again, redo passes. */
  make = false;
  test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.count == 5);
}

/* Script hosts give the flag through commandDefFlags; it is in the bound enum. */
static void test_flag()
{
  Parents s;
  test_assert(s.safe->has(CommandFlags::RerunSafe) &&
              !s.plain->has(CommandFlags::RerunSafe));
  const CommandDef *set = s.w.rt.ext<CommandRegistry>().find(kSetPropertyCommand);
  test_assert(!set); /* registered at the first setValueUndo */
  test_assert(setValueUndo(s.ctx, "tool.free", PropValue::ofFloat(1)).ok());
  set = s.w.rt.ext<CommandRegistry>().find(kSetPropertyCommand);
  test_assert(set && set->has(CommandFlags::RerunSafe));
}

int main()
{
  test_refused();
  test_allowed();
  test_redo_sets_again();
  test_checked_on_redo();
  test_flag();
  return test_end();
}
