/* setValueUndo and its undo handlers, cancelGesture, invocation, LastUsed, value literals
 * and registration. */
#include "command_fixture.h"

#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

test_init;

static void test_set_value_undo()
{
  Setup s;
  /* Through `active`; undo writes the same object after `active` moved. */
  test_assert(
      setValueUndo(s.ctx, "objects.active.location[1]", PropValue::ofFloat(3)).ok());
  test_assert(s.w.object(0).location[1] == 3 && s.history.size() == 1);
  s.w.scene.active = 1;
  test_assert(s.ex.undo(s.ctx).ok());
  test_assert(s.w.object(0).location[1] == 0 && s.w.object(1).location[1] == 0);
  test_assert(s.ex.redo(s.ctx).ok() && s.w.object(0).location[1] == 3);

  /* A gesture folds into one step; another gesture or member doesn't. */
  for (double v : {0.1, 0.2, 0.3}) {
    test_assert(setValueUndo(s.ctx, "tool.strength", PropValue::ofFloat(v), 42).ok());
  }
  test_assert(s.history.size() == 2 && s.w.tool.strength == 0.3);
  test_assert(setValueUndo(s.ctx, "tool.strength", PropValue::ofFloat(0.4), 43).ok());
  test_assert(setValueUndo(s.ctx, "tool.free", PropValue::ofFloat(1), 43).ok());
  test_assert(s.history.size() == 4);
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.undo(s.ctx).ok() && s.w.tool.strength == 0.3);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.strength == 0.5);

  /* Errors come back without a history entry. */
  test_assert(setValueUndo(s.ctx, "tool.version", PropValue::ofInt(1)).code() ==
              StatusCode::FailedPrecondition);
  test_assert(setValueUndo(s.ctx, "tool.nope", PropValue::ofInt(1)).code() ==
              StatusCode::NotFound);
  test_assert(s.history.size() == 4);

  /* Undo of a set whose target is gone leaves a sticky error. */
  Setup t;
  test_assert(setValueUndo(t.ctx, "objects[0].data.radius", PropValue::ofFloat(2)).ok());
  test_assert(t.w.lib.writeRef(t.w.object(0).mesh, t.w.meshId(1)).ok());
  test_assert(t.w.lib.markDeleted(t.w.meshes[0]).ok());
  test_assert(t.ex.undo(t.ctx).code() == StatusCode::NotFound);
}

/* A member that says itself what to put back. */
static void test_save()
{
  Setup s;
  struct Data {
    bool set = false;
    double value = 0;
    int updates = 0;
  };
  static Data data;
  data = Data();
  ApiStruct st("test.Saving");
  ValueAccessor a;
  a.get = [](const PointerRef &, Context &) {
    return PropValue::ofFloat(data.set ? data.value : 7);
  };
  a.set = [](const PointerRef &, Context &, const PropValue &v) {
    data.set = true;
    data.value = v.asFloat();
    return Status();
  };
  a.save = [](const PointerRef &, Context &) {
    ValueAccessor::Stored out;
    out.bytes = data.set ? 20000 : 1000;
    out.restore = [was = data](const PointerRef &, Context &) {
      if (was.set && was.value < 0) {
        return Status::error(StatusCode::Unsupported, "restore fails");
      }
      data.set = was.set;
      data.value = was.value;
      return Status();
    };
    return out;
  };
  st.add(PropertyDef::floatProp("value"), std::move(a))
      .update([](const PointerRef &, Context &) { data.updates++; });
  ApiRegistry &reg = s.w.rt.ext<ApiRegistry>();
  test_assert(reg.add(std::move(st)).ok());
  test_assert(reg.addRuntimeOwner("saving",
                                  StructId::of("test.Saving"),
                                  []() { return static_cast<void *>(&data); })
                  .ok());
  Context ctx(&s.w.rt, &s.w.lib, reg.runtimeOwner("saving"));
  ctx.setExecutor(&s.ex);
  int fired = 0;
  auto c = s.w.rt.ext<ChangeBus>().watch(
      ctx, "value", [&](const PropValue &, const Status &) { fired++; });
  auto flushed = [&](int want) {
    s.w.rt.ext<ChangeBus>().flush();
    return fired == want && data.updates == want;
  };
  const uint64_t empty = s.history.memoryUsed();
  test_assert(setValueUndo(ctx, "value", PropValue::ofFloat(3)).ok() && data.set &&
              flushed(1));
  const uint64_t held =
      s.history.memoryUsed() - empty; /* what both hold, and little more */
  test_assert(held >= 21000 && held < 23000);
  test_assert(s.ex.undo(ctx).ok() && !data.set && flushed(2));
  test_assert(s.ex.redo(ctx).ok() && data.set && data.value == 3 && flushed(3));
  /* It may fail. */
  test_assert(setValueUndo(ctx, "value", PropValue::ofFloat(-1)).ok());
  test_assert(setValueUndo(ctx, "value", PropValue::ofFloat(5)).ok());
  test_assert(s.ex.undo(ctx).code() == StatusCode::Unsupported && data.value == 5);
  s.history.clear();
}

