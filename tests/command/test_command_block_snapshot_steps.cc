/* Block snapshots over several steps: the preflight, folding, interactive commands, and
 * sub-commands that change listed blocks (docs/plans/2026-12-02-block-snapshot-undo.md
 * §11, stage S2). */
#include "flex_command.h"

test_init;

/* ---- listed blocks and sub-commands ---- */

/* A raw write and then a sub-command that puts the first value back: the images are
 * equal, but undoing the sub-command gives the raw write's value, so the block is
 * restored all the same. */
static void test_equal_images_with_sub()
{
  FlexSetup s;
  g_bump = s.a;
  test_assert(s.edit([&](Context &ctx, Flex &f) {
                 CDCC_TRY(f.snap.willChange(ctx, s.a));
                 noteOf(s.w.lib, s.a).value = -9; /* from 1; the bump adds 10 */
                 return runSubOf(ctx, *s.bump);
               }).ok());
  test_assert(s.value(s.a) == 1);
  test_assert(s.ex.undo(s.ctx).ok() && s.value(s.a) == 1);
  test_assert(s.ex.redo(s.ctx).ok() && s.value(s.a) == 1);
}

/* Raw writes before, between and after two sub-commands that snapshot the same block. An
 * undo or redo that fails at any of the three commands leaves the block as it was. */
static void test_failure_with_subs()
{
  FlexSetup s;
  const auto is = [&](int64_t value, const char *text) {
    const Note &n = noteOf(s.w.lib, s.a);
    return n.value == value && n.text == text;
  };
  const auto sub = [&](Context &ctx, const char *text) {
    g_flexExec = [&s, text](Context &c, Flex &f) {
      CDCC_TRY(f.snap.willChange(c, s.a));
      noteOf(s.w.lib, s.a).text += text;
      return Status();
    };
    return runSubOf(ctx, *s.flex);
  };
  test_assert(s.edit([&](Context &ctx, Flex &f) {
                 CDCC_TRY(f.snap.willChange(ctx, s.a));
                 noteOf(s.w.lib, s.a).value = 5;
                 CDCC_TRY(sub(ctx, "x"));
                 noteOf(s.w.lib, s.a).value = 6;
                 CDCC_TRY(sub(ctx, "y"));
                 noteOf(s.w.lib, s.a).value = 7;
                 return Status();
               }).ok());
  test_assert(is(7, "xy"));
  for (int at = 1; at <= 3; at++) {
    int calls = 0;
    const std::function<Status()> failAt = [&] {
      return ++calls == at ? Status::error(StatusCode::Internal, "then refused")
                           : Status();
    };
    g_flexThen = failAt;
    test_assert(hasMsg(s.ex.undo(s.ctx), "then refused"));
    test_assert(is(7, "xy") && s.history.canUndo());
    g_flexThen = nullptr;
    test_assert(s.ex.undo(s.ctx).ok() && is(1, ""));
    calls = 0;
    g_flexThen = failAt;
    test_assert(hasMsg(s.ex.redo(s.ctx), "then refused"));
    test_assert(is(1, "") && s.history.canRedo());
    g_flexThen = nullptr;
    test_assert(s.ex.redo(s.ctx).ok() && is(7, "xy"));
  }
}

/* An exec that fails with a sticky error pending still rolls its blocks back, and the
 * error is the one reported. */
static void test_rollback_with_sticky()
{
  FlexSetup s;
  Status r = s.edit([&](Context &ctx, Flex &f) {
    CDCC_TRY(f.snap.willChange(ctx, s.a));
    noteOf(s.w.lib, s.a).value = 50;
    ctx.runtime().setStickyError(Status::error(StatusCode::Internal, "sticky first"));
    return Status::error(StatusCode::Internal, "then failed");
  });
  test_assert(hasMsg(r, "then failed") && hasMsg(r, "sticky first"));
  test_assert(s.value(s.a) == 1 && !s.w.rt.hasStickyError());

  /* At once, not only at the discard. */
  Context ctx = s.w.context();
  BlockSnapshot snap;
  test_assert(snap.willChange(ctx, s.a).ok());
  noteOf(s.w.lib, s.a).value = 60;
  s.w.rt.setStickyError(Status::error(StatusCode::Internal, "pending"));
  test_assert(snap.rollback(ctx).ok() && s.value(s.a) == 1);
  test_assert(hasMsg(s.w.rt.takeStickyError(), "pending"));
  /* And at the discard. */
  noteOf(s.w.lib, s.a).value = 70;
  s.w.rt.setStickyError(Status::error(StatusCode::Internal, "pending"));
  snap.discard();
  test_assert(s.value(s.a) == 1 && hasMsg(s.w.rt.takeStickyError(), "pending"));
}

