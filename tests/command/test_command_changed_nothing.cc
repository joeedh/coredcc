/* A run that says it changed nothing (Context::setChangedNothing) succeeds and leaves the
 * history alone: no step, no barrier, and what could be redone stays. The rules are in
 * command/command.h, "A run that changed nothing". What the snapshot audit and
 * BlockSnapshot notice of a false claim is in test_command_snapshot_audit.cc. */
#include "command_fixture.h"

#include <string>
#include <vector>

test_init;

namespace {

/* Put's discard leaves a sticky error while it is set. */
bool g_failDiscard = false;

/* Sets tool.count to `to`, and says so when that changes nothing. Runs with one `key`
 * fold. Fails after its claim for a negative `to`, and leaves its output unset for 1000.
 */
struct Put {
  int64_t before = 0;
  int64_t key = 0;
  Runtime *rt = nullptr;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    rt = &ctx.runtime();
    const int64_t to = inputInt(ctx, "to");
    key = inputInt(ctx, "key");
    before = count(ctx);
    ctx.setChangedNothing(to == before || to < 0 || to == 1000);
    if (to < 0) {
      return Status::error(StatusCode::InvalidArgument, "negative");
    }
    if (to == 1000) {
      return Status();
    }
    if (to != before) {
      setCount(ctx, to);
    }
    return ctx.outputs()->set("was", PropValue::ofInt(before));
  }
  void undo(Context &ctx)
  {
    setCount(ctx, before);
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
    g_log += "discard;";
    if (g_failDiscard) {
      rt->setStickyError(Status::error(StatusCode::Internal, "discard failed"));
    }
  }
  uint64_t foldKey() const
  {
    return uint64_t(key);
  }
  bool foldFrom(Command next)
  {
    return next.as<Put>() != nullptr;
  }
  static lbt::Struct<Put> *defineBindings()
  {
    auto *st = new lbt::Struct<Put>("test::Put", sizeof(Put));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, foldKey, MARGS());
    BIND_STRUCT_METHOD(st, foldFrom, MARGS("next"));
    return st;
  }
};

