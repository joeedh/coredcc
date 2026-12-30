/* The undo preflight (Command::checkUndo, checkRedo) and the HistoryLost barrier
 * (UberTopo plan 2026-11-30-datapath-undo, §3.2.5 and §3.2.6, stage D3). */
#include "command_fixture.h"

#include <string>

test_init;

namespace {
enum class Answer { Ok, Refuse, Lost, Sticky };
} // namespace
static Answer g_undoAnswer[8], g_redoAnswer[8];
static int g_checkKey; /* the preflight counter's key */

/* Adds `amount` to tool.count. Its checks answer g_undoAnswer[id] and g_redoAnswer[id],
 * logging "U<id>@<n>;" or "R<id>@<n>;", n being the pass's counter before the check. */
struct Checked {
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
    setCount(ctx, before);
    g_log += "u" + std::to_string(id) + ";";
  }
  Status redo(Context &ctx)
  {
    setCount(ctx, before + amount);
    g_log += "r" + std::to_string(id) + ";";
    return Status();
  }
  Status checkUndo(Context &ctx) const
  {
    return answer(ctx, g_undoAnswer[id], "U");
  }
  Status checkRedo(Context &ctx) const
  {
    return answer(ctx, g_redoAnswer[id], "R");
  }
  Status answer(Context &ctx, Answer a, const char *tag) const
  {
    test_assert(ctx.preflight() != nullptr && ctx.inputs() != nullptr);
    int64_t &n = ctx.preflight()->counter(&g_checkKey);
    g_log += tag + std::to_string(id) + "@" + std::to_string(n++) + ";";
    switch (a) {
    case Answer::Ok:
      return Status();
    case Answer::Refuse:
      return Status::error(StatusCode::FailedPrecondition, "not now");
    case Answer::Lost:
      return Status::error(StatusCode::HistoryLost, "its journal was cleared");
    case Answer::Sticky:
      ctx.runtime().setStickyError(
          Status::error(StatusCode::FailedPrecondition, "sticky no"));
      return Status();
    }
    return Status();
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
    g_log += "d" + std::to_string(id) + ";";
  }
  static lbt::Struct<Checked> *defineBindings()
  {
    auto *st = new lbt::Struct<Checked>("test::Checked", sizeof(Checked));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, checkUndo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, checkRedo, MARGS("ctx"));
    return st;
  }
};

struct Pre : Setup {
  const CommandDef *checked = nullptr;
  const CommandDef *safe = nullptr;
  const CommandDef *drag = nullptr;
  const CommandDef *withRedo = nullptr;
  const CommandDef *plain = nullptr;

  Pre()
  {
    Runtime &rt = w.rt;
    for (int i = 0; i < 8; i++) {
      g_undoAnswer[i] = g_redoAnswer[i] = Answer::Ok;
    }
    const auto def = [](const char *name, CommandFlags flags) {
      return CommandDef(name)
          .flags(flags)
          .input(PropertyDef::intProp("id"))
          .input(PropertyDef::intProp("amount"));
    };
    checked = *addNativeCommand<Checked>(rt, def("test.checked", CommandFlags::None));
    safe =
        *addNativeCommand<Checked>(rt, def("test.checkedSafe", CommandFlags::RerunSafe));
    drag = *addNativeCommand<Checked>(rt,
                                      def("test.checkedDrag", CommandFlags::Interactive));
    withRedo = addBodyCommand(rt, "test.withRedo", true);
    plain = addBodyCommand(rt, "test.plain", false);
  }
  static PropertyBag inputs(const CommandDef &def, int64_t id, int64_t amount)
  {
    PropertyBag in = def.newInputs();
    test_assert(in.set("id", PropValue::ofInt(id)).ok());
    test_assert(in.set("amount", PropValue::ofInt(amount)).ok());
    return in;
  }
  Status run(int64_t id, int64_t amount)
  {
    return ex.run(ctx, *checked, inputs(*checked, id, amount)).status();
  }
  Status runBody(const CommandDef *body)
  {
    PropertyBag in = body->newInputs();
    test_assert(in.set("body", PropValue::ofInt(0)).ok());
    return ex.run(ctx, *body, std::move(in)).status();
  }
};