/* ---- the preflight ---- */

/* A group that edits a block and then detaches its attachment: at the preflight the
 * attachment isn't there, and undo works, since the detach is undone first. */
static void test_group_detach()
{
  FlexSetup s;
  s.tag(s.a, 5);
  test_assert(s.set(s.b, 20).ok()); /* an older step, which must survive */
  test_assert(s.ex.beginGroup(s.ctx, "edit and detach").ok());
  test_assert(s.set(s.a, 10).ok());
  test_assert(s.ex.run(s.ctx, kDetachBlockCommand, s.detachTagInputs(s.a)).ok());
  test_assert(s.ex.endGroup(s.ctx).ok() && !s.tagged(s.a));
  test_assert(s.ex.undo(s.ctx).ok());
  test_assert(s.history.lastNotice().empty() && s.history.size() == 2);
  test_assert(s.value(s.a) == 1 && s.tagged(s.a));
  test_assert(s.ex.redo(s.ctx).ok() && s.value(s.a) == 10 && !s.tagged(s.a));
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.undo(s.ctx).ok());
  test_assert(s.value(s.a) == 1 && s.value(s.b) == 2);
}

/* The attachment went outside the history: the first undo fails and changes nothing, and
 * works once the host has put it back. */
static void test_detached_outside()
{
  FlexSetup s;
  s.tag(s.a, 5);
  test_assert(s.set(s.a, 10).ok());
  Result<void *> data = s.w.lib.detach(s.a, kTagType);
  test_assert(data.ok());
  Status u = s.ex.undo(s.ctx);
  test_assert(hasMsg(u, "attachments changed outside the history"));
  test_assert(s.value(s.a) == 10 && s.history.canUndo());
  test_assert(s.w.lib.attach(s.a, kTagType, *data).ok());
  test_assert(s.ex.undo(s.ctx).ok() && s.value(s.a) == 1);
}

/* A block that is gone for good: history lost, with the steps before it. */
static void test_block_destroyed()
{
  FlexSetup s;
  test_assert(s.set(s.a, 10).ok());
  test_assert(s.w.lib.markDeleted(s.a).ok());
  test_assert(s.w.lib.destroyFromHistory(s.a).ok());
  test_assert(s.ex.undo(s.ctx).ok()); /* with a notice */
  test_assert(std::string(s.history.lastNotice()).find("is gone") != std::string::npos);
  test_assert(!s.history.canUndo());
}

/* A block that the host took: refused, with nothing changed, until it is back. */
static void test_host_destroyed()
{
  FlexSetup s;
  test_assert(s.set(s.a, 10).ok());
  test_assert(s.w.lib.onHostDestroyed(s.id(s.a)).ok());
  Status u = s.ex.undo(s.ctx);
  test_assert(u.code() == StatusCode::FailedPrecondition && hasMsg(u, "has no data"));
  test_assert(s.history.canUndo() && !s.w.rt.hasStickyError());
  test_assert(s.w.lib.onHostRestored(s.id(s.a)).ok());
  test_assert(s.ex.undo(s.ctx).ok() && s.value(s.a) == 1);
}

/* Through another document's Context: refused, and it can pass later. */
static void test_other_library()
{
  FlexSetup s;
  test_assert(s.set(s.a, 10).ok());
  Library other(&s.w.rt);
  Context ctx(&s.w.rt, &other, s.ctx.root());
  ctx.setExecutor(&s.ex);
  Status u = s.ex.undo(ctx);
  test_assert(u.code() == StatusCode::FailedPrecondition && hasMsg(u, "another Library"));
  test_assert(s.history.canUndo() && s.value(s.a) == 10);
  test_assert(s.ex.undo(s.ctx).ok() && s.value(s.a) == 1);
}