static void test_cancel_gesture()
{
  test_assert(strcmp(CommandDef("test.doIt").uiNameText().c_str(), "Do It") == 0);
  Setup s;
  Context &ctx = s.ctx;
  Runtime &rt = s.w.rt;
  test_assert(!isGesture(rt, 0) && !isGesture(rt, 1));
  test_assert(cancelGesture(ctx, 1).code() == StatusCode::InvalidArgument);
  const uint64_t a = beginGesture(rt), b = beginGesture(rt);
  test_assert(a != 0 && a != b && !isGesture(rt, 0) && isGesture(rt, a) &&
              isGesture(rt, b) && !isGesture(rt, b + 1));
  const double free = getValue(ctx, "tool.free")->asFloat();
  const auto set = [&](const char *path, double v, uint64_t g) {
    test_assert(setValueUndo(ctx, path, PropValue::ofFloat(v), g).ok());
  };
  /* Several members, and not those of another gesture before it. */
  set("tool.strength", 0.125, b);
  for (int i = 1; i <= 3; i++) {
    set("tool.strength", 0.25 * i, a);
    set("tool.free", i, a);
  }
  test_assert(s.history.size() == 7);
  test_assert(cancelGesture(ctx, a).ok());
  test_assert(s.w.tool.strength == 0.125 &&
              getValue(ctx, "tool.free")->asFloat() == free);
  test_assert(s.history.size() == 1 && !s.history.canRedo() && s.history.validate().ok());
  test_assert(cancelGesture(ctx, a).ok() &&
              s.history.size() == 1); /* there is none now */
  /* What comes after doesn't fold into what was before. */
  set("tool.strength", 0.375, b);
  test_assert(s.history.size() == 2 && s.history.head());
  test_assert(cancelGesture(ctx, b).ok() && s.history.size() == 0 &&
              s.w.tool.strength == 0.5);

  /* Not if a command was run since, or one undone. */
  set("tool.strength", 0.25, a);
  test_assert(s.runAdd(1).ok() && cancelGesture(ctx, a).ok() && s.history.size() == 2);
  test_assert(s.ex.undo(ctx).ok() && cancelGesture(ctx, a).ok() &&
              s.w.tool.strength == 0.25);
  test_assert(s.history.size() == 2 && s.history.canRedo());
  /* Nor past a barrier. */
  set("tool.strength", 0.75, b);
  s.history.pushBarrier();
  test_assert(cancelGesture(ctx, b).ok() && s.w.tool.strength == 0.75);

  /* An undo that fails is reported, and dropped. */
  set("tool.free", 5, a);
  rt.setStickyError(Status::error(StatusCode::Internal, "stray"));
  test_assert(cancelGesture(ctx, a).code() == StatusCode::FailedPrecondition);
  test_assert(getValue(ctx, "tool.free")->asFloat() == 5 && cancelGesture(ctx, a).ok());
  test_assert(getValue(ctx, "tool.free")->asFloat() == free);
  const int size = s.history.size();
  test_assert(setValueUndo(ctx, "objects[0].location[0]", PropValue::ofFloat(3), a).ok());
  Library &lib = s.w.lib;
  const BlockHandle h = s.w.scene.objects[0];
  test_assert(lib.markDeleted(h).ok());
  /* Its undo fails (the object isn't Live) and rolls forward: the record stays. */
  const Status rolled = cancelGesture(ctx, a);
  test_assert(!rolled.ok() && hasMsg(rolled, "redone and kept"));
  test_assert(s.history.size() == size + 1 && !rt.hasStickyError());

  /* Any records, of this executor's Contexts. */
  LinearHistory other;
  CommandExecutor ex2(&rt, &other);
  Context theirs(&rt, &lib, ctx.root());
  theirs.setExecutor(&ex2);
  test_assert(s.runAdd(1).ok());
  auto which = [&](CommandRecord &rec) { return &rec.def() == s.add; };
  test_assert(s.ex.revertHead(theirs, which).code() == StatusCode::FailedPrecondition);
  g_log.clear();
  test_assert(s.ex.revertHead(ctx, which).ok() && g_log.substr(0, 13) == "undo;discard;");

  Context bare(&rt, &lib, ctx.root());
  test_assert(cancelGesture(bare, a).code() == StatusCode::FailedPrecondition);
  test_assert(s.ex.beginInteractive(ctx, *s.drag, s.drag->newInputs()).ok());
  test_assert(cancelGesture(ctx, a).code() == StatusCode::Busy && s.ex.cancel(ctx).ok());
}