/* Makes a block, and says that it changed nothing. */
struct LyingMesh : CreateMesh {
  Status exec(Context &ctx)
  {
    ctx.setChangedNothing(true);
    return CreateMesh::exec(ctx);
  }
  static lbt::Struct<LyingMesh> *defineBindings()
  {
    auto *st = new lbt::Struct<LyingMesh>("test::LyingMesh", sizeof(LyingMesh));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

/* What a drag of tool.strength claims in its exec; its finishInteractive claims when the
 * drag ended where it began. */
bool g_claimAtBegin = false;
struct QuietDrag : Drag {
  Status exec(Context &ctx)
  {
    ctx.setChangedNothing(g_claimAtBegin);
    return Drag::exec(ctx);
  }
  Status finishInteractive(Context &ctx)
  {
    ctx.setChangedNothing(getValue(ctx, "tool.strength")->asFloat() == before);
    return Status();
  }
  static lbt::Struct<QuietDrag> *defineBindings()
  {
    auto *st = new lbt::Struct<QuietDrag>("test::QuietDrag", sizeof(QuietDrag));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, finishInteractive, MARGS("ctx"));
    return st;
  }
};
/* The same without finishInteractive. */
struct PlainDrag : QuietDrag {
  static lbt::Struct<PlainDrag> *defineBindings()
  {
    auto *st = new lbt::Struct<PlainDrag>("test::PlainDrag", sizeof(PlainDrag));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

CommandDef putDef(const char *id)
{
  return CommandDef(id)
      .input(PropertyDef::intProp("to"))
      .input(PropertyDef::intProp("key"))
      .output(PropertyDef::intProp("was"));
}

/* tool.count starts at 4. */
struct Quiet : Setup {
  const CommandDef *put = nullptr;
  const CommandDef *body = nullptr;     /* no redo slot */
  const CommandDef *bodyRedo = nullptr; /* a redo slot that does nothing */

  Quiet()
  {
    put = *addNativeCommand<Put>(w.rt, putDef("test.put"));
    body = addBodyCommand(w.rt, "test.body", false);
    bodyRedo = addBodyCommand(w.rt, "test.bodyRedo", true);
    g_failDiscard = g_claimAtBegin = false;
  }
  PropertyBag putInputs(int64_t to, int64_t key = 0)
  {
    PropertyBag in = put->newInputs();
    test_assert(in.set("to", PropValue::ofInt(to)).ok());
    test_assert(in.set("key", PropValue::ofInt(key)).ok());
    return in;
  }
  Result<PropertyBag> runPut(int64_t to, int64_t key = 0)
  {
    return ex.run(ctx, *put, putInputs(to, key));
  }
  Status putSub(Context &c, int64_t to)
  {
    return ex.runSub(c, *put, putInputs(to)).status();
  }
  Status runBody(const CommandDef *def, std::function<Status(Context &)> fn)
  {
    g_bodies[0] = std::move(fn);
    PropertyBag in = def->newInputs();
    test_assert(in.set("body", PropValue::ofInt(0)).ok());
    return ex.run(ctx, *def, std::move(in)).status();
  }
  bool same(const HistoryState &b)
  {
    const HistoryState a = history.state();
    return a.serial == b.serial && a.undoId == b.undoId && a.redoId == b.redoId &&
           a.oldestId == b.oldestId && history.validate().ok();
  }
  /* A step (count 4 to 5) and one undone after it (5 to 6), so that a push shows. */
  HistoryState withRedo()
  {
    test_assert(runAdd(1).ok() && runAdd(1).ok() && ex.undo(ctx).ok());
    test_assert(w.tool.count == 5 && history.canUndo() && history.canRedo());
    return history.state();
  }
};

} // namespace

/* The run succeeds with its outputs and is discarded once, and the history stays. */
static void test_top_level()
{
  Quiet s;
  const HistoryState before = s.withRedo();
  g_log.clear();
  Result<PropertyBag> r = s.runPut(5);
  test_assert(r.ok() && r->get("was")->asInt() == 5);
  test_assert(g_log == "discard;" && s.same(before) && !s.ctx.changedNothing());
  test_assert(!s.w.rt.hasStickyError());
  /* The inputs are remembered, as for any run that succeeds. */
  test_assert(*s.w.rt.ext<LastUsedStore>().get(*s.put, "to") == PropValue::ofInt(5));
  /* Undo and redo go on as if it hadn't run. */
  test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.count == 6);
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
  test_assert(!s.history.canUndo());
  /* A run that does change something is a step, and drops what could be redone. */
  test_assert(s.runPut(9).ok() && s.history.size() == 1 && !s.history.canRedo());
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
  /* The claim was that run's: the next command is recorded. */
  test_assert(s.runPut(4).ok() && s.runAdd(1).ok() && s.history.size() == 1);
}

/* A run that fails, or leaves an output unset, fails whatever it claims. */
static void test_failures()
{
  Quiet s;
  const HistoryState before = s.withRedo();
  test_assert(hasMsg(s.runPut(-1).status(), "negative") && s.same(before));
  test_assert(hasMsg(s.runPut(1000).status(), "left its output 'was' unset"));
  test_assert(s.same(before) && !s.w.rt.hasStickyError());
  /* An error of the discard is the run's, and says what happened. */
  g_failDiscard = true;
  Status d = s.runPut(5).status();
  test_assert(hasMsg(d, "changed nothing") && hasMsg(d, "discard failed"));
  test_assert(s.same(before) && !s.w.rt.hasStickyError());
  Status sub = s.runBody(s.body, [&](Context &c) { return s.putSub(c, 5); });
  test_assert(hasMsg(sub, "discard failed") && s.same(before));
  g_failDiscard = false;
}

/* Such a run adds nothing to an open group, and a group of only such runs is a group of
 * no commands. */
static void test_groups()
{
  Quiet s;
  const HistoryState before = s.withRedo();
  test_assert(s.ex.beginGroup(s.ctx, "quiet").ok());
  test_assert(s.runPut(5).ok() && s.runPut(5).ok() && s.ex.openGroup()->subCount() == 0);
  test_assert(s.ex.endGroup(s.ctx).ok() && s.same(before));
  /* One that changes something among them is recorded alone. */
  test_assert(s.ex.beginGroup(s.ctx, "one").ok());
  test_assert(s.runPut(5).ok() && s.runPut(7).ok() && s.runPut(7).ok());
  test_assert(s.ex.endGroup(s.ctx).ok());
  test_assert(s.history.size() == 2 && &s.history.at(1).def() == s.put);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 5);
  /* It doesn't come between two runs that fold. */
  test_assert(s.ex.beginGroup(s.ctx, "fold").ok());
  test_assert(s.runPut(8, 1).ok() && s.runPut(8, 1).ok() && s.runPut(9, 1).ok());
  test_assert(s.ex.openGroup()->subCount() == 1 && s.ex.endGroup(s.ctx).ok());
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 5);
}

