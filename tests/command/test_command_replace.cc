/* Commands replaced and removed while the history has steps of them
 * (docs/plans/2026-12-26-cpp-plugins.md, section 3). What the registry itself does is in
 * test_command_replace_registry.cc, and last-used values in
 * test_command_replace_values.cc. */
#include "replace_fixture.h"

test_init;

/* ---- folding ---- */

/* The same fold key and the same C++ type: only the defs say that these are two versions,
 * whose objects may differ. */
static void test_fold()
{
  Replacing s;
  test_assert(s.runFold(7).ok() && s.runFold(7).ok() && s.history.size() == 1);
  const CommandDef *old = s.fold;
  s.fold = checked(replaceNativeCommand<Foldable>(
      s.rt,
      CommandDef("test.fold")
          .input(PropertyDef::intProp("key"))
          .input(PropertyDef::intProp("more").defaultValue(PropValue::ofInt(0)))));
  test_assert(old->retired() && !s.fold->retired());
  test_assert(s.runFold(7).ok() && s.history.size() == 2);
  test_assert(&s.history.at(0).def() == old && &s.history.at(1).def() == s.fold);
  test_assert(s.runFold(7).ok() && s.history.size() == 2); /* the new version folds */
  test_assert(s.w.tool.count == 8);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 6);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
  test_assert(s.ex.redo(s.ctx).ok() && s.ex.redo(s.ctx).ok());

  /* A removed command's step takes no other command's run either, but two commands that
   * are both registered still fold, as they always did. */
  const CommandDef *other = checked(addNativeCommand<Foldable>(
      s.rt, CommandDef("test.foldOther").input(PropertyDef::intProp("key"))));
  s.history.clear();
  test_assert(s.runFold(7).ok());
  const auto runOther = [&] {
    PropertyBag in = other->newInputs();
    test_assert(in.set("key", PropValue::ofInt(7)).ok());
    return s.ex.run(s.ctx, *other, std::move(in)).status();
  };
  test_assert(runOther().ok() && s.history.size() == 1);
  test_assert(s.reg.remove("test.fold").ok());
  test_assert(runOther().ok() && s.history.size() == 2);
  test_assert(s.clean() && s.history.validate().ok());
}

/* ---- rerunHead ---- */

static void test_rerun_head()
{
  for (const bool removed : {false, true}) {
    Replacing s;
    test_assert(s.runAdd(3).ok() && s.w.tool.count == 7);
    PropertyBag in = s.add->newInputs();
    const CommandDef *now = nullptr;
    if (removed) {
      test_assert(s.reg.remove("test.add").ok());
    } else {
      now = s.replaceAdd();
    }
    const Status r = s.ex.rerunHead(s.ctx, std::move(in));
    test_assert(r.code() == StatusCode::FailedPrecondition);
    test_assert(
        hasMsg(r, removed ? "'test.add' was removed" : "'test.add' was replaced"));
    /* The new version's inputs don't make the old step the new command's either. */
    if (now) {
      test_assert(s.ex.rerunHead(s.ctx, now->newInputs()).code() ==
                  StatusCode::FailedPrecondition);
    }
    test_assert(s.w.tool.count == 7 && s.history.size() == 1 && s.history.head());
    test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
    test_assert(s.clean());
  }
}

/* The head's command is the same, but a sub-command of it was replaced. If the new run
 * failed, the old one would have to be put back by running its exec again, which would
 * run the new sub-command. So it is refused at once, and the step stays. */
static void test_rerun_head_sub()
{
  for (const bool deep : {false, true}) {
    Replacing s;
    /* A head with a redo slot, but its sub-command would run again. */
    const CommandDef *head = deep ? s.withRedo : s.plain;
    g_bodies[0] = [&](Context &ctx) {
      return deep ? runSubOf(ctx, *s.plain, 1) : Replacing::subAdd(ctx);
    };
    g_bodies[1] = Replacing::subAdd;
    test_assert(s.run(head, 0).ok() && s.w.tool.count == 5);
    s.replaceAdd();
    PropertyBag in = head->newInputs();
    test_assert(in.set("body", PropValue::ofInt(2)).ok());
    const Status r = s.ex.rerunHead(s.ctx, std::move(in));
    test_assert(r.code() == StatusCode::FailedPrecondition &&
                hasMsg(r, "'test.add' was replaced"));
    test_assert(s.w.tool.count == 5 && s.history.size() == 1 && g_bodyExecs[2] == 0);
    test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4 && s.clean());
  }
}

