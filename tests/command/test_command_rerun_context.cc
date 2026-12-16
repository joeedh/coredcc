/* A re-run command (one without a redo slot) is redone by running its exec again: in the
 * scene it first ran in, and with a warning when what it read from the context differs
 * from its first run (docs/plans/2026-12-02-rerun-determinism.md §4.2-§4.4, stage C2). */
#include "command_fixture.h"

#include <string>
#include <vector>

test_init;

namespace {

/* The scene each exec of a body saw, in order. */
std::vector<BlockHandle> g_scenes;
/* Whether body 0 runs test.leaf as a sub-command: a branch the context doesn't show. */
bool g_branch = false;

constexpr const char *kDrift = "ran in a changed context";

/* Folds runs with the same `key`; reads tool.strength, or tool.free when `which` is 1:
 * what it reads depends on its inputs. No redo slot. */
struct FoldRead {
  int64_t key = 0;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    key = inputInt(ctx, "key");
    return getValue(ctx, inputInt(ctx, "which") ? "tool.free" : "tool.strength").status();
  }
  void undo(Context &)
  {
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  uint64_t foldKey() const
  {
    return uint64_t(key);
  }
  bool foldFrom(Command next)
  {
    return next.as<FoldRead>() != nullptr;
  }
  static lbt::Struct<FoldRead> *defineBindings()
  {
    auto *st = new lbt::Struct<FoldRead>("test::FoldRead", sizeof(FoldRead));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, foldKey, MARGS());
    BIND_STRUCT_METHOD(st, foldFrom, MARGS("next"));
    return st;
  }
};

struct Drift : Setup {
  const CommandDef *body = nullptr;
  const CommandDef *bodyRedo = nullptr;
  const CommandDef *leaf = nullptr;
  const CommandDef *capSub = nullptr;
  const CommandDef *lastSub = nullptr;
  const CommandDef *capMode = nullptr;
  const CommandDef *foldRead = nullptr;
  std::vector<std::string> warned;
  BlockHandle sceneA, sceneB;

  Drift()
  {
    Runtime &rt = w.rt;
    body = addBodyCommand(rt, "test.body", false);
    bodyRedo = addBodyCommand(rt, "test.bodyRedo", true);
    /* Body 3 does nothing: the leaves below run it. */
    auto leafDef = [](const char *id) {
      return std::move(CommandDef(id).input(
          PropertyDef::intProp("body").defaultValue(PropValue::ofInt(3))));
    };
    leaf = *addNativeCommand<Body>(rt, leafDef("test.leaf"));
    capSub = *addNativeCommand<Body>(
        rt,
        std::move(leafDef("test.capSub")
                      .input(PropertyDef::pointerProp("x", kObject)
                                 .access(PropAccess::Optional)
                                 .fromContext("objects.active"))));
    lastSub = *addNativeCommand<Body>(
        rt,
        std::move(
            leafDef("test.lastSub")
                .input(PropertyDef::intProp("n").defaultValue(PropValue::ofInt(0)))));
    /* A block member: no .active step, no runtime owner, only the capture. */
    capMode = *addNativeCommand<Body>(
        rt,
        std::move(leafDef("test.capMode")
                      .input(PropertyDef::enumProp("x")
                                 .item("OBJECT", 0)
                                 .item("EDIT", 1)
                                 .fromContext("objects[\"Cube\"].mode"))));
    foldRead = *addNativeCommand<FoldRead>(rt,
                                           CommandDef("test.foldRead")
                                               .input(PropertyDef::intProp("key"))
                                               .input(PropertyDef::intProp("which")));
    rt.setWarningHandler([this](std::string_view m) { warned.emplace_back(m); });
    for (const char *name : {"SceneA", "SceneB"}) {
      Result<BlockHandle> h =
          w.lib.create(kMeshType, name, litestl::alloc::New<Mesh>("Mesh"));
      test_assert(h.ok());
      (sceneA ? sceneB : sceneA) = *h;
    }
    g_scenes.clear();
    g_branch = false;
  }
  ~Drift()
  {
    w.rt.setWarningHandler({});
  }
  Status run(const CommandDef *def, int64_t i)
  {
    PropertyBag in = def->newInputs();
    test_assert(in.set("body", PropValue::ofInt(i)).ok());
    return ex.run(ctx, *def, std::move(in)).status();
  }
  bool noticed() const
  {
    return std::string(history.lastNotice()).find(kDrift) != std::string::npos;
  }
  /* Undoes, applies `change`, redoes; whether the redo warned, in the notice and
   * through Runtime::warn. Both or neither, else the test fails. */
  bool cycle(const std::function<void()> &change)
  {
    test_assert(ex.undo(ctx).ok());
    change();
    const size_t before = warned.size();
    const Status r = ex.redo(ctx);
    test_assert(r.ok());
    const bool logged = warned.size() > before;
    test_assert(logged == noticed());
    if (logged) {
      test_assert(warned.back().find("redo of '") == 0);
    }
    return noticed();
  }
};

} // namespace

