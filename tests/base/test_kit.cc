#include "coredcc/base/kit.h"
#include "coredcc/base/runtime.h"

#include "litestl/tests/test_util.h"

#include <cstring>
#include <string>

test_init;

using namespace coredcc;

static bool has(const Status &s, StatusCode code, const char *text)
{
  return s.code() == code && strstr(s.message(), text) != nullptr;
}

static KitDef simple(const char *id, int *runs = nullptr)
{
  KitDef def(id);
  def.registerFn([runs](Runtime &) {
    if (runs) {
      (*runs)++;
    }
    return Status();
  });
  return def;
}

static void test_core()
{
  Runtime rt;
  KitRegistry &kits = rt.kits();
  test_assert(kits.size() == 1);
  const Kit *core = kits.core();
  test_assert(core == kits.find("core") && core == &kits.at(0));
  test_assert(core->state() == KitState::Loaded && core->def().versionNumber() == 1);
  test_assert(kits.current() == nullptr && kits.scopeDepth() == 0);
  test_assert(rt.validateAll().ok());
}

static void test_check_def()
{
  Runtime rt;
  KitRegistry &kits = rt.kits();
  for (const char *bad : {"", "A", "a..b", "a.", ".a", "1a", "a.1b", "a-b", "a b", "aB"})
  {
    test_assert(has(kits.checkDef(KitDef(bad)), StatusCode::InvalidArgument, "is not"));
  }
  for (const char *good : {"a", "a1", "a_b.c2", "sculpt.forgedcc", "corelib", "a.core"}) {
    test_assert(kits.checkDef(KitDef(good)).ok());
  }
  test_assert(
      has(kits.checkDef(KitDef("core")), StatusCode::InvalidArgument, "coredcc's"));
  test_assert(
      has(kits.checkDef(KitDef("core.x")), StatusCode::InvalidArgument, "coredcc's"));

  KitDef zero("a");
  zero.version(0);
  test_assert(has(kits.checkDef(zero), StatusCode::InvalidArgument, "version"));
  KitDef self("a");
  self.dependency("a");
  test_assert(has(kits.checkDef(self), StatusCode::InvalidArgument, "itself"));
  KitDef twice("a");
  twice.dependency("b").dependency("b", 2);
  test_assert(has(kits.checkDef(twice), StatusCode::InvalidArgument, "twice"));
  KitDef badDep("a");
  badDep.dependency("B");
  test_assert(has(kits.checkDef(badDep), StatusCode::InvalidArgument, "dependency 'B'"));
  KitDef depZero("a");
  depZero.dependency("b", 0);
  test_assert(has(kits.checkDef(depZero), StatusCode::InvalidArgument, "least version"));
  KitDef badNeed("a");
  badNeed.needs("No");
  test_assert(has(kits.checkDef(badNeed), StatusCode::InvalidArgument, "host feature"));

  /* None of that touched the registry. */
  test_assert(kits.size() == 1 && kits.refusedCount() == 0);

  /* add wants a function, begin wants none. */
  Result<const Kit *> noFn = kits.add(KitDef("a"));
  test_assert(
      has(noFn.status(), StatusCode::InvalidArgument, "no registration function"));
  Result<const Kit *> withFn = kits.begin(simple("a"));
  test_assert(has(withFn.status(), StatusCode::InvalidArgument, "use add"));
  test_assert(kits.size() == 1);
}