/* A head that is put back through redo slots, by the old sub-command's own code, runs
 * again with the new version, also when that fails. */
static void test_rerun_head_redo_slots()
{
  Replacing s;
  const int blocks = s.w.lib.size();
  g_bodies[0] = [&](Context &ctx) {
    return runSubOf(ctx, *s.reg.find("test.createMesh"));
  };
  test_assert(s.run(s.withRedo, 0).ok() && s.w.lib.size() == blocks + 1);
  const CommandDef *old = s.reg.find("test.createMesh");
  checked(replaceNativeCommand<Refuse>(s.rt, CommandDef("test.createMesh")));
  PropertyBag in = s.withRedo->newInputs();
  test_assert(in.set("body", PropValue::ofInt(0)).ok());
  test_assert(hasMsg(s.ex.rerunHead(s.ctx, std::move(in)), "nothing selected"));
  test_assert(g_bodyExecs[0] == 2 && s.history.size() == 1);
  test_assert(&s.history.at(0).sub(0).def() == old && s.w.lib.size() == blocks + 1);
  test_assert(s.ex.undo(s.ctx).ok() && s.clean());
}

/* ---- redo by running exec again ---- */

/* Undoes the only step, replaces or removes test.add, and expects a refused redo that
 * changes nothing. */
static void expectRefusedRedo(Replacing &s, bool removed)
{
  const int64_t after = s.w.tool.count;
  test_assert(s.history.size() == 1 && s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
  int execs[4];
  std::copy(std::begin(g_bodyExecs), std::end(g_bodyExecs), execs);
  if (removed) {
    test_assert(s.reg.remove("test.add").ok());
  } else {
    s.replaceAdd();
  }
  for (int i = 0; i < 2; i++) {
    const Status r = s.ex.redo(s.ctx);
    test_assert(r.code() == StatusCode::FailedPrecondition);
    test_assert(
        hasMsg(r, removed ? "'test.add' was removed" : "'test.add' was replaced"));
    test_assert(s.w.tool.count == 4 && s.history.canRedo() && !s.history.canUndo());
    test_assert(std::equal(std::begin(execs), std::end(execs), g_bodyExecs));
  }
  test_assert(after != 4 && s.clean() && s.history.validate().ok());
}

static void test_redo_replaced_sub()
{
  for (const bool removed : {false, true}) {
    {
      Replacing s;
      g_bodies[0] = Replacing::subAdd;
      test_assert(s.run(s.plain, 0).ok());
      expectRefusedRedo(s, removed);
    }
    { /* two levels down */
      Replacing s;
      g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *s.plain, 1); };
      g_bodies[1] = Replacing::subAdd;
      test_assert(s.run(s.plain, 0).ok());
      expectRefusedRedo(s, removed);
    }
    { /* under a parent with a redo slot, whose sub-command runs again */
      Replacing s;
      g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *s.plain, 1); };
      g_bodies[1] = Replacing::subAdd;
      test_assert(s.run(s.withRedo, 0).ok());
      expectRefusedRedo(s, removed);
    }
    { /* in a group, after a step that isn't concerned: it doesn't run again either */
      Replacing s;
      g_bodies[0] = Replacing::subAdd;
      test_assert(s.ex.beginGroup(s.ctx, "group").ok());
      test_assert(s.run(s.plain, 2).ok() && s.run(s.plain, 0).ok());
      test_assert(s.ex.endGroup(s.ctx).ok());
      expectRefusedRedo(s, removed);
    }
  }
}

/* A sub-command that failed isn't in the record, but the exec that went on without it
 * would take another way if the new version succeeds. */
