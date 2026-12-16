/* The re-run rule of runSub: under a command without a redo slot, which redo runs again,
 * only commands without one, or RerunSafe ones, may run (ubertopo plan
 * 2026-11-30-datapath-undo §3.2.7). */
#include "command_fixture.h"

#include "coredcc/command/block_edits.h"

#include <cstring>
#include <vector>

test_init;

/* Body parents: `plain` has no redo slot, `withRedo` has one, `safe` has one and is
 * RerunSafe, `quiet` has none and is NoUndo. */
struct Parents : Setup {
  const CommandDef *plain = nullptr;
  const CommandDef *withRedo = nullptr;
  const CommandDef *safe = nullptr;
  const CommandDef *quiet = nullptr;
  const CommandDef *createMesh = nullptr;

  Parents()
  {
    Runtime &rt = w.rt;
    plain = addBodyCommand(rt, "test.body", false);
    withRedo = addBodyCommand(rt, "test.bodyRedo", true);
    safe = addBodyCommand(rt, "test.bodySafe", true, CommandFlags::RerunSafe);
    quiet = addBodyCommand(rt, "test.bodyQuiet", false, CommandFlags::NoUndo);
    createMesh = rt.ext<CommandRegistry>().find("test.createMesh");
  }
  Result<PropertyBag> run(const CommandDef *def, int64_t body)
  {
    PropertyBag in = def->newInputs();
    test_assert(in.set("body", PropValue::ofInt(body)).ok());
    return ex.run(ctx, *def, std::move(in));
  }
};

/* A sub-command with a redo slot that isn't RerunSafe, under a parent or a grandparent
 * without one: refused before it runs, naming both, with nothing left behind. */
static void test_refused()
{
  Parents s;
  const int blocks = s.w.lib.size();
  g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *s.createMesh); };
  Result<PropertyBag> r = s.run(s.plain, 0);
  test_assert(r.status().code() == StatusCode::FailedPrecondition);
  test_assert(
      hasMsg(r.status(), "runSub(test.createMesh): 'test.body' has no redo slot"));
  test_assert(hasMsg(r.status(), "isn't RerunSafe"));
  test_assert(s.history.size() == 0 && s.w.lib.size() == blocks &&
              !s.w.rt.hasStickyError());

  /* Under a RerunSafe parent that is under one without redo: the grandparent counts. */
  g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *s.safe, 1); };
  g_bodies[1] = [&](Context &ctx) { return runSubOf(ctx, *s.createMesh); };
  r = s.run(s.plain, 0);
  test_assert(r.status().code() == StatusCode::FailedPrecondition &&
              hasMsg(r.status(), "'test.body' has no redo slot"));
  test_assert(s.history.size() == 0 && s.w.lib.size() == blocks);
  /* With redo all the way up, the same tree runs. */
  test_assert(s.run(s.withRedo, 0).ok() && s.w.lib.size() == blocks + 1);
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.redo(s.ctx).ok());
}

/* What may run under a parent without redo, and what anything may run under one with it.
 */
static void test_allowed()
{
  Parents s;
  /* A re-run command (test.add has no redo slot). */
  g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *s.add); };
  test_assert(s.run(s.plain, 0).ok() && s.w.tool.count == 5);
  /* A RerunSafe one: core.property.set. */
  g_bodies[0] = [](Context &ctx) {
    return setValueUndo(ctx, "tool.strength", PropValue::ofFloat(0.25));
  };
  test_assert(s.run(s.plain, 0).ok() && s.w.tool.strength == 0.25);
  test_assert(s.history.head()->subCount() == 1);
  /* Anything under a parent with redo, or one that nothing can redo: a NoUndo parent, or
   * an executor without a history. */
  const int blocks = s.w.lib.size();
  g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *s.createMesh); };
  test_assert(s.run(s.withRedo, 0).ok() && s.w.lib.size() == blocks + 1);
  test_assert(s.run(s.quiet, 0).ok() && s.w.lib.size() == blocks + 2);
  CommandExecutor none(&s.w.rt, nullptr);
  Context other = s.w.context();
  other.setExecutor(&none);
  PropertyBag in = s.plain->newInputs();
  test_assert(in.set("body", PropValue::ofInt(0)).ok());
  test_assert(none.run(other, *s.plain, std::move(in)).ok() &&
              s.w.lib.size() == blocks + 3);
  /* But a NoUndo command run as a sub-command doesn't exempt what is under it. */
  g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *s.quiet, 1); };
  g_bodies[1] = [&](Context &ctx) { return runSubOf(ctx, *s.createMesh); };
  test_assert(s.run(s.plain, 0).status().code() == StatusCode::FailedPrecondition);
}

