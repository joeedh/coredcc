/* CommandRegistry::replace and remove themselves: what they check, when they are Busy,
 * whose commands they may take, and what the lists, aliases, names and kits show after.
 * What becomes of the history is in test_command_replace.cc. */
#include "replace_fixture.h"

#include "coredcc/base/kit.h"

test_init;

/* ---- lists, generations, names ---- */

static void test_lists()
{
  Replacing s;
  const int size = s.reg.size();
  int at = 0;
  while (&s.reg.at(at) != s.add) {
    at++;
  }
  const CommandDef *after = &s.reg.at(at + 1);
  test_assert(s.add->generation() == 1 && !s.add->retired());
  test_assert(CommandDef("test.loose").generation() == 0);

  /* At the old one's place, under the same id. */
  const CommandDef *two = s.replaceAdd();
  test_assert(s.reg.size() == size && &s.reg.at(at) == two && &s.reg.at(at + 1) == after);
  test_assert(s.reg.find("test.add") == two && two->generation() == 2 && !two->retired());
  test_assert(s.add->retired() && s.add->generation() == 1 && s.add->id() == two->id());
  test_assert(s.add->implType() == TypeId::of("test.add#impl"));
  test_assert(two->implType() == TypeId::of("test.add#impl@2"));

  /* A def made from a retired one is a new one. */
  const CommandDef *three = checked(replaceNativeCommand<AddCount>(s.rt, *s.add));
  test_assert(three->generation() == 3 && !three->retired() && two->retired());

  /* Out of the lists; the order of the others stays. */
  test_assert(s.reg.remove("test.add").ok() && three->retired());
  test_assert(s.reg.size() == size - 1 && &s.reg.at(at) == after);
  test_assert(!s.reg.find("test.add"));
  test_assert(s.reg.remove("test.add").code() == StatusCode::NotFound);
  test_assert(replaceNativeCommand<AddTen>(s.rt, addTenDef()).status().code() ==
              StatusCode::NotFound);
  test_assert(s.reg.unknown("test.add").suggestions().size() == 0 ||
              std::string(s.reg.unknown("test.add").suggestions()[0].c_str()) !=
                  "test.add");

  /* Registered again, the count goes on: its implementation needs an unused name. */
  const CommandDef *four = checked(addNativeCommand<AddCount>(
      s.rt, CommandDef("test.add").input(PropertyDef::intProp("amount"))));
  test_assert(four->generation() == 4 && &s.reg.at(size - 1) == four);
  test_assert(four->implType() == TypeId::of("test.add#impl@4"));
  test_assert(s.clean());
}

/* What replaces is checked as what is added, and a refusal changes nothing: the same
 * replacement passes once it is right. */
static void test_checks()
{
  Replacing s;
  const auto refused = [&](const Status &r, StatusCode code, const char *why) {
    if (r.code() != code || !hasMsg(r, why)) {
      fprintf(stderr, "not '%s': %s\n", why, r.message());
      return false;
    }
    return s.reg.find("test.add") == s.add && !s.add->retired();
  };
  test_assert(refused(s.reg.replace(CommandDef("")).status(),
                      StatusCode::InvalidArgument,
                      "an empty id"));
  test_assert(refused(s.reg.replace(CommandDef("test.ad")).status(),
                      StatusCode::NotFound,
                      "no command 'test.ad'"));
  test_assert(s.reg.replace(CommandDef("test.ad")).status().suggestions().size() > 0);
  test_assert(refused(s.reg.replace(CommandDef("test.add")).status(),
                      StatusCode::InvalidArgument,
                      "no implementation"));
  test_assert(refused(replaceNativeCommand<AddTen>(s.rt,
                                                   CommandDef("test.add")
                                                       .input(PropertyDef::intProp("a"))
                                                       .input(PropertyDef::intProp("a")))
                          .status(),
                      StatusCode::AlreadyExists,
                      "input"));
  test_assert(refused(replaceNativeCommand<AddTen>(
                          s.rt, CommandDef("test.add").flags(CommandFlags::Interactive))
                          .status(),
                      StatusCode::InvalidArgument,
                      "redo slot"));
  test_assert(s.replaceAdd()->generation() == 2 && s.clean());
}

/* An alias goes on naming the id, whatever is registered under it. The registry's own
 * calls take the id itself. */
static void test_aliases()
{
  Replacing s;
  test_assert(s.reg.addAlias("old.add", "test.add").ok());
  const CommandDef *two = s.replaceAdd();
  test_assert(s.reg.find("old.add") == two);
  const Status byAlias = s.reg.remove("old.add");
  test_assert(byAlias.code() == StatusCode::InvalidArgument &&
              hasMsg(byAlias, "'test.add'"));
  test_assert(s.reg.replace(CommandDef("old.add")).status().code() ==
              StatusCode::InvalidArgument);
  test_assert(s.reg.remove("test.add").ok() && !s.reg.find("old.add"));
  test_assert(invoke(s.ctx, "old.add()").status().code() == StatusCode::NotFound);
  /* The old id isn't free, though what it names is gone. */
  test_assert(addNativeCommand<AddTen>(s.rt, CommandDef("old.add")).status().code() ==
              StatusCode::AlreadyExists);
  const CommandDef *back = checked(addNativeCommand<AddTen>(s.rt, addTenDef()));
  test_assert(s.reg.find("old.add") == back && invoke(s.ctx, "old.add(tens=2)").ok());
  test_assert(s.w.tool.count == 24 && s.clean());
}