static void test_redo_failed_sub()
{
  for (const int deep : {0, 1, 2}) {
    Replacing s;
    const auto tryAdd = [&](Context &ctx) {
      PropertyBag in = s.add->newInputs();
      test_assert(in.set("amount", PropValue::ofInt(-1)).ok());
      return ctx.executor()->runSub(ctx, *s.add, std::move(in)).status();
    };
    g_bodies[0] = [&](Context &ctx) {
      Status tried = deep == 0 ? tryAdd(ctx) : runSubOf(ctx, *s.plain, 1);
      test_assert(!tried.ok());
      setCount(ctx, 5);
      return Status();
    };
    g_bodies[1] = [&](Context &ctx) {
      /* It fails with test.add, or after a run of it that worked. */
      CDCC_TRY(deep == 1 ? tryAdd(ctx) : Replacing::subAdd(ctx));
      return Status::error(StatusCode::Internal, "no");
    };
    test_assert(s.run(s.plain, 0).ok() && s.w.tool.count == 5);
    test_assert(s.history.at(0).subCount() == 0);
    s.w.tool.count = 4;
    test_assert(s.ex.undo(s.ctx).ok() && s.ex.redo(s.ctx).ok());
    s.w.tool.count = 5;
    /* Still known after a redo that ran the exec again. */
    test_assert(s.ex.undo(s.ctx).ok());
    s.w.tool.count = 4;
    s.replaceAdd();
    const Status r = s.ex.redo(s.ctx);
    test_assert(r.code() == StatusCode::FailedPrecondition &&
                hasMsg(r, "'test.add' was replaced"));
    test_assert(s.w.tool.count == 4 && s.clean());
  }
}

/* One that canRun refused counts too. And a redo whose exec fails leaves the record as it
 * was, with what its last good run tried. */
static void test_redo_refused_sub()
{
  Replacing s;
  const CommandDef def("test.no");
  checked(addNativeCommand<Refuse>(s.rt, def));
  bool fail = false;
  g_bodies[0] = [&](Context &ctx) {
    if (fail) {
      return Status::error(StatusCode::Internal, "no");
    }
    test_assert(!runSubOf(ctx, *s.reg.find("test.no")).ok());
    setCount(ctx, 5);
    return Status();
  };
  test_assert(s.run(s.plain, 0).ok() && s.ex.undo(s.ctx).ok());
  fail = true;
  test_assert(s.ex.redo(s.ctx).code() == StatusCode::Internal && s.history.canRedo());
  fail = false;
  checked(replaceNativeCommand<Refuse>(s.rt, def));
  const Status r = s.ex.redo(s.ctx);
  test_assert(r.code() == StatusCode::FailedPrecondition &&
              hasMsg(r, "'test.no' was replaced"));
  test_assert(g_bodyExecs[0] == 2 && s.clean());
}

/* An undo that fails half-way redoes what it had undone, without a preflight. That can't
 * run a new version either, so the step is dropped, as one that can't be put back. */
static void test_roll_forward()
{
  for (const bool replace : {false, true}) {
    Replacing s;
    const CommandDef *stuck =
        checked(addNativeCommand<StuckUndo>(s.rt, CommandDef("test.stuck")));
    g_bodies[0] = [&](Context &ctx) {
      CDCC_TRY(runSubOf(ctx, *stuck));
      return runSubOf(ctx, *s.plain, 1);
    };
    g_bodies[1] = Replacing::subAdd;
    test_assert(s.run(s.withRedo, 0).ok() && s.w.tool.count == 5);
    if (replace) {
      s.replaceAdd();
    }
    const Status u = s.ex.undo(s.ctx);
    test_assert(!u.ok() && hasMsg(u, "stuck"));
    test_assert(hasMsg(u, "'test.add' was replaced") == replace);
    test_assert(g_bodyExecs[1] == (replace ? 1 : 2));
    test_assert(s.w.tool.count == (replace ? 4 : 5));
    test_assert(!s.history.canRedo() && s.clean() && s.history.validate().ok());
  }
}

/* ---- undo and redo across versions ---- */

