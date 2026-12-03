/* A command that makes blocks in its own exec needs a redo slot: one without fails its
 * first run, cleanly (docs/plans/2026-12-02-rerun-determinism.md §4.1, stage C1). The
 * script side is tests/bind/test_bind_made_blocks.cc. */
#include "command_fixture.h"

#include <cstring>

test_init;

namespace {

/* What the next test.make exec does, and what it made. */
struct MakeScript {
  bool sub = false;    /* runs test.add as a sub-command */
  bool ignore = false; /* runs test.refuse and ignores its error */
  BlockId adopt;       /* fills this MissingBlock instead of creating */
  BlockId made;
};
MakeScript g_make;

BlockHandle named(Library &lib, const char *name)
{
  BlockHandle found;
  lib.forEach([&](BlockHandle h, const Datablock &d) {
    if (!found && strcmp(d.name().c_str(), name) == 0) {
      found = h;
    }
  });
  return found;
}

/* Makes a mesh and renames CubeMesh; no redo slot. Its undo puts the name back. */
struct Make {
  Library *lib = nullptr;
  BlockHandle renamed;
  litestl::util::string oldName;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    lib = ctx.library();
    CommandRegistry &reg = ctx.runtime().ext<CommandRegistry>();
    if (g_make.sub) {
      CDCC_TRY(runSubOf(ctx, *reg.find("test.add")));
    }
    if (g_make.ignore) {
      runSubOf(ctx, *reg.find("test.refuse")).ignore();
    }
    Result<BlockHandle> h =
        g_make.adopt.local.isNull()
            ? lib->create(kMeshType, "made", litestl::alloc::New<Mesh>("Mesh"))
            : lib->createWithId(
                  kMeshType, g_make.adopt, "filled", litestl::alloc::New<Mesh>("Mesh"));
    CDCC_TRY(h.status());
    g_make.made = lib->get(*h)->id();
    renamed = named(*lib, "CubeMesh");
    if (!renamed) {
      return Status(); /* an earlier run renamed it */
    }
    oldName = lib->get(renamed)->name();
    return lib->rename(renamed, "edited");
  }
  void undo(Context &)
  {
    if (renamed) {
      lib->rename(renamed, oldName.c_str()).ignore();
    }
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  static lbt::Struct<Make> *defineBindings()
  {
    auto *st = new lbt::Struct<Make>("test::Make", sizeof(Make));
    BIND_COMMAND_CORE(st);
    return st;
  }
};

/* The same, registered NoUndo or UndoBarrier: an implementation per def. */
struct MakeQuiet : Make {
  static lbt::Struct<MakeQuiet> *defineBindings()
  {
    auto *st = new lbt::Struct<MakeQuiet>("test::MakeQuiet", sizeof(MakeQuiet));
    BIND_COMMAND_CORE(st);
    return st;
  }
};
struct MakeBarrier : Make {
  static lbt::Struct<MakeBarrier> *defineBindings()
  {
    auto *st = new lbt::Struct<MakeBarrier>("test::MakeBarrier", sizeof(MakeBarrier));
    BIND_COMMAND_CORE(st);
    return st;
  }
};

struct Makers : Setup {
  const CommandDef *make = nullptr;
  const CommandDef *quiet = nullptr;
  const CommandDef *barrier = nullptr;

  Makers()
  {
    g_make = MakeScript();
    Runtime &rt = w.rt;
    make = *addNativeCommand<Make>(rt, CommandDef("test.make"));
    quiet = *addNativeCommand<MakeQuiet>(
        rt, CommandDef("test.makeQuiet").flags(CommandFlags::NoUndo));
    barrier = *addNativeCommand<MakeBarrier>(
        rt, CommandDef("test.makeBarrier").flags(CommandFlags::UndoBarrier));
  }
  Result<PropertyBag> run(const CommandDef *def)
  {
    return ex.run(ctx, *def, def->newInputs());
  }
};

/* Counts what the Libraries report. */
struct Probe final : BlockLatch {
  int made = 0;
  void blockMade(Library &, BlockId) override
  {
    made++;
  }
};

constexpr const char *kCppMessage =
    "'test.make' makes blocks in its own exec: give it a redo slot (CreatedBlocks)";

} // namespace

