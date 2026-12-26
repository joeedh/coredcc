#pragma once

/* Shared by the tests of replacing and removing commands: later versions of the
 * fixture's commands, and Replacing (a Setup with parents for sub-command tests). */

#include "command_fixture.h"

/* A later version of test.add: adds ten times its input, which has another name. The
 * object is larger, and its members lie elsewhere. */
struct AddTen {
  double pad[32] = {};
  int64_t before = 0;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    before = count(ctx);
    setCount(ctx, before + 10 * inputInt(ctx, "tens"));
    g_log += "exec-ten;";
    return Status();
  }
  void undo(Context &ctx)
  {
    setCount(ctx, before);
    g_log += "undo-ten;";
  }
  uint64_t byteSize() const
  {
    return sizeof(*this);
  }
  void discard()
  {
    g_log += "discard-ten;";
  }
  static lbt::Struct<AddTen> *defineBindings()
  {
    auto *st = new lbt::Struct<AddTen>("test::AddTen", sizeof(AddTen));
    BIND_COMMAND_CORE(st);
    return st;
  }
};

/* Undoing it leaves a sticky error. */
struct StuckUndo : Refuse {
  Status canRun(Context &) const
  {
    return Status();
  }
  void undo(Context &ctx)
  {
    ctx.runtime().setStickyError(Status::error(StatusCode::Internal, "stuck"));
  }
  static lbt::Struct<StuckUndo> *defineBindings()
  {
    auto *st = new lbt::Struct<StuckUndo>("test::StuckUndo", sizeof(StuckUndo));
    BIND_COMMAND_CORE(st);
    return st;
  }
};

/* test.add's next version: fewer inputs, and another kind of object. */
inline CommandDef addTenDef()
{
  return CommandDef("test.add")
      .input(PropertyDef::intProp("tens").defaultValue(PropValue::ofInt(1)));
}

inline const CommandDef *checked(const Result<const CommandDef *> &def)
{
  if (!def.ok()) {
    fprintf(stderr, "refused: %s\n", def.status().message());
  }
  test_assert(def.ok());
  return def.ok() ? *def : nullptr;
}

/* `plain` has no redo slot, so its redo runs its exec again; `withRedo` has one, so its
 * redo redoes its sub-commands. Both run g_bodies[input `body`]. */
struct Replacing : Setup {
  Runtime &rt = w.rt;
  CommandRegistry &reg = w.rt.ext<CommandRegistry>();
  const CommandDef *plain = nullptr;
  const CommandDef *withRedo = nullptr;

  Replacing()
  {
    plain = addBodyCommand(rt, "test.body", false);
    withRedo = addBodyCommand(rt, "test.bodyRedo", true);
  }
  Status run(const CommandDef *def, int64_t body)
  {
    PropertyBag in = def->newInputs();
    test_assert(in.set("body", PropValue::ofInt(body)).ok());
    return ex.run(ctx, *def, std::move(in)).status();
  }
  /* test.add as it is registered now, as a sub-command of the running command. */
  static Status subAdd(Context &c)
  {
    return runSubOf(c, *c.runtime().ext<CommandRegistry>().find("test.add"));
  }
  const CommandDef *replaceAdd()
  {
    return checked(replaceNativeCommand<AddTen>(rt, addTenDef()));
  }
  bool clean() const
  {
    return !w.rt.hasStickyError() && w.rt.validateAll().ok();
  }
};