/* Redo of a parent without redo whose exec sets values: exec runs again, and the values
 * are the same. */
static void test_redo_sets_again()
{
  Parents s;
  g_bodies[0] = [](Context &ctx) {
    CDCC_TRY(setValueUndo(ctx, "tool.strength", PropValue::ofFloat(0.75)));
    CDCC_TRY(setValueUndo(ctx, "tool.free", PropValue::ofFloat(2)));
    return setValueUndo(ctx, "objects[0].location[1]", PropValue::ofFloat(3));
  };
  test_assert(s.run(s.plain, 0).ok() && g_bodyExecs[0] == 1);
  const auto applied = [&] {
    return s.w.tool.strength == 0.75 && s.w.tool.free == 2 &&
           s.w.object(0).location[1] == 3;
  };
  const auto unapplied = [&] {
    return s.w.tool.strength == 0.5 && s.w.tool.free == 0 &&
           s.w.object(0).location[1] == 0;
  };
  test_assert(applied() && s.history.head()->subCount() == 3);
  for (int i = 0; i < 2; i++) {
    test_assert(s.ex.undo(s.ctx).ok() && unapplied());
    test_assert(s.ex.redo(s.ctx).ok() && applied() && g_bodyExecs[0] == 2 + i);
    test_assert(s.history.at(0).subCount() == 3);
  }
  test_assert(s.history.validate().ok() && !s.w.rt.hasStickyError());
}

/* The rule holds when redo runs exec again too: a redo that now takes another branch is
 * refused, and fails as a redo does. */
static void test_checked_on_redo()
{
  Parents s;
  bool make = false;
  g_bodies[0] = [&](Context &ctx) {
    return make ? runSubOf(ctx, *s.createMesh) : runSubOf(ctx, *s.add);
  };
  test_assert(s.run(s.plain, 0).ok() && s.w.tool.count == 5);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
  make = true;
  const int blocks = s.w.lib.size();
  const Status r = s.ex.redo(s.ctx);
  test_assert(r.code() == StatusCode::FailedPrecondition && hasMsg(r, "isn't RerunSafe"));
  test_assert(s.w.lib.size() == blocks && s.w.tool.count == 4 && s.history.canRedo());
  /* Rolled back and kept, with the sub-command it had: once exec takes the allowed branch
   * again, redo passes. */
  test_assert(s.history.at(0).subCount() == 1);
  make = false;
  test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.count == 5);
}

/* Script hosts give the flag through commandDefFlags; it is in the bound enum. */
static void test_flag()
{
  Parents s;
  test_assert(s.safe->has(CommandFlags::RerunSafe) &&
              !s.plain->has(CommandFlags::RerunSafe));
  const CommandDef *set = s.w.rt.ext<CommandRegistry>().find(kSetPropertyCommand);
  test_assert(!set); /* registered at the first setValueUndo */
  test_assert(setValueUndo(s.ctx, "tool.free", PropValue::ofFloat(1)).ok());
  set = s.w.rt.ext<CommandRegistry>().find(kSetPropertyCommand);
  test_assert(set && set->has(CommandFlags::RerunSafe));
}

PropValue pointerTo(BlockId id)
{
  StableRef r;
  r.owner = OwnerKey::ofBlock(id);
  return PropValue::ofPointer(r);
}

/* A re-run keeps its old sub-commands' pins until its exec is done (rerun plan §11, G2).
 * The mesh is garbage that only a weak row points at. When the parent first runs, an
 * undone delete holds it, which the run then drops; after that only the parent's
 * unlinkRef holds it. A purge in the exec must spare it on every redo, as it did then, or
 * the next undo brings back a row to nothing. */