static void test_invoke_and_last_used()
{
  Setup s;
  Result<PropertyBag> r = invoke(s.ctx, "test.add(amount=5 mode=SLOW)");
  test_assert(r.ok() && s.w.tool.count == 9);
  /* Inputs not given take their LastUsed values. */
  test_assert(invoke(s.ctx, "test.add").ok() && s.w.tool.count == 14);
  LastUsedStore &lu = s.w.rt.ext<LastUsedStore>();
  test_assert(*lu.get(*s.add, "mode") == PropValue::ofEnum(1));
  test_assert(lu.get(*s.add, "mem") == nullptr); /* never set */

  Result<PropertyBag> bad = invoke(s.ctx, "test.add(amonut=1)");
  test_assert(bad.status().code() == StatusCode::NotFound);
  test_assert(hasMsg(bad.status(), "no input 'amonut' (at offset 9)"));
  test_assert(bad.status().suggestions().size() == 1);
  test_assert(invoke(s.ctx, "test.add(amount=\"x\")").status().code() ==
              StatusCode::InvalidArgument);
  test_assert(invoke(s.ctx, "test.nope").status().code() == StatusCode::NotFound);
  test_assert(!invoke(s.ctx, "test.add(").ok());

  /* serialize/load round trip, skipping what no longer exists. */
  const std::string text = lu.serialize();
  test_assert(text == "test.add(amount=5 mode=SLOW)\n");
  lu.clear();
  test_assert(
      lu.load("# comment\n\ntest.gone(x=1)\ntest.add(amount=7 nope=1 mode=FAST)\r\n")
          .ok());
  test_assert(*lu.get(*s.add, "amount") == PropValue::ofInt(7));
  test_assert(*lu.get(*s.add, "mode") == PropValue::ofEnum(0));
  test_assert(hasMsg(lu.load("test.add(amount=1)\ntest.add(\n"), "line 2"));
  test_assert(*lu.get(*s.add, "amount") == PropValue::ofInt(1));
  lu.clear();
  test_assert(lu.load(text).ok() && lu.serialize() == text);
}

/* Lines of commands that aren't registered (an addon that is off) survive a save. */
static void test_last_used_unknown()
{
  Setup s;
  Runtime &rt = s.w.rt;
  LastUsedStore &lu = rt.ext<LastUsedStore>();
  const char *text = "test.add(amount=5)\n"
                     "addon.op(x=1)\n"
                     "addon.other(y=2)\n"
                     "addon.op(x=3)\n";
  test_assert(lu.load(text).ok());
  /* One per command, a later line replacing an earlier one, in first-seen order. */
  litestl::util::Vector<std::string> unknown = lu.unknownCommands();
  test_assert(unknown.size() == 2 && unknown[0] == "addon.op" &&
              unknown[1] == "addon.other");
  const std::string kept = "test.add(amount=5)\naddon.op(x=3)\naddon.other(y=2)\n";
  test_assert(lu.serialize() == kept);
  /* A second load of the same text doesn't duplicate them. */
  test_assert(lu.load(text).ok() && lu.serialize() == kept);

  /* Registered after the load but not run: the kept line's values are the store's. */
  test_assert(addNativeCommand<AddCount>(rt,
                                         CommandDef("addon.op")
                                             .input(PropertyDef::intProp("x"))
                                             .input(PropertyDef::intProp("amount"))
                                             .input(PropertyDef::intProp("mem")))
                  .ok());
  const CommandDef *op = rt.ext<CommandRegistry>().find("addon.op");
  test_assert(*lu.get(*op, "x") == PropValue::ofInt(3));
  test_assert(lu.unknownCommands().size() == 1);
  test_assert(lu.serialize() == kept);
  test_assert(lu.load(lu.serialize()).ok() && lu.serialize() == kept);

  /* Registered after the load, then run with a new value for one input of three: that
   * input is replaced and the others stay, both for `apply` and in the save. */
  lu.clear();
  test_assert(lu.load("addon.late(x=1 amount=2 mem=4)\n").ok());
  test_assert(addNativeCommand<AddCount>(rt,
                                         CommandDef("addon.late")
                                             .input(PropertyDef::intProp("x"))
                                             .input(PropertyDef::intProp("amount"))
                                             .input(PropertyDef::intProp("mem")))
                  .ok());
  const CommandDef *late = rt.ext<CommandRegistry>().find("addon.late");
  PropertyBag fresh = late->newInputs();
  lu.apply(*late, fresh);
  test_assert(*fresh.get("amount") == PropValue::ofInt(2) &&
              *fresh.get("mem") == PropValue::ofInt(4));
  const int before = s.w.tool.count;
  test_assert(invoke(s.ctx, "addon.late(x=5)").ok());
  test_assert(s.w.tool.count == before + 2); /* ran with the kept amount */
  test_assert(lu.serialize() == "addon.late(x=5 amount=2 mem=4)\n");

  /* The same through an alias added after the load; the save uses the current name. */
  lu.clear();
  test_assert(lu.load("addon.old(x=1 mem=3)\n").ok());
  test_assert(rt.ext<CommandRegistry>().addAlias("addon.old", "addon.late").ok());
  test_assert(lu.serialize() == "addon.late(x=1 mem=3)\n");
  test_assert(invoke(s.ctx, "addon.late(x=6)").ok());
  test_assert(lu.serialize() == "addon.late(x=6 mem=3)\n");
  /* forget drops a kept line too. */
  lu.clear();
  test_assert(lu.load("addon.old(x=1)\n").ok());
  lu.forget(*late);
  test_assert(lu.get(*late, "x") == nullptr && lu.serialize().empty());
  lu.clear();
  test_assert(lu.unknownCommands().size() == 0 && lu.serialize().empty());
  test_assert(rt.validateAll().ok());
}

