#pragma once

/* A command with a BlockSnapshot and all of its slots, whose exec is a test's function.
 */

#include "block_snapshot_fixture.h"

#include "coredcc/command/attachment_commands.h"

struct Flex;
using FlexFn = std::function<Status(Context &, Flex &)>;
/* What the next exec and finishInteractive run. exec ends with `end`, or rolls back. */
inline FlexFn g_flexExec, g_flexFinish;
/* The next instance's fold key. */
inline uint64_t g_flexKey = 0;
/* What an undo or redo runs after the restore, if anything. */
inline std::function<Status()> g_flexThen;

struct Flex {
  BlockSnapshot snap;
  uint64_t key = 0;

  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    key = g_flexKey;
    const FlexFn body = g_flexExec; /* it may set another, for a sub-command */
    Status s = body ? body(ctx, *this) : Status();
    if (s.ok()) {
      s = snap.end(ctx);
    }
    if (!s.ok()) {
      snap.rollback(ctx).ignore();
    }
    return s;
  }
  void undo(Context &ctx)
  {
    if (g_flexThen) {
      snap.undo(ctx, g_flexThen);
    } else {
      snap.undo(ctx);
    }
  }
  Status redo(Context &ctx)
  {
    return g_flexThen ? snap.redo(ctx, g_flexThen) : snap.redo(ctx);
  }
  Status checkUndo(Context &ctx) const
  {
    return snap.checkUndo(ctx);
  }
  Status checkRedo(Context &ctx) const
  {
    return snap.checkRedo(ctx);
  }
  Status finishInteractive(Context &ctx)
  {
    CDCC_TRY(g_flexFinish ? g_flexFinish(ctx, *this) : Status());
    return snap.end(ctx);
  }
  uint64_t byteSize() const
  {
    return snap.byteSize();
  }
  void discard()
  {
    snap.discard();
  }
  Status putBack(Context &ctx, bool applied)
  {
    return snap.putBack(ctx, applied);
  }
  uint64_t foldKey() const
  {
    return key;
  }
  bool foldFrom(Command next)
  {
    Flex *n = next.as<Flex>();
    return n && snap.foldFrom(n->snap);
  }
  static lbt::Struct<Flex> *defineBindings()
  {
    auto *st = new lbt::Struct<Flex>("test::Flex", sizeof(Flex));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, checkUndo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, checkRedo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, finishInteractive, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, putBack, MARGS("ctx", "applied"));
    BIND_STRUCT_METHOD(st, foldKey, MARGS());
    BIND_STRUCT_METHOD(st, foldFrom, MARGS("next"));
    return st;
  }
};

/* The same, registered Interactive: an implementation per def. */
struct FlexDrag : Flex {
  static lbt::Struct<FlexDrag> *defineBindings()
  {
    auto *st = new lbt::Struct<FlexDrag>("test::FlexDrag", sizeof(FlexDrag));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, checkUndo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, checkRedo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, finishInteractive, MARGS("ctx"));
    return st;
  }
};

struct FlexSetup : Snap {
  const CommandDef *flex = nullptr;
  const CommandDef *drag = nullptr;

  FlexSetup()
  {
    g_flexExec = g_flexFinish = nullptr;
    g_flexThen = nullptr;
    g_flexKey = 0;
    flex = *addNativeCommand<Flex>(w.rt, CommandDef("test.flex"));
    drag = *addNativeCommand<FlexDrag>(
        w.rt, CommandDef("test.flexDrag").flags(CommandFlags::Interactive));
  }
  /* Runs test.flex with this body. */
  Status edit(FlexFn fn)
  {
    g_flexExec = std::move(fn);
    return run(flex);
  }
  /* Runs test.flex setting `h` to `v`. */
  Status set(BlockHandle h, int64_t v)
  {
    return edit([=, this](Context &cx, Flex &f) {
      CDCC_TRY(f.snap.willChange(cx, h));
      noteOf(w.lib, h).value = v;
      return Status();
    });
  }
  void tag(BlockHandle h, int64_t n)
  {
    Tag *t = litestl::alloc::New<Tag>("Tag");
    t->n = n;
    test_assert(w.lib.attach(h, kTagType, t).ok());
  }
  /* The inputs of core.block.detach for the Tag of `h`. */
  PropertyBag detachTagInputs(BlockHandle h)
  {
    StableRef r;
    r.owner = OwnerKey::ofBlock(id(h));
    PropertyBag in = w.rt.ext<CommandRegistry>().find(kDetachBlockCommand)->newInputs();
    test_assert(in.set("block", PropValue::ofPointer(r)).ok());
    test_assert(in.set("type", PropValue::ofString("test.Tag")).ok());
    return in;
  }
  bool tagged(BlockHandle h)
  {
    return w.lib.attachment(h, kTagType) != nullptr;
  }
};