/* Fills a missing block with a Note, undone by CreatedBlocks: a placeholder again. */
static BlockId g_fill;
struct Fill {
  CreatedBlocks created;
  Library *lib = nullptr;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    lib = ctx.library();
    Result<BlockHandle> h =
        lib->createWithId(kNoteType, g_fill, "filled", litestl::alloc::New<Note>("Note"));
    CDCC_TRY(h.status());
    created.add(*lib, *h);
    return Status();
  }
  void undo(Context &)
  {
    created.undo(*lib);
  }
  Status redo(Context &)
  {
    return created.redo(*lib);
  }
  uint64_t byteSize() const
  {
    return created.byteSize();
  }
  void discard()
  {
    if (lib) {
      created.discard(*lib);
    }
  }
  static lbt::Struct<Fill> *defineBindings()
  {
    auto *st = new lbt::Struct<Fill>("test::Fill", sizeof(Fill));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

/* A group that fills a missing block and then edits it: undone, the block is a
 * placeholder, which the redo's first step fills again. */
static void test_group_fill()
{
  FlexSetup s;
  const CommandDef *fill = *addNativeCommand<Fill>(s.w.rt, CommandDef("test.fill"));
  g_fill = BlockId{ClientId::of(kCoredccClient), s.w.rt.newLocalId()};
  PlaceholderInfo info;
  info.reason = PlaceholderReason::MissingBlock;
  test_assert(s.w.lib.addPlaceholder(g_fill, info).ok());
  const auto state = [&] { return s.w.lib.get(s.w.lib.find(g_fill))->state(); };
  test_assert(s.ex.beginGroup(s.ctx, "fill and edit").ok());
  test_assert(s.run(fill).ok());
  test_assert(s.set(s.w.lib.find(g_fill), 30).ok());
  test_assert(s.ex.endGroup(s.ctx).ok());
  test_assert(s.ex.undo(s.ctx).ok() && state() == BlockState::Placeholder);
  test_assert(s.ex.redo(s.ctx).ok() && state() == BlockState::Live);
  test_assert(s.value(s.w.lib.find(g_fill)) == 30);
}

/* A command that listed nothing: its checks pass, and what it runs after the restore
 * still runs. */
static void test_lists_nothing()
{
  FlexSetup s;
  test_assert(s.edit(nullptr).ok() && s.history.size() == 1);
  int ran = 0;
  g_flexThen = [&] {
    ran++;
    return Status();
  };
  test_assert(s.ex.undo(s.ctx).ok() && s.history.lastNotice().empty());
  test_assert(s.ex.redo(s.ctx).ok() && ran == 2 && s.history.canUndo());
}

/* ---- then ---- */

/* The command's own undo code runs once the blocks are restored. When it fails, by its
 * Status or a sticky error, the blocks go back to what they were. */
static void test_then()
{
  FlexSetup s;
  test_assert(s.set(s.a, 10).ok());
  int64_t seen = 0;
  g_flexThen = [&] {
    seen = s.value(s.a);
    return Status::error(StatusCode::Internal, "then refused");
  };
  test_assert(hasMsg(s.ex.undo(s.ctx), "then refused"));
  test_assert(seen == 1 && s.value(s.a) == 10 && s.history.canUndo());
  g_flexThen = [&] {
    s.w.rt.setStickyError(Status::error(StatusCode::Internal, "then threw"));
    return Status();
  };
  Notices notices(s.w.rt);
  Context ctx = s.w.context();
  const Edit *none = s.history.head() ? s.history.head()->command().as<Edit>() : nullptr;
  test_assert(!none);
  BlockSnapshot &snap = s.history.head()->command().as<Flex>()->snap;
  snap.undo(ctx, g_flexThen);
  test_assert(hasMsg(s.w.rt.takeStickyError(), "then threw") && !ctx.leftPartial());
  test_assert(s.value(s.a) == 10 && notices.of(s.id(s.a)) == 2); /* there and back */
  g_flexThen = nullptr;
  test_assert(s.ex.undo(s.ctx).ok() && s.value(s.a) == 1);
  g_flexThen = [] { return Status::error(StatusCode::Internal, "then refused"); };
  test_assert(hasMsg(s.ex.redo(s.ctx), "then refused") && s.value(s.a) == 1);
  g_flexThen = nullptr;
  test_assert(s.ex.redo(s.ctx).ok() && s.value(s.a) == 10);
  /* Best effort: it runs also when a block failed, and puts nothing back. */
  ctx.setUndoMode(UndoMode::BestEffort);
  g_failAssign = "A";
  seen = 0;
  auto count = [&] {
    seen++;
    return Status();
  };
  snap.undo(ctx, count);
  test_assert(hasMsg(s.w.rt.takeStickyError(), "assign refused") && seen == 1);
}

/* ---- folding ---- */

static std::shared_ptr<SnapshotStore> storeOf(FlexSetup &s)
{
  return s.history.snapshotStore(s.w.rt);
}

/* Steps fold: the first before image, the last after image, and no chunk left over. */
static void test_fold()
{
  FlexSetup s;
  g_flexKey = 7;
  test_assert(s.set(s.a, 10).ok() && s.set(s.a, 20).ok() && s.set(s.b, 30).ok());
  test_assert(s.history.size() == 1);
  test_assert(storeOf(s)->validate().ok() && storeOf(s)->chunkCount() == 4);
  test_assert(s.ex.undo(s.ctx).ok() && s.value(s.a) == 1 && s.value(s.b) == 2);
  test_assert(s.ex.redo(s.ctx).ok() && s.value(s.a) == 20 && s.value(s.b) == 30);
  s.history.clear();
  test_assert(storeOf(s)->chunkCount() == 0 && storeOf(s)->validate().ok());
}

/* Folding back to the first value leaves the block out, and later ones bring it back. */
static void test_fold_to_start()
{
  FlexSetup s;
  g_flexKey = 7;
  test_assert(s.set(s.a, 10).ok() && s.set(s.a, 1).ok() && s.history.size() == 1);
  const BlockSnapshot &snap = s.history.head()->command().as<Flex>()->snap;
  test_assert(snap.listed() == 1 && snap.size() == 0);
  test_assert(storeOf(s)->chunkCount() == 1); /* the before image stays */
  /* The second run found its block unchanged: its before image is the last state. */
  test_assert(s.set(s.a, 40).ok() && s.set(s.a, 40).ok() && s.history.size() == 1);
  test_assert(snap.size() == 1);
  test_assert(s.ex.undo(s.ctx).ok() && s.value(s.a) == 1);
  test_assert(s.ex.redo(s.ctx).ok() && s.value(s.a) == 40);
  s.history.clear();
  test_assert(storeOf(s)->chunkCount() == 0);
}

/* A NoUndo change between two steps, the second finding its block unchanged: the folded
 * step redoes to what the second saw. */
static void test_fold_unchanged_after_outside()
{
  FlexSetup s;
  g_flexKey = 7;
  test_assert(s.set(s.a, 10).ok());
  noteOf(s.w.lib, s.a).value = 15;
  test_assert(s.set(s.a, 15).ok() && s.history.size() == 1);
  test_assert(s.ex.undo(s.ctx).ok() && s.value(s.a) == 1);
  test_assert(s.ex.redo(s.ctx).ok() && s.value(s.a) == 15);
}

/* A refused fold leaves both whole. */
static void test_fold_refused()
{
  FlexSetup s;
  Context ctx = s.w.context();
  const auto snapOf = [&](BlockHandle h, int64_t v, bool end) {
    BlockSnapshot snap;
    test_assert(snap.willChange(ctx, h).ok());
    noteOf(s.w.lib, h).value = v;
    test_assert(!end || snap.end(ctx).ok());
    return snap;
  };
  s.tag(s.a, 5);
  BlockSnapshot first = snapOf(s.a, 10, true);
  BlockSnapshot open = snapOf(s.b, 11, false);
  test_assert(!first.foldFrom(open) && !open.foldFrom(first));
  open.discard();
  /* The attachments of the block they share differ. B moves nowhere either. */
  Result<void *> data = s.w.lib.detach(s.a, kTagType);
  test_assert(data.ok());
  BlockSnapshot next;
  test_assert(next.willChange(ctx, s.b).ok() && next.willChange(ctx, s.a).ok());
  noteOf(s.w.lib, s.b).value = 12;
  noteOf(s.w.lib, s.a).value = 13;
  test_assert(next.end(ctx).ok() && !first.foldFrom(next));
  test_assert(first.size() == 1 && next.size() == 2);
  next.undo(ctx);
  test_assert(!s.w.rt.hasStickyError() && s.value(s.a) == 10 && s.value(s.b) == 11);
  test_assert(s.w.lib.attach(s.a, kTagType, *data).ok());
  first.undo(ctx);
  test_assert(!s.w.rt.hasStickyError() && s.value(s.a) == 1);
  /* Rolled back. */
  BlockSnapshot back = snapOf(s.c, 14, true);
  test_assert(back.rollback(ctx).ok() && s.value(s.c) == 3);
  test_assert(!first.foldFrom(back) && !back.foldFrom(first));
  /* Another store: the history's, not the Runtime's. */
  test_assert(s.set(s.c, 15).ok());
  BlockSnapshot &kept = s.history.head()->command().as<Flex>()->snap;
  test_assert(!first.foldFrom(kept) && kept.size() == 1);
  back.discard();
  first.discard();
  next.discard();
  std::shared_ptr<SnapshotStore> shared =
      s.w.rt.ext<detail::SharedSnapshotStore>().store();
  test_assert(shared->chunkCount() == 0 && shared->validate().ok());
}

/* ---- interactive commands ---- */

/* Moves `h` during the drag; `end` as a tool that updates its undo as it goes would. */
static void moveTo(FlexSetup &s, BlockHandle h, int64_t v, bool end)
{
  test_assert(s.ex.updateInteractive(s.ctx,
                                     [&](Context &ctx, Command &cmd) {
                                       noteOf(s.w.lib, h).value = v;
                                       return end ? cmd.as<FlexDrag>()->snap.end(ctx)
                                                  : Status();
                                     })
                  .ok());
}

static Status beginDrag(FlexSetup &s)
{
  g_flexExec = [&s](Context &ctx, Flex &f) { return f.snap.willChange(ctx, s.a); };
  return s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs());
}