static void test_command_defaults_path()
{
  Setup s;
  Runtime &rt = s.w.rt;
  struct Prefs {
    int unused = 0;
  } prefs;
  ApiStruct root("Prefs");
  rt.ext<LastUsedStore>().addCollectionTo(root);
  test_assert(rt.ext<ApiRegistry>().add(std::move(root)).ok());
  test_assert(rt.ext<ApiRegistry>()
                  .addRuntimeOwner("prefs",
                                   StructId::of("Prefs"),
                                   [&prefs]() { return (void *)&prefs; })
                  .ok());
  Context pc(&rt, &s.w.lib, rt.ext<ApiRegistry>().runtimeOwner("prefs"));
  pc.setExecutor(&s.ex);

  test_assert(*getValue(pc, "commandDefaults[\"test.add\"].amount") ==
              PropValue::ofInt(1));
  test_assert(
      setValue(pc, "commandDefaults[\"test.add\"].amount", PropValue::ofInt(3)).ok());
  test_assert(*rt.ext<LastUsedStore>().get(*s.add, "amount") == PropValue::ofInt(3));
  test_assert(invoke(s.ctx, "test.add").ok() && s.w.tool.count == 7);
  /* NoUndo: setValueUndo writes directly. */
  test_assert(
      setValueUndo(pc, "commandDefaults[\"test.add\"].amount", PropValue::ofInt(4)).ok());
  test_assert(s.history.size() == 1);
  /* Watchers see a run, a write, and what is forgotten. */
  ChangeBus &bus = rt.ext<ChangeBus>();
  std::string seen;
  Result<ScopedConnection> watch =
      bus.watch(pc,
                "commandDefaults[\"test.add\"].amount",
                [&](const PropValue &v, const Status &) { seen += v.toString() + ";"; });
  test_assert(watch.ok() && bus.flush() == 0);
  const CommandDef *add = rt.ext<CommandRegistry>().find("test.add");
  LastUsedStore &store = rt.ext<LastUsedStore>();
  test_assert(store.set(*add, "amount", PropValue::ofInt(6)).ok() && bus.flush() == 1);
  const uint64_t epoch = bus.epoch();
  test_assert(store.set(*add, "amount", PropValue::ofInt(6)).ok() &&
              bus.epoch() == epoch);
  test_assert(invoke(s.ctx, "test.add(amount=7)").ok() && bus.flush() == 1);
  store.forget(*add);
  test_assert(bus.flush() == 1);
  test_assert(store.set(*add, "amount", PropValue::ofInt(8)).ok() && bus.flush() == 1);
  store.clear();
  test_assert(bus.flush() == 1);
  test_assert(seen == "6;7;1;8;1;");
  test_assert(
      setValue(pc, "commandDefaults[\"test.add\"].amount", PropValue::ofInt(4)).ok());
  watch = Status::error(StatusCode::NotFound, "");
  test_assert(*getValue(pc, "commandDefaults.length") ==
              PropValue::ofInt(rt.ext<CommandRegistry>().size()));
  Result<StableRef> c =
      canonicalize(pc, *parsePath("commandDefaults[\"test.add\"].mode"));
  test_assert(c.ok() && c->key.size() == 3);
  Result<PropValue> miss = getValue(pc, "commandDefaults[\"test.add\"].amonut");
  test_assert(miss.status().suggestions().size() == 1);
  test_assert(rt.validateAll().ok());
}

