/* Last-used values when their command is replaced or removed: carried over by name, kept
 * as text, and never read or written through an old def. */
#include "replace_fixture.h"

#include "coredcc/api/change_bus.h"

test_init;

/* Replacing, with commandDefaults on a root of its own, as a host has it. */
struct Values : Replacing {
  LastUsedStore &store = w.rt.ext<LastUsedStore>();
  int data = 0;
  Context prefs = root();

  Context root()
  {
    ApiRegistry &api = rt.ext<ApiRegistry>();
    ApiStruct prefsRoot("Prefs");
    store.addCollectionTo(prefsRoot);
    test_assert(api.add(std::move(prefsRoot)).ok());
    test_assert(api.addRuntimeOwner("prefs",
                                    StructId::of("Prefs"),
                                    [this] { return static_cast<void *>(&data); })
                    .ok());
    return Context(&rt, nullptr, api.runtimeOwner("prefs"));
  }
  Result<PropValue> at(const char *rest)
  {
    return getValue(prefs, std::string("commandDefaults[\"test.add\"]") + rest);
  }
  bool isInt(const CommandDef &def, const char *input, int64_t want) const
  {
    const PropValue *v = store.get(def, input);
    return v && *v == PropValue::ofInt(want);
  }
};

/* By name: a value whose input is gone, or that the new input can't take, is dropped, and
 * the others are there for the next run. */
static void test_replace_by_name()
{
  Values s;
  test_assert(s.store.load("test.add(amount=5 mem=70 mode=SLOW)").ok());
  const CommandDef *now = checked(replaceNativeCommand<AddTen>(
      s.rt,
      CommandDef("test.add")
          .input(PropertyDef::intProp("tens").defaultValue(PropValue::ofInt(1)))
          .input(PropertyDef::enumProp("mode") /* the same key, another number */
                     .item("OTHER", 1)
                     .item("SLOW", 7)
                     .defaultValue(PropValue::ofEnum(1)))
          .input(PropertyDef::floatProp("amount"))
          .input(PropertyDef::boolProp("mem").defaultValue(PropValue::ofBool(false)))));
  test_assert(*s.store.get(*now, "mode") == PropValue::ofEnum(7));
  test_assert(*s.store.get(*now, "amount") == PropValue::ofFloat(5));
  test_assert(!s.store.get(*now, "mem") && !s.store.get(*now, "tens"));
  PropertyBag in = now->newInputs();
  s.store.apply(*now, in);
  test_assert(in.isSet("mode") && in.isSet("amount") && !in.isSet("mem") &&
              !in.isSet("tens"));
  test_assert(s.store.serialize().find("mem=") == std::string::npos);
  test_assert(invoke(s.ctx, "test.add(tens=2)").ok() && s.w.tool.count == 24);
  test_assert(s.isInt(*now, "tens", 2) && s.clean());
}

/* On a removal they are a line of text, as for any command that isn't registered, and
 * they are back with the command. */
static void test_remove_keeps_text()
{
  Values s;
  test_assert(s.reg.addAlias("old.add", "test.add").ok());
  test_assert(invoke(s.ctx, "old.add(amount=5 mode=SLOW)").ok());
  const std::string text = s.store.serialize();
  test_assert(text == "test.add(amount=5 mode=SLOW)\n");
  test_assert(s.reg.remove("test.add").ok());
  test_assert(s.store.serialize() == text);
  test_assert(s.store.unknownCommands().size() == 1 &&
              s.store.unknownCommands()[0] == "test.add");
  /* A later line of a file replaces it, and it can be cleared. */
  test_assert(s.store.load("test.add(amount=6)").ok());
  test_assert(s.store.serialize() == "test.add(amount=6)\n");
  const CommandDef *back = checked(addNativeCommand<AddCount>(
      s.rt, CommandDef("test.add").input(PropertyDef::intProp("amount"))));
  test_assert(s.isInt(*back, "amount", 6) && s.store.unknownCommands().size() == 0);
  test_assert(s.reg.remove("test.add").ok());
  s.store.clear();
  test_assert(s.store.serialize().empty() && s.clean());

  /* A command with nothing remembered leaves no line. */
  test_assert(s.reg.remove("test.parent").ok() && s.store.serialize().empty());
}

/* What was loaded before the command was there, and not asked for since, goes along. */
static void test_kept_line()
{
  Values s;
  test_assert(s.store.load("late.command(amount=3)").ok());
  const CommandDef def = CommandDef("late.command").input(PropertyDef::intProp("amount"));
  checked(addNativeCommand<Refuse>(s.rt, def));
  const CommandDef *two = checked(replaceNativeCommand<Refuse>(s.rt, def));
  test_assert(s.isInt(*two, "amount", 3));
  checked(replaceNativeCommand<Refuse>(s.rt, def));
  test_assert(s.reg.remove("late.command").ok());
  test_assert(s.store.serialize() == "late.command(amount=3)\n");
}