/* An `end` in mid-drag, a return to the start, and a later move: committed, it is undone
 * and redone; cancelled, the block goes back, though the last `end` found it unchanged.
 */
static void test_drag()
{
  FlexSetup s;
  test_assert(beginDrag(s).ok());
  moveTo(s, s.a, 5, true);
  moveTo(s, s.a, 1, true);
  moveTo(s, s.a, 9, false);
  test_assert(s.ex.commit(s.ctx).ok());
  test_assert(s.ex.undo(s.ctx).ok() && s.value(s.a) == 1);
  test_assert(s.ex.redo(s.ctx).ok() && s.value(s.a) == 9);

  test_assert(beginDrag(s).ok()); /* its exec's `end` finds the block unchanged */
  moveTo(s, s.a, 12, false);
  test_assert(s.ex.cancel(s.ctx).ok() && s.value(s.a) == 9);

  test_assert(beginDrag(s).ok());
  moveTo(s, s.a, 12, true);
  moveTo(s, s.a, 9, true);
  moveTo(s, s.a, 13, false);
  test_assert(s.ex.cancel(s.ctx).ok() && s.value(s.a) == 9);
  test_assert(s.history.size() == 1);
}

/* finishInteractive fails after the drag returned to its start and moved on: cancelled,
 * the block goes back. */