/* A sub-command that changed nothing isn't kept, and its claim isn't its parent's. */
static void test_sub_commands()
{
  Quiet s;
  s.withRedo();
  /* The parent makes no claim: it is recorded, without the sub-command. */
  for (const CommandDef *def : {s.body, s.bodyRedo}) {
    g_log.clear();
    test_assert(s.runBody(def, [&](Context &c) { return s.putSub(c, 5); }).ok());
    test_assert(s.history.size() == 2 && s.history.head()->subCount() == 0);
    test_assert(g_log.find("discard;") != std::string::npos && !s.history.canRedo());
    test_assert(s.ex.undo(s.ctx).ok() && s.ex.redo(s.ctx).ok() && s.w.tool.count == 5);
    test_assert(s.ex.undo(s.ctx).ok());
  }
  /* The parent claims, and no sub-command is kept: nothing is recorded. */
  const HistoryState before = s.history.state();
  test_assert(s.history.canRedo());
  const auto quiet = [&](Context &c) {
    c.setChangedNothing(true);
    CDCC_TRY(s.putSub(c, 5));
    test_assert(c.changedNothing()); /* its own claim is back */
    return Status();
  };
  test_assert(s.runBody(s.body, quiet).ok() && s.same(before));
}

/* A parent's claim is only about its own changes: with a sub-command that is kept, the
 * run is a step like any other, at every depth. */
static void test_parent_with_changes()
{
  Quiet s;
  for (const CommandDef *def : {s.body, s.bodyRedo}) {
    test_assert(s.runBody(def, [&](Context &c) {
                   c.setChangedNothing(true);
                   CDCC_TRY(s.putSub(c, 4)); /* changes nothing */
                   return s.putSub(c, 9);
                 }).ok());
    test_assert(s.history.size() == 1 && s.history.head()->subCount() == 1);
    test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
    test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.count == 9);
    test_assert(s.ex.undo(s.ctx).ok());
  }
  /* The parent in the middle claims, over a sub-command that changed something. */
  g_bodies[1] = [&](Context &c) {
    c.setChangedNothing(true);
    return s.putSub(c, 9);
  };
  test_assert(s.runBody(s.bodyRedo, [&](Context &c) {
                 c.setChangedNothing(true);
                 return runSubOf(c, *s.bodyRedo, 1);
               }).ok());
  test_assert(s.history.size() == 1 && s.history.head()->subCount() == 1 &&
              s.history.head()->sub(0).subCount() == 1);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
}

/* A redo without a redo slot runs the exec again. What that run claims doesn't take the
 * step out of the history, nor do its sub-commands' claims. */
static void test_claim_in_redo()
{
  Quiet s;
  test_assert(s.runBody(s.body, [&](Context &c) { return s.putSub(c, 9); }).ok());
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
  g_bodies[0] = [&](Context &c) {
    c.setChangedNothing(true);
    return s.putSub(c, 4);
  };
  test_assert(s.ex.redo(s.ctx).ok() && s.history.size() == 1 && s.history.canUndo());
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4 && s.history.canRedo());
  test_assert(s.history.validate().ok());
}

/* A redo that would run the parent's exec again would start the dropped sub-command
 * again, so a new version of that command still refuses it (CommandRecord). */