/* Code that kept a pointer to the old def can't run it: neither its inputs nor its
 * implementation are the command's any more. */
static void test_retired_run()
{
  Replacing s;
  const CommandDef *now = s.replaceAdd();
  const auto refused = [](const Status &r, const char *why) {
    return r.code() == StatusCode::FailedPrecondition && hasMsg(r, why);
  };
  test_assert(refused(s.runAdd(1).status(), "'test.add' was replaced"));
  test_assert(refused(s.ex.canRun(s.ctx, *s.add, s.add->newInputs()), "was replaced"));
  test_assert(refused(s.ex.beginInteractive(s.ctx, *s.add, s.add->newInputs()),
                      "isn't interactive"));
  g_bodies[0] = [&](Context &ctx) { return runSubOf(ctx, *s.add); };
  test_assert(refused(s.run(s.plain, 0), "'test.add' was replaced"));
  /* An instance made elsewhere is discarded, as in every refused run. */
  g_log.clear();
  Result<Owned<Command>> made = s.add->instantiate(s.rt);
  test_assert(made.ok());
  test_assert(
      refused(s.ex.runInstance(s.ctx, *s.add, std::move(made).value(), s.add->newInputs())
                  .status(),
              "was replaced"));
  test_assert(g_log == "discard;");
  test_assert(s.reg.remove("test.add").ok());
  test_assert(refused(s.ex.run(s.ctx, *now, now->newInputs()).status(), "was removed"));
  test_assert(s.w.tool.count == 4 && s.history.size() == 0 && s.clean());
}

/* ---- Busy ---- */

/* Both are Busy now, and change nothing. */
static void expectBusy(Replacing &s, const char *why)
{
  const Status r = s.reg.remove("test.add");
  test_assert(r.code() == StatusCode::Busy);
  if (!hasMsg(r, why)) {
    fprintf(stderr, "not '%s': %s\n", why, r.message());
    test_assert(false);
  }
  test_assert(replaceNativeCommand<AddTen>(s.rt, addTenDef()).status().code() ==
              StatusCode::Busy);
  test_assert(s.reg.replace(addTenDef()).status().code() == StatusCode::Busy);
  test_assert(s.reg.find("test.add") == s.add && !s.add->retired());
}