static Status
runCheckedSub(Context &ctx, const CommandDef &def, int64_t id, int64_t amount)
{
  return ctx.executor()->runSub(ctx, def, Pre::inputs(def, id, amount)).status();
}

static bool sameState(const HistoryState &a, const HistoryState &b)
{
  return a.serial == b.serial && a.undoId == b.undoId && a.redoId == b.redoId &&
         a.oldestId == b.oldestId;
}

/* A refusing sub-command: nothing is undone, and the cursor, the redo side and the
 * history's state stay. The pass visits the subs newest first, sharing one counter;
 * redo's pass visits them oldest first. */
static void test_refusal_changes_nothing()
{
  Pre s;
  const int64_t base = count(s.ctx);
  g_bodies[0] = [&](Context &ctx) {
    CDCC_TRY(runCheckedSub(ctx, *s.checked, 1, 1));
    CDCC_TRY(runCheckedSub(ctx, *s.checked, 2, 10));
    return runCheckedSub(ctx, *s.checked, 3, 100);
  };
  test_assert(s.runBody(s.withRedo).ok());
  test_assert(s.run(4, 1000).ok() && s.ex.undo(s.ctx).ok());
  test_assert(count(s.ctx) == base + 111);
  g_undoAnswer[2] = Answer::Refuse;
  g_log.clear();
  const HistoryState before = s.history.state();
  const Status r = s.ex.undo(s.ctx);
  test_assert(r.code() == StatusCode::FailedPrecondition);
  test_assert(hasMsg(r, "'test.checked' can't be undone: not now"));
  test_assert(g_log == "U3@0;U2@1;");
  test_assert(count(s.ctx) == base + 111 && s.history.cursor() == 1);
  test_assert(s.history.canRedo() && sameState(s.history.state(), before));
  test_assert(s.history.lastNotice().empty());

  g_undoAnswer[2] = Answer::Ok;
  g_log.clear();
  test_assert(s.ex.undo(s.ctx).ok() && count(s.ctx) == base);
  test_assert(g_log == "U3@0;U2@1;U1@2;u3;u2;u1;");
  g_log.clear();
  g_redoAnswer[3] = Answer::Refuse;
  const HistoryState undone = s.history.state();
  test_assert(s.ex.redo(s.ctx).code() == StatusCode::FailedPrecondition);
  test_assert(g_log == "R1@0;R2@1;R3@2;" && count(s.ctx) == base);
  test_assert(sameState(s.history.state(), undone) && s.history.size() == 2);
  g_redoAnswer[3] = Answer::Ok;
  g_log.clear();
  test_assert(s.ex.redo(s.ctx).ok() && count(s.ctx) == base + 111);
  test_assert(g_log == "R1@0;R2@1;R3@2;r1;r2;r3;");
  test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
}

/* Redo of a parent without a redo slot drops its subs and runs exec again, so its pass
 * doesn't visit them; undo's does. */
static void test_rerun_parent()
{
  Pre s;
  g_bodies[0] = [&](Context &ctx) {
    CDCC_TRY(runCheckedSub(ctx, *s.safe, 1, 1));
    return runCheckedSub(ctx, *s.safe, 2, 10);
  };
  test_assert(s.runBody(s.plain).ok());
  g_log.clear();
  test_assert(s.ex.undo(s.ctx).ok() && g_log == "U2@0;U1@1;u2;u1;");
  g_log.clear();
  g_redoAnswer[1] = g_redoAnswer[2] = Answer::Refuse;
  test_assert(s.ex.redo(s.ctx).ok());
  test_assert(g_log.find('R') == std::string::npos);
  test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
}