/* A redo runs in the scene the record started in, and puts the outer scene back. A
 * listener called during the exec sees the locked scene; each switch moves the epoch. */
static void test_scene_switch()
{
  Drift s;
  BlockHandle heard;
  ScopedConnection listen = s.w.rt.ext<ChangeBus>().addListener(
      [&](const OwnerKey *) { heard = s.ctx.scene(); });
  g_bodies[0] = [](Context &ctx) {
    g_scenes.push_back(ctx.scene());
    setCount(ctx, 7); /* notifies */
    return Status();
  };
  s.ctx.setScene(s.sceneA);
  test_assert(s.run(s.body, 0).ok());
  test_assert(s.ex.undo(s.ctx).ok());
  s.ctx.setScene(s.sceneB);
  const uint64_t epoch = s.w.rt.ext<ChangeBus>().epoch();
  heard = BlockHandle();
  test_assert(s.ex.redo(s.ctx).ok());
  test_assert(g_scenes.size() == 2 && g_scenes[1] == s.sceneA);
  test_assert(heard == s.sceneA);
  test_assert(s.ctx.scene() == s.sceneB);
  test_assert(s.w.rt.ext<ChangeBus>().epoch() >= epoch + 2);

  /* Without an executor the history calls exec itself; the scene is locked the same. */
  test_assert(s.ex.undo(s.ctx).ok());
  Context bare = s.w.context();
  bare.setScene(s.sceneB);
  test_assert(s.history.redo(bare).ok());
  test_assert(g_scenes.size() == 3 && g_scenes[2] == s.sceneA);
  test_assert(bare.scene() == s.sceneB);

  /* A record that ran with no scene re-runs with none, in its own document only. */
  Drift t;
  g_bodies[0] = [](Context &ctx) {
    g_scenes.push_back(ctx.scene());
    return Status();
  };
  test_assert(t.run(t.body, 0).ok());
  test_assert(t.ex.undo(t.ctx).ok());
  t.ctx.setScene(t.sceneB);
  Library other(&t.w.rt);
  Context elsewhere(&t.w.rt, &other, t.w.rt.ext<ApiRegistry>().runtimeOwner("scene"));
  const Status refused = t.ex.redo(elsewhere);
  test_assert(refused.code() == StatusCode::FailedPrecondition &&
              hasMsg(refused, "in another document") && g_scenes.size() == 1 &&
              t.history.canRedo());
  test_assert(t.ex.redo(t.ctx).ok());
  test_assert(g_scenes.back() == BlockHandle() && t.ctx.scene() == t.sceneB);
}

/* An exec's own setScene stands, also when it goes away and back (A, B, A). */
static void test_exec_sets_scene()
{
  Drift s;
  static BlockHandle s_to;
  static BlockHandle s_via;
  const std::function<Status(Context &)> go = [](Context &ctx) {
    if (s_via) {
      ctx.setScene(s_via);
    }
    ctx.setScene(s_to);
    return Status();
  };
  g_bodies[0] = go;
  s_to = s.sceneB;
  s_via = BlockHandle();
  s.ctx.setScene(s.sceneA);
  test_assert(s.run(s.body, 0).ok() && s.ctx.scene() == s.sceneB);
  test_assert(s.ex.undo(s.ctx).ok());
  s.ctx.setScene(s.sceneB);
  test_assert(s.ex.redo(s.ctx).ok());
  test_assert(s.ctx.scene() == s.sceneB);

  /* Locked to A, it goes to B and back to A: A stands, the outer B isn't put back. */
  Drift t;
  g_bodies[0] = go; /* Drift clears the bodies */
  s_to = t.sceneA;
  s_via = t.sceneB;
  t.ctx.setScene(t.sceneA);
  test_assert(t.run(t.body, 0).ok());
  test_assert(t.ex.undo(t.ctx).ok());
  t.ctx.setScene(t.sceneB);
  test_assert(t.ex.redo(t.ctx).ok());
  test_assert(t.ctx.scene() == t.sceneA);
}

