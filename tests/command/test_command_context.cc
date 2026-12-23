/* fromContext inputs of C++ commands (retired plan 2026-12-02-script-inputs §4.2, stage O6):
 * the capture in start, a given value winning, the static check per root type, nothing
 * there against no such path, the captured flag through rerunHead and its `recapture`,
 * the checks of a value input (kind, unit, clamp, enum keys), LastUsedStore, and the
 * refusals of fromContext anywhere but on a command input. Scripts' are in
 * tests/wasm/context.test.ts. */
#include "../scene/command_doc.h"

#include "coredcc/bind/input_spec.h"
#include "coredcc/command/last_used.h"
#include "coredcc/tool/builtins.h"
#include "coredcc/tool/settings.h"
#include "coredcc/tool/stroke.h"

#include "litestl/tests/test_util.h"

#include <cstring>
#include <string>

test_init;

using namespace scene_test;
using coredcc::script::commandDefSpecInput;
using coredcc::script::commandDefSpecOutput;
using coredcc::script::inputSpecContext;
using coredcc::script::SpecResult;

namespace {

/* ---- the root's members ---- */

struct Values {
  PropValue strength = PropValue::ofFloat(0.25);
  PropValue distance = PropValue::ofFloat(2.0);
  PropValue offset = PropValue::ofVec3(1, 2, 3);
  PropValue mode = PropValue::ofEnum(0);
  PropValue flags = PropValue::ofFlags(0);
  PropValue focus = PropValue::ofEnum(0);
  PropValue weights; /* a list, from Doc() */
  Status nested;     /* what the `rerun` getter's run returned */
  int boomReads = 0;
};
Values g;

ValueAccessor stored(PropValue *v)
{
  ValueAccessor a;
  a.get = [v](const PointerRef &, Context &) { return *v; };
  a.set = [v](const PointerRef &, Context &, const PropValue &x) {
    *v = x;
    return Status();
  };
  return a;
}

void addMembers(Runtime &rt, ApiStruct &root)
{
  root.add(PropertyDef::floatProp("strength").range(0, 1), stored(&g.strength));
  root.add(PropertyDef::floatProp("distance")
               .subtype(PropSubtype::Distance)
               .unit(UnitFamily::Length),
           stored(&g.distance));
  root.add(PropertyDef::vecProp("offset", 3), stored(&g.offset));
  root.add(PropertyDef::enumProp("mode").item("OBJECT", 0).item("EDIT", 1),
           stored(&g.mode));
  root.add(PropertyDef::flagsProp("flags").item("SELECT", 1).item("HIDE", 2),
           stored(&g.flags));
  /* Its hook adds items by the instance, as the test app's `focus` does. */
  root.add(PropertyDef::enumProp("focus").item("NONE", 0), stored(&g.focus))
      .dynamic([](PropertyDef &d, const PointerRef &, Context &) {
        d.item("Cube", 1).item("Ball", 2);
      });
  root.add(PropertyDef::listProp("weights", PropertyDef::floatProp("weight")),
           stored(&g.weights));
  /* A dynamic numeric member, whose hook reads its owner (the test app's `level`). */
  root.add(PropertyDef::floatProp("level").range(0, 1).dynamic(
               [](PropertyDef &d, const void *) { d.range(0, 4); }),
           stored(&g.strength));
  /* And one whose member, not its def, has the hook. */
  root.add(PropertyDef::floatProp("gain").range(0, 1), stored(&g.strength))
      .dynamic([](PropertyDef &d, const PointerRef &, Context &) { d.range(0, 4); });
  ValueAccessor boom;
  boom.get = [](const PointerRef &, Context &ctx) {
    g.boomReads++;
    ctx.runtime().setStickyError(Status::error(StatusCode::Internal, "boom failed"));
    return PropValue::ofFloat(0);
  };
  root.add(PropertyDef::floatProp("boom"), std::move(boom));
  ValueAccessor rerun;
  rerun.get = [](const PointerRef &, Context &ctx) {
    g.nested = ctx.executor()->run(ctx, "test.probe", PropertyBag()).status();
    return PropValue::ofFloat(0);
  };
  root.add(PropertyDef::floatProp("rerun"), std::move(rerun));
  /* A pointer whose getter fails, met while the path resolves. */
  PointerAccessor broken;
  broken.target = StructId::of(kSceneObjectStruct);
  broken.get = [](const PointerRef &, Context &ctx) {
    ctx.runtime().setStickyError(Status::error(StatusCode::Internal, "broken failed"));
    return PointerRef();
  };
  root.addPointer(
      PropertyDef::pointerProp("broken", broken.target).access(PropAccess::Optional),
      std::move(broken));
  rt.ext<ToolSettingsStore>().addCollectionTo(root);
  /* `holder`: a struct whose subtype overrides its collection `things`, narrowing the
   * item struct. */
  auto things = [](const char *item) {
    CollectionAccessor c;
    c.length = [](const PointerRef &, Context &) { return int64_t(0); };
    c.at = [](const PointerRef &, Context &, int64_t) { return PointerRef(); };
    c.lookup = [](const PointerRef &, Context &, const KeySegment &) {
      return PointerRef();
    };
    c.keyOf = [](const PointerRef &, Context &, const PointerRef &) {
      return KeySegment::stringKey("");
    };
    c.active = [](const PointerRef &, Context &) { return PointerRef(); };
    c.itemStruct = StructId::of(item);
    return c;
  };
  ApiStruct base("test.Base");
  base.addCollection(
      PropertyDef::collectionProp("things", StructId::of(kSceneObjectStruct)),
      things(kSceneObjectStruct));
  must(rt.ext<ApiRegistry>().add(std::move(base)).status());
  ApiStruct derived("test.Derived");
  derived.parent(StructId::of("test.Base"));
  derived.addCollection(PropertyDef::collectionProp("things", StructId::of(kObjectType)),
                        things(kObjectType));
  must(rt.ext<ApiRegistry>().add(std::move(derived)).status());
  PointerAccessor holder;
  holder.target = StructId::of("test.Base");
  holder.get = [](const PointerRef &, Context &) { return PointerRef(); };
  root.addPointer(
      PropertyDef::pointerProp("holder", holder.target).access(PropAccess::Optional),
      std::move(holder));
}

/* ---- commands ---- */

/* What the last exec saw. */
PropertyBag g_seen;
int g_canRuns = 0;

struct Probe {
  Status canRun(Context &) const
  {
    g_canRuns++;
    return Status();
  }
  Status exec(Context &ctx)
  {
    g_seen = *ctx.inputs();
    return Status();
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
  static lbt::Struct<Probe> *defineBindings()
  {
    auto *st = new lbt::Struct<Probe>("test::Probe", sizeof(Probe));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};

const StructId kSceneObject = StructId::of(kSceneObjectStruct);

PropertyDef optional(PropertyDef d)
{
  return d.access(PropAccess::Optional);
}

struct Doc : CommandDoc {
  Doc() : CommandDoc(addMembers)
  {
    must(registerToolBuiltins(rt));
    g = Values();
    g.weights = PropValue::ofList({});
    add(CommandDef("test.probe"));
  }
  void add(CommandDef def)
  {
    must(addNativeCommand<Probe>(rt, std::move(def)).status());
  }
  /* One input `x` of `def`, taken from `path`. */
  void addOne(const char *id, PropertyDef def, const char *path)
  {
    add(std::move(CommandDef(id).input(def.fromContext(path))));
  }
  void setActive(BlockHandle h)
  {
    must(setValue(*ctx, "scene.activeObject", ptr(h)));
  }
  /* Runs `id` with `inputs` given, and what exec saw of `x`. */
  Result<PropValue> x(const char *id, Inputs inputs = {})
  {
    g_seen = PropertyBag();
    Result<PropertyBag> r = run(id, inputs);
    if (!r.ok()) {
      return r.status();
    }
    return *g_seen.get("x");
  }
  CommandRecord &head()
  {
    return *history->head();
  }
  bool sameBlock(const PropValue &v, BlockHandle h)
  {
    const StableRef *r = v.tryPointer();
    return r && lib->find(r->owner.block) == h;
  }
};

bool has(const Status &s, StatusCode code, const char *text)
{
  const bool ok = s.code() == code && strstr(s.message(), text);
  if (!ok) {
    fprintf(stderr,
            "wanted %d '%s', got: %s\n",
            int(code),
            text,
            s.ok() ? "ok" : s.message());
  }
  return ok;
}
template <class T> bool has(const Result<T> &r, StatusCode code, const char *text)
{
  return has(r.status(), code, text);
}

/* Captured when not given; a given value wins; nothing there refuses a required input
 * and leaves an Optional one unset, captured. */
void testPointer()
{
  Doc d;
  /* Untyped, so a bag takes any block's pointer: PropertyBag::set checks the struct
   * exactly, without the Runtime's subtypes. */
  d.addOne(
      "test.nudge", PropertyDef::pointerProp("x", StructId()), "scene.objects.active");
  d.addOne(
      "test.typed", PropertyDef::pointerProp("x", kSceneObject), "scene.objects.active");
  d.addOne("test.pivot",
           optional(PropertyDef::pointerProp("x", kSceneObject)),
           "scene.objects.active");
  const BlockHandle a = d.object("A");
  const BlockHandle b = d.hostObject("B"); /* a subtype of SceneObject */

  /* Nothing active: required is refused, naming the input and the path, before canRun. */
  g_canRuns = 0;
  const char *none = "'test.nudge' needs input 'x': fromContext('scene.objects.active') "
                     "found nothing";
  test_assert(has(d.x("test.nudge"), StatusCode::FailedPrecondition, none));
  const CommandDef &nudge = *d.rt.ext<CommandRegistry>().find("test.nudge");
  test_assert(has(d.ex->canRun(*d.ctx, nudge, nudge.newInputs()),
                  StatusCode::FailedPrecondition,
                  none));
  test_assert(g_canRuns == 0);
  /* Optional runs unset, and the record says it captured. */
  Result<PropValue> unset = d.x("test.pivot");
  test_assert(unset.ok() && unset->isUndefined());
  test_assert(d.head().inputs().captured(0) && !d.head().inputs().wasSet(0));

  d.setActive(a);
  Result<PropValue> got = d.x("test.nudge");
  test_assert(got.ok() && d.sameBlock(*got, a));
  test_assert(d.head().inputs().captured(0) && d.head().inputs().wasSet(0));
  /* canRun captures too, so it answers yes now. */
  test_assert(d.ex->canRun(*d.ctx, nudge, nudge.newInputs()).ok());
  /* An explicit input wins, and isn't marked captured. */
  got = d.x("test.nudge", {{"x", d.ptr(b)}});
  test_assert(got.ok() && d.sameBlock(*got, b) && !d.head().inputs().captured(0));
  /* A subtype's object is captured as one of the target's. */
  d.setActive(b);
  got = d.x("test.typed");
  test_assert(got.ok() && d.sameBlock(*got, b));
  /* Given as unset, an Optional input isn't captured, though something is active. */
  PropertyBag in = d.rt.ext<CommandRegistry>().find("test.pivot")->newInputs();
  test_assert(in.set("x", PropValue()).ok() && in.givenUnset(0));
  g_seen = PropertyBag();
  test_assert(d.ex->run(*d.ctx, "test.pivot", std::move(in)).ok());
  test_assert(g_seen.get("x")->isUndefined() && !d.head().inputs().captured(0));
  /* And a required one can't be given as unset. */
  in = nudge.newInputs();
  test_assert(!in.set("x", PropValue()).ok());
  /* An item by key or position is captured as its ref. */
  d.addOne(
      "test.item", PropertyDef::pointerProp("x", kSceneObject), "scene.objects[\"A\"]");
  got = d.x("test.item");
  test_assert(got.ok() && d.sameBlock(*got, a));
  d.addOne("test.first", PropertyDef::pointerProp("x", kSceneObject), "scene.objects[0]");
  got = d.x("test.first");
  test_assert(got.ok() && d.sameBlock(*got, a));
}

/* What is found must be what the input takes: anything else fails the run. */
void testWrongType()
{
  Doc d;
  d.addOne("test.scene",
           PropertyDef::pointerProp("x", StructId::of(kSceneType)),
           "scene.objects.active");
  d.addOne("test.int", PropertyDef::intProp("x"), "scene.objects.active");
  d.addOne("test.struct", PropertyDef::pointerProp("x", kSceneObject), "scene");
  d.setActive(d.object("A"));
  test_assert(has(d.x("test.scene"),
                  StatusCode::TypeMismatch,
                  "'test.scene' input 'x': fromContext('scene.objects.active'): "));
  test_assert(has(d.x("test.int"), StatusCode::TypeMismatch, "it names a struct"));
  test_assert(has(d.x("test.struct"), StatusCode::TypeMismatch, "x"));
  test_assert(!d.rt.hasStickyError());
}

/* A path the root can't have fails the run, for an Optional input too: a typo, a root
 * without `scene`, a missing key. The check is per root type. */
void testNoSuchPath()
{
  Doc d;
  d.addOne("test.typo",
           optional(PropertyDef::pointerProp("x", kSceneObject)),
           "scene.objekts.active");
  test_assert(
      has(d.x("test.typo"),
          StatusCode::NotFound,
          "'test.typo' input 'x': fromContext('scene.objekts.active'): the context "
          "root 'test.Root' has no such path"));
  d.addOne("test.pivot",
           optional(PropertyDef::pointerProp("x", kSceneObject)),
           "scene.objects.active");
  test_assert(d.x("test.pivot").ok());

  /* Another root type, without `scene`: the check that passed for test.Root doesn't
   * count for it. */
  ApiRegistry &api = d.rt.ext<ApiRegistry>();
  ApiStruct bare("test.Bare");
  bare.add(PropertyDef::intProp("n"), stored(&g.strength));
  must(api.add(std::move(bare)).status());
  int data = 0;
  must(api.addRuntimeOwner(
              "bare", StructId::of("test.Bare"), [&data]() -> void * { return &data; })
           .status());
  Context other(&d.rt, d.lib.get(), api.runtimeOwner("bare"));
  const CommandDef &pivot = *d.rt.ext<CommandRegistry>().find("test.pivot");
  Result<PropertyBag> r = d.ex->run(other, pivot, pivot.newInputs());
  test_assert(has(r,
                  StatusCode::NotFound,
                  "the context root 'test.Bare' has no such path: no member 'scene'"));

  /* A missing key fails the run, where a collection can't check keys statically. */
  d.addOne("test.nope",
           optional(PropertyDef::pointerProp("x", kSceneObject)),
           "scene.objects[\"Nope\"]");
  test_assert(has(d.x("test.nope"), StatusCode::NotFound, "fromContext('scene.objects"));
  /* toolSettings checks its keys statically. */
  d.addOne("test.tool",
           optional(PropertyDef::floatProp("x")),
           "toolSettings[\"typo\"].radius");
  test_assert(has(d.x("test.tool"), StatusCode::NotFound, "has no such path"));
  /* A path into a value isn't captured. */
  d.addOne("test.inside", optional(PropertyDef::floatProp("x")), "weights[0]");
  test_assert(
      has(d.x("test.inside"), StatusCode::InvalidArgument, "a path into a value"));
  test_assert(!d.rt.hasStickyError());
}

/* A getter that fails, or that runs a command, during a capture. */
void testGetters()
{
  Doc d;
  d.addOne("test.boom", optional(PropertyDef::floatProp("x")), "boom");
  test_assert(
      has(d.x("test.boom"), StatusCode::Internal, "fromContext('boom'): boom failed"));
  test_assert(!d.rt.hasStickyError() && g.boomReads == 1);
  /* While resolving: not "nothing there", though the getter gave no target. */
  d.addOne("test.broken",
           optional(PropertyDef::pointerProp("x", kSceneObject)),
           "broken.parent");
  test_assert(has(d.x("test.broken"),
                  StatusCode::Internal,
                  "fromContext('broken.parent'): broken failed"));
  test_assert(!d.rt.hasStickyError());
  d.addOne("test.rerun", PropertyDef::floatProp("x"), "rerun");
  test_assert(d.x("test.rerun").ok());
  test_assert(has(g.nested, StatusCode::FailedPrecondition, "inside a command"));
}

/* The captured flag through rerunHead, and `recapture`. */
void testRerun()
{
  Doc d;
  d.addOne(
      "test.nudge", PropertyDef::pointerProp("x", StructId()), "scene.objects.active");
  d.addOne("test.pivot",
           optional(PropertyDef::pointerProp("x", kSceneObject)),
           "scene.objects.active");
  const BlockHandle a = d.object("A");
  const BlockHandle b = d.object("B");
  d.setActive(a);
  test_assert(d.x("test.nudge").ok());
  d.setActive(b);
  /* The head's bag keeps its capture. */
  test_assert(d.ex->rerunHead(*d.ctx, d.head().inputs()).ok());
  test_assert(d.sameBlock(*g_seen.get("x"), a) && d.head().inputs().captured(0));
  /* Named in `recapture`, it is captured from the context of now. A required one passes
   * the check before the undo. */
  test_assert(d.ex->rerunHead(*d.ctx, d.head().inputs(), {"x"}).ok());
  test_assert(d.sameBlock(*g_seen.get("x"), b) && d.head().inputs().captured(0));
  /* A fresh bag captures again. */
  d.setActive(a);
  test_assert(d.ex->rerunHead(*d.ctx, d.head().def().newInputs()).ok());
  test_assert(d.sameBlock(*g_seen.get("x"), a));
  /* A name that isn't a fromContext input, or one given a value, is refused, with the
   * old run kept. */
  const uint64_t id = d.head().historyId();
  test_assert(has(d.ex->rerunHead(*d.ctx, d.head().inputs(), {"y"}),
                  StatusCode::InvalidArgument,
                  "no fromContext input 'y'"));
  test_assert(d.head().historyId() == id);
  d.add(
      std::move(CommandDef("test.mixed")
                    .input(PropertyDef::pointerProp("x", StructId())
                               .fromContext("scene.objects.active"))
                    .input(PropertyDef::intProp("n").defaultValue(PropValue::ofInt(1)))));
  test_assert(d.x("test.mixed").ok());
  test_assert(has(d.ex->rerunHead(*d.ctx, d.head().inputs(), {"n"}),
                  StatusCode::InvalidArgument,
                  "no fromContext input 'n'"));
  const uint64_t mixed = d.head().historyId();
  PropertyBag given = d.head().inputs();
  test_assert(given.set("x", d.ptr(b)).ok());
  test_assert(has(d.ex->rerunHead(*d.ctx, given, {"x"}),
                  StatusCode::InvalidArgument,
                  "is given a value and named to capture again"));
  test_assert(d.head().historyId() == mixed && d.sameBlock(*g_seen.get("x"), a));
  /* Nothing to capture: the recapture of a required input is refused after the undo,
   * and the old run is put back. */
  d.setActive(BlockHandle());
  test_assert(has(d.ex->rerunHead(*d.ctx, d.head().inputs(), {"x"}),
                  StatusCode::FailedPrecondition,
                  "found nothing"));
  test_assert(d.head().historyId() == mixed && d.head().inputs().captured(0));

  /* An Optional input that captured nothing isn't captured again. */
  test_assert(d.x("test.pivot").ok() && g_seen.get("x")->isUndefined());
  d.setActive(a);
  test_assert(d.ex->rerunHead(*d.ctx, d.head().inputs()).ok());
  test_assert(g_seen.get("x")->isUndefined() && d.head().inputs().captured(0));
  test_assert(d.ex->rerunHead(*d.ctx, d.head().inputs(), {"x"}).ok());
  test_assert(d.sameBlock(*g_seen.get("x"), a));
}

/* Value inputs: components, keys, lengths and whole lists capture; a clamp, a change of
 * kind or unit fails the run; enums map by key. */
void testValues()
{
  Doc d;
  d.addOne("test.y", PropertyDef::floatProp("x"), "offset[1]");
  d.addOne("test.hide", PropertyDef::boolProp("x"), "flags[HIDE]");
  d.addOne("test.count", PropertyDef::intProp("x"), "scene.objects.length");
  d.addOne(
      "test.weights", PropertyDef::listProp("x", PropertyDef::floatProp("w")), "weights");
  d.addOne("test.strength", PropertyDef::floatProp("x"), "strength");
  d.addOne("test.half", PropertyDef::floatProp("x").range(0, 0.5), "strength");
  d.addOne("test.vec", PropertyDef::vecProp("x", 3), "strength");
  d.addOne("test.asInt", PropertyDef::intProp("x"), "strength");
  d.addOne(
      "test.metres",
      PropertyDef::floatProp("x").subtype(PropSubtype::Distance).unit(UnitFamily::Length),
      "strength");
  d.addOne(
      "test.distance",
      PropertyDef::floatProp("x").subtype(PropSubtype::Distance).unit(UnitFamily::Length),
      "distance");

  test_assert(*d.x("test.y") == PropValue::ofFloat(2));
  test_assert(*d.x("test.hide") == PropValue::ofBool(false));
  g.flags = PropValue::ofFlags(2);
  test_assert(*d.x("test.hide") == PropValue::ofBool(true));
  d.object("A");
  test_assert(*d.x("test.count") == PropValue::ofInt(1));
  const double w[3] = {0.5, 1, 2};
  g.weights = PropValue::ofNumbers(w);
  test_assert(*d.x("test.weights") == g.weights);
  test_assert(*d.x("test.distance") == PropValue::ofFloat(2));

  test_assert(*d.x("test.half") == PropValue::ofFloat(0.25));
  g.strength = PropValue::ofFloat(0.75);
  test_assert(
      has(d.x("test.half"),
          StatusCode::InvalidArgument,
          "'test.half' input 'x': fromContext('strength'): the input would hold"));
  test_assert(has(
      d.x("test.vec"), StatusCode::TypeMismatch, "holds Float, and the input is Vec3"));
  test_assert(has(
      d.x("test.asInt"), StatusCode::TypeMismatch, "holds Float, and the input is Int"));
  test_assert(has(d.x("test.metres"), StatusCode::TypeMismatch, "the input in Length"));

  /* A captured value isn't remembered, so a second fresh run captures again. */
  LastUsedStore &store = d.rt.ext<LastUsedStore>();
  const CommandDef &strength = *d.rt.ext<CommandRegistry>().find("test.strength");
  test_assert(*d.x("test.strength") == PropValue::ofFloat(0.75));
  test_assert(d.x("test.strength", {{"x", PropValue::ofFloat(0.5)}}).ok());
  test_assert(store.get(strength, "x") == nullptr);
  g.strength = PropValue::ofFloat(0.125);
  PropertyBag in = strength.newInputs();
  store.apply(strength, in);
  test_assert(!in.wasSet(0));
  g_seen = PropertyBag();
  test_assert(d.ex->run(*d.ctx, strength, std::move(in)).ok());
  test_assert(*g_seen.get("x") == PropValue::ofFloat(0.125));

  /* Enums map by key: items numbered otherwise, and a key the input lacks. */
  d.addOne(
      "test.mode", PropertyDef::enumProp("x").item("EDIT", 5).item("OBJECT", 7), "mode");
  d.addOne("test.objectOnly", PropertyDef::enumProp("x").item("OBJECT", 0), "mode");
  test_assert(*d.x("test.mode") == PropValue::ofEnum(7));
  g.mode = PropValue::ofEnum(1);
  test_assert(*d.x("test.mode") == PropValue::ofEnum(5));
  test_assert(
      has(d.x("test.objectOnly"), StatusCode::NotFound, "the input has no item 'EDIT'"));
  d.addOne("test.flags",
           PropertyDef::flagsProp("x").item("HIDE", 4).item("SELECT", 8),
           "flags");
  g.flags = PropValue::ofFlags(3);
  test_assert(*d.x("test.flags") == PropValue::ofFlags(12));
  /* A dynamic member's items come from its hook, with the instance at hand. */
  d.addOne("test.focus",
           PropertyDef::enumProp("x").item("NONE", 0).item("Ball", 7).item("Cube", 9),
           "focus");
  must(setValue(*d.ctx, "focus", PropValue::ofString("Cube")));
  test_assert(g.focus == PropValue::ofEnum(1));
  test_assert(*d.x("test.focus") == PropValue::ofEnum(9));
  test_assert(!d.rt.hasStickyError());
}

/* fromContext anywhere but on a command input, or with a default, is refused. */
void testRefusals()
{
  Doc d;
  CommandRegistry &commands = d.rt.ext<CommandRegistry>();
  auto refused = [&](CommandDef def, const char *text) {
    Status s = addNativeCommand<Probe>(d.rt, std::move(def)).status();
    test_assert(has(s, StatusCode::InvalidArgument, text));
  };
  refused(std::move(CommandDef("test.out")
                        .output(PropertyDef::floatProp("x").fromContext("strength"))),
          "only a command input takes fromContext");
  refused(std::move(CommandDef("test.def")
                        .input(PropertyDef::floatProp("x")
                                   .defaultValue(PropValue::ofFloat(1))
                                   .fromContext("strength"))),
          "a fromContext input has no default value");
  refused(std::move(CommandDef("test.syntax")
                        .input(PropertyDef::floatProp("x").fromContext("strength[["))),
          "fromContext('strength[[')");
  refused(std::move(CommandDef("test.item")
                        .input(PropertyDef::listProp(
                            "x", PropertyDef::floatProp("w").fromContext("strength")))),
          "only a command input takes fromContext");
  test_assert(!commands.find("test.out") && !commands.find("test.def"));
  ApiStruct member("test.Member");
  member.add(PropertyDef::floatProp("x").fromContext("strength"), stored(&g.strength));
  test_assert(has(d.rt.ext<ApiRegistry>().add(std::move(member)),
                  StatusCode::InvalidArgument,
                  "only a command input takes fromContext"));
  /* The catalog's and the metadata's: the path. */
  d.addOne("test.ok", PropertyDef::floatProp("x"), "strength");
  test_assert(strcmp(commands.find("test.ok")->inputDef(0).contextPath().c_str(),
                     "strength") == 0);
}

/* A subtype of SceneObject with a member of its own, `radius`, and an override of
 * `parent` that narrows its target; and an object of it. */
BlockHandle addRich(Doc &d, const char *type, PropertyDef radius)
{
  d.addSlotType(type);
  must(registerImpl<Transformable, scene_test::Host>(d.rt, type));
  ApiStruct st(type);
  st.parent(kSceneObject);
  ValueAccessor r;
  r.get = [](const PointerRef &, Context &) { return PropValue::ofFloat(3); };
  st.add(std::move(radius), std::move(r));
  PointerAccessor parent;
  parent.target = StructId::of(kObjectType);
  parent.get = [](const PointerRef &, Context &) { return PointerRef(); };
  st.addPointer(
      PropertyDef::pointerProp("parent", parent.target).access(PropAccess::Optional),
      std::move(parent));
  must(d.rt.ext<ApiRegistry>().add(std::move(st)).status());
  const BlockHandle h = d.addSlot<scene_test::Host>(type, "Rich");
  d.host(h).info.transformType = TypeId::of(kTrsTransform);
  d.host(h).channels = d.trs->defaults();
  must(d.sc().add(*d.lib, d.scene, h));
  return h;
}

/* A script's input def, derived from the path (inputSpecContext), as a command has it. */
Result<PropertyDef> derived(Doc &d, const char *path, bool required = false)
{
  SpecResult r = inputSpecContext(*d.ctx, "x", path, required, false);
  if (!r.status.ok()) {
    return r.status;
  }
  CommandDef def("test.derived");
  must(commandDefSpecInput(def, r.value));
  return def.inputDef(0);
}

/* Scripts' defs: one target for `.active` with subtypes about and an override that
 * narrows, a subtype's own member, and what is refused. */
void testDerive()
{
  Doc d;
  addRich(d, "test.Rich", PropertyDef::floatProp("radius"));
  Result<PropertyDef> active = derived(d, "scene.objects.active");
  test_assert(active.ok() && active->kind() == PropKind::Pointer &&
              active->target()->target == kSceneObject && active->isOptional());
  test_assert(!derived(d, "scene.objects.active", true)->isOptional());
  Result<PropertyDef> parent = derived(d, "scene.objects.active.parent");
  test_assert(parent.ok() && parent->target()->target == kSceneObject);
  /* The same through a collection a subtype overrides: the declared item struct. */
  Result<PropertyDef> thing = derived(d, "holder.things.active");
  test_assert(thing.ok() && thing->target()->target == kSceneObject &&
              thing->isOptional());
  Result<PropertyDef> radius = derived(d, "scene.objects.active.radius");
  test_assert(radius.ok() && radius->kind() == PropKind::Float && !radius->isOptional());
  test_assert(strcmp(radius->contextPath().c_str(), "scene.objects.active.radius") == 0);
  /* A dynamic numeric member: its kind, without the hook or its hard range. */
  Result<PropertyDef> level = derived(d, "level");
  test_assert(level.ok() && !level->isDynamic() && level->numeric()->hardMax > 1e300);
  Result<PropertyDef> gain = derived(d, "gain");
  test_assert(gain.ok() && gain->numeric()->hardMax > 1e300);
  test_assert(has(derived(d, "focus"), StatusCode::InvalidArgument, "is a dynamic Enum"));
  test_assert(
      has(derived(d, "weights[0]"), StatusCode::InvalidArgument, "a path into a value"));
  test_assert(has(derived(d, "scene.objekts"), StatusCode::NotFound, "has no such path"));
  test_assert(
      has(derived(d, "scene.objects"), StatusCode::InvalidArgument, "is a collection"));
  /* A second subtype whose `radius` is another kind: no one def. */
  addRich(d, "test.Rich2", PropertyDef::intProp("radius"));
  test_assert(has(derived(d, "scene.objects.active.radius"),
                  StatusCode::InvalidArgument,
                  "differ in kind, unit, range or items"));
  /* On an output, it is refused. */
  SpecResult out = inputSpecContext(*d.ctx, "x", "strength", false, false);
  CommandDef def("test.out");
  test_assert(has(commandDefSpecOutput(def, out.value),
                  StatusCode::InvalidArgument,
                  "only a command input takes fromContext"));
}

/* A member only a subtype has captures nothing while a plain object is active. */
void testSubtypeMember()
{
  Doc d;
  const BlockHandle rich = addRich(d, "test.Rich", PropertyDef::floatProp("radius"));
  d.addOne(
      "test.maybe", optional(PropertyDef::floatProp("x")), "scene.objects.active.radius");
  d.addOne("test.must", PropertyDef::floatProp("x"), "scene.objects.active.radius");
  d.setActive(d.object("Plain"));
  test_assert(d.x("test.maybe")->isUndefined() && d.head().inputs().captured(0));
  test_assert(has(d.x("test.must"), StatusCode::FailedPrecondition, "found nothing"));
  d.setActive(rich);
  test_assert(*d.x("test.must") == PropValue::ofFloat(3));
}

} // namespace

int main()
{
  testPointer();
  testWrongType();
  testNoSuchPath();
  testGetters();
  testRerun();
  testValues();
  testRefusals();
  testDerive();
  testSubtypeMember();
  /* The globals' payloads would count as leaks. */
  g = Values();
  g_seen = PropertyBag();
  return test_end();
}