/* A sticky error a check leaves (a foreign slot's way of failing) is its answer. */
static void test_sticky_answer()
{
  Pre s;
  const int64_t base = count(s.ctx);
  test_assert(s.run(1, 5).ok());
  g_undoAnswer[1] = Answer::Sticky;
  const Status r = s.ex.undo(s.ctx);
  test_assert(r.code() == StatusCode::FailedPrecondition && hasMsg(r, "sticky no"));
  test_assert(count(s.ctx) == base + 5 && s.history.canUndo());
  test_assert(!s.w.rt.hasStickyError());
}

/* cancel, rollback and the executor's destructor never preflight: they must act. */
static void test_cancel_never_checks()
{
  Pre s;
  const int64_t base = count(s.ctx);
  g_undoAnswer[1] = Answer::Refuse;
  test_assert(s.ex.beginInteractive(s.ctx, *s.drag, Pre::inputs(*s.drag, 1, 7)).ok());
  test_assert(count(s.ctx) == base + 7);
  g_log.clear();
  test_assert(s.ex.cancel(s.ctx).ok() && count(s.ctx) == base);
  test_assert(g_log == "u1;d1;");
  /* A failed exec rolls back its subs without asking them. */
  g_bodies[0] = [&](Context &ctx) {
    CDCC_TRY(runCheckedSub(ctx, *s.checked, 1, 1));
    return Status::error(StatusCode::Internal, "parent failed");
  };
  g_log.clear();
  test_assert(!s.runBody(s.withRedo).ok() && count(s.ctx) == base);
  test_assert(g_log.find('U') == std::string::npos);
}

/* rerunHead and revertHead ask too: a refusal, or HistoryLost, changes nothing and sets
 * no barrier. */
static void test_other_callers()
{
  Pre s;
  const int64_t base = count(s.ctx);
  test_assert(s.run(1, 5).ok());
  for (Answer a : {Answer::Refuse, Answer::Lost}) {
    g_undoAnswer[1] = a;
    const StatusCode code =
        a == Answer::Lost ? StatusCode::HistoryLost : StatusCode::FailedPrecondition;
    Status r = s.ex.rerunHead(s.ctx, Pre::inputs(*s.checked, 1, 9));
    test_assert(r.code() == code &&
                hasMsg(r, "rerunHead: 'test.checked' can't be undone"));
    r = s.ex.revertHead(s.ctx, [](CommandRecord &) { return true; });
    test_assert(r.code() == code && hasMsg(r, "revertHead: "));
    test_assert(count(s.ctx) == base + 5 && s.history.size() == 1 && s.history.canUndo());
    test_assert(s.history.lastNotice().empty());
  }
  g_undoAnswer[1] = Answer::Ok;
  test_assert(s.ex.rerunHead(s.ctx, Pre::inputs(*s.checked, 1, 9)).ok());
  test_assert(count(s.ctx) == base + 9);
  test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
}

/* HistoryLost on undo: a barrier at that record. Undo returns ok with a notice, undoes
 * nothing, and releases the record and those older at once; the redo side stays. The next
 * undo, redo or push clears the notice. */
static void test_lost_on_undo()
{
  Pre s;
  const int64_t base = count(s.ctx);
  test_assert(s.run(1, 1).ok() && s.run(2, 10).ok() && s.run(3, 100).ok());
  test_assert(s.ex.undo(s.ctx).ok() && count(s.ctx) == base + 11);
  g_undoAnswer[2] = Answer::Lost;
  g_log.clear();
  const uint64_t serial = s.history.state().serial;
  test_assert(s.ex.undo(s.ctx).ok());
  test_assert(count(s.ctx) == base + 11 && g_log == "U2@0;d1;d2;");
  const std::string notice(s.history.lastNotice());
  test_assert(notice.find("nothing more to undo") != std::string::npos);
  test_assert(notice.find("'test.checked' can't be undone: its journal was cleared") !=
              std::string::npos);
  test_assert(!s.history.canUndo() && s.history.canRedo() && s.history.size() == 1);
  const HistoryState st = s.history.state();
  test_assert(st.undoId == 0 && st.redoId != 0 && st.serial != serial);
  test_assert(s.history.validate().ok());

  /* The next call clears the notice, a failed one too. */
  test_assert(s.ex.undo(s.ctx).code() == StatusCode::FailedPrecondition);
  test_assert(s.history.lastNotice().empty());
  g_undoAnswer[2] = Answer::Lost;
  test_assert(s.run(4, 1).ok() && s.run(2, 1).ok());
  test_assert(s.ex.undo(s.ctx).ok() && !s.history.lastNotice().empty());
  test_assert(s.ex.redo(s.ctx).code() == StatusCode::FailedPrecondition);
  test_assert(s.history.lastNotice().empty());
  test_assert(s.run(2, 1).ok() && s.ex.undo(s.ctx).ok());
  test_assert(!s.history.lastNotice().empty());
  test_assert(s.run(5, 1).ok() && s.history.lastNotice().empty());
  test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
}

