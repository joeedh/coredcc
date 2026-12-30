/* Roll-forward on a failed undo, roll-back on a failed redo, and what LinearHistory,
 * rerunHead, revertHead and cancel do with each outcome (UberTopo plan
 * 2026-11-30-datapath-undo, §3.2.6, stage D5). */
#include "command_fixture.h"

#include <string>

test_init;

static bool g_undoFails[8], g_redoFails[8], g_lost[8];
static bool g_parentFails = false;

/* Adds `amount` to tool.count. Its undo fails (leaving its state as it was) while
 * g_undoFails[id] is set, and its redo while g_redoFails[id] is. Logs "u<id>;", "r<id>;",
 * and "U!<id>;", "R!<id>;" for a failure. */
struct Flaky {
  int64_t id = 0, amount = 0, before = 0;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    id = inputInt(ctx, "id");
    amount = inputInt(ctx, "amount");
    before = count(ctx);
    setCount(ctx, before + amount);
    return Status();
  }
  void undo(Context &ctx)
  {
    const std::string n = std::to_string(id);
    if (g_undoFails[id]) {
      g_log += "U!" + n + ";";
      ctx.runtime().setStickyError(
          Status::error(StatusCode::Internal, ("undo " + n + " failed").c_str()));
      return;
    }
    setCount(ctx, before);
    g_log += "u" + n + ";";
  }
  Status redo(Context &ctx)
  {
    const std::string n = std::to_string(id);
    if (g_redoFails[id]) {
      g_log += "R!" + n + ";";
      return Status::error(StatusCode::Internal, ("redo " + n + " failed").c_str());
    }
    setCount(ctx, before + amount);
    g_log += "r" + n + ";";
    return Status();
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  static lbt::Struct<Flaky> *defineBindings()
  {
    auto *st = new lbt::Struct<Flaky>("test::Flaky", sizeof(Flaky));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

namespace {
/* A Flaky with a checkUndo slot: Ok, or HistoryLost while g_lost[id] is set. */
struct Checked : Flaky {
  Status checkUndo(Context &) const
  {
    return g_lost[id] ? Status::error(StatusCode::HistoryLost, "its journal was cleared")
                      : Status();
  }
  static lbt::Struct<Checked> *defineBindings()
  {
    auto *st = new lbt::Struct<Checked>("test::RollChecked", sizeof(Checked));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, checkUndo, MARGS("ctx"));
    return st;
  }
};
} // namespace

/* A parent with a redo slot whose exec runs g_bodies[body]. Its own undo fails while
 * g_parentFails is set. Logs "uP;", "rP;", "P!;". */
struct FlakyBody : BodyRedo {
  void undo(Context &ctx)
  {
    if (g_parentFails) {
      g_log += "P!;";
      ctx.runtime().setStickyError(Status::error(StatusCode::Internal, "parent failed"));
      return;
    }
    g_log += "uP;";
  }
  Status redo(Context &)
  {
    g_log += "rP;";
    return Status();
  }
  static lbt::Struct<FlakyBody> *defineBindings()
  {
    auto *st = new lbt::Struct<FlakyBody>("test::FlakyBody", sizeof(FlakyBody));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

struct Roll : Setup {
  const CommandDef *plain = nullptr;   /* Flaky: no checkUndo */
  const CommandDef *checked = nullptr; /* Checked */
  const CommandDef *body = nullptr;    /* FlakyBody */
  const CommandDef *dragBody = nullptr;
  const CommandDef *rerun = nullptr; /* Body: no redo slot */
  int64_t base = 0;

  Roll()
  {
    Runtime &rt = w.rt;
    for (int i = 0; i < 8; i++) {
      g_undoFails[i] = g_redoFails[i] = g_lost[i] = false;
    }
    g_parentFails = false;
    const auto def = [](const char *name) {
      return CommandDef(name)
          .input(PropertyDef::intProp("id"))
          .input(PropertyDef::intProp("amount"));
    };
    plain = *addNativeCommand<Flaky>(rt, def("test.flaky"));
    checked = *addNativeCommand<Checked>(rt, def("test.flakyChecked"));
    rerun = addBodyCommand(rt, "test.rerunBody", false); /* clears the bodies */
    body = *addNativeCommand<FlakyBody>(
        rt, CommandDef("test.flakyBody").input(PropertyDef::intProp("body")));
    dragBody = *addNativeCommand<FlakyBody>(rt,
                                            CommandDef("test.flakyDrag")
                                                .flags(CommandFlags::Interactive)
                                                .input(PropertyDef::intProp("body")));
    base = count(ctx);
  }
  static PropertyBag inputs(const CommandDef &def, int64_t id, int64_t amount)
  {
    PropertyBag in = def.newInputs();
    test_assert(in.set("id", PropValue::ofInt(id)).ok());
    test_assert(in.set("amount", PropValue::ofInt(amount)).ok());
    return in;
  }
  Status run(const CommandDef &def, int64_t id, int64_t amount)
  {
    return ex.run(ctx, def, inputs(def, id, amount)).status();
  }
  Status runBody(const CommandDef &def, int64_t b = 0)
  {
    PropertyBag in = def.newInputs();
    test_assert(in.set("body", PropValue::ofInt(b)).ok());
    return ex.run(ctx, def, std::move(in)).status();
  }
  /* g_bodies[b] runs Checked subs 1, 2 and 3, adding 1, 10 and 100. */
  void threeSubs(int b = 0)
  {
    g_bodies[b] = [this](Context &c) {
      CDCC_TRY(sub(c, *checked, 1, 1));
      CDCC_TRY(sub(c, *checked, 2, 10));
      return sub(c, *checked, 3, 100);
    };
  }
  static Status sub(Context &c, const CommandDef &def, int64_t id, int64_t amount)
  {
    return c.executor()->runSub(c, def, inputs(def, id, amount)).status();
  }
  int64_t added() const
  {
    return count(const_cast<Context &>(ctx)) - base;
  }
};

/* Sub 2 of three fails: 3 is undone, then redone; 1 was never undone. The undo's error
 * doesn't reach the redos, so it is RolledForward, not Partial, and the record is still
 * undoable once the fault clears. */
static void test_sub_fails()
{
  Roll s;
  s.threeSubs();
  test_assert(s.runBody(*s.body).ok() && s.added() == 111);
  g_undoFails[2] = true;
  g_log.clear();
  const UndoReport direct = s.history.head()->undo(s.ctx);
  test_assert(direct.outcome == UndoOutcome::RolledForward && direct.checked);
  test_assert(hasMsg(s.w.rt.takeStickyError(), "undo 2 failed"));
  test_assert(g_log == "u3;U!2;r3;" && s.added() == 111);

  g_log.clear();
  const Status u = s.ex.undo(s.ctx);
  test_assert(u.code() == StatusCode::Internal && hasMsg(u, "undo 2 failed"));
  test_assert(hasMsg(u, "undo can try again"));
  test_assert(g_log == "u3;U!2;r3;" && s.added() == 111);
  test_assert(s.history.canUndo() && s.history.cursor() == 1 && s.history.head());
  test_assert(s.history.lastNotice().empty() && !s.w.rt.hasStickyError());

  g_undoFails[2] = false;
  test_assert(s.ex.undo(s.ctx).ok() && s.added() == 0);
  test_assert(s.ex.redo(s.ctx).ok() && s.added() == 111);
  test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
}

/* The parent's own undo fails: every sub is redone, in order. FlakyBody has no
 * checkUndo, so the record becomes a barrier at once, and the older one goes too. */
static void test_parent_fails()
{
  Roll s;
  s.threeSubs();
  test_assert(s.run(*s.checked, 5, 1000).ok());
  test_assert(s.runBody(*s.body).ok() && s.added() == 1111);
  g_parentFails = true;
  g_log.clear();
  const Status u = s.ex.undo(s.ctx);
  g_parentFails = false;
  test_assert(hasMsg(u, "parent failed") && hasMsg(u, "nothing before it can be undone"));
  test_assert(g_log == "u3;u2;u1;P!;r1;r2;r3;" && s.added() == 1111);
  test_assert(!s.history.canUndo() && s.history.size() == 0);
  test_assert(s.history.lastNotice().find("nothing more to undo: undo of "
                                          "'test.flakyBody' failed: parent failed") == 0);
  test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
}

/* A rolled-forward record whose failing command has no checkUndo becomes a barrier at
 * once; one whose check passed is kept, and becomes a barrier when it rolls forward again
 * on the next undo, unless another history change came in between. */
static void test_barrier_rules()
{
  {
    Roll s;
    test_assert(s.run(*s.plain, 1, 1).ok() && s.run(*s.plain, 2, 10).ok());
    g_undoFails[2] = true;
    const Status u = s.ex.undo(s.ctx);
    test_assert(hasMsg(u, "nothing before it can be undone") && s.added() == 11);
    test_assert(!s.history.canUndo() && s.history.size() == 0);
    test_assert(!s.history.lastNotice().empty());
  }
  {
    Roll s;
    test_assert(s.run(*s.checked, 1, 1).ok() && s.run(*s.checked, 2, 10).ok());
    g_undoFails[2] = true;
    test_assert(hasMsg(s.ex.undo(s.ctx), "undo can try again"));
    test_assert(s.history.canUndo() && s.history.lastNotice().empty());
    const Status again = s.ex.undo(s.ctx);
    test_assert(hasMsg(again, "nothing before it can be undone") && s.added() == 11);
    test_assert(!s.history.canUndo() && s.history.size() == 0);
    test_assert(s.history.lastNotice().find("failed again") != std::string_view::npos);
  }
  {
    Roll s;
    test_assert(s.run(*s.checked, 1, 1).ok());
    g_undoFails[1] = true;
    test_assert(hasMsg(s.ex.undo(s.ctx), "undo can try again"));
    /* A push and an undo in between: the next roll-forward is a first one again. */
    test_assert(s.run(*s.checked, 2, 10).ok() && s.ex.undo(s.ctx).ok());
    test_assert(hasMsg(s.ex.undo(s.ctx), "undo can try again"));
    test_assert(s.history.canUndo() && s.history.canRedo() && s.added() == 1);
    /* Nothing in between this time: the barrier, and the redo side stays. */
    test_assert(hasMsg(s.ex.undo(s.ctx), "nothing before it can be undone"));
    test_assert(!s.history.canUndo() && s.history.canRedo() && s.history.size() == 1);
    test_assert(s.ex.redo(s.ctx).ok() && s.added() == 11);
  }
}

/* Nested: sub B's own sub Y fails; B rolls Z forward, then the parent rolls X forward. */
static void test_nested()
{
  Roll s;
  g_bodies[1] = [&s](Context &c) {
    CDCC_TRY(Roll::sub(c, *s.checked, 1, 1)); /* Y */
    return Roll::sub(c, *s.checked, 2, 10);   /* Z */
  };
  g_bodies[0] = [&s](Context &c) {
    PropertyBag in = s.body->newInputs();
    CDCC_TRY(in.set("body", PropValue::ofInt(1)));
    CDCC_TRY(c.executor()->runSub(c, *s.body, std::move(in)).status()); /* B */
    return Roll::sub(c, *s.checked, 4, 1000);                           /* X */
  };
  test_assert(s.runBody(*s.body).ok() && s.added() == 1011);
  test_assert(s.history.head()->subCount() == 2 &&
              s.history.head()->sub(0).subCount() == 2);
  g_undoFails[1] = true;
  g_log.clear();
  const Status u = s.ex.undo(s.ctx);
  test_assert(hasMsg(u, "undo 1 failed") && hasMsg(u, "undo can try again"));
  test_assert(g_log == "u4;u2;U!1;r2;r4;" && s.added() == 1011);
  g_undoFails[1] = false;
  g_log.clear();
  test_assert(s.ex.undo(s.ctx).ok() && s.added() == 0);
  test_assert(g_log == "u4;u2;u1;uP;uP;");
}

/* A redo that fails while rolling forward makes it Partial: the record and what follows
 * are dropped, and the error names both failures. */
static void test_roll_forward_fails()
{
  Roll s;
  s.threeSubs();
  test_assert(s.runBody(*s.body).ok());
  g_undoFails[2] = g_redoFails[3] = true;
  const UndoReport direct = s.history.head()->undo(s.ctx);
  test_assert(direct.outcome == UndoOutcome::Partial);
  const Status sticky = s.w.rt.takeStickyError();
  test_assert(hasMsg(sticky, "undo 2 failed") && hasMsg(sticky, "redo 3 failed"));
  test_assert(s.added() == 11); /* 3 stayed undone */

  Roll t;
  t.threeSubs();
  test_assert(t.run(*t.checked, 6, 1000).ok() && t.runBody(*t.body).ok());
  test_assert(t.run(*t.checked, 5, 10000).ok() && t.ex.undo(t.ctx).ok());
  test_assert(t.added() == 1111 && t.history.canRedo());
  g_undoFails[2] = g_redoFails[3] = true;
  g_log.clear();
  const Status u = t.ex.undo(t.ctx);
  test_assert(hasMsg(u, "rolling forward, a redo failed too: redo 3 failed"));
  test_assert(hasMsg(u, "failed, so it and the commands after it were dropped"));
  test_assert(g_log == "u3;U!2;R!3;" && t.added() == 1011);
  test_assert(t.history.size() == 1 && t.history.cursor() == 1 && !t.history.canRedo());
  test_assert(t.history.validate().ok() && !t.w.rt.hasStickyError());
}

/* A failed redo undoes what it redid and stays on the redo side (RolledBack); when that
 * undo fails too it is Partial, and the record and what follows are dropped. */
static void test_redo_rolls_back()
{
  Roll s;
  s.threeSubs();
  test_assert(s.runBody(*s.body).ok() && s.run(*s.checked, 5, 1000).ok());
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.undo(s.ctx).ok() && s.added() == 0);
  g_redoFails[3] = true;
  g_log.clear();
  UndoOutcome how = UndoOutcome::Done;
  CommandRecord &rec = const_cast<CommandRecord &>(s.history.at(0));
  test_assert(hasMsg(rec.redo(s.ctx, &how), "redo 3 failed"));
  test_assert(how == UndoOutcome::RolledBack && g_log == "r1;r2;R!3;u2;u1;");
  test_assert(s.added() == 0 && !s.w.rt.hasStickyError());

  test_assert(hasMsg(s.ex.redo(s.ctx), "redo 3 failed"));
  test_assert(s.added() == 0 && s.history.size() == 2 && s.history.cursor() == 0);
  g_redoFails[3] = false;
  test_assert(s.ex.redo(s.ctx).ok() && s.added() == 111);
  test_assert(s.ex.undo(s.ctx).ok());

  g_redoFails[3] = g_undoFails[1] = true;
  g_log.clear();
  const Status r = s.ex.redo(s.ctx);
  test_assert(hasMsg(r, "redo 3 failed") && hasMsg(r, "undo 1 failed"));
  test_assert(hasMsg(r, "undoing what it had redone failed too"));
  test_assert(g_log == "r1;r2;R!3;u2;U!1;" && s.added() == 1);
  test_assert(s.history.size() == 0 && !s.history.canRedo());
  test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
}

/* A cancel never rolls forward: every command is undone, the failure is returned. */
static void test_cancel_doesnt_redo()
{
  Roll s;
  s.threeSubs();
  PropertyBag in = s.dragBody->newInputs();
  test_assert(in.set("body", PropValue::ofInt(0)).ok());
  test_assert(s.ex.beginInteractive(s.ctx, *s.dragBody, std::move(in)).ok());
  test_assert(s.added() == 111);
  g_undoFails[2] = true;
  g_log.clear();
  const Status c = s.ex.cancel(s.ctx);
  test_assert(hasMsg(c, "undo 2 failed") && g_log == "u3;U!2;u1;uP;");
  test_assert(s.added() == 0 && s.history.size() == 0 && !s.ex.interactiveDef());
  test_assert(!s.w.rt.hasStickyError());
}

/* rerunHead and revertHead keep a rolled-forward record where it was, still applied, and
 * return the error; on a HistoryLost preflight they refuse with nothing changed, and the
 * next plain undo sets the barrier. */
static void test_other_callers()
{
  Roll s;
  test_assert(s.run(*s.checked, 1, 1).ok());
  const uint64_t id = s.history.head()->historyId();
  g_undoFails[1] = true;
  const Status r = s.ex.rerunHead(s.ctx, Roll::inputs(*s.checked, 1, 5));
  test_assert(hasMsg(r, "rerunHead: undoing the previous run failed, so it was redone"));
  test_assert(s.history.size() == 1 && s.history.head() &&
              s.history.head()->historyId() == id && s.added() == 1);
  const Status v = s.ex.revertHead(s.ctx, [](CommandRecord &) { return true; });
  test_assert(
      hasMsg(v, "revertHead: undoing 'test.flakyChecked' failed, so it was redone"));
  test_assert(s.history.size() == 1 && s.history.head() && s.added() == 1);
  g_undoFails[1] = false;
  test_assert(s.ex.rerunHead(s.ctx, Roll::inputs(*s.checked, 1, 5)).ok());
  test_assert(s.added() == 5 && s.history.head()->historyId() == id);

  g_lost[1] = true;
  const HistoryState before = s.history.state();
  const Status lr = s.ex.rerunHead(s.ctx, Roll::inputs(*s.checked, 1, 7));
  test_assert(lr.code() == StatusCode::HistoryLost && s.added() == 5);
  const Status lv = s.ex.revertHead(s.ctx, [](CommandRecord &) { return true; });
  test_assert(lv.code() == StatusCode::HistoryLost && s.added() == 5);
  test_assert(s.history.state().serial == before.serial && s.history.canUndo());
  test_assert(s.history.lastNotice().empty());
  test_assert(s.ex.undo(s.ctx).ok() && !s.history.canUndo() && s.added() == 5);
  test_assert(!s.history.lastNotice().empty());
  test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
}

/* A sub without a redo slot that ran property-set subs rolls forward by running exec
 * again, with the same values (OQ-D9). A Context with no executor can't run its subs,
 * so that roll-forward is Partial. */
static void test_rerun_sub()
{
  Roll s;
  const double strength = s.w.tool.strength;
  g_bodies[1] = [](Context &c) {
    return setValueUndo(c, "tool.strength", PropValue::ofFloat(0.625));
  };
  g_bodies[0] = [&s](Context &c) {
    CDCC_TRY(Roll::sub(c, *s.checked, 1, 1));
    return runSubOf(c, *s.rerun, 1);
  };
  test_assert(s.runBody(*s.body).ok() && s.w.tool.strength == 0.625 && s.added() == 1);
  test_assert(g_bodyExecs[1] == 1 && s.history.head()->sub(1).subCount() == 1);
  g_undoFails[1] = true;
  test_assert(hasMsg(s.ex.undo(s.ctx), "undo can try again"));
  test_assert(g_bodyExecs[1] == 2 && s.w.tool.strength == 0.625 && s.added() == 1);
  test_assert(s.history.head()->sub(1).subCount() == 1);

  RecordPtr rec = s.history.popHead();
  Context bare = s.w.context();
  test_assert(!bare.executor());
  const UndoReport r = rec->undo(bare);
  test_assert(r.outcome == UndoOutcome::Partial && s.w.tool.strength == strength);
  test_assert(hasMsg(s.w.rt.takeStickyError(), "the Context has no executor"));
  rec->discard();
  g_undoFails[1] = false;
}

/* A stray sticky error from before an undo isn't taken as the undo's, and stays. */
static void test_stray_error()
{
  Roll s;
  test_assert(s.run(*s.checked, 1, 1).ok());
  CommandRecord *head = s.history.head();
  s.w.rt.setStickyError(Status::error(StatusCode::Internal, "stray"));
  const UndoReport r = head->undo(s.ctx);
  test_assert(r.outcome == UndoOutcome::Done && s.added() == 0);
  test_assert(hasMsg(s.w.rt.takeStickyError(), "stray"));
  test_assert(head->redo(s.ctx).ok() && s.added() == 1);
  g_undoFails[1] = true;
  s.w.rt.setStickyError(Status::error(StatusCode::Internal, "stray"));
  test_assert(head->undo(s.ctx).outcome == UndoOutcome::RolledForward);
  const Status both = s.w.rt.takeStickyError();
  test_assert(hasMsg(both, "stray") && hasMsg(both, "undo 1 failed"));
  g_undoFails[1] = false;
}

int main()
{
  test_sub_fails();
  test_parent_fails();
  test_barrier_rules();
  test_nested();
  test_roll_forward_fails();
  test_redo_rolls_back();
  test_cancel_doesnt_redo();
  test_other_callers();
  test_rerun_sub();
  test_stray_error();
  return test_end();
}
