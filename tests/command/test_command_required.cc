/* What the executor checks from plan 13 O3 (docs/plans/2026-12-02-optional-props.md
 * §4.2, §4.3): required inputs in start, rerunHead and invocations, a refused instance
 * discarded, a remembered value filling a required input, a command's outputs after its
 * exec (a run, a redo and an interactive commit), and Pointer members that aren't
 * Optional. */
#include "command_fixture.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/base/text.h"

#include <cstring>
#include <string>

test_init;

using litestl::util::Vector;

namespace {

PropertyDef optional(PropertyDef d)
{
  return d.access(PropAccess::Optional);
}

bool hasCode(const Status &s, StatusCode code)
{
  if (s.code() != code) {
    fprintf(stderr, "wanted code %d, got '%s'\n", int(code), s.ok() ? "ok" : s.message());
  }
  return s.code() == code;
}

template <class T> bool hasCode(const Result<T> &r, StatusCode code)
{
  return hasCode(r.status(), code);
}

bool says(const Status &s, const char *text)
{
  const bool found = !s.ok() && strstr(s.message(), text) != nullptr;
  if (!found) {
    fprintf(stderr, "wanted '%s', got '%s'\n", text, s.ok() ? "ok" : s.message());
  }
  return found;
}

template <class T> bool says(const Result<T> &r, const char *text)
{
  return says(r.status(), text);
}

/* A pointer to a block that needn't exist: the required check comes before canRun. */
PropValue somePointer(BlockId id = BlockId{ClientId::of("x"), {1, 1}})
{
  StableRef r;
  r.owner = OwnerKey::ofBlock(id);
  return PropValue::ofPointer(r);
}

/* ---- req.take: required inputs ---- */

struct TakeLog {
  int canRuns = 0, execs = 0, undos = 0, discards = 0;
  PropValue n;
};
TakeLog g_take;

struct Take {
  Status canRun(Context &) const
  {
    g_take.canRuns++;
    return Status();
  }
  Status exec(Context &ctx)
  {
    g_take.execs++;
    g_take.n = *ctx.inputs()->get("n");
    return Status();
  }
  void undo(Context &)
  {
    g_take.undos++;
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
    g_take.discards++;
  }
  static lbt::Struct<Take> *defineBindings()
  {
    auto *st = new lbt::Struct<Take>("test::RequiredTake", sizeof(Take));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

/* req.count's: an implementation per def. */
struct TakeCount : Take {
  static lbt::Struct<TakeCount> *defineBindings()
  {
    auto *st = new lbt::Struct<TakeCount>("test::RequiredCount", sizeof(TakeCount));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

/* ---- req.out: a command's outputs ---- */

enum class Write { Value, Undefined, Unset };

/* What the next req.out exec does, and what happened. */
struct OutScript {
  Write target = Write::Value; /* the Pointer output */
  Write n = Write::Value;      /* the Int output */
  bool sub = false;            /* runs test.add after its own edit */
  bool make = false;           /* makes a mesh itself (it has no redo slot) */
  Status wrote;                /* what writing Undefined to `target` returned */
  int execs = 0, undos = 0;
  BlockId made;
};
OutScript g_out;

/* Adds 10 to tool.count itself, then writes its outputs, last, as command.h says. Its
 * undo puts the count back. No redo slot: a redo runs exec again. */
struct Out {
  int64_t before = 0;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    g_out.execs++;
    before = count(ctx);
    setCount(ctx, before + 10);
    if (g_out.sub) { /* undone before this one's undo */
      CDCC_TRY(runSubOf(ctx, *ctx.runtime().ext<CommandRegistry>().find("test.add")));
    }
    if (g_out.make) {
      Library &lib = *ctx.library();
      Result<BlockHandle> h =
          lib.create(kMeshType, "made", litestl::alloc::New<Mesh>("Mesh"));
      CDCC_TRY(h.status());
      g_out.made = lib.get(*h)->id();
    }
    PropertyBag &out = *ctx.outputs();
    if (g_out.target == Write::Value) {
      CDCC_TRY(out.set("target", somePointer()));
    } else if (g_out.target == Write::Undefined) {
      g_out.wrote = out.set("target", PropValue());
    }
    if (g_out.n == Write::Value) {
      CDCC_TRY(out.set("n", PropValue::ofInt(7)));
    } else if (g_out.n == Write::Undefined) {
      out.set("n", PropValue()).ignore();
    }
    return Status();
  }
  void undo(Context &ctx)
  {
    g_out.undos++;
    setCount(ctx, before);
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  static lbt::Struct<Out> *defineBindings()
  {
    auto *st = new lbt::Struct<Out>("test::RequiredOut", sizeof(Out));
    BIND_COMMAND_CORE(st);
    return st;
  }
};

/* The same, registered NoUndo: an implementation per def. */
struct OutQuiet : Out {
  static lbt::Struct<OutQuiet> *defineBindings()
  {
    auto *st = new lbt::Struct<OutQuiet>("test::RequiredOutQuiet", sizeof(OutQuiet));
    BIND_COMMAND_CORE(st);
    return st;
  }
};

/* ---- req.drag: an interactive command's outputs ---- */

enum class Phase { Exec, Update, Finish, Never };

struct DragScript {
  Phase phase = Phase::Finish; /* where it writes its output */
  bool undefined = false;      /* writes Undefined there, ignoring the error */
  int undos = 0;
};
DragScript g_drag;

struct OutDrag {
  int64_t before = 0;
  Status canRun(Context &) const
  {
    return Status();
  }
  static void write(Context &ctx, Phase now)
  {
    if (g_drag.phase == now) {
      ctx.outputs()
          ->set("n", g_drag.undefined ? PropValue() : PropValue::ofInt(3))
          .ignore();
    }
  }
  Status exec(Context &ctx)
  {
    before = count(ctx);
    setCount(ctx, before + 1);
    write(ctx, Phase::Exec);
    return Status();
  }
  Status finishInteractive(Context &ctx)
  {
    write(ctx, Phase::Finish);
    return Status();
  }
  void undo(Context &ctx)
  {
    g_drag.undos++;
    setCount(ctx, before);
  }
  Status redo(Context &ctx)
  {
    setCount(ctx, before + 1);
    return Status();
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  static lbt::Struct<OutDrag> *defineBindings()
  {
    auto *st = new lbt::Struct<OutDrag>("test::RequiredDrag", sizeof(OutDrag));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, finishInteractive, MARGS("ctx"));
    return st;
  }
};

struct ReqSetup : Setup {
  const CommandDef *take = nullptr;
  const CommandDef *count1 = nullptr;
  const CommandDef *out = nullptr;
  const CommandDef *quiet = nullptr;
  const CommandDef *drag = nullptr;

  ReqSetup()
  {
    g_take = TakeLog();
    g_out = OutScript();
    g_drag = DragScript();
    Runtime &rt = w.rt;
    take = *addNativeCommand<Take>(
        rt,
        CommandDef("req.take")
            .input(PropertyDef::intProp("n"))
            .input(PropertyDef::pointerProp("p", StructId()))
            .input(optional(PropertyDef::pointerProp("opt", StructId())))
            .input(PropertyDef::intProp("d").defaultValue(PropValue::ofInt(3))));
    count1 = *addNativeCommand<TakeCount>(
        rt, CommandDef("req.count").input(PropertyDef::intProp("n")));
    const auto outputs = [](CommandDef def) {
      def.output(PropertyDef::pointerProp("target", StructId()))
          .output(PropertyDef::intProp("n"))
          .output(optional(PropertyDef::intProp("maybe")))
          .output(PropertyDef::intProp("dflt").defaultValue(PropValue::ofInt(1)));
      return def;
    };
    out = *addNativeCommand<Out>(rt, outputs(CommandDef("req.out")));
    quiet = *addNativeCommand<OutQuiet>(
        rt, outputs(CommandDef("req.outQuiet").flags(CommandFlags::NoUndo)));
    drag = *addNativeCommand<OutDrag>(rt,
                                      CommandDef("req.drag")
                                          .flags(CommandFlags::Interactive)
                                          .output(PropertyDef::intProp("n")));
  }
  PropertyBag takeInputs(bool n, bool p)
  {
    PropertyBag in = take->newInputs();
    if (n) {
      test_assert(in.set("n", PropValue::ofInt(4)).ok());
    }
    if (p) {
      test_assert(in.set("p", somePointer()).ok());
    }
    return in;
  }
};

} // namespace

/* A required input that wasn't given refuses the run in start, before the command's
 * canRun: so canRun answers no too, and a given instance is discarded. */
static void test_required_inputs()
{
  ReqSetup s;
  for (const bool n : {false, true}) {
    for (const bool p : {false, true}) {
      g_take = TakeLog();
      const Status can = s.ex.canRun(s.ctx, *s.take, s.takeInputs(n, p));
      Result<PropertyBag> ran = s.ex.run(s.ctx, *s.take, s.takeInputs(n, p));
      if (n && p) {
        test_assert(can.ok() && ran.ok() && g_take.execs == 1);
        continue;
      }
      const char *want = !n ? "'req.take' needs input 'n'" : "'req.take' needs input 'p'";
      test_assert(hasCode(can, StatusCode::FailedPrecondition) && says(can, want));
      test_assert(hasCode(ran, StatusCode::FailedPrecondition) && says(ran, want));
      test_assert(g_take.canRuns == 0 && g_take.execs == 0);
      /* The factory's instance was made after the check: none to discard. */
      test_assert(g_take.discards == 0);
    }
  }
  /* An Optional one and one with a default may be left out; Undefined on the Optional
   * one is "given as unset", and on a required one is refused by the bag. */
  PropertyBag in = s.takeInputs(true, true);
  test_assert(in.set("opt", PropValue()).ok());
  test_assert(hasCode(in.set("p", PropValue()), StatusCode::InvalidArgument));
  test_assert(in.wasSet(in.indexOf("p")) && s.ex.run(s.ctx, *s.take, std::move(in)).ok());

  /* An instance run that is refused discards the instance it was handed, once. */
  g_take = TakeLog();
  Result<Owned<Command>> cmd = s.take->instantiate(s.w.rt);
  test_assert(cmd.ok());
  Result<PropertyBag> refused =
      s.ex.runInstance(s.ctx, *s.take, std::move(cmd).value(), s.take->newInputs());
  test_assert(says(refused, "'req.take' needs input 'n'"));
  test_assert(g_take.discards == 1 && g_take.canRuns == 0 && g_take.execs == 0);
  test_assert(!s.w.rt.hasStickyError());
}

/* Invocations: "" for a Pointer is no pointer, which bagFor refuses for one that isn't
 * Optional, before start; a remembered value fills a required input. */
static void test_invocations()
{
  ReqSetup s;
  std::string p = " p=";
  appendQuoted(p, formatRef(s.w.rt, somePointer().asPointer()));
  test_assert(invoke(s.ctx, "req.take(n=1" + p + ")").ok() && g_take.execs == 1);
  Result<PropertyBag> empty = invoke(s.ctx, "req.take(n=1 p='')");
  test_assert(hasCode(empty, StatusCode::InvalidArgument) &&
              says(empty, "p: needs a value (it isn't Optional)"));
  test_assert(
      hasCode(canInvoke(s.ctx, "req.take(n=1 p='')"), StatusCode::InvalidArgument));
  test_assert(g_take.canRuns == 1 && g_take.execs == 1);
  test_assert(invoke(s.ctx, "req.take(n=1 opt=''" + p + ")").ok() && g_take.execs == 2);
  /* Leaving it out is start's refusal. */
  test_assert(says(invoke(s.ctx, "req.take(n=1)"), "'req.take' needs input 'p'"));

  /* req.count's `n` isn't remembered yet, then is. */
  LastUsedStore &lu = s.w.rt.ext<LastUsedStore>();
  lu.forget(*s.count1);
  test_assert(says(invoke(s.ctx, "req.count"), "'req.count' needs input 'n'"));
  test_assert(lu.set(*s.count1, "n", PropValue::ofInt(5)).ok());
  test_assert(invoke(s.ctx, "req.count").ok() && g_take.n == PropValue::ofInt(5));
  test_assert(canInvoke(s.ctx, "req.count").ok());
}

/* rerunHead checks the new inputs before it undoes the head: a refusal leaves the head
 * as it was, applied and in the history. */
static void test_rerun_head()
{
  ReqSetup s;
  test_assert(s.ex.run(s.ctx, *s.take, s.takeInputs(true, true)).ok());
  CommandRecord *head = s.history.head();
  const int size = s.history.size();
  g_take = TakeLog();
  const Status r = s.ex.rerunHead(s.ctx, s.takeInputs(true, false));
  test_assert(hasCode(r, StatusCode::FailedPrecondition) &&
              says(r, "rerunHead: 'req.take' needs input 'p'"));
  test_assert(s.history.head() == head && s.history.size() == size);
  test_assert(g_take.undos == 0 && g_take.execs == 0 && g_take.discards == 0);
  /* With it, the re-run goes ahead. */
  test_assert(s.ex.rerunHead(s.ctx, s.takeInputs(true, true)).ok());
  test_assert(g_take.undos == 1 && g_take.execs == 1 && s.history.size() == size);
}

/* An exec that returned ok but got its outputs wrong fails the run: the sub-commands are
 * rolled back, its own undo runs once, and nothing reaches the history. */
static void test_outputs()
{
  struct Case {
    Write target, n;
    bool sub, make;
    StatusCode code;
    const char *says;
  };
  const Case cases[] = {
      /* Undefined written to a Pointer output: the write itself is refused. */
      {Write::Undefined,
       Write::Value,
       true,
       false,
       StatusCode::InvalidArgument,
       "'req.out' wrote no value to an output that isn't Optional: target: needs a "
       "value"},
      /* ...and when exec ignores the error. */
      {Write::Value,
       Write::Undefined,
       false,
       false,
       StatusCode::InvalidArgument,
       "'req.out' wrote no value to an output that isn't Optional: n: needs a value"},
      /* Left unset. */
      {Write::Unset,
       Write::Value,
       true,
       false,
       StatusCode::FailedPrecondition,
       "'req.out' left its output 'target' unset"},
      {Write::Value,
       Write::Unset,
       false,
       false,
       StatusCode::FailedPrecondition,
       "'req.out' left its output 'n' unset"},
      /* With blocks made in exec too: both reasons, and one undo. */
      {Write::Value,
       Write::Unset,
       false,
       true,
       StatusCode::FailedPrecondition,
       "makes blocks in its own exec: give it a redo slot (CreatedBlocks); also: "
       "'req.out' left its output 'n' unset"},
  };
  for (const Case &c : cases) {
    ReqSetup s;
    setCount(s.ctx, 100);
    g_out.target = c.target;
    g_out.n = c.n;
    g_out.sub = c.sub;
    g_out.make = c.make;
    Result<PropertyBag> r = s.ex.run(s.ctx, *s.out, s.out->newInputs());
    test_assert(hasCode(r, c.code) && says(r, c.says));
    test_assert(g_out.execs == 1 && g_out.undos == 1);
    test_assert(count(s.ctx) == 100); /* its own edit and the sub-command's, undone */
    test_assert(s.history.size() == 0 && !s.w.rt.hasStickyError());
    if (c.target == Write::Undefined) {
      test_assert(hasCode(g_out.wrote, StatusCode::InvalidArgument));
    }
    if (c.make) {
      test_assert(!s.w.lib.find(g_out.made)); /* deleted and destroyed */
    }
    test_assert(s.w.lib.validate().ok());
  }
  /* The Optional output and the one with a default may be left alone. */
  {
    ReqSetup s;
    Result<PropertyBag> r = s.ex.run(s.ctx, *s.out, s.out->newInputs());
    test_assert(r.ok() && r->get("maybe")->isUndefined() &&
                *r->get("dflt") == PropValue::ofInt(1) && g_out.undos == 0);
  }
  /* A NoUndo command fails as well, and its undo isn't called. */
  {
    ReqSetup s;
    g_out.n = Write::Unset;
    Result<PropertyBag> r = s.ex.run(s.ctx, *s.quiet, s.quiet->newInputs());
    test_assert(hasCode(r, StatusCode::FailedPrecondition) &&
                says(r, "'req.outQuiet' left its output 'n' unset"));
    test_assert(g_out.execs == 1 && g_out.undos == 0 && s.history.size() == 0);
  }
}

/* A redo that runs exec again checks the outputs that exec wrote, not the first run's:
 * a failure undoes the redo's edits, and the history keeps the record. */
static void test_redo()
{
  ReqSetup s;
  setCount(s.ctx, 100);
  test_assert(s.ex.run(s.ctx, *s.out, s.out->newInputs()).ok() && count(s.ctx) == 110);
  test_assert(s.ex.undo(s.ctx).ok() && count(s.ctx) == 100 && g_out.undos == 1);
  g_out.n = Write::Unset;
  const Status r = s.ex.redo(s.ctx);
  test_assert(hasCode(r, StatusCode::FailedPrecondition) &&
              says(r, "'req.out' left its output 'n' unset"));
  test_assert(g_out.execs == 2 && g_out.undos == 2 && count(s.ctx) == 100);
  test_assert(s.history.size() == 1 && s.history.canRedo() && !s.w.rt.hasStickyError());
  /* Then it can be redone. */
  g_out.n = Write::Value;
  test_assert(s.ex.redo(s.ctx).ok() && count(s.ctx) == 110 && g_out.execs == 3);
  test_assert(*s.history.at(0).outputs().get("n") == PropValue::ofInt(7));
}

/* An interactive command's outputs may be written in any phase, so they are checked at
 * commit; a wrong one cancels it. */
static void test_interactive()
{
  for (const Phase phase : {Phase::Exec, Phase::Update, Phase::Finish, Phase::Never}) {
    for (const bool undefined : {false, true}) {
      if (phase == Phase::Never && undefined) {
        continue;
      }
      ReqSetup s;
      setCount(s.ctx, 100);
      g_drag.phase = phase;
      g_drag.undefined = undefined;
      test_assert(s.ex.beginInteractive(s.ctx, *s.drag, s.drag->newInputs()).ok());
      test_assert(s.ex.updateInteractive(s.ctx,
                                         [](Context &ctx, Command &) {
                                           OutDrag::write(ctx, Phase::Update);
                                           return Status();
                                         })
                      .ok());
      const Status c = s.ex.commit(s.ctx);
      if (phase != Phase::Never && !undefined) {
        test_assert(c.ok() && s.history.size() == 1 && count(s.ctx) == 101);
        test_assert(*s.history.at(0).outputs().get("n") == PropValue::ofInt(3));
        continue;
      }
      test_assert(says(c,
                       undefined ? "'req.drag' wrote no value to an output"
                                 : "'req.drag' left its output 'n' unset"));
      test_assert(says(c, "so the command was cancelled"));
      test_assert(s.history.size() == 0 && count(s.ctx) == 100 && g_drag.undos == 1);
      test_assert(!s.ex.interactiveCommand() && !s.w.rt.hasStickyError());
    }
  }
}

/* ---- Pointer members that aren't Optional ---- */

namespace {

bool g_held = false;

/* A root `req.Holder` whose pointers `held` (not Optional) and `maybe` (Optional) point
 * at one `req.Target`, another runtime owner, while g_held is set. */
struct HolderWorld {
  Setup s;
  Context ctx;
  static inline int data = 0, target = 0;

  HolderWorld() : ctx(rootOf(s))
  {
    ctx.setExecutor(&s.ex);
  }
  static Context rootOf(Setup &s)
  {
    g_held = false;
    ApiRegistry &reg = s.w.rt.ext<ApiRegistry>();
    ApiStruct t("req.Target");
    ValueAccessor x;
    x.get = [](const PointerRef &, Context &) { return PropValue::ofInt(1); };
    t.add(PropertyDef::intProp("x"), std::move(x));
    test_assert(reg.add(std::move(t)).ok());
    test_assert(reg.addRuntimeOwner("reqTarget",
                                    StructId::of("req.Target"),
                                    []() { return static_cast<void *>(&target); })
                    .ok());
    ApiStruct st("req.Holder");
    for (const bool opt : {false, true}) {
      PointerAccessor a;
      a.target = StructId::of("req.Target");
      a.get = [](const PointerRef &, Context &ctx) {
        return g_held ? ctx.runtime().ext<ApiRegistry>().runtimeOwner("reqTarget")
                      : PointerRef();
      };
      a.set = [](const PointerRef &, Context &, const PointerRef &to) {
        g_held = !to.isNull();
        return Status();
      };
      PropertyDef d = PropertyDef::pointerProp(opt ? "maybe" : "held", a.target);
      st.addPointer(opt ? optional(d) : d, std::move(a));
    }
    test_assert(reg.add(std::move(st)).ok());
    test_assert(reg.addRuntimeOwner("holder",
                                    StructId::of("req.Holder"),
                                    []() { return static_cast<void *>(&data); })
                    .ok());
    return Context(&s.w.rt, &s.w.lib, reg.runtimeOwner("holder"));
  }
};

} // namespace

static void test_pointer_members()
{
  HolderWorld w;
  Context &ctx = w.ctx;
  /* A getter that gives no target is an error for one that isn't Optional. */
  test_assert(hasCode(getValue(ctx, "held"), StatusCode::Internal) &&
              says(getValue(ctx, "held"), "returned no target, and it isn't Optional"));
  test_assert(getValue(ctx, "maybe")->isUndefined());
  /* Walking through either is NotFound. */
  test_assert(hasCode(getValue(ctx, "held.x"), StatusCode::NotFound) &&
              hasCode(getValue(ctx, "maybe.x"), StatusCode::NotFound));
  g_held = true;
  Result<PropValue> to = getValue(ctx, "held");
  test_assert(to.ok() && to->tryPointer() &&
              *getValue(ctx, "held.x") == PropValue::ofInt(1));
  /* setValue of Undefined: refused for one that isn't Optional, and nothing changes. */
  test_assert(hasCode(setValue(ctx, "held", PropValue()), StatusCode::InvalidArgument) &&
              says(setValue(ctx, "held", PropValue()), "held: needs a value"));
  test_assert(g_held);
  test_assert(setValue(ctx, "maybe", PropValue()).ok() && !g_held);
  test_assert(setValue(ctx, "held", *to).ok() && g_held);
}

int main()
{
  test_required_inputs();
  test_invocations();
  test_rerun_head();
  test_outputs();
  test_redo();
  test_interactive();
  test_pointer_members();
  g_take = TakeLog();
  g_out = OutScript();
  return test_end();
}
