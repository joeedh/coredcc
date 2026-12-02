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