static void test_replaced_sub_command()
{
  Quiet s;
  test_assert(s.runBody(s.body, [&](Context &c) {
                 CDCC_TRY(s.putSub(c, 4));
                 return runSubOf(c, *s.add);
               }).ok());
  test_assert(s.w.tool.count == 5 && s.ex.undo(s.ctx).ok());
  test_assert(replaceNativeCommand<Put>(s.w.rt, putDef("test.put")).ok());
  Status r = s.ex.redo(s.ctx);
  test_assert(r.code() == StatusCode::FailedPrecondition && hasMsg(r, "test.put"));
  test_assert(s.w.tool.count == 4 && s.history.canRedo());
}

/* A drag that ends where it began: its finishInteractive says so, and commit records
 * nothing. A claim from the exec, before the live edit, doesn't count. */
static void test_interactive()
{
  Quiet s;
  const CommandDef *quiet = *addNativeCommand<QuietDrag>(
      s.w.rt, CommandDef("test.quietDrag").flags(CommandFlags::Interactive));
  const CommandDef *plain = *addNativeCommand<PlainDrag>(
      s.w.rt, CommandDef("test.plainDrag").flags(CommandFlags::Interactive));
  const auto drag = [&](const CommandDef *def, double to) {
    test_assert(s.ex.beginInteractive(s.ctx, *def, def->newInputs()).ok());
    for (double v : {0.7, to}) {
      test_assert(setValue(s.ctx, "tool.strength", PropValue::ofFloat(v)).ok());
    }
    return s.ex.commit(s.ctx);
  };
  const HistoryState before = s.withRedo();
  test_assert(drag(quiet, 0.5).ok() && s.same(before) && !s.ex.interactiveOpen());
  /* In a group too, which then has no commands. */
  test_assert(s.ex.beginGroup(s.ctx, "drag").ok() && drag(quiet, 0.5).ok());
  test_assert(s.ex.endGroup(s.ctx).ok() && s.same(before));
  g_claimAtBegin = true;
  for (const CommandDef *def : {quiet, plain}) {
    test_assert(drag(def, 0.8).ok() && s.history.size() == 2);
    test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.strength == 0.5);
  }
}

/* A history that gives no ids and no state: only a list. */
struct PlainHistory final : UndoHistory {
  std::vector<RecordPtr> list;
  void push(RecordPtr rec) override
  {
    list.push_back(std::move(rec));
  }
  void pushBarrier() override
  {
  }
  bool canUndo() const override
  {
    return !list.empty();
  }
  bool canRedo() const override
  {
    return false;
  }
  Status undo(Context &ctx) override
  {
    list.back()->undo(ctx);
    popHead()->discard();
    return Status();
  }
  Status redo(Context &) override
  {
    return Status();
  }
  CommandRecord *head() override
  {
    return list.empty() ? nullptr : list.back().get();
  }
  RecordPtr popHead() override
  {
    RecordPtr r = std::move(list.back());
    list.pop_back();
    return r;
  }
  void clear() override
  {
    for (RecordPtr &r : list) {
      r->discard();
    }
    list.clear();
  }
};

/* rerunHead replaces a step, so the step stays, with its id, when the new inputs change
 * nothing: the panel that adjusts it can go on, and doesn't get the step before. */
static void test_rerun_head()
{
  Quiet s;
  test_assert(s.runPut(7).ok() && s.runPut(9).ok());
  const HistoryState before = s.history.state();
  test_assert(s.ex.rerunHead(s.ctx, s.putInputs(7)).ok() && s.w.tool.count == 7);
  HistoryState now = s.history.state();
  test_assert(s.history.size() == 2 && now.undoId == before.undoId &&
              now.serial != before.serial && s.history.validate().ok());
  test_assert(s.history.head()->inputs().get("to")->asInt() == 7);
  /* It is adjusted again, and undone alone. */
  test_assert(s.ex.rerunHead(s.ctx, s.putInputs(8)).ok() && s.w.tool.count == 8);
  test_assert(s.history.size() == 2 && s.history.state().undoId == before.undoId);
  test_assert(s.ex.rerunHead(s.ctx, s.putInputs(7)).ok());
  /* The kept id isn't the next command's, whether or not that one is recorded. */
  test_assert(s.runPut(7).ok() && s.history.state().undoId == before.undoId);
  test_assert(s.runAdd(1).ok() && s.history.state().undoId > before.undoId);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 7);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 7);
  test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.count == 7);
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);

  PlainHistory plain;
  {
    CommandExecutor ex(&s.w.rt, &plain);
    Context ctx = s.w.context();
    ctx.setExecutor(&ex);
    test_assert(ex.run(ctx, *s.put, s.putInputs(7)).ok());
    test_assert(ex.rerunHead(ctx, s.putInputs(4)).ok() && plain.list.size() == 1);
    test_assert(ex.run(ctx, *s.put, s.putInputs(4)).ok() && plain.list.size() == 1);
    plain.clear();
  }
}