static void test_literals()
{
  Runtime rt;
  struct Case {
    PropertyDef def;
    PropValue value;
    const char *text;
  };
  const double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  Case cases[] = {
      {PropertyDef::boolProp("b"), PropValue::ofBool(true), "true"},
      {PropertyDef::intProp("i"), PropValue::ofInt(-12), "-12"},
      {PropertyDef::floatProp("f"), PropValue::ofFloat(0.1), "0.1"},
      {PropertyDef::floatProp("f"), PropValue::ofFloat(INFINITY), "inf"},
      {PropertyDef::stringProp("s"), PropValue::ofString("a\"b\n"), "\"a\\\"b\\n\""},
      {PropertyDef::enumProp("e").item("A", 0).item("B", 3), PropValue::ofEnum(3), "B"},
      {PropertyDef::flagsProp("g").item("X", 1).item("Y", 4),
       PropValue::ofFlags(5),
       "\"X|Y\""},
      {PropertyDef::flagsProp("g").item("X", 1), PropValue::ofFlags(0), "0"},
      {PropertyDef::vecProp("v", 3), PropValue::ofVec3(1, -0.5, 2), "(1, -0.5, 2)"},
      {PropertyDef::mat4Prop("m"),
       PropValue::ofComponents(PropValue::Type::Mat4, m),
       nullptr},
  };
  for (Case &c : cases) {
    Result<std::string> lit = formatLiteral(rt, c.def, c.value);
    test_assert(lit.ok());
    if (c.text && *lit != c.text) {
      fprintf(stderr, "literal was %s, expected %s\n", lit->c_str(), c.text);
      test_assert(false);
    }
    Result<Invocation> inv = parseInvocation("x(a=" + *lit + ")");
    test_assert(inv.ok());
    Result<PropValue> back = parseLiteral(rt, c.def, inv->args[0].value);
    test_assert(back.ok() && *back == c.value);
  }
  test_assert(
      formatLiteral(rt, PropertyDef::enumProp("e").item("A", 0), PropValue::ofEnum(9))
          .status()
          .code() == StatusCode::InvalidArgument);
  /* Clamped on the way in. */
  Result<Invocation> inv = parseInvocation("x(a=5)");
  test_assert(*parseLiteral(rt,
                            PropertyDef::floatProp("f").range(0, 1),
                            inv->args[0].value) == PropValue::ofFloat(1));
  test_assert(!parseLiteral(rt, PropertyDef::vecProp("v", 2), inv->args[0].value).ok());
}

static void test_registration()
{
  Setup s;
  Runtime &rt = s.w.rt;
  test_assert(addNativeCommand<AddCount>(rt, CommandDef("test.add")).status().code() ==
              StatusCode::AlreadyExists);
  /* Interactive needs a redo slot. */
  test_assert(
      hasMsg(addNativeCommand<AddCount>(
                 rt, CommandDef("test.dragNoRedo").flags(CommandFlags::Interactive))
                 .status(),
             "redo slot"));
  /* No implementation, an unregistered one, duplicate inputs. */
  test_assert(hasMsg(rt.ext<CommandRegistry>().add(CommandDef("test.bare")).status(),
                     "no implementation"));
  CommandDef ghost("test.ghost");
  ghost.impl("test.ghost#impl",
             [](Runtime &) { return Result<Owned<Command>>(Owned<Command>()); });
  test_assert(rt.ext<CommandRegistry>().add(std::move(ghost)).status().code() ==
              StatusCode::NotFound);
  test_assert(hasMsg(addNativeCommand<AddCount>(rt,
                                                CommandDef("test.dup")
                                                    .input(PropertyDef::intProp("a"))
                                                    .input(PropertyDef::intProp("a")))
                         .status(),
                     "input"));
  test_assert(rt.validateAll().ok());
}

/* ---- undo modes: a member's or a block type's undo handler ---- */

struct HeldInner {
  double depth = 0;
};
/* The data of the test.Held and test.Bare block types. */
struct HeldData {
  double value = 0;
  double plain = 0;
  double quiet = 0;
  HeldInner inner;
};
struct HeldProvider {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &, RefVisitor &) const
  {
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<HeldData *>(b.clientData()));
  }
  static lbt::Struct<HeldProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<HeldProvider>("test::HeldProvider", sizeof(HeldProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    return st;
  }
};