static void test_add()
{
  Runtime rt;
  KitRegistry &kits = rt.kits();
  const Kit *seen = nullptr;
  KitState seenState = KitState::Loaded;
  KitDef def("mesh");
  def.version(3).uiName("Mesh").description("Meshes.").registerFn([&](Runtime &r) {
    seen = r.kits().current();
    seenState = seen->state();
    test_assert(r.kits().scopeDepth() == 1);
    return Status();
  });
  Result<const Kit *> added = kits.add(std::move(def));
  test_assert(added.ok());
  const Kit *mesh = *added;
  test_assert(seen == mesh && seenState == KitState::Loading);
  test_assert(mesh->state() == KitState::Loaded && mesh->error().ok());
  test_assert(mesh->def().versionNumber() == 3);
  test_assert(strcmp(mesh->def().uiNameText().c_str(), "Mesh") == 0);
  test_assert(strcmp(mesh->def().descriptionText().c_str(), "Meshes.") == 0);
  test_assert(kits.find("mesh") == mesh && kits.size() == 2 && &kits.at(1) == mesh);
  test_assert(kits.current() == nullptr && kits.scopeDepth() == 0);
  test_assert(rt.validateAll().ok());

  /* A loaded id is taken, and the second function doesn't run. */
  int runs = 0;
  Result<const Kit *> again = kits.add(simple("mesh", &runs));
  test_assert(has(again.status(), StatusCode::AlreadyExists, "loaded already"));
  test_assert(runs == 0 && kits.size() == 2);
}

static void test_dependencies()
{
  Runtime rt;
  KitRegistry &kits = rt.kits();
  int runs = 0;
  auto sculpt = [&runs](uint32_t least) {
    KitDef def = simple("sculpt", &runs);
    def.dependency("mesh", least);
    return def;
  };

  Result<const Kit *> missing = kits.add(sculpt(1));
  test_assert(
      has(missing.status(), StatusCode::FailedPrecondition, "'mesh', which is not"));
  test_assert(runs == 0 && kits.size() == 1 && kits.find("sculpt") == nullptr);
  test_assert(kits.refusedCount() == 1);
  test_assert(strcmp(kits.refusedAt(0).name.c_str(), "sculpt") == 0);
  test_assert(
      has(kits.refusedAt(0).reason, StatusCode::FailedPrecondition, "not loaded"));

  KitDef mesh = simple("mesh");
  mesh.version(2);
  test_assert(kits.add(std::move(mesh)).ok());

  /* Too old; the refusal replaces the earlier one. */
  Result<const Kit *> old = kits.add(sculpt(3));
  test_assert(has(old.status(), StatusCode::FailedPrecondition, "version 3 or later"));
  test_assert(has(old.status(), StatusCode::FailedPrecondition, "version 2 is loaded"));
  test_assert(runs == 0 && kits.refusedCount() == 1);
  test_assert(has(kits.refusedAt(0).reason, StatusCode::FailedPrecondition, "version 3"));

  /* A refused id is free, and loading it takes it off the list. */
  Result<const Kit *> ok = kits.add(sculpt(2));
  test_assert(ok.ok() && runs == 1 && kits.refusedCount() == 0);
  test_assert((*ok)->def().dependencyCount() == 1);
  test_assert((*ok)->def().dependencyAt(0).minVersion == 2);
  test_assert(rt.validateAll().ok());
}

static void test_host_features()
{
  Runtime rt;
  KitRegistry &kits = rt.kits();
  test_assert(has(kits.addHostFeature("GPU"), StatusCode::InvalidArgument, "is not"));
  int runs = 0;
  auto part = [&runs]() {
    KitDef def = simple("sculpt.forgedcc", &runs);
    def.needs("forgedcc.gpu");
    return def;
  };
  Result<const Kit *> refused = kits.add(part());
  test_assert(has(refused.status(), StatusCode::Unsupported, "'forgedcc.gpu'"));
  test_assert(runs == 0 && kits.size() == 1 && kits.refusedCount() == 1);
  test_assert(kits.refusedAt(0).reason.code() == StatusCode::Unsupported);
  /* A host goes on without the part. */
  test_assert(rt.validateAll().ok());

  test_assert(kits.addHostFeature("forgedcc.gpu").ok());
  test_assert(kits.addHostFeature("forgedcc.gpu").ok());
  test_assert(kits.hostFeatureCount() == 1 && kits.hasHostFeature("forgedcc.gpu"));
  test_assert(kits.hostFeatureAt(0) == "forgedcc.gpu");
  Result<const Kit *> ok = kits.add(part());
  test_assert(ok.ok() && runs == 1 && kits.refusedCount() == 0);
  test_assert((*ok)->def().needCount() == 1);
}