/* It doesn't come between runs of one gesture either, and cancelling the gesture takes
 * back those that changed something. */
static void test_folding()
{
  Quiet s;
  test_assert(s.runPut(7, 1).ok());
  const HistoryState before = s.history.state();
  test_assert(s.runPut(7, 1).ok() && s.same(before) && !s.history.head()->folded());
  test_assert(s.runPut(9, 1).ok() && s.history.size() == 1);
  test_assert(s.history.head()->folded() && s.history.state().undoId == before.undoId);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);

  const uint64_t gesture = beginGesture(s.w.rt);
  for (int64_t to : {7, 7, 9, 9}) {
    test_assert(
        s.ex.runUndoable(s.ctx, *s.put, Owned<Command>(), gesture, s.putInputs(to)).ok());
  }
  test_assert(s.history.size() == 2);
  test_assert(cancelGesture(s.ctx, gesture).ok());
  test_assert(s.history.size() == 0 && s.w.tool.count == 4);
}

/* A NoUndo command is never recorded, so its claim adds nothing. An UndoBarrier command
 * that changed nothing sets no barrier; with a sub-command that is kept, it does. */
static void test_flags()
{
  Quiet s;
  const CommandDef *noUndo =
      addBodyCommand(s.w.rt, "test.noUndo", false, CommandFlags::NoUndo);
  const CommandDef *barrier =
      addBodyCommand(s.w.rt, "test.barrier", false, CommandFlags::UndoBarrier);
  const auto claim = [](Context &c) {
    c.setChangedNothing(true);
    return Status();
  };
  const HistoryState before = s.withRedo();
  test_assert(s.runBody(noUndo, claim).ok() && s.same(before));
  test_assert(s.runBody(barrier, claim).ok() && s.same(before));
  test_assert(s.runBody(barrier, [&](Context &c) {
                 c.setChangedNothing(true);
                 return s.putSub(c, 8);
               }).ok());
  test_assert(!s.history.canUndo() && !s.history.canRedo() && s.w.tool.count == 8);
}

/* A command that made a block did change something: the claim is ignored with a warning,
 * and the step can be undone. */
static void test_made_blocks()
{
  Quiet s;
  std::vector<std::string> warned;
  s.w.rt.setWarningHandler([&](std::string_view m) { warned.emplace_back(m); });
  const CommandDef *lying = *addNativeCommand<LyingMesh>(
      s.w.rt, CommandDef("test.lyingMesh").output(PropertyDef::intProp("block")));
  const int live = s.w.lib.size();
  test_assert(s.ex.run(s.ctx, *lying, lying->newInputs()).ok());
  test_assert(s.history.size() == 1 && s.w.lib.size() == live + 1);
  test_assert(warned.size() == 1 &&
              warned[0].find("'test.lyingMesh' said that it changed nothing") !=
                  std::string::npos);
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.redo(s.ctx).ok() && s.ex.undo(s.ctx).ok());
  /* A sub-command that made one is kept like any other. */
  test_assert(s.runBody(s.bodyRedo, [&](Context &c) {
                 c.setChangedNothing(true);
                 return runSubOf(c, *lying);
               }).ok());
  test_assert(s.history.size() == 1 && s.history.head()->subCount() == 1);
  test_assert(s.ex.undo(s.ctx).ok() && warned.size() == 2);
  s.w.rt.setWarningHandler({});
}

int main()
{
  test_top_level();
  test_failures();
  test_groups();
  test_sub_commands();
  test_parent_with_changes();
  test_claim_in_redo();
  test_replaced_sub_command();
  test_interactive();
  test_rerun_head();
  test_folding();
  test_flags();
  test_made_blocks();
  return test_end();
}