static void test_rerun_keeps_old_pins()
{
  Parents s;
  Library &lib = s.w.lib;
  std::vector<BlockHandle> all;
  lib.forEach([&](BlockHandle h, const Datablock &) { all.push_back(h); });
  for (BlockHandle h : all) {
    lib.setFlag(h, BlockFlags::FakeUser, true);
  }
  Result<BlockHandle> m =
      lib.create(kMeshType, "Loose", litestl::alloc::New<Mesh>("Mesh"));
  test_assert(m.ok());
  const BlockId mesh = lib.get(*m)->id();
  PlaceholderInfo info;
  info.typeName = "gone.Widget";
  info.name = "ph";
  RefCell weak(RefKind::Weak);
  weak.target = mesh;
  info.payload.refs.append(RefCell(RefKind::Weak));
  info.payload.refs.append(weak);
  Result<BlockHandle> ph =
      lib.addPlaceholder(BlockId{ClientId::of("gone"), s.w.rt.newLocalId()}, info);
  test_assert(ph.ok());
  const BlockId owner = lib.get(*ph)->id();
  const auto row = [&]() {
    return lib.get(lib.find(owner))->placeholderData().refs[1].target;
  };

  const CommandRegistry &reg = s.w.rt.ext<CommandRegistry>();
  const CommandDef *del = reg.find(kDeleteBlockCommand);
  const CommandDef *purge = reg.find(kPurgeBlockCommand);
  const CommandDef *unlink = reg.find(kUnlinkBlockRefCommand);
  PropertyBag in = del->newInputs();
  test_assert(in.set("block", pointerTo(mesh)).ok());
  test_assert(s.ex.run(s.ctx, *del, std::move(in)).ok() && s.ex.undo(s.ctx).ok());
  test_assert(lib.find(mesh) && s.history.canRedo());

  int64_t purged = -1;
  g_bodies[0] = [&](Context &ctx) {
    Result<PropertyBag> p = ctx.executor()->runSub(ctx, *purge, purge->newInputs());
    CDCC_TRY(p.status());
    purged = p->get("count")->asInt();
    PropertyBag u = unlink->newInputs();
    CDCC_TRY(u.set("block", pointerTo(owner)));
    CDCC_TRY(u.set("index", PropValue::ofInt(1)));
    return ctx.executor()->runSub(ctx, *unlink, std::move(u)).status();
  };
  test_assert(s.run(s.plain, 0).ok());
  test_assert(purged == 0 && lib.find(mesh) && row().isNull() && s.history.size() == 1);
  for (int i = 0; i < 2; i++) {
    test_assert(s.ex.undo(s.ctx).ok() && row() == mesh && lib.find(mesh));
    purged = -1;
    const Status r = s.ex.redo(s.ctx);
    if (!r.ok() || purged != 0 || !lib.find(mesh)) {
      fprintf(stderr,
              "redo %d: %s, purged %d, mesh %s\n",
              i,
              r.message(),
              int(purged),
              lib.find(mesh) ? "kept" : "gone");
    }
    test_assert(r.ok() && purged == 0 && lib.find(mesh) && row().isNull());
  }
  test_assert(s.ex.undo(s.ctx).ok() && row() == mesh && lib.find(mesh));
  test_assert(s.history.lastNotice().empty() && !s.w.rt.hasStickyError());
  /* Once the history lets go, the mesh is garbage again. */
  s.history.clear();
  Result<int> n = lib.collect();
  test_assert(n.ok() && *n == 1 && !lib.find(mesh));
}

/* RerunSafe, with a discard that fails. */
int g_failDiscards = 0;
struct FailDiscard {
  Runtime *rt = nullptr;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    rt = &ctx.runtime();
    return Status();
  }
  void undo(Context &)
  {
  }
  Status redo(Context &)
  {
    return Status();
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
    if (rt && g_failDiscards-- > 0) {
      rt->setStickyError(Status::error(StatusCode::Internal, "journal locked"));
    }
  }
  static lbt::Struct<FailDiscard> *defineBindings()
  {
    auto *st = new lbt::Struct<FailDiscard>("test::FailDiscard", sizeof(FailDiscard));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

/* A re-run discards its old sub-commands after its exec, when the redo has taken effect:
 * an error from a discard is a warning, not a failed redo. */
static void test_discard_error_warns()
{
  Parents s;
  Result<const CommandDef *> def = addNativeCommand<FailDiscard>(
      s.w.rt, CommandDef("test.failDiscard").flags(CommandFlags::RerunSafe));
  test_assert(def.ok());
  std::vector<std::string> warned;
  s.w.rt.setWarningHandler([&](std::string_view m) { warned.emplace_back(m); });
  g_bodies[0] = [&](Context &ctx) {
    CDCC_TRY(runSubOf(ctx, **def));
    return runSubOf(ctx, *s.add);
  };
  test_assert(s.run(s.plain, 0).ok() && s.w.tool.count == 5);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == 4);
  g_failDiscards = 1;
  const Status r = s.ex.redo(s.ctx);
  test_assert(r.ok() && s.w.tool.count == 5 && !s.history.canRedo());
  test_assert(!s.w.rt.hasStickyError() && warned.size() == 1 &&
              warned[0].find("discarding the sub-commands of its previous run failed: "
                             "journal locked") != std::string::npos);
  test_assert(s.history.lastNotice().find("journal locked") != std::string_view::npos);
  s.w.rt.setWarningHandler({});
  g_failDiscards = 0;
}

int main()
{
  test_refused();
  test_allowed();
  test_redo_sets_again();
  test_checked_on_redo();
  test_flag();
  test_rerun_keeps_old_pins();
  test_discard_error_warns();
  return test_end();
}