/* Tries it in every slot that runs. */
struct Meddler {
  static inline Replacing *world = nullptr;
  static inline int tries = 0;
  static void meddle()
  {
    tries++;
    expectBusy(*world, "a command is running");
  }
  Status canRun(Context &) const
  {
    meddle();
    return Status();
  }
  Status exec(Context &)
  {
    meddle();
    return Status();
  }
  void undo(Context &)
  {
    meddle();
  }
  Status redo(Context &)
  {
    meddle();
    return Status();
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
    if (world) {
      meddle();
    }
  }
  static lbt::Struct<Meddler> *defineBindings()
  {
    auto *st = new lbt::Struct<Meddler>("test::Meddler", sizeof(Meddler));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

static void test_busy()
{
  Replacing s;
  Meddler::world = &s;
  Meddler::tries = 0;
  const CommandDef *meddle =
      checked(addNativeCommand<Meddler>(s.rt, CommandDef("test.meddle")));
  test_assert(s.ex.run(s.ctx, *meddle, meddle->newInputs()).ok());
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.redo(s.ctx).ok());
  /* A history that is driven without its executor. */
  test_assert(s.history.undo(s.ctx).ok() && s.history.redo(s.ctx).ok());
  test_assert(Meddler::tries == 6);
  /* A new step drops the undone one, and discards it. */
  test_assert(s.ex.undo(s.ctx).ok() && s.runAdd(1).ok() && s.ex.undo(s.ctx).ok());
  test_assert(Meddler::tries == 8);
  /* A sub-command, seen from another executor's point of view: all of the Runtime's
   * executors count. */
  LinearHistory history;
  {
    CommandExecutor other(&s.rt, &history);
    Context ctx = s.w.context();
    ctx.setExecutor(&other);
    test_assert(other.beginGroup(ctx, "group").ok());
    expectBusy(s, "a group is open");
    test_assert(other.endGroup(ctx).ok());
    test_assert(other.beginInteractive(ctx, *s.drag, s.drag->newInputs()).ok());
    expectBusy(s, "an interactive command (test.drag) is open");
    test_assert(other
                    .updateInteractive(ctx,
                                       [&](Context &, Command &) {
                                         expectBusy(s, "a command is running");
                                         return Status();
                                       })
                    .ok());
    test_assert(other.cancel(ctx).ok());
    test_assert(other.beginInteractive(ctx, *s.drag, s.drag->newInputs()).ok());
  } /* the executor cancels the drag, and is no longer asked */
  test_assert(s.reg.executors()->all.size() == 1);
  test_assert(s.ex.beginGroup(s.ctx, "group").ok());
  expectBusy(s, "a group is open");
  test_assert(s.ex.endGroup(s.ctx).ok());
  {
    EvaluationScope scope(s.rt);
    expectBusy(s, "graph");
  }
  /* None of the refusals used up anything. */
  test_assert(s.replaceAdd()->generation() == 2 && s.clean());
  Meddler::world = nullptr;
}

/* ---- kits ---- */

static const Kit *addKit(Runtime &rt, const char *id)
{
  KitDef def(id);
  def.registerFn([](Runtime &) { return Status(); });
  Result<const Kit *> kit = rt.kits().add(std::move(def));
  test_assert(kit.ok());
  return *kit;
}

static bool owns(const KitRegistry &kits, const Kit &kit, const char *id)
{
  bool found = false;
  kits.forEachOwned(kit, [&](std::string_view registry, std::string_view name) {
    found = found || (registry == CommandRegistry::kExtName && name == id);
  });
  return found;
}

static void test_kits()
{
  Replacing s;
  KitRegistry &kits = s.rt.kits();
  const Kit *one = addKit(s.rt, "one");
  const Kit *two = addKit(s.rt, "two");
  const CommandDef def("kit.command");
  const CommandDef *first = nullptr;
  {
    KitScope scope(s.rt, one);
    first = checked(addNativeCommand<Refuse>(s.rt, def));
  }
  test_assert(kits.ownerOf<CommandRegistry>("kit.command") == one);
  const auto refused = [&] {
    const Status r = s.reg.remove("kit.command");
    const Status p = replaceNativeCommand<Refuse>(s.rt, def).status();
    return r.code() == StatusCode::FailedPrecondition && hasMsg(r, "kit 'one'") &&
           p.code() == StatusCode::FailedPrecondition && hasMsg(p, "kit 'one'") &&
           s.reg.find("kit.command") == first;
  };
  test_assert(refused()); /* with no scope open */
  {
    KitScope scope(s.rt, two);
    test_assert(refused());
    /* Nor may a kit take one that nobody owns. */
    const Status r = s.reg.remove("test.add");
    test_assert(r.code() == StatusCode::FailedPrecondition && hasMsg(r, "no kit"));
  }
  kits.setStrict();
  test_assert(s.reg.remove("kit.command").code() == StatusCode::FailedPrecondition);
  test_assert(s.reg.remove("test.add").code() == StatusCode::FailedPrecondition);
  const int owned = one->ownedCount();
  {
    KitScope scope(s.rt, one);
    checked(replaceNativeCommand<Refuse>(s.rt, def));
    test_assert(owns(kits, *one, "kit.command") && one->ownedCount() == owned);
    test_assert(s.reg.remove("kit.command").ok());
  }
  /* Nobody's now, so another kit may register it, and then the first can't take it. */
  test_assert(!owns(kits, *one, "kit.command") && one->ownedCount() == owned - 1);
  test_assert(kits.ownerOf<CommandRegistry>("kit.command") == nullptr);
  {
    KitScope scope(s.rt, two);
    test_assert(checked(addNativeCommand<Refuse>(s.rt, def))->generation() == 3);
  }
  test_assert(kits.ownerOf<CommandRegistry>("kit.command") == two &&
              owns(kits, *two, "kit.command"));
  {
    KitScope scope(s.rt, one);
    test_assert(hasMsg(s.reg.remove("kit.command"), "kit 'two'"));
  }
  test_assert(s.clean());
}

/* An entry that nobody owns is given up in the ledger too. */
static void test_unowned()
{
  Replacing s;
  const KitRegistry &kits = s.rt.kits();
  const int unowned = kits.unownedCount();
  test_assert(s.reg.remove("test.add").ok() && kits.unownedCount() == unowned - 1);
  checked(addNativeCommand<AddTen>(s.rt, addTenDef()));
  test_assert(kits.unownedCount() == unowned && s.clean());
}

/* An executor may outlive the Runtime's extensions, as a host's member can. */
static void test_executor_outlives()
{
  std::unique_ptr<CommandExecutor> ex;
  {
    Runtime rt;
    ex = std::make_unique<CommandExecutor>(&rt, nullptr);
    test_assert(checked(addNativeCommand<Refuse>(rt, CommandDef("test.a"))));
    test_assert(rt.ext<CommandRegistry>().remove("test.a").ok());
  }
  ex.reset();
  test_assert(true);
}

int main()
{
  test_lists();
  test_checks();
  test_aliases();
  test_retired_run();
  test_busy();
  test_kits();
  test_unowned();
  test_executor_outlives();
  return test_end();
}
