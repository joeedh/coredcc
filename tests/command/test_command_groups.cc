/* Undo groups: CommandExecutor::beginGroup, endGroup, clearHistory and UndoGroup
 * (UberTopo plan 2026-11-30-datapath-undo, §3.2.4, stage D2). */
#include "command_fixture.h"

#include <cstring>

test_init;

static int groupSubs(const Setup &s)
{
  return s.ex.openGroup() ? s.ex.openGroup()->subCount() : -1;
}

static void checkClean(Setup &s)
{
  test_assert(s.history.validate().ok());
  test_assert(!s.w.rt.hasStickyError());
}

/* Three commands are one undo step, undone newest first and redone in order. */
static void test_one_step()
{
  Setup s;
  const int64_t base = count(s.ctx);
  test_assert(s.ex.beginGroup(s.ctx, "three").ok() && s.ex.groupDepth() == 1);
  test_assert(s.runAdd(1).ok() && s.runAdd(2).ok() && s.runAdd(3).ok());
  test_assert(s.history.size() == 0 && groupSubs(s) == 3);
  test_assert(s.ex.endGroup(s.ctx).ok() && s.ex.groupDepth() == 0 && !s.ex.openGroup());
  test_assert(s.history.size() == 1 && count(s.ctx) == base + 6);
  const CommandRecord &g = s.history.at(0);
  test_assert(g.isGroup() && g.subCount() == 3 && !g.fromFactory());
  test_assert(strcmp(g.inputs().get("label")->asString().c_str(), "three") == 0);

  g_log.clear();
  test_assert(s.ex.undo(s.ctx).ok() && count(s.ctx) == base);
  test_assert(g_log == "undo;undo;undo;");
  test_assert(!s.history.canUndo());
  g_log.clear();
  test_assert(s.ex.redo(s.ctx).ok() && count(s.ctx) == base + 6);
  test_assert(g_log == "exec1;exec2;exec3;"); /* test.add has no redo: exec runs again */
  test_assert(s.history.at(0).subCount() == 3);
  checkClean(s);
}

/* Nested groups: only the outermost end records, under the outermost label. */
static void test_nesting()
{
  Setup s;
  const int64_t base = count(s.ctx);
  test_assert(s.ex.beginGroup(s.ctx, "outer").ok() && s.runAdd(1).ok());
  test_assert(s.ex.beginGroup(s.ctx, "inner").ok() && s.ex.groupDepth() == 2);
  test_assert(s.runAdd(2).ok());
  test_assert(s.ex.endGroup(s.ctx).ok() && s.ex.groupDepth() == 1);
  test_assert(s.history.size() == 0 && groupSubs(s) == 2);
  test_assert(s.runAdd(3).ok() && s.ex.endGroup(s.ctx).ok());
  test_assert(s.history.size() == 1 && s.history.at(0).subCount() == 3);
  test_assert(
      strcmp(s.history.at(0).inputs().get("label")->asString().c_str(), "outer") == 0);
  test_assert(s.ex.undo(s.ctx).ok() && count(s.ctx) == base);
  test_assert(s.ex.endGroup(s.ctx).code() == StatusCode::FailedPrecondition);
  checkClean(s);
}

/* A group of none records nothing; a group of one records the command alone, which then
 * folds into the history's head and can be re-run (OQ-D7). */
static void test_empty_and_one()
{
  Setup s;
  const int64_t base = count(s.ctx);
  const HistoryState before = s.history.state();
  test_assert(s.ex.beginGroup(s.ctx, "none").ok() && s.ex.endGroup(s.ctx).ok());
  test_assert(s.history.size() == 0 && s.history.state().serial == before.serial);

  test_assert(s.runFold(7).ok() && s.history.size() == 1);
  test_assert(s.ex.beginGroup(s.ctx, "one").ok() && s.runFold(7).ok());
  test_assert(s.ex.endGroup(s.ctx).ok());
  test_assert(s.history.size() == 1 && !s.history.at(0).isGroup());
  test_assert(count(s.ctx) == base + 2);
  test_assert(s.ex.undo(s.ctx).ok() && count(s.ctx) == base); /* folded: one step */

  test_assert(s.ex.beginGroup(s.ctx, "one").ok() && s.runAdd(5).ok());
  test_assert(s.ex.endGroup(s.ctx).ok());
  test_assert(s.history.head() && s.history.head()->fromFactory());
  PropertyBag in = s.add->newInputs();
  test_assert(in.set("amount", PropValue::ofInt(9)).ok());
  test_assert(s.ex.rerunHead(s.ctx, std::move(in)).ok() && count(s.ctx) == base + 9);
  test_assert(s.history.size() == 1);
  checkClean(s);
}