/* Sets one double, and puts it back: what the handlers run. */
struct HeldSet {
  double *field = nullptr;
  double was = 0;
  double now = 0;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &)
  {
    was = *field;
    *field = now;
    return Status();
  }
  void undo(Context &)
  {
    *field = was;
  }
  Status redo(Context &)
  {
    *field = now;
    return Status();
  }
  uint64_t byteSize() const
  {
    return 8;
  }
  void discard()
  {
  }
  static lbt::Struct<HeldSet> *defineBindings()
  {
    auto *st = new lbt::Struct<HeldSet>("test::HeldSet", sizeof(HeldSet));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

/* A call of a handler. */
struct HandlerCall {
  std::string which;
  std::string path;
  uint64_t gesture = 0;
};
static std::vector<HandlerCall> g_calls;

static double *fieldOf(const ResolvedPath &rp)
{
  const std::string name = rp.member->name();
  if (name == "depth") {
    return &static_cast<HeldInner *>(rp.ptr.data)->depth;
  }
  HeldData *d = static_cast<HeldData *>(rp.ptr.data);
  return name == "value" ? &d->value : name == "plain" ? &d->plain : &d->quiet;
}

/* Runs a HeldSet through runUndoable, with the gesture. */
static SetUndoFn heldHandler(const char *which)
{
  return [which](Context &ctx,
                 const ResolvedPath &rp,
                 const Path &path,
                 const PropValue &value,
                 uint64_t gesture) -> Status {
    g_calls.push_back(HandlerCall{which, path.toString(), gesture});
    HeldSet *impl = litestl::alloc::New<HeldSet>("HeldSet");
    impl->field = fieldOf(rp);
    impl->now = value.asFloat();
    Result<Owned<Command>> cmd = own<Command>(ctx.runtime(), "test.heldSet#impl", impl);
    if (!cmd.ok()) {
      return cmd.status();
    }
    const CommandDef *def = ctx.runtime().ext<CommandRegistry>().find("test.heldSet");
    return runUndoable(ctx, *def, std::move(cmd).value(), gesture).status();
  };
}

/* Two blocks with the struct test.Held: `held`, whose block type has a handler, and
 * `bare`, whose type has none. In each, `value` has a member handler, `quiet` is NoUndo,
 * and `inner.depth` is in a nested struct. `hctx` is rooted at both. */
struct HeldSetup : Setup {
  BlockHandle held, bare;
  std::unique_ptr<Context> hctx;

  HeldSetup()
  {
    g_calls.clear();
    Runtime &rt = w.rt;
    test_assert(addNativeCommand<HeldSet>(rt, CommandDef("test.heldSet")).ok());
    ApiRegistry &reg = rt.ext<ApiRegistry>();
    ApiStruct inner("test.HeldInner");
    inner.addField(PropertyDef::floatProp("depth"), &HeldInner::depth);
    test_assert(reg.add(std::move(inner)).ok());
    ApiStruct st("test.Held");
    st.addField(PropertyDef::floatProp("value"), &HeldData::value)
        .undoHandler(heldHandler("member"));
    st.addField(PropertyDef::floatProp("plain"), &HeldData::plain);
    st.addField(PropertyDef::floatProp("quiet").access(PropAccess::NoUndo),
                &HeldData::quiet);
    PointerAccessor in;
    in.get = [](const PointerRef &self, Context &) {
      return PointerRef{&static_cast<HeldData *>(self.data)->inner,
                        StructId::of("test.HeldInner"),
                        OwnerKey()};
    };
    st.addPointer(PropertyDef::pointerProp("inner", StructId::of("test.HeldInner")),
                  std::move(in));
    test_assert(reg.add(std::move(st)).ok());
    held = addHeld("test.Held", heldHandler("block"));
    bare = addHeld("test.Bare", SetUndoFn());

    ApiStruct root("test.HeldRoot");
    for (const char *name : {"held", "bare"}) {
      const BlockHandle h = std::string(name) == "held" ? held : bare;
      PointerAccessor p;
      p.get = [h](const PointerRef &, Context &c) {
        return blockRef(*c.library(), h, StructId::of("test.Held"));
      };
      root.addPointer(PropertyDef::pointerProp(name, StructId::of("test.Held")),
                      std::move(p));
    }
    test_assert(reg.add(std::move(root)).ok());
    static int unused = 0;
    test_assert(reg.addRuntimeOwner("heldRoot",
                                    StructId::of("test.HeldRoot"),
                                    []() { return static_cast<void *>(&unused); })
                    .ok());
    hctx = std::make_unique<Context>(&rt, &w.lib, reg.runtimeOwner("heldRoot"));
    hctx->setExecutor(&ex);
  }
  BlockHandle addHeld(const char *type, SetUndoFn setUndo)
  {
    Runtime &rt = w.rt;
    const std::string impl = std::string(type) + "#provider";
    test_assert((registerImpl<BlockProvider, HeldProvider>(rt, impl).ok()));
    Result<Owned<BlockProvider>> p =
        own<BlockProvider>(rt, impl, litestl::alloc::New<HeldProvider>("provider"));
    test_assert(p.ok());
    BlockTypeInfo info;
    info.name = type;
    info.client = ClientId::of(kCoredccClient);
    info.dataStruct = StructId::of("test.Held");
    info.setUndo = std::move(setUndo);
    test_assert(rt.ext<BlockTypeRegistry>().add(info, std::move(p).value()).ok());
    Result<BlockHandle> h =
        w.lib.create(TypeId::of(type), type, litestl::alloc::New<HeldData>("HeldData"));
    test_assert(h.ok());
    return *h;
  }
  HeldData &data(BlockHandle h)
  {
    return *static_cast<HeldData *>(w.lib.data(h));
  }
  Status set(const char *path, double v, uint64_t gesture = 0)
  {
    return setValueUndo(*hctx, path, PropValue::ofFloat(v), gesture);
  }
  const char *headName()
  {
    CommandRecord *h = history.head();
    return h ? h->def().name().c_str() : "";
  }
};

static void test_undo_handlers()
{
  HeldSetup s;
  /* A member's handler replaces core.property.set, under a block type without one. */
  test_assert(s.set("bare.value", 2).ok() && s.data(s.bare).value == 2);
  test_assert(g_calls.size() == 1 && g_calls[0].which == "member" &&
              g_calls[0].path == "bare.value" && g_calls[0].gesture == 0);
  test_assert(s.history.size() == 1 && strcmp(s.headName(), "test.heldSet") == 0);
  /* A block type's, for a member without one, through nested structs too. */
  test_assert(s.set("held.plain", 3).ok() && s.data(s.held).plain == 3);
  test_assert(s.set("held.inner.depth", 4).ok() && s.data(s.held).inner.depth == 4);
  test_assert(g_calls.size() == 3 && g_calls[1].which == "block" &&
              g_calls[2].which == "block" && g_calls[2].path == "held.inner.depth");
  test_assert(s.history.size() == 3 && strcmp(s.headName(), "test.heldSet") == 0);
  /* Neither: core.property.set. */
  test_assert(s.set("bare.plain", 5).ok() && s.data(s.bare).plain == 5);
  test_assert(s.set("bare.inner.depth", 5).ok());
  test_assert(g_calls.size() == 3 && strcmp(s.headName(), kSetPropertyCommand) == 0);
  /* The member's handler wins over its block type's. */
  test_assert(s.set("held.value", 6).ok() && g_calls.back().which == "member");
  /* So does a member's NoUndo: set directly, with no handler and no record. */
  const int size = s.history.size();
  test_assert(s.set("held.quiet", 7).ok() && s.data(s.held).quiet == 7);
  test_assert(g_calls.size() == 4 && s.history.size() == size);
  /* The handler gets the gesture, and runUndoable gives it to the record. */
  const uint64_t g = beginGesture(s.w.rt);
  test_assert(s.set("held.plain", 8, g).ok() && g_calls.back().gesture == g);
  test_assert(s.history.head() && s.history.head()->gesture() == g);
  /* Undone and redone by the handler's commands. */
  test_assert(s.ex.undo(*s.hctx).ok() && s.data(s.held).plain == 3);
  test_assert(s.ex.redo(*s.hctx).ok() && s.data(s.held).plain == 8);
  while (s.history.canUndo()) {
    test_assert(s.ex.undo(*s.hctx).ok());
  }
  test_assert(s.data(s.bare).value == 0 && s.data(s.held).plain == 0 &&
              s.data(s.held).inner.depth == 0 && s.data(s.bare).plain == 0);
  test_assert(s.data(s.held).quiet == 7); /* NoUndo */
  /* What doesn't resolve never reaches a handler. */
  test_assert(s.set("held.nope", 1).code() == StatusCode::NotFound &&
              g_calls.size() == 5);
  /* Inside a command's exec, the handler's command is its sub-command. */
  const CommandDef *parent = addBodyCommand(s.w.rt, "test.body", true);
  g_bodies[0] = [](Context &ctx) {
    return setValueUndo(ctx, "held.plain", PropValue::ofFloat(9));
  };
  PropertyBag in = parent->newInputs();
  test_assert(in.set("body", PropValue::ofInt(0)).ok());
  test_assert(s.ex.run(*s.hctx, *parent, std::move(in)).ok());
  test_assert(s.history.head()->subCount() == 1 &&
              strcmp(s.history.head()->sub(0).def().name().c_str(), "test.heldSet") == 0);
}

/* cancelGesture follows records' gesture, which any runUndoable command has. */
static void test_cancel_gesture_records()
{
  HeldSetup s;
  Runtime &rt = s.w.rt;
  const uint64_t g = beginGesture(rt);
  test_assert(s.set("held.plain", 1).ok()); /* not the gesture's: stays */
  for (int i = 1; i <= 3; i++) {
    test_assert(s.set("held.plain", 10 * i, g).ok() && s.set("bare.value", i, g).ok());
  }
  test_assert(s.history.size() == 7 && strcmp(s.headName(), "test.heldSet") == 0);
  test_assert(cancelGesture(*s.hctx, g).ok());
  test_assert(s.data(s.held).plain == 1 && s.data(s.bare).value == 0);
  test_assert(s.history.size() == 1 && !s.history.canRedo());

  /* A record holding the gesture's records as sub-commands: refused, nothing changed. */
  const CommandDef *parent = addBodyCommand(rt, "test.body", true);
  const uint64_t h = beginGesture(rt);
  g_bodies[0] = [h](Context &ctx) {
    return setValueUndo(ctx, "held.plain", PropValue::ofFloat(5), h);
  };
  PropertyBag in = parent->newInputs();
  test_assert(in.set("body", PropValue::ofInt(0)).ok());
  test_assert(s.ex.run(*s.hctx, *parent, std::move(in)).ok());
  test_assert(s.history.head()->gesture() == 0 &&
              s.history.head()->sub(0).gesture() == h);
  const Status inside = cancelGesture(*s.hctx, h);
  test_assert(inside.code() == StatusCode::FailedPrecondition &&
              hasMsg(inside, "inside 'test.body'"));
  test_assert(s.data(s.held).plain == 5 && s.history.size() == 2);
  /* One with neither is left alone. */
  test_assert(cancelGesture(*s.hctx, g).ok() && s.history.size() == 2);
}

/* Records innermost() in its exec, and runs itself as a sub-command while `depth` > 0. */
static std::vector<const CommandRecord *> g_innermost;
struct Probe {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    g_innermost.push_back(ctx.executor()->innermost());
    const int64_t depth = inputInt(ctx, "depth");
    if (depth == 0) {
      return Status();
    }
    const CommandDef *self = ctx.runtime().ext<CommandRegistry>().find("test.probe");
    PropertyBag in = self->newInputs();
    test_assert(in.set("depth", PropValue::ofInt(depth - 1)).ok());
    return ctx.executor()->runSub(ctx, *self, std::move(in)).status();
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
    BIND_COMMAND_CORE(st);
    return st;
  }
};

