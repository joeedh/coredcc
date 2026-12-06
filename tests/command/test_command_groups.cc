/* Undo groups: CommandExecutor::beginGroup, endGroup, clearHistory, rewindGroup and
 * UndoGroup (UberTopo plan 2026-11-30-datapath-undo, §3.2.4, stages D2 and D5b). */
#include "command_fixture.h"

#include <cstring>
#include <string>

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
  /* A record's inputs count too: the group's label is a string. */
  test_assert(s.ex.endGroup(s.ctx).ok());
  const uint64_t label = s.history.at(1).inputs().get("label")->deepBytes();
  test_assert(label > 0 && s.history.memoryUsed() == 220 + label);
  /* Over the budget the oldest record goes; the group is newest and stays whole. */
  s.history.setMemoryBudget(150 + label);
  test_assert(s.history.size() == 1 && s.history.at(0).subCount() == 2);
  test_assert(s.history.memoryUsed() == 120 + label);
  checkClean(s);
}

/* ---- rewindGroup (stage D5b) ---- */

enum class Answer : uint8_t { Ok, Refuse, Lost };
static bool g_undoFails[8], g_redoFails[8];
static Answer g_answer[8];
static int g_passKey; /* the preflight counter's key */

/* Adds `amount` to tool.count. Its undo fails (leaving its state as it was) while
 * g_undoFails[id] is set, and its redo while g_redoFails[id] is. Its checkUndo answers
 * g_answer[id], and logs "c<id>:<n>;" with n counting the checks of one pass. */
struct Picky {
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
  Status checkUndo(Context &ctx) const
  {
    test_assert(ctx.preflight() != nullptr);
    g_log += "c" + std::to_string(id) + ":" +
             std::to_string(ctx.preflight()->counter(&g_passKey)++) + ";";
    switch (g_answer[id]) {
    case Answer::Refuse:
      return Status::error(StatusCode::FailedPrecondition, "not now");
    case Answer::Lost:
      return Status::error(StatusCode::HistoryLost, "its journal was cleared");
    default:
      return Status();
    }
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  static lbt::Struct<Picky> *defineBindings()
  {
    auto *st = new lbt::Struct<Picky>("test::Picky", sizeof(Picky));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, checkUndo, MARGS("ctx"));
    return st;
  }
};

struct Rewind : Setup {
  const CommandDef *picky = nullptr;
  int64_t base = 0;

  Rewind()
  {
    for (int i = 0; i < 8; i++) {
      g_undoFails[i] = g_redoFails[i] = false;
      g_answer[i] = Answer::Ok;
    }
    picky = *addNativeCommand<Picky>(w.rt,
                                     CommandDef("test.picky")
                                         .input(PropertyDef::intProp("id"))
                                         .input(PropertyDef::intProp("amount")));
    base = count(ctx);
  }
  /* Runs Picky `id`, which adds 10^(id-1). */
  void run(int64_t id)
  {
    PropertyBag in = picky->newInputs();
    int64_t amount = 1;
    for (int64_t i = 1; i < id; i++) {
      amount *= 10;
    }
    test_assert(in.set("id", PropValue::ofInt(id)).ok());
    test_assert(in.set("amount", PropValue::ofInt(amount)).ok());
    test_assert(ex.run(ctx, *picky, std::move(in)).ok());
  }
};

/* At depth 1 it undoes the whole group, newest first, in one preflight pass; the group
 * stays open and takes more commands. */
static void test_rewind_whole()
{
  Rewind s;
  test_assert(s.ex.beginGroup(s.ctx, "tool").ok());
  s.run(1), s.run(2), s.run(3);
  test_assert(count(s.ctx) == s.base + 111);
  g_log.clear();
  test_assert(s.ex.rewindGroup(s.ctx).ok());
  test_assert(g_log == "c3:0;c2:1;c1:2;u3;u2;u1;");
  test_assert(count(s.ctx) == s.base && groupSubs(s) == 0 && s.ex.groupDepth() == 1);
  test_assert(s.history.size() == 0);
  s.run(4);
  test_assert(groupSubs(s) == 1 && s.ex.endGroup(s.ctx).ok());
  test_assert(s.history.size() == 1 && count(s.ctx) == s.base + 1000);
  test_assert(s.ex.undo(s.ctx).ok() && count(s.ctx) == s.base);
  test_assert(!s.history.canUndo());
  checkClean(s);
}

/* In a nested group it undoes only the innermost level's commands. */
static void test_rewind_nested()
{
  Rewind s;
  test_assert(s.ex.beginGroup(s.ctx, "outer").ok());
  s.run(1);
  test_assert(s.ex.beginGroup(s.ctx, "inner").ok());
  s.run(2), s.run(3);
  g_log.clear();
  test_assert(s.ex.rewindGroup(s.ctx).ok());
  test_assert(g_log == "c3:0;c2:1;u3;u2;");
  test_assert(count(s.ctx) == s.base + 1 && groupSubs(s) == 1);
  test_assert(s.ex.groupDepth() == 2);
  s.run(4);
  test_assert(groupSubs(s) == 2 && count(s.ctx) == s.base + 1001);
  test_assert(s.ex.endGroup(s.ctx).ok() && s.ex.groupDepth() == 1);
  g_log.clear();
  test_assert(s.ex.rewindGroup(s.ctx).ok() && g_log == "c4:0;c1:1;u4;u1;");
  test_assert(count(s.ctx) == s.base && groupSubs(s) == 0);
  test_assert(s.ex.endGroup(s.ctx).ok() && s.history.size() == 0);
  checkClean(s);
}