static void test_failed()
{
  Runtime rt;
  KitRegistry &kits = rt.kits();
  KitDef def("broken");
  def.registerFn([](Runtime &r) {
    r.kits().recordOwner("test.Registry", "kept");
    return Status::error(StatusCode::Internal, "half way");
  });
  Result<const Kit *> added = kits.add(std::move(def));
  test_assert(has(added.status(), StatusCode::Internal, "half way"));
  const Kit *broken = kits.find("broken");
  test_assert(broken && broken->state() == KitState::Failed);
  test_assert(has(broken->error(), StatusCode::Internal, "half way"));
  /* What it registered stays, and is still its own. */
  test_assert(kits.ownerOf("test.Registry", "kept") == broken &&
              broken->ownedCount() == 1);
  test_assert(kits.current() == nullptr && kits.refusedCount() == 0);

  test_assert(has(rt.validateAll(), StatusCode::FailedPrecondition, "'broken' failed"));
  test_assert(has(rt.validateAll(), StatusCode::FailedPrecondition, "half way"));

  /* Final: the id stays taken, and a kit that depends on it is refused. */
  int runs = 0;
  Result<const Kit *> again = kits.add(simple("broken", &runs));
  test_assert(has(again.status(), StatusCode::AlreadyExists, "failed to load earlier"));
  KitDef user = simple("user", &runs);
  user.dependency("broken");
  Result<const Kit *> dependent = kits.add(std::move(user));
  test_assert(has(dependent.status(), StatusCode::FailedPrecondition, "failed to load"));
  test_assert(runs == 0 && kits.refusedCount() == 1);
}

static void test_no_nested_load()
{
  Runtime rt;
  KitRegistry &kits = rt.kits();
  int innerRuns = 0;
  Status inner;
  KitDef outer("outer");
  outer.registerFn([&](Runtime &r) {
    inner = r.kits().add(simple("inner", &innerRuns)).status();
    return Status();
  });
  test_assert(kits.add(std::move(outer)).ok());
  test_assert(has(inner, StatusCode::FailedPrecondition, "while kit 'outer' is loading"));
  test_assert(innerRuns == 0 && kits.find("inner") == nullptr &&
              kits.refusedCount() == 0);
  test_assert(kits.add(simple("inner", &innerRuns)).ok() && innerRuns == 1);
}

static void test_begin_end()
{
  Runtime rt;
  KitRegistry &kits = rt.kits();
  test_assert(has(kits.end(nullptr, Status()), StatusCode::FailedPrecondition, "no kit"));
  test_assert(
      has(kits.end(kits.core(), Status()), StatusCode::FailedPrecondition, "no kit"));

  Result<const Kit *> begun = kits.begin(KitDef("script"));
  test_assert(begun.ok());
  const Kit *script = *begun;
  test_assert(script->state() == KitState::Loading && kits.current() == script);
  test_assert(has(rt.validateAll(), StatusCode::FailedPrecondition, "scope is open"));

  /* Its scope is closed by ending it, and by nothing else. */
  test_assert(
      has(kits.closeScope(kits.scopeDepth()), StatusCode::FailedPrecondition, "ending"));
  test_assert(
      has(kits.end(kits.core(), Status()), StatusCode::FailedPrecondition, "can't end"));

  /* Not while a scope opened inside it is open. */
  const int inner = kits.openScope(kits.core());
  test_assert(kits.current() == kits.core());
  test_assert(
      has(kits.end(script, Status()), StatusCode::FailedPrecondition, "can't end"));
  test_assert(script->state() == KitState::Loading && kits.scopeDepth() == 2);
  test_assert(kits.closeScope(inner).ok());

  kits.recordOwner("test.Registry", "thing");
  test_assert(kits.end(script, Status()).ok());
  test_assert(script->state() == KitState::Loaded && kits.current() == nullptr);
  test_assert(kits.ownerOf("test.Registry", "thing") == script);
  test_assert(has(kits.end(script, Status()), StatusCode::FailedPrecondition, "no kit"));
  test_assert(rt.validateAll().ok());

  /* A body that failed. */
  Result<const Kit *> second = kits.begin(KitDef("thrower"));
  test_assert(second.ok());
  Status ended = kits.end(*second, Status::error(StatusCode::Internal, "threw"));
  test_assert(has(ended, StatusCode::Internal, "threw"));
  test_assert((*second)->state() == KitState::Failed && kits.scopeDepth() == 0);
}