/* Refused after exec, with the document as before: the sub-commands rolled back, the
 * command's own undo run, and the block it made destroyed. */
static void test_refused()
{
  for (int variant = 0; variant < 3; variant++) {
    Makers s;
    g_make.sub = variant == 1;
    g_make.ignore = variant == 2; /* an ignored error doesn't hide the block */
    const int blocks = s.w.lib.size();
    const int64_t count0 = s.w.tool.count;
    Result<PropertyBag> r = s.run(s.make);
    test_assert(r.status().code() == StatusCode::FailedPrecondition);
    test_assert(hasMsg(r.status(), kCppMessage));
    test_assert(!g_make.made.local.isNull());
    test_assert(!s.w.lib.find(g_make.made)); /* destroyed, not only deleted */
    test_assert(s.w.lib.size() == blocks && s.w.tool.count == count0);
    test_assert(named(s.w.lib, "CubeMesh") && !named(s.w.lib, "edited"));
    test_assert(s.history.size() == 0 && !s.w.rt.hasStickyError());
    test_assert(s.w.rt.blockLatch() == nullptr);
  }
}

/* Filling a MissingBlock is latched too, and the block is missing again after. */
static void test_adopt()
{
  Makers s;
  const BlockId id{ClientId::of(kCoredccClient), s.w.rt.newLocalId()};
  PlaceholderInfo info;
  info.reason = PlaceholderReason::MissingBlock;
  Result<BlockHandle> lost = s.w.lib.addPlaceholder(id, info);
  test_assert(lost.ok());
  const int blocks = s.w.lib.size();
  g_make.adopt = id;
  Result<PropertyBag> r = s.run(s.make);
  test_assert(hasMsg(r.status(), kCppMessage) && g_make.made == id);
  const Datablock *b = s.w.lib.get(s.w.lib.find(id));
  test_assert(b && b->state() == BlockState::Placeholder &&
              b->placeholderReason() == PlaceholderReason::MissingBlock);
  test_assert(s.w.lib.size() == blocks && !s.w.rt.hasStickyError());
}

/* Nothing of the run is ever redone: no history, a NoUndo or an UndoBarrier command. */
static void test_exempt()
{
  Makers s;
  int blocks = s.w.lib.size();
  test_assert(s.run(s.quiet).ok() && s.w.lib.size() == blocks + 1);
  test_assert(s.run(s.barrier).ok() && s.w.lib.size() == blocks + 2);

  CommandExecutor alone(&s.w.rt, nullptr);
  Context ctx = s.w.context();
  ctx.setExecutor(&alone);
  blocks = s.w.lib.size();
  test_assert(alone.run(ctx, *s.make, s.make->newInputs()).ok());
  test_assert(s.w.lib.size() == blocks + 1 && s.w.lib.find(g_make.made));
}

/* A block made by a sub-command with a redo slot is that sub-command's; a CreatedBlocks
 * redo makes nothing new. */
static void test_not_charged()
{
  Makers s;
  const CommandDef *parent = addBodyCommand(s.w.rt, "test.bodyRedo", true);
  const CommandDef *createMesh = s.w.rt.ext<CommandRegistry>().find("test.createMesh");
  g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *createMesh); };
  PropertyBag in = parent->newInputs();
  test_assert(in.set("body", PropValue::ofInt(0)).ok());
  const int blocks = s.w.lib.size();
  test_assert(s.ex.run(s.ctx, *parent, std::move(in)).ok());
  test_assert(s.w.lib.size() == blocks + 1);
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.redo(s.ctx).ok());

  Probe probe;
  s.w.rt.setBlockLatch(&probe);
  Result<BlockHandle> h =
      s.w.lib.create(kMeshType, "probed", litestl::alloc::New<Mesh>("Mesh"));
  test_assert(h.ok() && probe.made == 1);
  CreatedBlocks created;
  created.add(s.w.lib, *h);
  created.undo(s.w.lib);
  test_assert(created.redo(s.w.lib).ok());
  test_assert(probe.made == 1 && s.w.lib.get(*h)->state() == BlockState::Live);
  s.w.rt.setBlockLatch(nullptr);
  created.discard(s.w.lib);
}

int main()
{
  test_refused();
  test_adopt();
  test_exempt();
  test_not_charged();
  return test_end();
}