/* innermost(): the record whose exec runs, the sub-command's inside it. */
static void test_innermost()
{
  Setup s;
  const CommandDef *probe = *addNativeCommand<Probe>(
      s.w.rt, CommandDef("test.probe").input(PropertyDef::intProp("depth")));
  g_innermost.clear();
  test_assert(s.ex.innermost() == nullptr);
  PropertyBag in = probe->newInputs();
  test_assert(in.set("depth", PropValue::ofInt(1)).ok());
  test_assert(s.ex.run(s.ctx, *probe, std::move(in)).ok());
  test_assert(s.ex.innermost() == nullptr && g_innermost.size() == 2);
  const CommandRecord *top = &s.history.at(0);
  test_assert(g_innermost[0] == top && g_innermost[1] != top &&
              g_innermost[1] != nullptr);
  test_assert(top->subCount() == 1);
  /* Redo runs the exec again (Probe has no redo slot): the record itself is innermost. */
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.redo(s.ctx).ok());
  test_assert(g_innermost.size() == 4 && g_innermost[2] == top);
  test_assert(g_innermost[3] != top && g_innermost[3] != nullptr);
}

int main()
{
  test_set_value_undo();
  test_save();
  test_invoke_and_last_used();
  test_last_used_unknown();
  test_cancel_gesture();
  test_command_defaults_path();
  test_literals();
  test_registration();
  test_undo_handlers();
  test_cancel_gesture_records();
  test_innermost();
  return test_end();
}