/* The redo preflight checks the scene: another document's context or none is refused
 * and keeps the redo side; another state is refused; a scene gone from its library is
 * HistoryLost, which drops the redo side. Nothing runs. */
static void test_scene_checks()
{
  Drift s;
  int execs = 0;
  g_bodies[0] = [&execs](Context &) {
    execs++;
    return Status();
  };
  s.ctx.setScene(s.sceneA);
  test_assert(s.run(s.body, 0).ok());
  test_assert(s.ex.undo(s.ctx).ok());

  Library other(&s.w.rt);
  Context elsewhere(&s.w.rt, &other, s.w.rt.ext<ApiRegistry>().runtimeOwner("scene"));
  Status r = s.ex.redo(elsewhere);
  test_assert(r.code() == StatusCode::FailedPrecondition);
  test_assert(hasMsg(r, "in another document"));
  Context none(&s.w.rt, nullptr, s.w.rt.ext<ApiRegistry>().runtimeOwner("scene"));
  test_assert(s.ex.redo(none).code() == StatusCode::FailedPrecondition);
  test_assert(s.history.canRedo() && execs == 1);

  test_assert(s.w.lib.markDeleted(s.sceneA).ok());
  r = s.ex.redo(s.ctx);
  test_assert(r.code() == StatusCode::FailedPrecondition);
  test_assert(hasMsg(r, "was live then, and is deleted now"));
  test_assert(s.history.canRedo() && execs == 1);

  test_assert(s.w.lib.destroyFromHistory(s.sceneA).ok());
  test_assert(s.ex.redo(s.ctx).ok()); /* HistoryLost: dropped, with a notice */
  test_assert(!s.history.canRedo() && execs == 1);
  test_assert(std::string(s.history.lastNotice()).find("the scene it ran in is gone") !=
              std::string::npos);
}

/* An unchanged context doesn't warn; each kind of context read that changed does, and
 * the redo proceeds in the new context. */
static void test_drift_kinds()
{
  struct Case {
    const char *what;
    std::function<Status(Context &)> exec;
    std::function<void(Drift &)> change;
  };
  const Case cases[] = {
      {"a runtime owner's member",
       [](Context &ctx) {
         g_scenes.push_back(BlockHandle());
         return getValue(ctx, "tool.strength").status();
       },
       [](Drift &s) { s.w.tool.strength = 0.75; }},
      {"an .active step",
       [](Context &ctx) {
         resolve(ctx, "objects.active").status().ignore();
         return Status();
       },
       [](Drift &s) { s.w.scene.active = 1; }},
      {"no active item any more",
       [](Context &ctx) {
         resolve(ctx, "objects.active").status().ignore();
         return Status();
       },
       [](Drift &s) { s.w.scene.active = -1; }},
      {"a dynamic def",
       [](Context &ctx) { return getMeta(ctx, "tool.pick").status(); },
       [](Drift &s) { s.w.tool.count = 9; }},
      {"a sub-command's fromContext capture",
       [](Context &ctx) {
         const CommandDef &sub =
             *ctx.runtime().ext<CommandRegistry>().find("test.capSub");
         return runSubOf(ctx, sub);
       },
       [](Drift &s) { s.w.scene.active = 1; }},
      {"a sub-command's capture of a block member",
       [](Context &ctx) {
         const CommandDef &sub =
             *ctx.runtime().ext<CommandRegistry>().find("test.capMode");
         return runSubOf(ctx, sub);
       },
       [](Drift &s) { s.w.object(0).mode = 1; }},
      {"what a sub-command read",
       [](Context &ctx) {
         const CommandDef &sub = *ctx.runtime().ext<CommandRegistry>().find("test.body");
         return runSubOf(ctx, sub, 1);
       },
       [](Drift &s) { s.w.tool.strength = 0.75; }},
      {"a LastUsed value given to a sub-command",
       [](Context &ctx) {
         const CommandDef &sub =
             *ctx.runtime().ext<CommandRegistry>().find("test.lastSub");
         PropertyBag in = sub.newInputs();
         ctx.runtime().ext<LastUsedStore>().apply(sub, in);
         return ctx.executor()->runSub(ctx, sub, std::move(in)).status();
       },
       [](Drift &s) {
         test_assert(
             s.w.rt.ext<LastUsedStore>().set(*s.lastSub, "n", PropValue::ofInt(5)).ok());
       }},
      {"a branch that runs another sub-command",
       [](Context &ctx) {
         if (g_branch) {
           const CommandDef &sub =
               *ctx.runtime().ext<CommandRegistry>().find("test.leaf");
           return runSubOf(ctx, sub);
         }
         return Status();
       },
       [](Drift &) { g_branch = true; }},
  };
  for (const Case &c : cases) {
    fprintf(stderr, "case: %s\n", c.what);
    Drift s;
    g_bodies[0] = c.exec;
    g_bodies[1] = [](Context &ctx) { return getValue(ctx, "tool.strength").status(); };
    test_assert(s.run(s.body, 0).ok());
    test_assert(!s.cycle([] {})); /* the same context */
    test_assert(s.cycle([&] { c.change(s); }));
    test_assert(s.history.canUndo()); /* it was redone: applied */
  }
}