/* In a group, one lost sub puts the barrier above the whole group: nothing in it is
 * undone. */
static void test_lost_in_group()
{
  Pre s;
  const int64_t base = count(s.ctx);
  test_assert(s.run(1, 1).ok());
  test_assert(s.ex.beginGroup(s.ctx, "g").ok());
  test_assert(s.run(2, 10).ok() && s.run(3, 100).ok());
  test_assert(s.ex.endGroup(s.ctx).ok() && s.history.size() == 2);
  g_undoAnswer[2] = Answer::Lost;
  g_log.clear();
  test_assert(s.ex.undo(s.ctx).ok() && count(s.ctx) == base + 111);
  test_assert(g_log == "U3@0;U2@1;d1;d2;d3;");
  test_assert(!s.history.canUndo() && s.history.size() == 0);
  test_assert(!s.history.lastNotice().empty());
  test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
}

/* HistoryLost on redo: that record and the redo side above it are dropped, with a notice;
 * what is applied stays. */
static void test_lost_on_redo()
{
  Pre s;
  const int64_t base = count(s.ctx);
  test_assert(s.run(1, 1).ok() && s.run(2, 10).ok() && s.run(3, 100).ok());
  for (int i = 0; i < 3; i++) {
    test_assert(s.ex.undo(s.ctx).ok());
  }
  g_redoAnswer[2] = Answer::Lost;
  test_assert(s.ex.redo(s.ctx).ok() && count(s.ctx) == base + 1);
  g_log.clear();
  test_assert(s.ex.redo(s.ctx).ok() && count(s.ctx) == base + 1);
  test_assert(g_log == "R2@0;d3;d2;");
  const std::string notice(s.history.lastNotice());
  test_assert(notice.find("nothing more to redo") != std::string::npos);
  test_assert(!s.history.canRedo() && s.history.canUndo() && s.history.size() == 1);
  test_assert(s.ex.undo(s.ctx).ok() && count(s.ctx) == base);
  test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
}

/* core.property.set's checks: a member a dynamic hook made read-only refuses; a deleted
 * owner answers Ok, since an earlier step of the same undo brings it back. */
static void test_set_property()
{
  Pre s;
  test_assert(setValueUndo(s.ctx, "tool.guarded", PropValue::ofInt(5)).ok());
  test_assert(setValue(s.ctx, "tool.locked", PropValue::ofBool(true)).ok());
  const Status r = s.ex.undo(s.ctx);
  test_assert(
      r.code() == StatusCode::FailedPrecondition &&
      hasMsg(r, "'core.property.set' can't be undone: 'guarded' is read-only now"));
  test_assert(s.w.tool.guarded == 5 && s.history.canUndo());
  test_assert(setValue(s.ctx, "tool.locked", PropValue::ofBool(false)).ok());
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.guarded == 0);
  test_assert(setValue(s.ctx, "tool.locked", PropValue::ofBool(true)).ok());
  test_assert(s.ex.redo(s.ctx).code() == StatusCode::FailedPrecondition);
  test_assert(setValue(s.ctx, "tool.locked", PropValue::ofBool(false)).ok());
  test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.guarded == 5);

  /* A group [set on a mesh, delete the mesh]: undone, the delete's undo brings the mesh
   * back before the set's undo runs. */
  const auto radius = [&] {
    return getValue(s.ctx, "objects[0].data.radius")->asFloat();
  };
  const double before = radius();
  const PropValue mesh = *getValue(s.ctx, "objects[0].data");
  test_assert(s.ex.beginGroup(s.ctx, "set and delete").ok());
  test_assert(setValueUndo(s.ctx, "objects[0].data.radius", PropValue::ofFloat(4)).ok());
  PropertyBag del = s.w.rt.ext<CommandRegistry>().find(kDeleteBlockCommand)->newInputs();
  test_assert(del.set("block", mesh).ok());
  test_assert(s.ex.run(s.ctx, kDeleteBlockCommand, std::move(del)).ok());
  test_assert(s.ex.endGroup(s.ctx).ok());
  test_assert(s.ex.undo(s.ctx).ok() && radius() == before);
  test_assert(s.ex.redo(s.ctx).ok());
  test_assert(*getValue(s.ctx, "objects[0].data") == PropValue());
  test_assert(s.ex.undo(s.ctx).ok() && radius() == before);
  test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
}

