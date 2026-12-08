#pragma once

/** \file
 * Scopes and helpers shared by the executor's source files. Not part of the API.
 */

#include "coredcc/command/executor.h"

#include <string>

namespace coredcc::detail {

/* Points ctx's command bags, path prefix and the Runtime's block latch at one record
 * for the length of a slot call, restoring the outer ones after: sub-commands nest.
 * `exec` arms the latch, so only blocks the exec itself makes are charged to it. */
class BagScope {
public:
  BagScope(Context &ctx, CommandRecord &rec, bool exec = false)
      : ctx_(ctx), inputs_(ctx.inputs()), outputs_(ctx.outputs()),
        prefix_(ctx, rec.prefix()), latch_(ctx.runtime().blockLatch()), rec_(rec),
        armed_(rec.latch_.armed)
  {
    ctx.setCommandBags(&rec.inputs(), &rec.outputs());
    ctx.runtime().setBlockLatch(&rec.latch_);
    rec.latch_.armed = exec;
  }
  ~BagScope()
  {
    rec_.latch_.armed = armed_;
    ctx_.runtime().setBlockLatch(latch_);
    ctx_.setCommandBags(inputs_, outputs_);
  }

private:
  Context &ctx_;
  const PropertyBag *inputs_;
  PropertyBag *outputs_;
  PrefixScope prefix_;
  BlockLatch *latch_;
  CommandRecord &rec_;
  bool armed_;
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

/* `s`, with a sticky error set by the slot call folded in: a failed foreign slot only
 * sets the sticky error, and returns an ok Status. */
Status withSticky(Context &ctx, Status s);

} // namespace coredcc::detail
