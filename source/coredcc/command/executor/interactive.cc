/* Interactive commands: CommandExecutor::beginInteractive and the calls that end one. */
#include "coredcc/command/executor/internal.h"

#include "coredcc/command/executor/auditor.h"
#include "coredcc/lib/library.h"

#include <string>
#include <utility>

namespace coredcc {

using detail::BagScope;
using detail::Binding;
using detail::combine;
using detail::SlotScope;

Status
CommandExecutor::beginInteractive(Context &ctx, const CommandDef &def, PropertyBag inputs)
{
  CDCC_TRY(rt_.busyIfEvaluating("beginInteractive"));
  CDCC_TRY(refuseNested("beginInteractive"));
  if (open_) {
    return busy(def.name().c_str());
  }
  if (!def.has(CommandFlags::Interactive)) {
    return Status::error(
        StatusCode::FailedPrecondition,
        ("'" + std::string(def.name().c_str()) + "' isn't interactive").c_str());
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  Result<RecordPtr> rec = start(ctx, def, Owned<Command>(), std::move(inputs));
  if (!rec.ok()) {
    return rec.status();
  }
  CDCC_TRY(execRecord(ctx, **rec));
  auditor_->keepListing();
  open_ = std::move(rec).value();
  interactiveSerial_++;
  openCtx_ = &ctx;
  openLib_ = ctx.library();
  if (openLib_) {
    openLib_->beginNoCollect();
  }
  return Status();
}

Command *CommandExecutor::interactiveCommand()
{
  return open_ ? &open_->command() : nullptr;
}

const CommandDef *CommandExecutor::interactiveDef() const
{
  return open_ ? &open_->def() : nullptr;
}

Status CommandExecutor::updateInteractive(
    Context &ctx, litestl::util::function_ref<Status(Context &ctx, Command &cmd)> fn)
{
  CDCC_TRY(rt_.busyIfEvaluating("updateInteractive"));
  if (running() || slotDepth_ > 0) {
    return Status::error(StatusCode::FailedPrecondition,
                         "updateInteractive inside a command");
  }
  if (!open_) {
    return Status::error(StatusCode::FailedPrecondition,
                         "updateInteractive: no interactive command");
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  SlotScope slot(slotDepth_);
  BagScope scope(ctx, *open_);
  return fn(ctx, open_->command());
}

Status CommandExecutor::commit(Context &ctx)
{
  CDCC_TRY(rt_.busyIfEvaluating("commit"));
  if (running() || slotDepth_ > 0) {
    return Status::error(StatusCode::FailedPrecondition, "commit inside a command");
  }
  if (!open_) {
    return Status::error(StatusCode::FailedPrecondition,
                         "commit: no interactive command");
  }
  if (rt_.hasStickyError()) {
    /* The live phase failed: what it left applied is unknown, so undo it all. */
    Status live = rt_.takeStickyError();
    Status c = cancel(ctx);
    Status s = Status::error(live.code(),
                             ("commit: the live edit failed, so the command "
                              "was cancelled: " +
                              std::string(live.message()))
                                 .c_str());
    return c.ok() ? s : combine(s, "; also: ", c);
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  if (open_->command().hasFinishInteractive()) {
    Status f;
    {
      SlotScope slot(slotDepth_);
      BagScope scope(ctx, *open_);
      auditor_->beginCommit(ctx);
      f = open_->command().finishInteractive(ctx);
      if (f.ok()) {
        open_->noteClaim(ctx);
      }
      auditor_->end(ctx, *open_, f.ok() && !rt_.hasStickyError());
    }
    auditor_->dropListing();
    f = collect(f);
    if (!f.ok()) {
      /* The edit is half finished: undo all of it, as for a failed live phase. */
      Status c = cancel(ctx);
      Status s = Status::error(f.code(),
                               ("commit: finishInteractive failed, so the command was "
                                "cancelled: " +
                                std::string(f.message()))
                                   .c_str());
      return c.ok() ? s : combine(s, "; also: ", c);
    }
  }
  /* Its outputs may be written in any phase, so they are checked once it is done. */
  if (Status o = checkOutputs(open_->def(), open_->outputs()); !o.ok()) {
    Status c = cancel(ctx);
    Status s = Status::error(
        o.code(),
        ("commit: " + std::string(o.message()) + ", so the command was cancelled")
            .c_str());
    return c.ok() ? s : combine(s, "; also: ", c);
  }
  if (openLib_) {
    openLib_->endNoCollect();
  }
  openLib_ = nullptr;
  openCtx_ = nullptr;
  RecordPtr rec = std::move(open_);
  interactiveSerial_++;
  Result<PropertyBag> out = finish(ctx, std::move(rec));
  return runPendingEnds(out.ok() ? Status() : out.status());
}

Status CommandExecutor::cancel(Context &ctx)
{
  CDCC_TRY(rt_.busyIfEvaluating("cancel"));
  if (running() || slotDepth_ > 0) {
    return Status::error(StatusCode::FailedPrecondition, "cancel inside a command");
  }
  if (!open_) {
    return Status::error(StatusCode::FailedPrecondition,
                         "cancel: no interactive command");
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  RecordPtr rec = std::move(open_);
  interactiveSerial_++;
  auditor_->dropListing();
  {
    SlotScope slot(slotDepth_);
    rec->undo(ctx, RollForward::Off); /* a cancelled drag ends undone, never redone */
    rec->discard();
  }
  if (openLib_) {
    openLib_->endNoCollect();
  }
  openLib_ = nullptr;
  openCtx_ = nullptr;
  return runPendingEnds(collect(Status()));
}

} // namespace coredcc