/* Inside a group a command folds into the group's newest one, but not into one recorded
 * before the innermost level began. rerunHead refuses a group record. */
static void test_folding()
{
  Setup s;
  const int64_t base = count(s.ctx);
  test_assert(s.ex.beginGroup(s.ctx, "drag").ok());
  test_assert(s.runFold(3).ok() && s.runFold(3).ok() && groupSubs(s) == 1);
  test_assert(s.ex.beginGroup(s.ctx, "inner").ok());
  test_assert(s.runFold(3).ok() && groupSubs(s) == 2); /* below the inner mark */
  test_assert(s.runFold(3).ok() && groupSubs(s) == 2); /* into the inner level's own */
  test_assert(s.runFold(4).ok() && groupSubs(s) == 3); /* another key */
  test_assert(s.ex.endGroup(s.ctx).ok() && s.ex.endGroup(s.ctx).ok());
  test_assert(s.history.size() == 1 && s.history.at(0).subCount() == 3);
  test_assert(count(s.ctx) == base + 5);

  const Status r = s.ex.rerunHead(s.ctx, s.add->newInputs());
  test_assert(r.code() == StatusCode::FailedPrecondition &&
              hasMsg(r, "run from an instance"));
  test_assert(count(s.ctx) == base + 5 && s.history.size() == 1);
  /* Nothing folds into the group record itself either: it has sub-commands. */
  test_assert(s.runFold(4).ok() && s.history.size() == 2);
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.undo(s.ctx).ok() && count(s.ctx) == base);
  checkClean(s);
}

/* Undo, redo and rerunHead refuse while a group is open, with nothing changed; undo still
 * cancels a drag inside one. */
static void test_refused_while_open()
{
  Setup s;
  test_assert(s.runAdd(1).ok() && s.runAdd(1).ok() && s.ex.undo(s.ctx).ok());
  const int64_t before = count(s.ctx);
  test_assert(s.ex.beginGroup(s.ctx, "g").ok() && s.runAdd(2).ok());
  const HistoryState state = s.history.state();
  for (const Status &r :
       {s.ex.undo(s.ctx), s.ex.redo(s.ctx), s.ex.rerunHead(s.ctx, s.add->newInputs())})
  {
    test_assert(r.code() == StatusCode::FailedPrecondition &&
                hasMsg(r, "a group is open"));
  }
  test_assert(count(s.ctx) == before + 2 && s.ex.groupDepth() == 1 && groupSubs(s) == 1);
  test_assert(s.history.state().serial == state.serial);

  /* A drag inside the group: undo cancels it, and the group stays open. */
  test_assert(s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs()).ok());
  test_assert(setValue(s.ctx, "tool.strength", PropValue::ofFloat(0.9)).ok());
  test_assert(s.ex.undo(s.ctx).ok() && !s.ex.interactiveOpen());
  test_assert(s.w.tool.strength == 0.5 && s.ex.groupDepth() == 1 && groupSubs(s) == 1);
  test_assert(s.ex.endGroup(s.ctx).ok());
  /* The one-command group went in alone and truncated the redo side. */
  test_assert(s.history.size() == 2 && !s.history.canRedo());
  checkClean(s);
}

/* revertHead inside a group takes the group's newest commands, clamps the levels' marks,
 * and nothing folds into a command older than one it took. */