static void test_scopes()
{
  Runtime rt;
  KitRegistry &kits = rt.kits();
  const Kit *a = *kits.add(simple("a"));
  const Kit *b = *kits.add(simple("b"));

  test_assert(has(kits.closeScope(0), StatusCode::FailedPrecondition, "innermost"));
  test_assert(has(kits.closeScope(1), StatusCode::FailedPrecondition, "innermost"));

  const int outer = kits.openScope(a);
  test_assert(kits.current() == a);
  const int inner = kits.openScope(b);
  test_assert(kits.current() == b && kits.scopeDepth() == 2);
  /* Innermost first: closing the outer one changes nothing. */
  test_assert(has(kits.closeScope(outer), StatusCode::FailedPrecondition, "innermost"));
  test_assert(kits.current() == b && kits.scopeDepth() == 2);
  test_assert(kits.closeScope(inner).ok() && kits.current() == a);
  test_assert(kits.closeScope(outer).ok() && kits.current() == nullptr);

  {
    KitScope sa(rt, a);
    test_assert(kits.current() == a);
    {
      /* A scope with no kit hides the ones around it. */
      KitScope none(rt, nullptr);
      test_assert(kits.current() == nullptr && kits.scopeDepth() == 2);
      CoreKitScope core(rt);
      test_assert(kits.current() == kits.core());
    }
    test_assert(kits.current() == a);
  }
  test_assert(kits.scopeDepth() == 0 && rt.validateAll().ok());
}

struct TypedRegistry {
  static constexpr const char *kExtName = "test.Commands";
};

static void test_ledger()
{
  Runtime rt;
  KitRegistry &kits = rt.kits();
  const Kit *a = *kits.add(simple("a"));
  const Kit *b = *kits.add(simple("b"));

  /* Outside every scope, and in a scope with no kit: unowned. */
  kits.recordOwner("test.Commands", "free");
  {
    KitScope none(rt, nullptr);
    kits.recordOwner("test.Commands", "free2");
  }
  test_assert(kits.ownerOf("test.Commands", "free") == nullptr);
  test_assert(kits.ownerOf("test.Commands", "free2") == nullptr);
  test_assert(kits.unownedCount() == 2);

  {
    KitScope sa(rt, a);
    kits.recordOwner("test.Commands", "mesh.extrude");
    kits.recordOwner("test.Structs", "mesh.extrude");
    kits.recordOwner("test.Commands", "shared");
    {
      KitScope sb(rt, b);
      kits.recordOwner("test.Commands", "b.thing");
      /* The first owner stays. */
      kits.recordOwner("test.Commands", "shared");
    }
    /* The first record decides, also when it said "nobody". */
    kits.recordOwner("test.Commands", "free");
  }
  test_assert(kits.ownerOf("test.Commands", "mesh.extrude") == a);
  test_assert(kits.ownerOf("test.Structs", "mesh.extrude") == a);
  test_assert(kits.ownerOf("test.Tools", "mesh.extrude") == nullptr);
  test_assert(kits.ownerOf("test.Commands", "shared") == a);
  test_assert(kits.ownerOf("test.Commands", "b.thing") == b);
  test_assert(kits.ownerOf("test.Commands", "free") == nullptr);
  test_assert(a->ownedCount() == 3 && b->ownedCount() == 1 && kits.unownedCount() == 2);

  std::string listed;
  kits.forEachOwned(*a, [&listed](std::string_view registry, std::string_view name) {
    listed += std::string(registry) + "/" + std::string(name) + ";";
  });
  test_assert(listed == "test.Commands/mesh.extrude;test.Structs/mesh.extrude;"
                        "test.Commands/shared;");
  listed.clear();
  kits.forEachUnowned([&listed](std::string_view registry, std::string_view name) {
    listed += std::string(registry) + "/" + std::string(name) + ";";
  });
  test_assert(listed == "test.Commands/free;test.Commands/free2;");

  test_assert(kits.ownerOf<TypedRegistry>("b.thing") == b);
}

