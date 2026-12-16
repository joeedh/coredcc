/* SnapshotAudit: commands with a BlockSnapshot that change blocks they didn't list
 * (docs/plans/2026-12-02-block-snapshot-undo.md §11.5). An object that waits for its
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

int main()
{
  test_unlisted();
  test_late();
  test_windows();
  test_drag();
  return test_end();
}