static void test_revert_in_group()
{
  Setup s;
  const int64_t base = count(s.ctx);
  test_assert(s.ex.beginGroup(s.ctx, "outer").ok());
  test_assert(s.runAdd(1).ok() && s.runAdd(2).ok());
  test_assert(s.ex.beginGroup(s.ctx, "inner").ok() && s.runAdd(4).ok());
  int left = 2;
  test_assert(s.ex.revertHead(s.ctx, [&](CommandRecord &) { return left-- > 0; }).ok());
  test_assert(groupSubs(s) == 1 && count(s.ctx) == base + 1);
  /* The inner mark was 2 and is now 1: a new command lands at the inner level. */
  test_assert(s.runFold(6).ok() && groupSubs(s) == 2);
  test_assert(s.runFold(6).ok() && groupSubs(s) == 2);
  /* A revert, then the same key again: no fold into the older one. */
  test_assert(s.runFold(8).ok() && groupSubs(s) == 3);
  left = 1;
  test_assert(s.ex.revertHead(s.ctx, [&](CommandRecord &) { return left-- > 0; }).ok());
  test_assert(s.runFold(6).ok() && groupSubs(s) == 3);
  test_assert(s.ex.endGroup(s.ctx).ok() && s.ex.endGroup(s.ctx).ok());
  test_assert(s.history.size() == 1 && s.history.at(0).subCount() == 3);
  test_assert(count(s.ctx) == base + 4);
  test_assert(s.ex.undo(s.ctx).ok() && count(s.ctx) == base);
  checkClean(s);

  /* With the group's commands all taken, revertHead goes on to the history's head. */
  Setup t;
  test_assert(t.runAdd(1).ok());
  test_assert(t.ex.beginGroup(t.ctx, "g").ok() && t.runAdd(2).ok());
  test_assert(t.ex.revertHead(t.ctx, [](CommandRecord &) { return true; }).ok());
  test_assert(groupSubs(t) == 0 && t.history.size() == 0 && count(t.ctx) == base);
  test_assert(t.ex.endGroup(t.ctx).ok() && t.history.size() == 0);
  checkClean(t);
}

/* cancelGesture inside an open group takes the gesture's records; after endGroup they are
 * inside a group record, and it refuses. */
static void test_cancel_gesture()
{
  Setup s;
  const uint64_t g = beginGesture(s.w.rt);
  test_assert(s.ex.beginGroup(s.ctx, "g").ok() && s.runAdd(1).ok());
  test_assert(setValueUndo(s.ctx, "tool.strength", PropValue::ofFloat(0.25), g).ok());
  test_assert(setValueUndo(s.ctx, "tool.strength", PropValue::ofFloat(0.75), g).ok());
  test_assert(groupSubs(s) == 2);
  test_assert(cancelGesture(s.ctx, g).ok() && s.w.tool.strength == 0.5);
  test_assert(groupSubs(s) == 1);
  test_assert(setValueUndo(s.ctx, "tool.strength", PropValue::ofFloat(0.25), g).ok());
  test_assert(s.ex.endGroup(s.ctx).ok() && s.history.at(0).isGroup());
  const Status r = cancelGesture(s.ctx, g);
  test_assert(r.code() == StatusCode::FailedPrecondition &&
              hasMsg(r, "the gesture's records are inside a group"));
  test_assert(s.w.tool.strength == 0.25 && s.history.size() == 1);
  checkClean(s);
}

/* An interactive command committed inside a group lands in it. */
static void test_interactive_in_group()
{
  Setup s;
  const int64_t base = count(s.ctx);
  test_assert(s.ex.beginGroup(s.ctx, "g").ok() && s.runAdd(1).ok());
  test_assert(s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs()).ok());
  test_assert(s.ex.beginGroup(s.ctx, "x").code() == StatusCode::Busy);
  test_assert(s.ex.endGroup(s.ctx).code() == StatusCode::Busy);
  test_assert(setValue(s.ctx, "tool.strength", PropValue::ofFloat(0.9)).ok());
  test_assert(s.ex.commit(s.ctx).ok() && groupSubs(s) == 2);
  test_assert(s.ex.endGroup(s.ctx).ok() && s.history.size() == 1);
  test_assert(s.ex.undo(s.ctx).ok() && count(s.ctx) == base && s.w.tool.strength == 0.5);
  test_assert(s.ex.redo(s.ctx).ok() && count(s.ctx) == base + 1 &&
              s.w.tool.strength == 0.9);
  checkClean(s);
}

/* An UndoGroup that goes out of scope during a drag leaves a pending end, which runs when
 * the drag is committed, or cancelled. Until then undo and redo refuse and leave the drag
 * open. */
