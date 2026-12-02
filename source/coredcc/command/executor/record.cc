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

uint64_t CommandRecord::byteSize() const
{
  uint64_t n = const_cast<Owned<Command> &>(cmd_).get().byteSize();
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
  BagScope scope(ctx, *this);
  return cmd_.get().exec(ctx);
}

void CommandRecord::undo(Context &ctx)
{
  for (int i = int(subs_.size()) - 1; i >= 0; i--) {
    subs_[i]->undo(ctx);
  }
  BagScope scope(ctx, *this);
  cmd_.get().undo(ctx);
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

Status CommandRecord::redo(Context &ctx)
{
  if (!cmd_.get().hasRedo()) {
    for (CommandRecord *s : subs_) {
      s->discard();
      litestl::alloc::Delete(s);
    }
    subs_.clear();
    /* exec runs its sub-commands again; ctx's executor must collect them. */
    CommandExecutor *ex = ctx.executor();
    Status s = withSticky(ctx, ex ? ex->execFrame(ctx, *this) : exec(ctx));
    if (!s.ok()) {
      rollBackSubs(ctx);
    }
    return s;
  }
  int done = 0;
  Status s;
  for (; done < int(subs_.size()); done++) {
    s = subs_[done]->redo(ctx);
    if (!s.ok()) {
      break;
    }
  }
  if (s.ok()) {
    BagScope scope(ctx, *this);
    s = withSticky(ctx, cmd_.get().redo(ctx));
  }
  if (!s.ok()) {
    for (int i = done - 1; i >= 0; i--) {
      subs_[i]->undo(ctx);
    }
  }
  return s;
}

void CommandRecord::rollBackSubs(Context &ctx)
{
  for (int i = int(subs_.size()) - 1; i >= 0; i--) {
    subs_[i]->undo(ctx);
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