/* The store neither gives nor takes anything through an old def. */
static void test_retired_ignored()
{
  Values s;
  test_assert(s.store.load("test.add(amount=5)").ok());
  test_assert(s.at("").ok()); /* the struct of generation 1 */
  const CommandDef *now = checked(replaceNativeCommand<AddCount>(
      s.rt,
      CommandDef("test.add")
          .input(PropertyDef::stringProp("mode"))
          .input(PropertyDef::intProp("amount")))); /* at another place in the bag */
  const std::string text = s.store.serialize();
  test_assert(!s.store.get(*s.add, "amount"));
  PropertyBag in = s.add->newInputs();
  s.store.apply(*s.add, in);
  test_assert(!in.isSet("amount"));
  test_assert(in.set("amount", PropValue::ofInt(8)).ok());
  s.store.remember(*s.add, in);
  const Status set = s.store.set(*s.add, "amount", PropValue::ofInt(9));
  test_assert(set.code() == StatusCode::FailedPrecondition &&
              hasMsg(set, "'test.add' was replaced"));
  s.store.forget(*s.add);
  test_assert(!s.store.itemStruct(*s.add));
  test_assert(s.store.serialize() == text && s.isInt(*now, "amount", 5));
  test_assert(s.store.validate().ok() && s.clean());
}

/* ---- the datapath ---- */

static void test_path()
{
  Values s;
  test_assert(
      setValue(s.prefs, "commandDefaults[\"test.add\"].amount", PropValue::ofInt(3))
          .ok());
  ChangeBus &bus = s.rt.ext<ChangeBus>();
  std::string seen;
  Result<ScopedConnection> watch =
      bus.watch(s.prefs,
                "commandDefaults[\"test.add\"].amount",
                [&](const PropValue &v, const Status &st) {
                  seen += (st.ok() ? v.toString() : std::string("gone")) + ";";
                });
  test_assert(watch.ok() && bus.flush() == 0);
  /* A path that was resolved before, used after: C++ code can hold one. */
  Result<ResolvedPath> held = resolve(s.prefs, "commandDefaults[\"test.add\"].amount");
  Result<ResolvedPath> mode = resolve(s.prefs, "commandDefaults[\"test.add\"].mode");
  test_assert(held.ok() && mode.ok());

  const CommandDef *now = checked(replaceNativeCommand<AddTen>(
      s.rt,
      CommandDef("test.add")
          .input(PropertyDef::stringProp("tens"))
          .input(PropertyDef::floatProp("amount").defaultValue(PropValue::ofFloat(1)))));
  test_assert(*s.at(".amount") == PropValue::ofFloat(3));
  test_assert(s.at(".mode").status().code() == StatusCode::NotFound);
  test_assert(
      setValue(s.prefs, "commandDefaults[\"test.add\"].tens", PropValue::ofString("x"))
          .ok());
  test_assert(*s.store.get(*now, "tens") == PropValue::ofString("x"));
  test_assert(bus.flush() == 1 && !seen.empty());

  /* The struct of the new version has a name of its own, and the old one's accessors
   * don't touch the command any more. */
  const ApiRegistry &api = s.rt.ext<ApiRegistry>();
  test_assert(s.store.itemStruct(*now) ==
              StructId::of("coredcc.CommandDefaults:test.add@2"));
  const StructId old = StructId::of("coredcc.CommandDefaults:test.add");
  test_assert(api.findMember(old, "mode") && !api.findMember(old, "tens"));
  for (const ResolvedPath *path : {&*held, &*mode}) {
    test_assert(!getValue(s.prefs, *path).ok());
    const Status w = setValue(s.prefs, *path, PropValue::ofInt(1));
    test_assert(w.code() == StatusCode::FailedPrecondition &&
                hasMsg(w, "'test.add' was replaced"));
  }
  test_assert(*s.at(".amount") == PropValue::ofFloat(3));

  /* Removed, the path is gone; registered again, the values are back. */
  test_assert(s.reg.remove("test.add").ok());
  test_assert(s.at(".amount").status().code() == StatusCode::NotFound);
  bus.flush();
  test_assert(seen.find("gone") != std::string::npos);
  checked(
      addNativeCommand<AddTen>(s.rt, addTenDef().input(PropertyDef::intProp("amount"))));
  test_assert(*s.at(".amount") == PropValue::ofInt(3) &&
              *s.at(".tens") == PropValue::ofInt(1));
  s.store.clear(); /* the held paths' bag stays */
  test_assert(!getValue(s.prefs, *held).ok() && s.clean());
}

/* An Optional input's old accessor is an error too, not "no value". */
static void test_path_optional()
{
  Values s;
  const auto def = [] {
    return CommandDef("test.optional")
        .input(PropertyDef::floatProp("size").access(PropAccess::Optional))
        .input(PropertyDef::boolProp("on"));
  };
  checked(addNativeCommand<Refuse>(s.rt, def()));
  const char *size = "commandDefaults[\"test.optional\"].size";
  Result<ResolvedPath> held = resolve(s.prefs, size);
  Result<ResolvedPath> on = resolve(s.prefs, "commandDefaults[\"test.optional\"].on");
  test_assert(held.ok() && on.ok() && getValue(s.prefs, *held)->isUndefined());
  checked(replaceNativeCommand<Refuse>(s.rt, def()));
  test_assert(!getValue(s.prefs, *held).ok() && !getValue(s.prefs, *on).ok());
  test_assert(getValue(s.prefs, size)->isUndefined() && s.clean());
}

int main()
{
  test_replace_by_name();
  test_remove_keeps_text();
  test_kept_line();
  test_retired_ignored();
  test_path();
  test_path_optional();
  return test_end();
}