static void test_pending_end()
{
  for (bool commit : {true, false}) {
    Setup s;
    const int64_t base = count(s.ctx);
    std::string misuse;
    s.ex.setGroupMisuseHook([&](const char *msg) { misuse = msg; });
    {
      UndoGroup group(s.ctx, "tool");
      test_assert(group.status().ok() && s.runAdd(1).ok());
      test_assert(s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs()).ok());
    }
    test_assert(misuse.find("interactive command is open") != std::string::npos);
    test_assert(s.ex.groupDepth() == 1 && s.ex.interactiveOpen());
    test_assert(setValue(s.ctx, "tool.strength", PropValue::ofFloat(0.9)).ok());
    const Status u = s.ex.undo(s.ctx);
    test_assert(u.code() == StatusCode::FailedPrecondition &&
                hasMsg(u, "a group is open"));
    test_assert(s.ex.redo(s.ctx).code() == StatusCode::FailedPrecondition);
    test_assert(s.ex.interactiveOpen() && s.w.tool.strength == 0.9);
    if (commit) {
      test_assert(s.ex.commit(s.ctx).ok() && s.ex.groupDepth() == 0);
      test_assert(s.history.size() == 1 && s.history.at(0).isGroup());
      test_assert(s.history.at(0).subCount() == 2);
    } else {
      test_assert(s.ex.cancel(s.ctx).ok() && s.ex.groupDepth() == 0);
      test_assert(s.w.tool.strength == 0.5);
      test_assert(s.history.size() == 1 && !s.history.at(0).isGroup());
    }
    test_assert(s.ex.undo(s.ctx).ok() && count(s.ctx) == base &&
                s.w.tool.strength == 0.5);
    checkClean(s);
  }

  /* An UndoGroup ended by hand, and one whose begin failed. */
  Setup s;
  {
    UndoGroup group(s.ctx, "g");
    test_assert(s.runAdd(1).ok() && group.end().ok() && s.ex.groupDepth() == 0);
    test_assert(group.end().code() == StatusCode::FailedPrecondition);
  }
  test_assert(s.history.size() == 1);
  test_assert(s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs()).ok());
  {
    UndoGroup group(s.ctx, "g");
    test_assert(group.status().code() == StatusCode::Busy);
  }
  test_assert(s.ex.cancel(s.ctx).ok() && s.ex.groupDepth() == 0);
  checkClean(s);
}

/* An UndoBarrier command is refused while a group is open, before it runs. */
static void test_barrier_refused()
{
  Setup s;
  const CommandDef *barrier =
      addBodyCommand(s.w.rt, "test.barrier", false, CommandFlags::UndoBarrier);
  test_assert(s.runAdd(1).ok());
  test_assert(s.ex.beginGroup(s.ctx, "g").ok() && s.runAdd(2).ok());
  PropertyBag in = barrier->newInputs();
  test_assert(in.set("body", PropValue::ofInt(0)).ok());
  const Status r = s.ex.run(s.ctx, *barrier, in).status();
  test_assert(r.code() == StatusCode::FailedPrecondition && hasMsg(r, "a group is open"));
  test_assert(s.ex.canRun(s.ctx, *barrier, in).code() == StatusCode::FailedPrecondition);
  test_assert(g_bodyExecs[0] == 0 && groupSubs(s) == 1 && s.ex.groupDepth() == 1);
  test_assert(s.ex.endGroup(s.ctx).ok() && s.history.canUndo());
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.undo(s.ctx).ok());
  test_assert(s.ex.run(s.ctx, *barrier, std::move(in)).ok() && g_bodyExecs[0] == 1);
  checkClean(s);
}