/* An item named by a key that a NoUndo rename changed: the path no longer resolves while
 * its owner is there, so core.property.set answers HistoryLost. */
struct Shelf {
  struct Item {
    std::string name;
    int v = 0;
  } items[2] = {{"one", 1}, {"two", 2}};
};

static void test_set_property_lost()
{
  Pre s;
  Runtime &rt = s.w.rt;
  ApiRegistry &reg = rt.ext<ApiRegistry>();
  ApiStruct item("PreflightItem");
  item.addField(PropertyDef::intProp("v"), &Shelf::Item::v);
  test_assert(reg.add(std::move(item)).ok());
  ApiStruct shelf("PreflightShelf");
  CollectionAccessor c;
  const StructId itemId = StructId::of("PreflightItem");
  c.length = [](const PointerRef &, Context &) { return int64_t(2); };
  c.at = [itemId](const PointerRef &self, Context &, int64_t i) {
    return PointerRef{&static_cast<Shelf *>(self.data)->items[i], itemId, OwnerKey()};
  };
  c.lookup = [itemId](const PointerRef &self, Context &, const KeySegment &k) {
    for (Shelf::Item &i : static_cast<Shelf *>(self.data)->items) {
      if (i.name == k.text.c_str()) {
        return PointerRef{&i, itemId, OwnerKey()};
      }
    }
    return PointerRef();
  };
  c.keyOf = [](const PointerRef &, Context &, const PointerRef &it) {
    return KeySegment::stringKey(static_cast<Shelf::Item *>(it.data)->name.c_str());
  };
  c.itemStruct = itemId;
  shelf.addCollection(PropertyDef::collectionProp("items", itemId), std::move(c));
  test_assert(reg.add(std::move(shelf)).ok());
  Shelf data;
  test_assert(reg.addRuntimeOwner("shelf",
                                  StructId::of("PreflightShelf"),
                                  [&data]() { return (void *)&data; })
                  .ok());
  Context ctx(&rt, &s.w.lib, reg.runtimeOwner("shelf"));
  ctx.setExecutor(&s.ex);

  test_assert(s.run(1, 1).ok());
  test_assert(setValueUndo(ctx, "items[\"one\"].v", PropValue::ofInt(7)).ok());
  data.items[0].name = "uno"; /* a rename that undo doesn't cover */
  test_assert(s.ex.undo(ctx).ok() && data.items[0].v == 7);
  const std::string notice(s.history.lastNotice());
  test_assert(notice.find("its path no longer resolves") != std::string::npos);
  test_assert(!s.history.canUndo() && s.history.size() == 0);
  test_assert(s.history.validate().ok() && !rt.hasStickyError());
}

int main()
{
  test_refusal_changes_nothing();
  test_rerun_parent();
  test_sticky_answer();
  test_cancel_never_checks();
  test_other_callers();
  test_lost_on_undo();
  test_lost_in_group();
  test_lost_on_redo();
  test_set_property();
  test_set_property_lost();
  return test_end();
}
