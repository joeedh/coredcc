/* Undo groups: CommandExecutor::beginGroup and the rest, and UndoGroup (UberTopo plan
 * 2026-11-30-datapath-undo, §3.2.4). */
#include "coredcc/command/executor/internal.h"

#include "coredcc/base/assert.h"
#include "coredcc/base/kit.h"
#include "coredcc/command/block_commands.h"

#include <cstdio>
#include <string>
#include <utility>

namespace coredcc {

using detail::Binding;
using detail::combine;
using detail::SlotScope;

namespace {

constexpr const char *kGroupImpl = "core.group#impl";

/* The group record's command. The group's commands are its sub-commands, and its own
 * slots do nothing; having a redo slot makes CommandRecord::redo redo the sub-commands in
 * order rather than drop them and run exec again. */
struct GroupCommand {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &)
  {
    return Status();
  }
  void undo(Context &)
  {
  }
  Status redo(Context &)
  {
    return Status();
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  static lbt::Struct<GroupCommand> *defineBindings()
  {
    auto *st =
        new lbt::Struct<GroupCommand>("coredcc::GroupCommand", sizeof(GroupCommand));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};

/* `core.group`, registered at the first beginGroup. */
Result<const CommandDef *> groupDef(Runtime &rt)
{
  if (const CommandDef *d = rt.ext<CommandRegistry>().find(kGroupCommand)) {
    if (d->implType() != TypeId::of(kGroupImpl)) {
      return Status::error(StatusCode::AlreadyExists,
                           "core.group is registered with another implementation");
    }
    return d;
  }
  CommandDef def(kGroupCommand);
  def.uiName("Group")
      .flags(CommandFlags::Private)
      .input(PropertyDef::stringProp("label"));
  CoreKitScope scope(rt); /* registered by the first group, in whatever scope that is */
  return addNativeCommand<GroupCommand>(rt, std::move(def));
}

} // namespace

Status CommandExecutor::beginGroup(Context &ctx, std::string_view label)
{
  CDCC_TRY(rt_.busyIfEvaluating("beginGroup"));
  CDCC_TRY(refuseNested("beginGroup"));
  if (open_) {
    return busy("beginGroup");
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  if (!group_) {
    Result<const CommandDef *> def = groupDef(rt_);
    if (!def.ok()) {
      return def.status();
    }
    PropertyBag inputs = (*def)->newInputs();
    CDCC_TRY(inputs.set("label", PropValue::ofString(label)));
    Result<Owned<Command>> made = [&] {
      SlotScope slot(slotDepth_);
      return (*def)->instantiate(rt_);
    }();
    if (!made.ok()) {
      return collect(made.status());
    }
    /* Made from an instance, as runInstance does: rerunHead refuses it. */
    group_.reset(litestl::alloc::New<CommandRecord>(
        "coredcc::CommandRecord", *def, std::move(made).value(), std::move(inputs)));
    group_->rt_ = &rt_;
    groupFoldable_ = false;
  }
  groupMarks_.append(group_->subCount());
  return Status();
}

Status CommandExecutor::endGroup(Context &ctx)
{
  CDCC_TRY(rt_.busyIfEvaluating("endGroup"));
  CDCC_TRY(refuseNested("endGroup"));
  if (open_) {
    return busy("endGroup");
  }
  if (!group_) {
    return Status::error(StatusCode::FailedPrecondition, "endGroup: no group is open");
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  return popGroupLevel();
}

Status CommandExecutor::popGroupLevel()
{
  groupMarks_.pop_back();
  if (groupMarks_.size() > 0) {
    return Status();
  }
  RecordPtr group = std::move(group_);
  groupFoldable_ = false;
  {
    SlotScope slot(slotDepth_);
    if (group->subCount() == 1 && history_) {
      /* Alone, so that it can fold into the history's head and be re-run. */
      RecordPtr only(group->subs_[0]);
      group->subs_.clear();
      group->discard();
      history_->push(std::move(only));
    } else if (group->subCount() > 1 && history_) {
      history_->push(std::move(group));
    } else {
      group->discard();
    }
  }
  if (rt_.hasStickyError()) {
    Status s = rt_.takeStickyError();
    return Status::error(
        s.code(),
        (std::string("the group was recorded, but the history's upkeep failed: ") +
         s.message())
            .c_str());
  }
  return Status();
}

void CommandExecutor::addToGroup(RecordPtr rec)
{
  CommandRecord &group = *group_;
  if (groupFoldable_ && group.subCount() > groupMarks_.last() &&
      group.subs_.last()->tryFold(*rec))
  {
    return;
  }
  group.subs_.append(rec.release());
  groupFoldable_ = true;
}

void CommandExecutor::discardGroup()
{
  if (group_) {
    const detail::HistoryDestroysScope together(rt_);
    SlotScope slot(slotDepth_);
    group_->discard();
  }
  group_.reset();
  groupMarks_.clear();
  groupFoldable_ = false;
  pendingEnds_ = 0;
}

Status CommandExecutor::clearHistory(Context &ctx)
{
  CDCC_TRY(rt_.busyIfEvaluating("clearHistory"));
  CDCC_TRY(refuseNested("clearHistory"));
  if (open_) {
    return busy("clearHistory");
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  discardGroup();
  if (history_) {
    SlotScope slot(slotDepth_);
    history_->clear();
  }
  return collect(Status());
}

namespace {

Status rewindError(const char *what, const Status &s)
{
  return Status::error(s.code(),
                       (std::string("rewindGroup: ") + what + s.message()).c_str());
}

} // namespace

Status CommandExecutor::rewindGroup(Context &ctx)
{
  CDCC_TRY(rt_.busyIfEvaluating("rewindGroup"));
  CDCC_TRY(refuseNested("rewindGroup"));
  if (open_) {
    return busy("rewindGroup");
  }
  if (!group_) {
    return Status::error(StatusCode::FailedPrecondition, "rewindGroup: no group is open");
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  CommandRecord &group = *group_;
  const int from = groupMarks_.last();
  {
    /* One pass over the span, so the checks see what earlier undos in it would do. */
    UndoPreflight pass;
    SlotScope slot(slotDepth_);
    for (int i = group.subCount() - 1; i >= from; i--) {
      if (Status pre = group.subs_[i]->preflightUndo(ctx, pass); !pre.ok()) {
        return rewindError("", pre);
      }
    }
  }
  UndoReport undone;
  {
    SlotScope slot(slotDepth_);
    undone = group.undoFrom(ctx, from, RollForward::On, false);
  }
  Status u = collect(Status());
  if (const std::string w = group.takeWarnings(); !w.empty() && !u.ok()) {
    /* A roll-forward that re-ran a command in a changed context (§4.3). */
    u = Status::error(u.code(), (std::string(u.message()) + "; " + w).c_str());
  }
  if (undone.outcome == UndoOutcome::RolledForward) {
    return rewindError("an undo failed, so what it had undone was redone: ", u);
  }
  while (group.subCount() > from) {
    RecordPtr rec(group.subs_.last());
    group.subs_.pop_back();
    discardRecord(*rec);
  }
  groupFoldable_ = false;
  if (!u.ok()) {
    return collect(rewindError("an undo failed and couldn't be rolled forward, so the "
                               "commands it was rewinding were dropped: ",
                               u));
  }
  return collect(Status());
}

CommandRecord *CommandExecutor::revertTarget()
{
  if (group_ && group_->subCount() > 0) {
    return group_->subs_.last();
  }
  return history_ ? history_->head() : nullptr;
}

Status CommandExecutor::runPendingEnds(Status s)
{
  while (pendingEnds_ > 0 && group_) {
    pendingEnds_--;
    Status e = popGroupLevel();
    if (!e.ok()) {
      s = s.ok() ? e : combine(s, "; also: ", e);
    }
  }
  pendingEnds_ = 0;
  return s;
}

void CommandExecutor::groupMisuse(const char *msg)
{
  if (groupMisuseHook_) {
    groupMisuseHook_(msg);
    return;
  }
  CDCC_ASSERT(false, msg);
  fprintf(stderr, "coredcc: %s\n", msg); /* release builds */
}

/* ---- UndoGroup ---- */

UndoGroup::UndoGroup(Context &ctx, std::string_view label)
    : ctx_(ctx), ex_(ctx.executor())
{
  if (!ex_) {
    began_ = Status::error(StatusCode::FailedPrecondition,
                           "UndoGroup: the Context has no executor");
    return;
  }
  began_ = ex_->beginGroup(ctx, label);
  open_ = began_.ok();
}

UndoGroup::~UndoGroup()
{
  if (!open_) {
    return;
  }
  const Status s = ex_->endGroup(ctx_);
  if (s.ok()) {
    return;
  }
  if (ex_->interactiveOpen()) {
    ex_->pendingEnds_++;
    ex_->groupMisuse("UndoGroup ended while an interactive command is open: its group "
                     "ends when that command is committed or cancelled");
    return;
  }
  const std::string msg = std::string("UndoGroup couldn't end its group: ") + s.message();
  ex_->groupMisuse(msg.c_str());
}

Status UndoGroup::end()
{
  if (!open_) {
    return Status::error(StatusCode::FailedPrecondition, "UndoGroup: no group to end");
  }
  Status s = ex_->endGroup(ctx_);
  open_ = !s.ok();
  return s;
}

} // namespace coredcc