/* Each redo compares with the first run, not with the redo before. */
static void test_second_redo()
{
  Drift s;
  g_bodies[0] = [](Context &ctx) { return getValue(ctx, "tool.strength").status(); };
  test_assert(s.run(s.body, 0).ok());
  test_assert(s.cycle([&] { s.w.tool.strength = 0.75; }));
  test_assert(s.cycle([] {})); /* still not what the first run read */
  test_assert(!s.cycle([&] { s.w.tool.strength = 0.5; }));
}

/* A re-run sub-command under a parent with a no-op redo slot is redone by its own redo,
 * against its own first run, and its warning reaches the history. */
static void test_sub_under_redo_parent()
{
  Drift s;
  g_bodies[0] = [&s](Context &ctx) { return runSubOf(ctx, *s.body, 1); };
  g_bodies[1] = [](Context &ctx) { return getValue(ctx, "tool.strength").status(); };
  test_assert(s.run(s.bodyRedo, 0).ok());
  test_assert(!s.cycle([] {}));
  test_assert(s.cycle([&] { s.w.tool.strength = 0.75; }));
  test_assert(hasMsg(Status::error(StatusCode::Internal, s.history.lastNotice().data()),
                     "redo of 'test.body'"));
}

/* D5's roll-forward re-runs a sub-command: its warning reaches the notice; and when its
 * scene can't be put back, the roll-forward fails, loudly. */
static void test_roll_forward()
{
  {
    Drift s;
    g_bodies[0] = [&s](Context &ctx) {
      CDCC_TRY(runSubOf(ctx, *s.add)); /* undone last, and its undo fails */
      return runSubOf(ctx, *s.body, 1);
    };
    g_bodies[1] = [](Context &ctx) { return getValue(ctx, "tool.strength").status(); };
    test_assert(s.run(s.bodyRedo, 0).ok());
    s.w.tool.strength = 0.75;
    g_failUndo = true;
    const Status u = s.ex.undo(s.ctx);
    g_failUndo = false;
    test_assert(!u.ok());
    test_assert(s.noticed() && s.warned.size() == 1);
    test_assert(hasMsg(Status::error(StatusCode::Internal, s.history.lastNotice().data()),
                       "redo of 'test.body'"));
  }
  {
    Drift s;
    g_bodies[0] = [&s](Context &ctx) {
      CDCC_TRY(runSubOf(ctx, *s.add));
      return runSubOf(ctx, *s.body, 1);
    };
    s.ctx.setScene(s.sceneA);
    test_assert(s.run(s.bodyRedo, 0).ok());
    test_assert(s.w.lib.markDeleted(s.sceneA).ok());
    g_failUndo = true;
    const Status u = s.ex.undo(s.ctx);
    g_failUndo = false;
    test_assert(hasMsg(u, "the scene it ran in was live then"));
  }
}

/* rerunHead runs the new record in the head's scene. When the new run fails, the old
 * run is redone: its warning is added to the error, and doesn't linger. */
