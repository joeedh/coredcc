/* SnapshotAudit: commands with a BlockSnapshot that change blocks they didn't list
 * (retired plan 2026-12-02-block-snapshot-undo §11.5). An object that waits for its
 * transform type is in tests/scene/test_scene_assign.cc. */
#include "flex_command.h"

#include "coredcc/command/snapshot_audit.h"

#include <vector>

test_init;

namespace {

struct Audited : FlexSetup {
  std::vector<std::string> warned;

  Audited()
  {
    w.rt.ext<SnapshotAudit>().setEnabled(true);
    w.rt.setWarningHandler([this](std::string_view m) { warned.emplace_back(m); });
  }
  ~Audited()
  {
    w.rt.setWarningHandler({});
  }
  int findings()
  {
    return w.rt.ext<SnapshotAudit>().findings();
  }
  bool said(const char *what)
  {
    return !warned.empty() && warned.back().find(what) != std::string::npos;
  }
};

} // namespace

/* Listed blocks are fine, an unlisted one is named, and a command without a snapshot
 * isn't judged. */
static void test_unlisted()
{
  Audited s;
  test_assert(s.set(s.a, 10).ok());
  g_bump = s.a;
  test_assert(s.run(s.bump).ok() && s.findings() == 0);
  test_assert(s.edit([&](Context &ctx, Flex &f) {
                 CDCC_TRY(f.snap.willChange(ctx, s.a));
                 noteOf(s.w.lib, s.b).value = 50;
                 return Status();
               }).ok());
  test_assert(s.findings() == 1 && s.said("'test.flex'") && s.said("'B' (not listed"));
  /* Off: nothing more. */
  s.w.rt.ext<SnapshotAudit>().setEnabled(false);
  test_assert(s.run(s.flex).ok() && s.findings() == 1);
}

/* A change made before the block is listed is in its before image. */
static void test_late()
{
  Audited s;
  test_assert(s.edit([&](Context &ctx, Flex &f) {
                 noteOf(s.w.lib, s.a).value = 50;
                 return f.snap.willChange(ctx, s.a);
               }).ok());
  test_assert(s.findings() == 1 && s.said("'A' (changed before its willChange)"));
}

/* A sub-command's changes are its own. The parent's after it count, also to a block the
 * sub-command made; those to a block the parent made itself don't. */
static void test_windows()
{
  Audited s;
  g_bump = s.b;
  test_assert(s.edit([&](Context &ctx, Flex &f) {
                 CDCC_TRY(f.snap.willChange(ctx, s.a));
                 noteOf(s.w.lib, s.a).value = 10;
                 return runSubOf(ctx, *s.bump);
               }).ok());
  test_assert(s.findings() == 0);
  for (const bool before : {true, false}) {
    const int was = s.findings();
    test_assert(s.edit([&](Context &ctx, Flex &f) {
                   CDCC_TRY(f.snap.willChange(ctx, s.a));
                   noteOf(s.w.lib, s.c).value += before ? 1 : 0;
                   CDCC_TRY(runSubOf(ctx, *s.bump));
                   noteOf(s.w.lib, s.c).value += before ? 0 : 1;
                   return Status();
                 }).ok());
    test_assert(s.findings() == was + 1 && s.said("'C' (not listed"));
  }
  const int was = s.findings();
  CreatedBlocks made;
  test_assert(s.edit([&](Context &ctx, Flex &f) {
                 CDCC_TRY(f.snap.willChange(ctx, s.a));
                 const BlockHandle own = s.note("Own", 1);
                 made.add(s.w.lib, own);
                 CDCC_TRY(runSubOf(ctx, *s.bump));
                 noteOf(s.w.lib, own).value = 2;
                 return Status();
               }).ok());
  test_assert(s.findings() == was);
  made.discard(s.w.lib);
}

/* The exec and finishInteractive of a drag are audited, the drag isn't, and what the exec
 * listed counts at the commit. */