/* clearHistory discards an open group without undoing it, then clears the history. */
static void test_clear_history()
{
  Setup s;
  const int64_t base = count(s.ctx);
  test_assert(s.runAdd(1).ok());
  test_assert(s.ex.beginGroup(s.ctx, "g").ok() && s.ex.beginGroup(s.ctx, "h").ok());
  test_assert(s.runAdd(2).ok());
  g_log.clear();
  test_assert(s.ex.clearHistory(s.ctx).ok());
  test_assert(s.ex.groupDepth() == 0 && !s.ex.openGroup() && s.history.size() == 0);
  test_assert(count(s.ctx) == base + 3 && g_log == "discard;discard;");
  test_assert(s.ex.undo(s.ctx).code() == StatusCode::FailedPrecondition);
  test_assert(s.ex.endGroup(s.ctx).code() == StatusCode::FailedPrecondition);
  test_assert(s.runAdd(1).ok() && s.history.size() == 1);

  test_assert(s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs()).ok());
  test_assert(s.ex.clearHistory(s.ctx).code() == StatusCode::Busy);
  test_assert(s.ex.cancel(s.ctx).ok() && s.history.size() == 1);

  /* The executor's destructor discards an open group too. */
  {
    CommandExecutor other(&s.w.rt, &s.history);
    Context c = s.w.context();
    c.setExecutor(&other);
    test_assert(other.beginGroup(c, "g").ok());
    PropertyBag in = s.add->newInputs();
    test_assert(other.run(c, *s.add, std::move(in)).ok());
    g_log.clear();
  }
  test_assert(g_log == "discard;" && s.history.size() == 1);
  checkClean(s);
}

/* beginGroup, endGroup and clearHistory are Busy while a graph evaluates, and refused
 * from inside a command. */
static void test_refusals()
{
  Setup s;
  {
    EvaluationScope scope(s.w.rt);
    test_assert(s.ex.beginGroup(s.ctx, "g").code() == StatusCode::Busy);
    test_assert(s.ex.clearHistory(s.ctx).code() == StatusCode::Busy);
  }
  test_assert(s.ex.beginGroup(s.ctx, "g").ok());
  {
    EvaluationScope scope(s.w.rt);
    test_assert(s.ex.endGroup(s.ctx).code() == StatusCode::Busy);
    test_assert(s.ex.clearHistory(s.ctx).code() == StatusCode::Busy);
  }
  test_assert(s.ex.groupDepth() == 1 && s.ex.endGroup(s.ctx).ok());

  const CommandDef *body = addBodyCommand(s.w.rt, "test.body", true);
  g_bodies[0] = [](Context &ctx) { return ctx.executor()->beginGroup(ctx, "inside"); };
  PropertyBag in = body->newInputs();
  test_assert(in.set("body", PropValue::ofInt(0)).ok());
  Result<PropertyBag> r = s.ex.run(s.ctx, *body, in);
  test_assert(r.status().code() == StatusCode::FailedPrecondition &&
              hasMsg(r.status(), "inside a command"));
  test_assert(s.ex.groupDepth() == 0);
  g_bodies[0] = [](Context &ctx) { return ctx.executor()->endGroup(ctx); };
  test_assert(s.ex.beginGroup(s.ctx, "g").ok());
  test_assert(s.ex.run(s.ctx, *body, in).status().code() ==
              StatusCode::FailedPrecondition);
  test_assert(s.ex.groupDepth() == 1 && s.ex.endGroup(s.ctx).ok());
  checkClean(s);
}

/* The history counts an open group's memory at endGroup, as one record. */
static void test_budget()
{
  Setup s;
  test_assert(s.runAdd(1, 100).ok() && s.history.memoryUsed() == 100);
  test_assert(s.ex.beginGroup(s.ctx, "g").ok());
  test_assert(s.runAdd(1, 50).ok() && s.runAdd(1, 70).ok());
  test_assert(s.history.memoryUsed() == 100);
  test_assert(s.ex.endGroup(s.ctx).ok() && s.history.memoryUsed() == 220);
  /* Over the budget the oldest record goes; the group is newest and stays whole. */
  s.history.setMemoryBudget(150);
  test_assert(s.history.size() == 1 && s.history.at(0).subCount() == 2);
  test_assert(s.history.memoryUsed() == 120);
  checkClean(s);
}

int main()
{
  test_one_step();
  test_nesting();
  test_empty_and_one();
  test_folding();
  test_refused_while_open();
  test_revert_in_group();
  test_cancel_gesture();
  test_interactive_in_group();
  test_pending_end();
  test_barrier_refused();
  test_clear_history();
  test_refusals();
  test_budget();
  return test_end();
}