/* Steps of both versions: the old one's object, bags and code are its own. */
static void test_undo_redo()
{
  Replacing s;
  test_assert(s.runAdd(2).ok() && s.w.tool.count == 6);
  const CommandDef *old = s.add;
  const CommandDef *now = s.replaceAdd();
  test_assert(old->findInput("amount") && now->findInput("tens"));
  PropertyBag in = now->newInputs();
  test_assert(in.set("tens", PropValue::ofInt(3)).ok());
  test_assert(s.ex.run(s.ctx, *now, std::move(in)).ok() && s.w.tool.count == 36);
  test_assert(s.history.size() == 2);
  for (int i = 0; i < 2; i++) {
    g_log.clear();
    test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 6 && g_log == "undo-ten;");
    test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4 &&
                g_log == "undo-ten;undo;");
    g_log.clear();
    /* Neither has a redo slot or a sub-command: the old exec runs again. */
    test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.count == 6 && g_log == "exec2;");
    test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.count == 36);
  }
  /* The old step still shows what it was. */
  const CommandRecord &first = s.history.at(0);
  test_assert(&first.def() == old && old->retired() && old->generation() == 1);
  test_assert(std::string(old->name().c_str()) == "test.add" &&
              first.inputs().get("amount")->asInt() == 2);
  /* And after a removal, both. */
  test_assert(s.reg.remove("test.add").ok() && now->retired());
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
  test_assert(s.ex.redo(s.ctx).ok() && s.ex.redo(s.ctx).ok() && s.w.tool.count == 36);
  g_log.clear();
  s.history.clear();
  test_assert(g_log.find("discard;") != std::string::npos &&
              g_log.find("discard-ten;") != std::string::npos);
  test_assert(s.clean());
}

/* A redo slot of the old version, in a group and under a parent that has one: nothing
 * runs again, so nothing is refused. */
static void test_undo_redo_slots()
{
  Replacing s;
  const int blocks = s.w.lib.size();
  const auto live = [&] {
    int n = 0;
    s.w.lib.forEach([&](BlockHandle, const Datablock &b) {
      n += b.state() == BlockState::Live ? 1 : 0;
    });
    return n;
  };
  g_bodies[0] = [&](Context &ctx) {
    return runSubOf(ctx, *s.reg.find("test.createMesh"));
  };
  test_assert(s.run(s.withRedo, 0).ok());
  test_assert(s.ex.beginGroup(s.ctx, "group").ok());
  test_assert(s.run(s.withRedo, 0).ok() && s.runAdd(1).ok());
  test_assert(s.ex.endGroup(s.ctx).ok() && s.history.size() == 2);
  test_assert(live() == blocks + 2 && s.w.tool.count == 5);

  test_assert(checked(replaceNativeCommand<Refuse>(s.rt, CommandDef("test.createMesh"))));
  s.replaceAdd();
  checked(replaceNativeCommand<Refuse>(s.rt, CommandDef("test.bodyRedo")));
  for (int i = 0; i < 2; i++) {
    test_assert(s.ex.undo(s.ctx).ok() && live() == blocks + 1 && s.w.tool.count == 4);
    test_assert(s.ex.undo(s.ctx).ok() && live() == blocks);
    test_assert(s.ex.redo(s.ctx).ok() && live() == blocks + 1);
    test_assert(s.ex.redo(s.ctx).ok() && live() == blocks + 2 && s.w.tool.count == 5);
  }
  test_assert(s.clean() && s.history.validate().ok());
}

/* A parent that is itself replaced, with sub-commands that weren't: its old exec runs
 * again, as it would have. */
static void test_redo_replaced_parent()
{
  Replacing s;
  g_bodies[0] = Replacing::subAdd;
  test_assert(s.run(s.plain, 0).ok() && s.w.tool.count == 5);
  checked(replaceNativeCommand<Refuse>(s.rt, CommandDef("test.body")));
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
  test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.count == 5 && g_bodyExecs[0] == 2);
  test_assert(s.clean());
}

/* An interactive step of an old version is undone and redone by its slots. */
static void test_interactive_step()
{
  Replacing s;
  test_assert(s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs()).ok());
  test_assert(setValue(s.ctx, "tool.strength", PropValue::ofFloat(0.875)).ok());
  test_assert(s.ex.commit(s.ctx).ok());
  test_assert(s.reg.remove("test.drag").ok());
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.strength == 0.5);
  test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.strength == 0.875);
  test_assert(s.clean());
}

int main()
{
  test_fold();
  test_rerun_head();
  test_rerun_head_sub();
  test_rerun_head_redo_slots();
  test_redo_replaced_sub();
  test_redo_failed_sub();
  test_redo_refused_sub();
  test_roll_forward();
  test_undo_redo();
  test_undo_redo_slots();
  test_redo_replaced_parent();
  test_interactive_step();
  return test_end();
}
