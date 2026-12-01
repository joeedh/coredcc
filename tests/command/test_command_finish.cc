/* The optional finishInteractive slot: commit calls it before pushing, and a failure
 * cancels the command (ubertopo plan 2026-11-29-delegated-undo §3.5). The optional
 * writeInteractive slot, which writeInteractive calls (2026-11-30-datapath-undo §3.2.3).
 */
#include "command_fixture.h"

#include <cstring>

test_init;

/* What a FinishDrag's finishInteractive does. */
struct FinishMode {
  enum Kind { Ok, Fail, Sticky, RunInside } kind = Ok;
  int calls = 0;
  int historySizeSeen = -1; /* history.size() when it was called */
  bool sawBags = false;
  Status runInside; /* what run returned when called from inside */
  LinearHistory *history = nullptr;
  const CommandDef *add = nullptr;
};
inline FinishMode g_finish;

/* Drag, with finishInteractive. */
struct FinishDrag : Drag {
  Status finishInteractive(Context &ctx)
  {
    FinishMode &m = g_finish;
    m.calls++;
    m.historySizeSeen = m.history ? m.history->size() : -1;
    m.sawBags = ctx.inputs() != nullptr && ctx.outputs() != nullptr;
    g_log += "finish;";
    switch (m.kind) {
      case FinishMode::Ok:
        return Status();
      case FinishMode::Fail:
        return Status::error(StatusCode::OutOfRange, "the live edit was lost");
      case FinishMode::Sticky:
        ctx.runtime().setStickyError(Status::error(StatusCode::Internal, "sticky"));
        return Status();
      case FinishMode::RunInside:
        m.runInside = ctx.executor()->run(ctx, *m.add, m.add->newInputs()).status();
        return Status();
    }
    return Status();
  }
  uint64_t byteSize() const
  {
    g_log += "byteSize;";
    return 16;
  }
  void discard()
  {
    g_log += "discard;";
  }
  void undo(Context &ctx)
  {
    g_log += "undo;";
    Drag::undo(ctx);
  }
  static lbt::Struct<FinishDrag> *defineBindings()
  {
    auto *st = new lbt::Struct<FinishDrag>("test::FinishDrag", sizeof(FinishDrag));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, finishInteractive, MARGS("ctx"));
    return st;
  }
};

struct FinishSetup : Setup {
  const CommandDef *finishDrag = nullptr;
  FinishSetup()
  {
    finishDrag = *addNativeCommand<FinishDrag>(
        w.rt, CommandDef("test.finishDrag").flags(CommandFlags::Interactive));
    g_finish = FinishMode{};
    g_finish.history = &history;
    g_finish.add = add;
    g_log.clear();
  }
  Status startDrag(double to)
  {
    CDCC_TRY(ex.beginInteractive(ctx, *finishDrag, finishDrag->newInputs()));
    return setValue(ctx, "tool.strength", PropValue::ofFloat(to));
  }
};

/* Called once, by commit, before the record is pushed; then undo and redo as usual. */
static void test_called_before_push()
{
  FinishSetup s;
  test_assert(s.runAdd(1).ok() && s.history.size() == 1);
  test_assert(s.startDrag(0.8).ok());
  test_assert(g_finish.calls == 0);
  test_assert(s.ex.interactiveCommand()->hasFinishInteractive());
  g_log.clear();
  test_assert(s.ex.commit(s.ctx).ok());
  test_assert(g_finish.calls == 1 && g_finish.historySizeSeen == 1 && g_finish.sawBags);
  /* byteSize is read when the record is pushed, after finishing */
  test_assert(g_log.rfind("finish;byteSize;", 0) == 0);
  test_assert(s.history.size() == 2 && !s.ex.interactiveOpen());
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.strength == 0.5);
  test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.strength == 0.8);
  test_assert(g_finish.calls == 1); /* undo and redo don't call it */
  test_assert(!s.w.rt.hasStickyError());
}