/* A refusal or HistoryLost from any command's check changes nothing. */
static void test_rewind_refused()
{
  Rewind s;
  test_assert(s.ex.beginGroup(s.ctx, "tool").ok());
  s.run(1), s.run(2), s.run(3);
  const Answer answers[] = {Answer::Refuse, Answer::Lost};
  const StatusCode codes[] = {StatusCode::FailedPrecondition, StatusCode::HistoryLost};
  for (int k = 0; k < 2; k++) {
    g_answer[2] = answers[k];
    g_log.clear();
    const Status r = s.ex.rewindGroup(s.ctx);
    test_assert(r.code() == codes[k] && hasMsg(r, "rewindGroup: 'test.picky' can't be"));
    test_assert(g_log == "c3:0;c2:1;");
    test_assert(count(s.ctx) == s.base + 111 && groupSubs(s) == 3);
    test_assert(s.ex.groupDepth() == 1 && !s.w.rt.hasStickyError());
  }
  g_answer[2] = Answer::Ok;
  test_assert(s.ex.rewindGroup(s.ctx).ok() && count(s.ctx) == s.base);
  test_assert(s.ex.endGroup(s.ctx).ok() && s.history.size() == 0);
  checkClean(s);
}

/* An undo that fails while acting rolls the level forward: the group is as it was. */
static void test_rewind_rolls_forward()
{
  Rewind s;
  test_assert(s.ex.beginGroup(s.ctx, "outer").ok());
  s.run(1);
  test_assert(s.ex.beginGroup(s.ctx, "inner").ok());
  s.run(2), s.run(3), s.run(4);
  g_undoFails[3] = true;
  g_log.clear();
  const Status r = s.ex.rewindGroup(s.ctx);
  test_assert(r.code() == StatusCode::Internal);
  test_assert(hasMsg(r,
                     "rewindGroup: an undo failed, so what it had undone was "
                     "redone: undo 3 failed"));
  test_assert(g_log == "c4:0;c3:1;c2:2;u4;U!3;r4;");
  test_assert(count(s.ctx) == s.base + 1111 && groupSubs(s) == 4);
  test_assert(s.ex.groupDepth() == 2 && !s.w.rt.hasStickyError());
  g_undoFails[3] = false;
  g_log.clear();
  test_assert(s.ex.rewindGroup(s.ctx).ok() && g_log == "c4:0;c3:1;c2:2;u4;u3;u2;");
  test_assert(count(s.ctx) == s.base + 1 && groupSubs(s) == 1);
  test_assert(s.ex.endGroup(s.ctx).ok() && s.ex.endGroup(s.ctx).ok());
  test_assert(s.history.size() == 1 && count(s.ctx) == s.base + 1);
  checkClean(s);
}

/* A roll-forward that fails too drops the level's commands; the group stays open. */
static void test_rewind_partial()
{
  Rewind s;
  test_assert(s.ex.beginGroup(s.ctx, "tool").ok());
  s.run(1), s.run(2), s.run(3);
  g_undoFails[2] = g_redoFails[3] = true;
  g_log.clear();
  const Status r = s.ex.rewindGroup(s.ctx);
  test_assert(r.code() == StatusCode::Internal &&
              hasMsg(r,
                     "couldn't be rolled forward, so the commands it was rewinding "
                     "were dropped: undo 2 failed; rolling forward, a redo failed "
                     "too: redo 3 failed"));
  test_assert(g_log == "c3:0;c2:1;c1:2;u3;U!2;R!3;");
  test_assert(groupSubs(s) == 0 && s.ex.groupDepth() == 1);
  test_assert(s.ex.endGroup(s.ctx).ok() && s.history.size() == 0);
  checkClean(s);
}

/* No group is FailedPrecondition; Busy while evaluating or during a drag; refused from
 * inside a command. Nothing changes. */
static void test_rewind_refusals()
{
  Rewind s;
  test_assert(s.ex.rewindGroup(s.ctx).code() == StatusCode::FailedPrecondition);
  test_assert(s.ex.beginGroup(s.ctx, "g").ok());
  s.run(1);
  {
    EvaluationScope scope(s.w.rt);
    test_assert(s.ex.rewindGroup(s.ctx).code() == StatusCode::Busy);
  }
  test_assert(s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs()).ok());
  g_log.clear();
  test_assert(s.ex.rewindGroup(s.ctx).code() == StatusCode::Busy && g_log.empty());
  test_assert(s.ex.interactiveOpen() && groupSubs(s) == 1);
  test_assert(s.ex.cancel(s.ctx).ok() && groupSubs(s) == 1);
  const CommandDef *body = addBodyCommand(s.w.rt, "test.body", true);
  g_bodies[0] = [](Context &ctx) { return ctx.executor()->rewindGroup(ctx); };
  PropertyBag in = body->newInputs();
  test_assert(in.set("body", PropValue::ofInt(0)).ok());
  const Status r = s.ex.run(s.ctx, *body, in).status();
  test_assert(r.code() == StatusCode::FailedPrecondition &&
              hasMsg(r, "inside a command"));
  test_assert(groupSubs(s) == 1 && count(s.ctx) == s.base + 1);
  test_assert(s.ex.endGroup(s.ctx).ok());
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
  test_rewind_whole();
  test_rewind_nested();
  test_rewind_refused();
  test_rewind_rolls_forward();
  test_rewind_partial();
  test_rewind_refusals();
  return test_end();
}