static void test_strict()
{
  Runtime rt;
  KitRegistry &kits = rt.kits();
  const Kit *a = *kits.add(simple("a"));
  test_assert(!kits.strict());
  test_assert(kits.checkOwner("test.Commands", "x").ok());
  kits.setStrict();
  test_assert(kits.strict());

  Status refused = kits.checkOwner("test.Commands", "x");
  test_assert(has(refused, StatusCode::FailedPrecondition, "test.Commands: 'x'"));
  test_assert(has(refused, StatusCode::FailedPrecondition, "outside a kit"));
  {
    KitScope sa(rt, a);
    test_assert(kits.checkOwner("test.Commands", "x").ok());
    KitScope none(rt, nullptr);
    test_assert(!kits.checkOwner("test.Commands", "x").ok());
  }
  {
    CoreKitScope core(rt);
    test_assert(kits.checkOwner("test.Commands", "x").ok());
  }
  /* Strict mode alone doesn't fail validation. */
  test_assert(rt.validateAll().ok());
}

static const Kit *g_seenInCore = nullptr;
static const Kit *g_seenInOther = nullptr;

struct CoreExt {
  static constexpr const char *kExtName = "coredcc.test.CoreExt";
  explicit CoreExt(Runtime *rt)
  {
    g_seenInCore = rt->kits().current();
  }
};

struct OtherExt {
  static constexpr const char *kExtName = "test.OtherExt";
  explicit OtherExt(Runtime *rt)
  {
    g_seenInOther = rt->kits().current();
    /* One of coredcc's, made from a kit's own extension, is still core's. */
    rt->ext<CoreExt>();
  }
};

static void test_extension_scopes()
{
  {
    Runtime rt;
    rt.ext<CoreExt>();
    test_assert(g_seenInCore == rt.kits().core() && rt.kits().scopeDepth() == 0);
  }
  {
    Runtime rt;
    const Kit *a = *rt.kits().add(simple("a"));
    g_seenInCore = nullptr;
    {
      KitScope sa(rt, a);
      rt.ext<OtherExt>();
      test_assert(rt.kits().current() == a);
    }
    test_assert(g_seenInOther == a && g_seenInCore == rt.kits().core());
  }
  {
    Runtime rt;
    rt.ext<OtherExt>();
    test_assert(g_seenInOther == nullptr);
  }
}

static void test_two_runtimes()
{
  Runtime r1, r2;
  const Kit *a1 = *r1.kits().add(simple("a"));
  test_assert(r2.kits().find("a") == nullptr);
  const Kit *a2 = *r2.kits().add(simple("a"));
  test_assert(a1 != a2 && r1.kits().core() != r2.kits().core());
  r1.kits().setStrict();
  test_assert(!r2.kits().strict());
}

int main()
{
  test_core();
  test_check_def();
  test_add();
  test_dependencies();
  test_host_features();
  test_failed();
  test_no_nested_load();
  test_begin_end();
  test_scopes();
  test_ledger();
  test_strict();
  test_extension_scopes();
  test_two_runtimes();
  return test_end();
}
