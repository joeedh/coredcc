#pragma once

/** \file
 * Scopes and helpers shared by the executor's source files. Not part of the API.
 */

#include "coredcc/command/executor.h"
#include "coredcc/lib/library.h"

#include <string>

namespace coredcc::detail {

/* Points ctx's command bags, path prefix and the Runtime's block latch at one record
 * for the length of a slot call, restoring the outer ones after: sub-commands nest.
 * `exec` arms the latch, so only blocks the exec itself makes are charged to it, and
 * points the Runtime's ContextReads at the record's drift hash; other slots' reads
 * count for no record. A claim that a slot changed nothing (Context::setChangedNothing)
 * can be read inside the scope only. */
class BagScope {
public:
  BagScope(Context &ctx, CommandRecord &rec, bool exec = false)
      : ctx_(ctx), inputs_(ctx.inputs()), outputs_(ctx.outputs()),
        prefix_(ctx, rec.prefix()), latch_(ctx.runtime().blockLatch()),
        reads_(ctx.runtime().contextReads()), rec_(rec), armed_(rec.latch_.armed),
        changedNothing_(ctx.changedNothing())
  {
    ctx.setChangedNothing(false);
    ctx.setCommandBags(&rec.inputs(), &rec.outputs());
    ctx.runtime().setBlockLatch(&rec.latch_);
    ctx.runtime().setContextReads(exec ? &rec.reads_ : nullptr);
    rec.latch_.armed = exec;
  }
  ~BagScope()
  {
    ctx_.setChangedNothing(changedNothing_);
    rec_.latch_.armed = armed_;
    ctx_.runtime().setContextReads(reads_);
    ctx_.runtime().setBlockLatch(latch_);
    ctx_.setCommandBags(inputs_, outputs_);
  }

private:
  Context &ctx_;
  const PropertyBag *inputs_;
  PropertyBag *outputs_;
  PrefixScope prefix_;
  BlockLatch *latch_;
  ContextReads *reads_;
  CommandRecord &rec_;
  bool armed_;
  bool changedNothing_;
};

/* Puts a re-run in the scene its record started in, and the outer scene back after,
 * unless the exec chose another (rerun-determinism plan §4.2). */
class SceneScope {
public:
  SceneScope(Context &ctx, const detail::SceneLock &lock) : ctx_(ctx)
  {
    BlockHandle target;
    if (lock.kind == detail::SceneLock::Kind::Off) {
      return;
    }
    if (lock.kind == detail::SceneLock::Kind::Block) {
      Library *lib = lock.lib.get();
      target = lib ? lib->find(lock.id) : BlockHandle(); /* checkScene found it */
    }
    if (ctx.scene() == target) {
      return;
    }
    outer_ = ctx.scene();
    ctx.setScene(target);
    changes_ = ctx.sceneChanges();
    switched_ = true;
  }
  ~SceneScope()
  {
    if (switched_ && ctx_.sceneChanges() == changes_) {
      ctx_.setScene(outer_);
    }
  }
  SceneScope(const SceneScope &) = delete;
  SceneScope &operator=(const SceneScope &) = delete;

private:
  Context &ctx_;
  BlockHandle outer_;
  uint64_t changes_ = 0;
  bool switched_ = false;
};

/* Marks a slot call other than exec, so the slot can't call back into the executor. */
class SlotScope {
public:
  explicit SlotScope(int &depth) : depth_(depth)
  {
    depth_++;
  }
  ~SlotScope()
  {
    depth_--;
  }

private:
  int &depth_;
};

/* Binds a Context with no executor to `ex` for one call. */
class Binding {
public:
  Binding(Context &ctx, CommandExecutor *ex) : ctx_(ctx)
  {
    if (!ctx.executor()) {
      ctx.setExecutor(ex);
      bound_ = true;
    }
    ok_ = ctx.executor() == ex;
  }
  ~Binding()
  {
    if (bound_) {
      ctx_.setExecutor(nullptr);
    }
  }
  Status status() const
  {
    return ok_ ? Status()
               : Status::error(StatusCode::FailedPrecondition,
                               "the Context belongs to another executor");
  }

private:
  Context &ctx_;
  bool bound_ = false;
  bool ok_ = false;
};

inline Status combine(const Status &first, const char *joint, const Status &second)
{
  return Status::error(first.code(),
                       (std::string(first.message()) + joint + second.message()).c_str());
}

/* Captures each fromContext input of `bag` that wasn't given and hasn't captured
 * (capture.cc). Call it under a SlotScope: a script getter may run. */
Status captureInputs(Context &ctx, const CommandDef &def, PropertyBag &bag);

/* The scene `ctx` has now, to lock a record to (drift.cc). */
SceneLock lockScene(const Context &ctx);
/* A drift entry for a failure: its code, never its message, which may hold addresses. */
uint64_t statusHash(const Status &s);
/* The drift entry for sub-command `position` of an exec starting with `inputs`. */
uint64_t
subStartHash(uint32_t position, const CommandDef &def, const PropertyBag &inputs);

/* `s`, with a sticky error set by the slot call folded in: a failed foreign slot only
 * sets the sticky error, and returns an ok Status. */
Status withSticky(Context &ctx, Status s);

} // namespace coredcc::detail
