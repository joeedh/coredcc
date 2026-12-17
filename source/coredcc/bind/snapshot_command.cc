#include "coredcc/bind/snapshot_command.h"

#include "coredcc/base/iface/registry.h"
#include "coredcc/command/executor.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <string>
#include <utility>

namespace coredcc::script::detail {

namespace lbt = litestl::binding::types;

namespace {

/* The script's slots run inside the snapshot's: blocks go back first, then the script's
 * `undo` or `redo` does what it has for state outside them. */
struct SnapshotCommand {
  Owned<Command> inner;
  BlockSnapshot snap;
  /** Noted in exec: the def of its record, and the record's gesture if the def folds
   * (CommandDef::folds), else 0, which never folds. */
  const CommandDef *def = nullptr;
  uint64_t gesture = 0;

  Status canRun(Context &ctx) const
  {
    return inner->canRun(ctx);
  }
  Status exec(Context &ctx)
  {
    Runtime &rt = ctx.runtime();
    noteRun(ctx);
    Status s = inner->exec(ctx);
    if (s.ok() && !rt.hasStickyError()) {
      s = snap.end(ctx);
    }
    if (s.ok() && !rt.hasStickyError()) {
      return s;
    }
    /* The executor drops a command that failed without undoing it. */
    Status back = snap.rollback(ctx);
    if (s.ok() || back.ok()) {
      return s.ok() ? back : s;
    }
    return Status::error(s.code(),
                         (std::string(s.message()) +
                          "; putting its blocks back failed too: " + back.message())
                             .c_str());
  }
  void undo(Context &ctx)
  {
    snap.undo(ctx, [&] {
      inner->undo(ctx); /* a throw is a sticky error, which the snapshot takes */
      return Status();
    });
  }
  Status redo(Context &ctx)
  {
    return snap.redo(ctx, [&] { return inner->hasRedo() ? inner->redo(ctx) : Status(); });
  }
  Status checkUndo(Context &ctx) const
  {
    CDCC_TRY(snap.checkUndo(ctx));
    return inner->hasCheckUndo() ? inner->checkUndo(ctx) : Status();
  }
  Status checkRedo(Context &ctx) const
  {
    CDCC_TRY(snap.checkRedo(ctx));
    return inner->hasCheckRedo() ? inner->checkRedo(ctx) : Status();
  }
  Status putBack(Context &ctx, bool applied)
  {
    return snap.putBack(ctx, applied);
  }
  Status finishInteractive(Context &ctx)
  {
    if (inner->hasFinishInteractive()) {
      CDCC_TRY(inner->finishInteractive(ctx));
      if (ctx.runtime().hasStickyError()) {
        return Status(); /* a throw; the commit collects it and cancels */
      }
    }
    return snap.end(ctx);
  }
  uint64_t byteSize() const
  {
    return snap.byteSize() + inner->byteSize();
  }
  void discard()
  {
    snap.discard();
    inner->discard();
  }
  uint64_t foldKey() const
  {
    return gesture;
  }
  /* Either wrapper type; defined below both. */
  bool foldFrom(Command next);
  /* The innermost record is this command's own, also as a sub-command. */
  void noteRun(const Context &ctx)
  {
    const CommandExecutor *ex = ctx.executor();
    const CommandRecord *rec = ex ? ex->innermost() : nullptr;
    def = rec ? &rec->def() : nullptr;
    gesture = rec && rec->def().folds() ? rec->gesture() : 0;
  }

  template <class T> static void bindSlots(lbt::Struct<T> *st)
  {
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, checkUndo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, checkRedo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, putBack, MARGS("ctx", "applied"));
    BIND_STRUCT_METHOD(st, finishInteractive, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    BIND_STRUCT_METHOD(st, foldKey, MARGS());
    BIND_STRUCT_METHOD(st, foldFrom, MARGS("next"));
  }
  static const lbt::Struct<SnapshotCommand> *defineBindings()
  {
    auto *st = new lbt::Struct<SnapshotCommand>("coredcc::script::SnapshotCommand",
                                                sizeof(SnapshotCommand));
    bindSlots(st);
    return st;
  }
};

/* The slot's presence says who writes during a drag, so a script without it needs a type
 * without it. */
struct SnapshotWriteCommand : SnapshotCommand {
  Status writeInteractive(Context &ctx,
                          const litestl::util::string &path,
                          const PropValue &value)
  {
    return inner->writeInteractive(ctx, path, value);
  }
  static const lbt::Struct<SnapshotWriteCommand> *defineBindings()
  {
    auto *st = new lbt::Struct<SnapshotWriteCommand>(
        "coredcc::script::SnapshotWriteCommand", sizeof(SnapshotWriteCommand));
    bindSlots(st);
    BIND_STRUCT_METHOD(st, writeInteractive, MARGS("ctx", "path", "value"));
    return st;
  }
};

SnapshotCommand *wrapperOf(Command c)
{
  SnapshotCommand *w = c.as<SnapshotCommand>();
  return w ? w : c.as<SnapshotWriteCommand>();
}

/* The fold calls no script code: the blocks are all there is to fold, and
 * BlockSnapshot::foldFrom decides before it moves anything. */
bool SnapshotCommand::foldFrom(Command next)
{
  SnapshotCommand *n = wrapperOf(next);
  if (!n || !def || n->def != def || !snap.continuedBy(n->snap)) {
    return false;
  }
  return snap.foldFrom(n->snap);
}

template <class T>
Result<Owned<Command>> wrap(Runtime &rt, Owned<Command> inner, bool writes)
{
  T *w = litestl::alloc::New<T>("coredcc::script::SnapshotCommand");
  w->inner = std::move(inner);
  return own<Command>(rt, snapshotCommandImpl(writes), w);
}

template <class T> Status registerOnce(Runtime &rt, bool writes)
{
  const std::string_view name = snapshotCommandImpl(writes);
  if (rt.ifaces().find(TypeId::of(name), InterfaceId::of(Command::ifaceName))) {
    return Status();
  }
  return registerImpl<Command, T>(rt, name);
}

} // namespace

std::string_view snapshotCommandImpl(bool writes)
{
  return writes ? "coredcc.script.SnapshotWriteCommand"
                : "coredcc.script.SnapshotCommand";
}

Status registerSnapshotCommands(Runtime &rt)
{
  CDCC_TRY(registerOnce<SnapshotCommand>(rt, false));
  return registerOnce<SnapshotWriteCommand>(rt, true);
}

Result<Owned<Command>> wrapInSnapshot(Runtime &rt, Owned<Command> inner, bool writes)
{
  return writes ? wrap<SnapshotWriteCommand>(rt, std::move(inner), true)
                : wrap<SnapshotCommand>(rt, std::move(inner), false);
}

BlockSnapshot *runningSnapshot(const Context &ctx)
{
  const CommandExecutor *ex = ctx.executor();
  const CommandRecord *rec = ex ? ex->innermost() : nullptr;
  if (!rec) {
    return nullptr;
  }
  SnapshotCommand *c = wrapperOf(rec->command());
  return c ? &c->snap : nullptr;
}

} // namespace coredcc::script::detail