static void test_drag()
{
  Audited s;
  g_flexExec = [&](Context &ctx, Flex &f) { return f.snap.willChange(ctx, s.a); };
  g_flexFinish = [&](Context &, Flex &) {
    noteOf(s.w.lib, s.a).value = 30;
    return Status();
  };
  const auto drag = [&] {
    test_assert(s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs()).ok());
    noteOf(s.w.lib, s.b).value += 1; /* the host's */
    test_assert(s.ex.commit(s.ctx).ok());
  };
  drag();
  test_assert(s.findings() == 0);
  g_flexFinish = [&](Context &, Flex &) {
    noteOf(s.w.lib, s.b).value = 30;
    return Status();
  };
  drag();
  test_assert(s.findings() == 1 && s.said("'test.flexDrag'") && s.said("'B'"));
  /* A block that the exec made is its own at the commit too. */
  CreatedBlocks made;
  BlockHandle own;
  g_flexExec = [&](Context &ctx, Flex &f) {
    CDCC_TRY(f.snap.willChange(ctx, s.a));
    own = s.note("Own", 1);
    made.add(s.w.lib, own);
    return Status();
  };
  g_flexFinish = [&](Context &, Flex &) {
    noteOf(s.w.lib, own).value = 2;
    return Status();
  };
  drag();
  test_assert(s.findings() == 1);
  made.discard(s.w.lib);
}

/* A run that says it changed nothing (Context::setChangedNothing). BlockSnapshot notices
 * a listed block that did change, audit or not, and the step is kept. The audit names the
 * others, which can't be undone any more. */
static void test_changed_nothing()
{
  Audited s;
  const auto claimed = [&](FlexFn fn) {
    return s.edit([=](Context &ctx, Flex &f) {
      ctx.setChangedNothing(true);
      return fn(ctx, f);
    });
  };
  /* True: listed, and nothing changed. */
  test_assert(
      claimed([&](Context &ctx, Flex &f) { return f.snap.willChange(ctx, s.a); }).ok());
  test_assert(s.history.size() == 0 && s.findings() == 0 && s.warned.empty());
  const int64_t was = noteOf(s.w.lib, s.a).value;
  test_assert(claimed([&](Context &ctx, Flex &f) {
                CDCC_TRY(f.snap.willChange(ctx, s.a));
                noteOf(s.w.lib, s.a).value = 50;
                return Status();
              }).ok());
  test_assert(s.history.size() == 1 && s.findings() == 0 && s.warned.size() == 1);
  test_assert(s.said("'test.flex' said that it changed nothing") && s.said("is ignored"));
  test_assert(s.ex.undo(s.ctx).ok() && noteOf(s.w.lib, s.a).value == was);
  test_assert(claimed([&](Context &, Flex &) {
                noteOf(s.w.lib, s.b).value = 50;
                return Status();
              }).ok());
  test_assert(!s.history.canUndo() && s.history.canRedo() && s.findings() == 1);
  test_assert(s.said("'test.flex'") && s.said("'B' (it said that it changed nothing)"));

  /* A drag: the block moved during it, or ended as it began. */
  s.history.clear();
  g_flexExec = [&](Context &ctx, Flex &f) { return f.snap.willChange(ctx, s.a); };
  g_flexFinish = [&](Context &ctx, Flex &) {
    ctx.setChangedNothing(true);
    return Status();
  };
  for (const int64_t moved : {0, 5}) {
    test_assert(s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs()).ok());
    noteOf(s.w.lib, s.a).value += moved;
    test_assert(s.ex.commit(s.ctx).ok() && s.history.size() == (moved ? 1 : 0));
  }
  test_assert(s.said("'test.flexDrag' said") && s.findings() == 1);
}

int main()
{
  test_unlisted();
  test_late();
  test_windows();
  test_drag();
  test_changed_nothing();
  return test_end();
}