/* A failure, returned or sticky, cancels: undo, then discard, and nothing is pushed. */
static void test_failure_cancels()
{
  for (FinishMode::Kind kind : {FinishMode::Fail, FinishMode::Sticky}) {
    FinishSetup s;
    g_finish.kind = kind;
    test_assert(s.runAdd(1).ok());
    test_assert(s.startDrag(0.8).ok());
    const uint64_t serial = s.ex.interactiveSerial();
    g_log.clear();
    Status st = s.ex.commit(s.ctx);
    test_assert(!st.ok());
    test_assert(st.code() == (kind == FinishMode::Fail ? StatusCode::OutOfRange
                                                       : StatusCode::Internal));
    test_assert(strstr(st.message(), "finishInteractive failed") != nullptr);
    test_assert(strstr(st.message(), kind == FinishMode::Fail ? "the live edit was lost"
                                                              : "sticky") != nullptr);
    test_assert(g_log == "finish;undo;discard;");
    test_assert(s.w.tool.strength == 0.5 && s.history.size() == 1);
    test_assert(!s.ex.interactiveOpen() && s.ex.interactiveSerial() != serial);
    test_assert(!s.w.rt.hasStickyError());
    /* the executor is usable again */
    test_assert(s.runAdd(1).ok() && s.history.size() == 2);
    test_assert(s.ex.undo(s.ctx).ok() && s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
  }
}

/* Cancel, and undo during the drag, don't call it. A sticky error from the live phase
 * cancels before it is called. */
static void test_not_called_on_cancel()
{
  FinishSetup s;
  test_assert(s.startDrag(0.8).ok());
  test_assert(s.ex.cancel(s.ctx).ok());
  test_assert(s.startDrag(0.7).ok());
  test_assert(s.ex.undo(s.ctx).ok() && !s.ex.interactiveOpen());
  test_assert(s.startDrag(0.6).ok());
  s.w.rt.setStickyError(Status::error(StatusCode::Internal, "live"));
  test_assert(s.ex.commit(s.ctx).code() == StatusCode::Internal);
  test_assert(g_finish.calls == 0 && s.history.size() == 0 && s.w.tool.strength == 0.5);
}

/* From inside the slot, run is refused, as from any slot but exec. */
static void test_no_commands_inside()
{
  FinishSetup s;
  g_finish.kind = FinishMode::RunInside;
  test_assert(s.startDrag(0.8).ok());
  test_assert(s.ex.commit(s.ctx).ok());
  test_assert(g_finish.runInside.code() == StatusCode::FailedPrecondition);
  test_assert(s.history.size() == 1 && s.w.tool.count == 4);
}

/* A command without the slot commits as before. */
static void test_without_slot()
{
  FinishSetup s;
  test_assert(s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs()).ok());
  test_assert(!s.ex.interactiveCommand()->hasFinishInteractive());
  test_assert(setValue(s.ctx, "tool.strength", PropValue::ofFloat(0.8)).ok());
  test_assert(s.ex.commit(s.ctx).ok() && s.history.size() == 1);
  test_assert(g_finish.calls == 0);
}

/* Drag, with writeInteractive: writes twice the value, and logs the call. */
struct WriteDrag : Drag {
  Status writeInteractive(Context &ctx,
                          const litestl::util::string &path,
                          const PropValue &value)
  {
    g_log += std::string("write ") + path.c_str() + " " +
             std::to_string(value.asFloat()) + ";";
    if (value.asFloat() < 0) {
      return Status::error(StatusCode::OutOfRange, "no negative strength");
    }
    return setValue(ctx, path.c_str(), PropValue::ofFloat(2 * value.asFloat()));
  }
  static lbt::Struct<WriteDrag> *defineBindings()
  {
    auto *st = new lbt::Struct<WriteDrag>("test::WriteDrag", sizeof(WriteDrag));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, writeInteractive, MARGS("ctx", "path", "value"));
    return st;
  }
};

/* writeInteractive reaches the open command's slot when it has one, else setValue. */
static void test_write_interactive()
{
  Setup s;
  const CommandDef *writeDrag = *addNativeCommand<WriteDrag>(
      s.w.rt, CommandDef("test.writeDrag").flags(CommandFlags::Interactive));
  const PropValue v = PropValue::ofFloat(0.25);
  /* No open command. */
  test_assert(writeInteractive(s.ctx, "tool.strength", v).code() ==
              StatusCode::FailedPrecondition);
  /* With the slot: the command writes, and gets the path as given. */
  test_assert(s.ex.beginInteractive(s.ctx, *writeDrag, writeDrag->newInputs()).ok());
  test_assert(s.ex.interactiveCommand()->hasWriteInteractive());
  g_log.clear();
  test_assert(writeInteractive(s.ctx, "tool.strength", v).ok());
  test_assert(g_log == "write tool.strength 0.250000;" && s.w.tool.strength == 0.5);
  test_assert(writeInteractive(s.ctx, "tool.strength", PropValue::ofFloat(0.375)).ok() &&
              s.w.tool.strength == 0.75);
  /* Its error comes back, and the drag stays open. */
  test_assert(writeInteractive(s.ctx, "tool.strength", PropValue::ofFloat(-1)).code() ==
              StatusCode::OutOfRange);
  test_assert(s.ex.interactiveOpen() && s.w.tool.strength == 0.75);
  test_assert(s.ex.commit(s.ctx).ok() && s.history.size() == 1);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.strength == 0.5);
  test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.strength == 0.75);
  /* Without it: setValue, as before. */
  test_assert(s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs()).ok());
  test_assert(!s.ex.interactiveCommand()->hasWriteInteractive());
  g_log.clear();
  test_assert(writeInteractive(s.ctx, "tool.strength", v).ok());
  test_assert(g_log.empty() && s.w.tool.strength == 0.25);
  test_assert(writeInteractive(s.ctx, "tool.nope", v).code() == StatusCode::NotFound);
  test_assert(s.ex.cancel(s.ctx).ok() && s.w.tool.strength == 0.75);
}

int main()
{
  test_called_before_push();
  test_failure_cancels();
  test_not_called_on_cancel();
  test_no_commands_inside();
  test_without_slot();
  test_write_interactive();
  return test_end();
}