static void test_drag_finish_fails()
{
  FlexSetup s;
  test_assert(beginDrag(s).ok());
  moveTo(s, s.a, 1, true);
  moveTo(s, s.a, 9, false);
  g_flexFinish = [](Context &, Flex &) {
    return Status::error(StatusCode::Internal, "finish refused");
  };
  test_assert(hasMsg(s.ex.commit(s.ctx), "finish refused") && s.value(s.a) == 1);
}

/* A drag may list more blocks, unless its exec ran a sub-command. */
static void test_drag_lists_more()
{
  FlexSetup s;
  auto list = [&](Context &ctx, Command &cmd) {
    return cmd.as<FlexDrag>()->snap.willChange(ctx, s.b);
  };
  test_assert(beginDrag(s).ok());
  test_assert(s.ex.updateInteractive(s.ctx, list).ok());
  moveTo(s, s.b, 8, false);
  test_assert(s.ex.commit(s.ctx).ok() && s.ex.undo(s.ctx).ok() && s.value(s.b) == 2);

  g_bump = s.b;
  g_flexExec = [&](Context &ctx, Flex &f) {
    CDCC_TRY(f.snap.willChange(ctx, s.a));
    return runSubOf(ctx, *s.bump);
  };
  test_assert(s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs()).ok());
  Status r = s.ex.updateInteractive(s.ctx, list);
  test_assert(hasMsg(r, "call willChange for every block before running sub-commands"));
  test_assert(s.ex.cancel(s.ctx).ok() && s.value(s.b) == 2);
}

int main()
{
  test_equal_images_with_sub();
  test_failure_with_subs();
  test_rollback_with_sticky();
  test_group_detach();
  test_detached_outside();
  test_block_destroyed();
  test_host_destroyed();
  test_other_library();
  test_group_fill();
  test_lists_nothing();
  test_then();
  test_fold();
  test_fold_to_start();
  test_fold_unchanged_after_outside();
  test_fold_refused();
  test_drag();
  test_drag_finish_fails();
  test_drag_lists_more();
  return test_end();
}