static void test_rerun_head()
{
  Drift s;
  g_bodies[0] = [](Context &ctx) {
    g_scenes.push_back(ctx.scene());
    return getValue(ctx, "tool.strength").status();
  };
  g_bodies[1] = [](Context &) {
    return Status::error(StatusCode::InvalidArgument, "body 1 fails");
  };
  s.ctx.setScene(s.sceneA);
  test_assert(s.run(s.body, 0).ok());
  s.ctx.setScene(s.sceneB);
  PropertyBag again = s.body->newInputs();
  test_assert(again.set("body", PropValue::ofInt(0)).ok());
  test_assert(s.ex.rerunHead(s.ctx, std::move(again)).ok());
  test_assert(g_scenes.size() == 2 && g_scenes[1] == s.sceneA);
  test_assert(s.ctx.scene() == s.sceneB);

  s.w.tool.strength = 0.75;
  PropertyBag failing = s.body->newInputs();
  test_assert(failing.set("body", PropValue::ofInt(1)).ok());
  const Status r = s.ex.rerunHead(s.ctx, std::move(failing));
  test_assert(hasMsg(r, "body 1 fails") && hasMsg(r, kDrift));
  test_assert(s.history.canUndo() && s.warned.size() == 1);
  /* Nothing is left on the record for a later undo to report. */
  test_assert(s.ex.undo(s.ctx).ok() && !s.noticed());

  /* A head whose scene can't be put back isn't re-run, and stays applied. */
  s.ctx.setScene(s.sceneA);
  test_assert(s.run(s.body, 0).ok());
  s.ctx.setScene(s.sceneB);
  test_assert(s.w.lib.markDeleted(s.sceneA).ok());
  PropertyBag blocked = s.body->newInputs();
  test_assert(blocked.set("body", PropValue::ofInt(0)).ok());
  const size_t execs = g_scenes.size();
  test_assert(hasMsg(s.ex.rerunHead(s.ctx, std::move(blocked)),
                     "rerunHead: 'test.body': the scene it ran in"));
  test_assert(g_scenes.size() == execs && s.history.canUndo());

  /* A recapture reads the context as it is now: the run goes in the Context's scene,
   * and the head's scene needn't be there. */
  Drift t;
  g_bodies[3] = [](Context &ctx) {
    g_scenes.push_back(ctx.scene());
    return Status();
  };
  t.ctx.setScene(t.sceneA);
  test_assert(t.ex.run(t.ctx, *t.capSub, t.capSub->newInputs()).ok());
  t.ctx.setScene(t.sceneB);
  test_assert(t.w.lib.markDeleted(t.sceneA).ok());
  test_assert(t.ex.rerunHead(t.ctx, t.capSub->newInputs(), {"x"}).ok());
  test_assert(g_scenes.back() == t.sceneB && t.ctx.scene() == t.sceneB);
}

/* Listeners called during the exec read what they like: a listener added between the
 * run and the redo doesn't make it warn. */
static void test_listener_reads()
{
  Drift s;
  g_bodies[0] = [](Context &ctx) {
    return setValue(ctx, "tool.free", PropValue::ofFloat(2));
  };
  test_assert(s.run(s.body, 0).ok());
  int heard = 0;
  ScopedConnection listen = s.w.rt.ext<ChangeBus>().addListener([&](const OwnerKey *) {
    heard++;
    getValue(s.ctx, "tool.count").status().ignore();
    s.w.rt.ext<ChangeBus>().flush();
  });
  test_assert(!s.cycle([] {}));
  test_assert(heard > 0);
}

/* A folded head re-runs with the last run's inputs from the state before the first:
 * neither run's reads are the redo's, so its first redo sets those later ones compare
 * with. */
static void test_folded()
{
  Drift s;
  test_assert(s.runFold(1).ok() && s.runFold(1).ok());
  test_assert(s.history.size() == 1);
  test_assert(!s.cycle([] {}));
  test_assert(!s.cycle([] {}));
  test_assert(s.cycle([&] { s.w.tool.count = 40; }));

  /* The first run read tool.strength, the folded one tool.free, which the redo reads. */
  Drift t;
  auto runFoldRead = [&t](int64_t which) {
    PropertyBag in = t.foldRead->newInputs();
    test_assert(in.set("key", PropValue::ofInt(1)).ok());
    test_assert(in.set("which", PropValue::ofInt(which)).ok());
    return t.ex.run(t.ctx, *t.foldRead, std::move(in)).status();
  };
  test_assert(runFoldRead(0).ok() && runFoldRead(1).ok());
  test_assert(t.history.size() == 1);
  test_assert(!t.cycle([] {}));
  test_assert(!t.cycle([&] { t.w.tool.strength = 0.75; }));
  test_assert(t.cycle([&] { t.w.tool.free = 3; }));
}

int main()
{
  test_scene_switch();
  test_exec_sets_scene();
  test_scene_checks();
  test_drift_kinds();
  test_second_redo();
  test_sub_under_redo_parent();
  test_roll_forward();
  test_rerun_head();
  test_listener_reads();
  test_folded();
  return test_end();
}
