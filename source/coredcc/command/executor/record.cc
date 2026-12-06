#include "coredcc/command/executor/internal.h"

#include <cstring>
#include <utility>

namespace coredcc {

using detail::BagScope;
using detail::combine;
using detail::withSticky;

CommandRecord::CommandRecord(const CommandDef *def,
                             Owned<Command> cmd,
                             PropertyBag inputs)
    : def_(def), cmd_(std::move(cmd)), inputs_(std::move(inputs)),
      outputs_(def->newOutputs())
{
}

CommandRecord::~CommandRecord()
{
  for (CommandRecord *s : subs_) {
    litestl::alloc::Delete(s);
  }
}

void RecordDeleter::operator()(CommandRecord *r) const
{
  litestl::alloc::Delete(r);
}

/* What a bag's values keep outside themselves: a set of 100,000 blocks is 26 MB. */
static uint64_t valueBytes(const PropertyBag &bag)
{
  uint64_t n = 0;
  for (int i = 0; i < bag.size(); i++) {
    n += bag.value(i).deepBytes();
  }
  return n;
}

uint64_t CommandRecord::byteSize() const
{
  uint64_t n = const_cast<Owned<Command> &>(cmd_).get().byteSize();
  n += valueBytes(inputs_) + valueBytes(outputs_);
  for (const CommandRecord *s : subs_) {
    n += s->byteSize();
  }
  return n;
}

int64_t &UndoPreflight::counter(const void *key)
{
  for (std::pair<const void *, int64_t> &c : counters_) {
    if (c.first == key) {
      return c.second;
    }
  }
  counters_.emplace_back(key, 0);
  return counters_.back().second;
}

namespace {

/* Points ctx.preflight() at a pass for its length. */
class PreflightScope {
public:
  PreflightScope(Context &ctx, UndoPreflight &pass) : ctx_(ctx), outer_(ctx.preflight())
  {
    ctx.setPreflight(&pass);
  }
  ~PreflightScope()
  {
    ctx_.setPreflight(outer_);
  }

private:
  Context &ctx_;
  UndoPreflight *outer_;
};

/* A check's answer, naming the command. */
Status named(const CommandRecord &rec, const Status &s, const char *what)
{
  return Status::error(s.code(),
                       ("'" + std::string(rec.def().name().c_str()) + "' can't be " +
                        what + ": " + s.message())
                           .c_str());
}

} // namespace

Status CommandRecord::preflightUndo(Context &ctx)
{
  UndoPreflight pass;
  return preflightUndo(ctx, pass);
}

Status CommandRecord::preflightUndo(Context &ctx, UndoPreflight &pass)
{
  PreflightScope scope(ctx, pass);
  return checkUndoPass(ctx);
}

Status CommandRecord::preflightRedo(Context &ctx)
{
  UndoPreflight pass;
  return preflightRedo(ctx, pass);
}

Status CommandRecord::preflightRedo(Context &ctx, UndoPreflight &pass)
{
  PreflightScope scope(ctx, pass);
  return checkRedoPass(ctx);
}

Status CommandRecord::checkUndoPass(Context &ctx)
{
  for (int i = int(subs_.size()) - 1; i >= 0; i--) {
    CDCC_TRY(subs_[i]->checkUndoPass(ctx));
  }
  if (!cmd_.get().hasCheckUndo()) {
    return Status();
  }
  Status s;
  {
    BagScope scope(ctx, *this);
    s = withSticky(ctx, cmd_.get().checkUndo(ctx));
  }
  return s.ok() ? s : named(*this, s, "undone");
}

Status CommandRecord::checkRedoPass(Context &ctx)
{
  Command &cmd = cmd_.get();
  if (cmd.hasRedo()) { /* else redo drops the sub-commands and runs exec again */
    for (CommandRecord *s : subs_) {
      CDCC_TRY(s->checkRedoPass(ctx));
    }
  }
  if (!cmd.hasCheckRedo()) {
    return Status();
  }
  Status s;
  {
    BagScope scope(ctx, *this);
    s = withSticky(ctx, cmd.checkRedo(ctx));
  }
  return s.ok() ? s : named(*this, s, "redone");
}

Status CommandRecord::exec(Context &ctx)
{
  BagScope scope(ctx, *this, true);
  return cmd_.get().exec(ctx);
}

namespace {

/* Adds `next` to `errors`. */
void gather(Status &errors, const char *joint, Status next)
{
  errors = errors.ok() ? std::move(next) : combine(errors, joint, next);
}

/* Takes the sticky error out of the way for the length of a call, then sets it again,
 * ahead of any error the call left. */
class StrayScope {
public:
  explicit StrayScope(Runtime &rt) : rt_(rt), stray_(rt.takeStickyError())
  {
  }
  ~StrayScope()
  {
    if (!stray_.ok()) {
      Status mine = rt_.takeStickyError();
      rt_.setStickyError(mine.ok() ? stray_ : combine(stray_, "; also: ", mine));
    }
  }

private:
  Runtime &rt_;
  Status stray_;
};

} // namespace

UndoReport CommandRecord::undo(Context &ctx, RollForward rf)
{
  return undoFrom(ctx, 0, rf, true);
}

UndoReport CommandRecord::undoFrom(Context &ctx, int from, RollForward rf, bool self)
{
  Runtime &rt = ctx.runtime();
  const StrayScope stray(rt);
  const int n = int(subs_.size());
  UndoReport report;
  Status failure;
  int failed = -1; /* the sub-command that failed first, or n for this command */
  for (int i = n - 1; i >= from; i--) {
    const UndoReport sub = subs_[i]->undo(ctx, rf);
    if (rt.hasStickyError()) {
      gather(failure, "; also: ", rt.takeStickyError());
      if (failed < 0) {
        failed = i;
        report = sub;
      }
      if (rf == RollForward::On) {
        break;
      }
    }
  }
  if (self && (failed < 0 || rf == RollForward::Off)) {
    bool partial = false;
    {
      BagScope scope(ctx, *this);
      const UndoMode mode = ctx.undoMode();
      const bool outerPartial = ctx.leftPartial();
      ctx.setUndoMode(rf == RollForward::On ? UndoMode::Exact : UndoMode::BestEffort);
      ctx.setLeftPartial(false);
      cmd_.get().undo(ctx);
      partial = ctx.leftPartial();
      ctx.setUndoMode(mode);
      ctx.setLeftPartial(outerPartial);
    }
    if (rt.hasStickyError()) {
      gather(failure, "; also: ", rt.takeStickyError());
      if (failed < 0) {
        failed = n;
        report = partial
                     ? UndoReport{UndoOutcome::Partial, false}
                     : UndoReport{UndoOutcome::RolledForward, cmd_.get().hasCheckUndo()};
      }
    }
  }
  if (failure.ok()) {
    return UndoReport();
  }
  if (rf == RollForward::Off || report.outcome == UndoOutcome::Partial) {
    rt.setStickyError(std::move(failure));
    return {UndoOutcome::Partial, false};
  }
  /* The failed command left its state as it was (it rolled its own sub-commands
   * forward); redo the ones this pass undid. Their redo mustn't see the undo's error. */
  for (int j = failed == n ? from : failed + 1; j < n; j++) {
    if (Status r = subs_[j]->redo(ctx); !r.ok()) {
      failure = combine(failure, "; rolling forward, a redo failed too: ", r);
      report = {UndoOutcome::Partial, false};
      break;
    }
  }
  rt.setStickyError(std::move(failure));
  return report;
}

Status detail::withSticky(Context &ctx, Status s)
{
  Runtime &rt = ctx.runtime();
  if (!rt.hasStickyError()) {
    return s;
  }
  Status sticky = rt.takeStickyError();
  return s.ok() ? sticky : combine(s, "; also: ", sticky);
}

Status CommandRecord::redo(Context &ctx, UndoOutcome *outcome)
{
  UndoOutcome ignored;
  UndoOutcome &how = outcome ? *outcome : ignored;
  how = UndoOutcome::Done;
  Status s;
  if (!cmd_.get().hasRedo()) {
    for (CommandRecord *sub : subs_) {
      sub->discard();
      litestl::alloc::Delete(sub);
    }
    subs_.clear();
    /* exec runs its sub-commands again; ctx's executor must collect them. */
    CommandExecutor *ex = ctx.executor();
    s = withSticky(ctx, ex ? ex->execFrame(ctx, *this) : exec(ctx));
    latch_.made.clear(); /* without an executor nothing checks them */
    if (s.ok()) {
      return s;
    }
    rollBackSubs(ctx);
  } else {
    int done = 0;
    UndoOutcome subHow = UndoOutcome::Done;
    for (; done < int(subs_.size()); done++) {
      s = subs_[done]->redo(ctx, &subHow);
      if (!s.ok()) {
        break;
      }
    }
    bool partial = false;
    if (s.ok()) {
      BagScope scope(ctx, *this);
      const bool outerPartial = ctx.leftPartial();
      ctx.setLeftPartial(false);
      s = withSticky(ctx, cmd_.get().redo(ctx));
      partial = ctx.leftPartial();
      ctx.setLeftPartial(outerPartial);
    }
    if (s.ok()) {
      return s;
    }
    for (int i = done - 1; i >= 0; i--) {
      subs_[i]->undo(ctx, RollForward::Off);
    }
    if (subHow == UndoOutcome::Partial || partial) {
      how = UndoOutcome::Partial;
    }
  }
  if (Status back = withSticky(ctx, Status()); !back.ok()) {
    how = UndoOutcome::Partial;
    return combine(s, "; undoing what it had redone failed too: ", back);
  }
  if (how != UndoOutcome::Partial) {
    how = UndoOutcome::RolledBack;
  }
  return s;
}

void CommandRecord::rollBackSubs(Context &ctx)
{
  for (int i = int(subs_.size()) - 1; i >= 0; i--) {
    subs_[i]->undo(ctx, RollForward::Off);
    subs_[i]->discard();
    litestl::alloc::Delete(subs_[i]);
  }
  subs_.clear();
}

void CommandRecord::discard()
{
  for (CommandRecord *s : subs_) {
    s->discard();
  }
  cmd_.get().discard();
}

void CommandRecord::adoptBags(CommandRecord &from)
{
  std::swap(inputs_, from.inputs_);
  std::swap(outputs_, from.outputs_);
}

bool CommandRecord::tryFold(CommandRecord &next)
{
  Command &mine = cmd_.get();
  Command &theirs = next.command();
  if (subs_.size() > 0 || next.subCount() > 0 || !mine.hasFold() || !theirs.hasFold()) {
    return false;
  }
  const uint64_t key = theirs.foldKey();
  if (key == 0 || mine.foldKey() != key || prefix_ != next.prefix_ ||
      !mine.foldFrom(theirs))
  {
    return false;
  }
  adoptBags(next);
  next.discard();
  return true;
}

bool CommandRecord::isGroup() const
{
  return strcmp(def_->name().c_str(), kGroupCommand) == 0;
}

} // namespace coredcc
