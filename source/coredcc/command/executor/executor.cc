#include "coredcc/command/executor/internal.h"

#include "coredcc/api/resolve.h"
#include "coredcc/command/executor/auditor.h"
#include "coredcc/command/block_commands.h"
#include "coredcc/command/last_used.h"
#include "coredcc/lib/library.h"

#include <string>
#include <utility>

namespace coredcc {

using detail::BagScope;
using detail::Binding;
using detail::combine;
using detail::SceneScope;
using detail::SlotScope;

namespace {

/* def.newInputs() with the caller's entries copied in: the values given, those given as
 * unset, those captured (an Optional one may have captured nothing), and the record of a
 * struct value's missing fields, which the coerced values can't show again. */
Result<PropertyBag>
conformInputs(const Runtime &rt, const CommandDef &def, const PropertyBag &given)
{
  PropertyBag bag = def.newInputs();
  for (int i : given.setOrder()) {
    const char *name = given.def(i).apiName().c_str();
    const int at = bag.indexOf(name);
    if (at < 0) {
      return Status::error(
          StatusCode::InvalidArgument,
          ("'" + std::string(def.name().c_str()) + "' has no input '" + name + "'")
              .c_str());
    }
    if (!given.wasSet(i) && !given.givenUnset(i) && !given.captured(i)) {
      continue;
    }
    if (Status s = bag.copyEntry(rt, at, given, i); !s.ok()) {
      return Status::error(StatusCode::InvalidArgument,
                           ("'" + std::string(def.name().c_str()) + "' input '" + name +
                            "': " + s.message())
                               .c_str());
    }
  }
  return bag;
}

/* Why `inputs` can't run `def`: a required input that wasn't given, or a required field
 * missing from a struct value given as one (plan 13 §4.3, §4.5). Ok when nothing is.
 * `beforeCapture`: fromContext inputs that start will capture aren't missing. */
Status
missingInput(const CommandDef &def, const PropertyBag &inputs, bool beforeCapture = false)
{
  const std::string missing = inputs.missingRequired(beforeCapture);
  if (missing.empty()) {
    return Status();
  }
  const bool input = inputs.indexOf(missing) >= 0;
  return Status::error(StatusCode::FailedPrecondition,
                       ("'" + std::string(def.name().c_str()) + "' needs " +
                        (input ? "input " : "") + "'" + missing + "'")
                           .c_str());
}

/* `s`, an error, with the warnings of the re-runs that `rec`'s undo or redo made: a
 * roll-forward or a fallback (rerun-determinism plan §4.3). Clears them either way. */
Status withWarnings(Status s, CommandRecord &rec)
{
  const std::string w = rec.takeWarnings();
  if (w.empty() || s.ok()) {
    return s;
  }
  return Status::error(s.code(), (std::string(s.message()) + "; " + w).c_str());
}

/* Deletes and destroys the blocks a refused exec made, newest first, as CreatedBlocks
 * would on undo and discard: a filled MissingBlock is one again. One the command's own
 * undo already deleted is only destroyed. Failures go to the sticky error. */
void destroyMade(Runtime &rt,
                 const litestl::util::Vector<detail::RecordLatch::Made> &made)
{
  for (int i = int(made.size()) - 1; i >= 0; i--) {
    const detail::RecordLatch::Made &m = made[i];
    Library *lib = m.lib.get();
    const BlockHandle h = lib ? lib->find(m.id) : BlockHandle();
    const Datablock *b = h ? lib->get(h) : nullptr;
    if (!b || b->state() == BlockState::Doomed ||
        (m.adopted && b->state() != BlockState::Live))
    {
      continue; /* gone, or its own undo emptied the MissingBlock again */
    }
    if (b->state() == BlockState::InHistory) {
      if (Status s = lib->destroyFromHistory(h); !s.ok()) {
        rt.setStickyError(std::move(s));
      }
      continue;
    }
    CreatedBlocks one;
    one.add(*lib, h);
    one.undo(*lib);
    one.discard(*lib);
  }
}

} // namespace

CommandExecutor::CommandExecutor(Runtime *rt, UndoHistory *history)
    : rt_(*rt), history_(history), auditor_(std::make_unique<detail::SnapshotAuditor>())
{
}

void CommandExecutor::noteListed(Context &ctx, BlockHandle h)
{
  auditor_->listed(ctx, h);
}

CommandExecutor::~CommandExecutor()
{
  CDCC_CHECK(stack_.size() == 0 && slotDepth_ == 0,
             "CommandExecutor destroyed while a command runs");
  if (open_) {
    /* Cancel: leave neither the live edit nor the collection block behind. A sticky
     * error from the undo stays pending for the next caller. */
    SlotScope slot(slotDepth_);
    if (openCtx_) {
      open_->undo(*openCtx_, RollForward::Off);
    }
    open_->discard();
    open_.reset();
    if (openLib_) {
      openLib_->endNoCollect();
    }
  }
  discardGroup();
}

Status CommandExecutor::busy(const char *what) const
{
  return Status::error(StatusCode::Busy,
                       (std::string(what) + ": an interactive command (" +
                        open_->def().name().c_str() + ") is open")
                           .c_str());
}

Status CommandExecutor::refuseNested(const char *what)
{
  if (running() || slotDepth_ > 0) {
    return Status::error(
        StatusCode::FailedPrecondition,
        (std::string(what) + " inside a command: only exec may call runSub").c_str());
  }
  if (rt_.hasStickyError()) {
    Status stray = rt_.takeStickyError();
    return Status::error(
        StatusCode::FailedPrecondition,
        (std::string(what) + ": an earlier error was never collected: " + stray.message())
            .c_str());
  }
  return Status();
}

Status CommandExecutor::collect(Status s)
{
  if (!rt_.hasStickyError()) {
    return s;
  }
  Status sticky = rt_.takeStickyError();
  return s.ok() ? sticky : combine(s, "; also: ", sticky);
}

void CommandExecutor::discardRecord(CommandRecord &rec)
{
  SlotScope slot(slotDepth_);
  rec.discard();
}

Status CommandExecutor::checkRerun(const CommandDef &def, Command &cmd) const
{
  if (stack_.size() == 0 || !cmd.hasRedo() || def.has(CommandFlags::RerunSafe)) {
    return Status();
  }
  if (neverRedone()) {
    return Status();
  }
  for (int i = int(stack_.size()) - 1; i >= 0; i--) {
    if (!stack_[i]->command().hasRedo()) {
      const std::string sub = def.name().c_str();
      const std::string parent = stack_[i]->def().name().c_str();
      return Status::error(StatusCode::FailedPrecondition,
                           ("runSub(" + sub + "): '" + parent +
                            "' has no redo slot, so its redo discards its sub-commands "
                            "and runs its exec again, and '" +
                            sub + "' has a redo slot and isn't RerunSafe: give '" +
                            parent + "' a redo slot")
                               .c_str());
    }
  }
  return Status();
}

Result<RecordPtr> CommandExecutor::start(Context &ctx,
                                         const CommandDef &def,
                                         Owned<Command> cmd,
                                         PropertyBag inputs,
                                         uint64_t gesture)
{
  if (ctx.executor() != this) {
    return Status::error(StatusCode::FailedPrecondition,
                         "the Context belongs to another executor");
  }
  Result<PropertyBag> bag = conformInputs(rt_, def, inputs);
  Status refused = bag.status();
  if (refused.ok()) {
    /* Before the required check, so a required one with nothing there is refused
     * naming its path, and before canRun, which may look at what was captured. */
    SlotScope slot(slotDepth_);
    refused = detail::captureInputs(ctx, def, *bag);
  }
  refused = refused.ok() ? missingInput(def, *bag) : refused;
  if (!refused.ok()) {
    if (cmd) {
      SlotScope slot(slotDepth_);
      cmd.get().discard();
    }
    return refused;
  }
  std::optional<StableRef> prefix;
  if (ctx.hasPrefix()) {
    Result<StableRef> address = canonicalize(ctx, Path());
    if (!address.ok()) {
      if (cmd) {
        SlotScope slot(slotDepth_);
        cmd.get().discard();
      }
      return Status::error(
          address.status().code(),
          (std::string("the path prefix: ") + address.status().message()).c_str());
    }
    prefix = std::move(address).value();
  }
  const bool fromFactory = !cmd;
  if (!cmd) {
    SlotScope slot(slotDepth_);
    Result<Owned<Command>> made = def.instantiate(rt_);
    if (!made.ok()) {
      return collect(made.status());
    }
    cmd = std::move(made).value();
  }
  RecordPtr rec(litestl::alloc::New<CommandRecord>(
      "coredcc::CommandRecord", &def, std::move(cmd), std::move(bag).value()));
  rec->rt_ = &rt_;
  rec->fromFactory_ = fromFactory;
  rec->sub_ = stack_.size() > 0;
  rec->gesture_ = gesture;
  rec->prefix_ = std::move(prefix);
  rec->scene_ = detail::lockScene(ctx);
  if (Status r = checkRerun(def, rec->command()); !r.ok()) {
    discardRecord(*rec);
    return collect(r);
  }
  if (group_ && !rec->sub_ && def.has(CommandFlags::UndoBarrier)) {
    discardRecord(*rec);
    return collect(Status::error(StatusCode::FailedPrecondition,
                                 ("'" + std::string(def.name().c_str()) +
                                  "' is an UndoBarrier, and a group is open")
                                     .c_str()));
  }
  Status ok;
  {
    SlotScope slot(slotDepth_);
    BagScope scope(ctx, *rec);
    ok = rec->command().canRun(ctx);
  }
  ok = collect(ok);
  if (!ok.ok()) {
    discardRecord(*rec);
    return ok;
  }
  return rec;
}

bool CommandExecutor::neverRedone() const
{
  const CommandRecord &top = *stack_[0];
  return !history_ ||
         (!top.sub_ && top.def().has(CommandFlags::NoUndo | CommandFlags::UndoBarrier));
}

Status CommandExecutor::execFrame(Context &ctx, CommandRecord &rec)
{
  /* "Left unset" means unset by this exec: a redo without a redo slot runs it again. */
  rec.outputs().resetAll();
  rec.outputs().clearRefused();
  const int savedDepth = slotDepth_;
  slotDepth_ = 0;
  stack_.append(&rec);
  auditor_->begin(ctx);
  Status s = rec.exec(ctx);
  auditor_->end(ctx, rec, s.ok() && !rt_.hasStickyError());
  const bool exempt = neverRedone();
  stack_.pop_back();
  slotDepth_ = savedDepth;
  return checkExec(ctx, rec, exempt, std::move(s));
}

Status CommandExecutor::checkOutputs(const CommandDef &def, const PropertyBag &outputs)
{
  const std::string id = def.name().c_str();
  if (const Status &w = outputs.refused(); !w.ok()) {
    return Status::error(
        w.code(),
        ("'" + id + "' wrote no value to an output that isn't Optional: " + w.message())
            .c_str());
  }
  for (int i = 0; i < outputs.size(); i++) {
    if (outputs.isRequired(i) && !outputs.wasSet(i)) {
      return Status::error(StatusCode::FailedPrecondition,
                           ("'" + id + "' left its output '" +
                            outputs.def(i).apiName().c_str() +
                            "' unset, and it isn't Optional and has no default")
                               .c_str());
    }
  }
  return Status();
}

Status
CommandExecutor::checkExec(Context &ctx, CommandRecord &rec, bool exempt, Status ran)
{
  litestl::util::Vector<detail::RecordLatch::Made> made;
  std::swap(made, rec.latch_.made);
  const CommandDef &def = rec.def();
  /* A failed exec fails the run anyway, and leaves its state as a failed exec does. */
  if (!ran.ok() || rt_.hasStickyError()) {
    return ran;
  }
  const std::string id = def.name().c_str();
  const bool madeBad =
      made.size() > 0 && !exempt && (!rec.command().hasRedo() || def.isScript());
  Status refused;
  if (madeBad) {
    refused = Status::error(
        StatusCode::FailedPrecondition,
        def.isScript()
            ? ("'" + id +
               "' makes blocks directly: make them through sub-commands, and give it a "
               "redo slot that does nothing")
                  .c_str()
            : ("'" + id +
               "' makes blocks in its own exec: give it a redo slot (CreatedBlocks)")
                  .c_str());
  }
  /* An interactive command's outputs are checked at commit. */
  if (!def.has(CommandFlags::Interactive) || rec.sub_) {
    if (Status o = checkOutputs(def, rec.outputs()); !o.ok()) {
      refused = refused.ok() ? std::move(o) : combine(refused, "; also: ", o);
    }
  }
  if (refused.ok()) {
    return ran;
  }
  /* Its exec returned ok, so its own edits are applied: undo them once, whichever check
   * failed. A NoUndo or UndoBarrier command's undo may do nothing, so it isn't called for
   * its outputs. The record is the caller's to discard (or, on a redo, to keep). */
  SlotScope slot(slotDepth_);
  rec.rollBackSubs(ctx);
  if (madeBad || !def.has(CommandFlags::NoUndo | CommandFlags::UndoBarrier)) {
    rec.undo(ctx, RollForward::Off);
  }
  if (madeBad) {
    destroyMade(rt_, made);
  }
  return refused; /* the caller collects the sticky errors of the clean-up */
}

Status CommandExecutor::execRecord(Context &ctx, CommandRecord &rec)
{
  Status s = collect(execFrame(ctx, rec));
  if (!s.ok()) {
    {
      SlotScope slot(slotDepth_);
      rec.rollBackSubs(ctx);
      rec.discard();
    }
    s = collect(s);
  }
  return s;
}

Result<PropertyBag> CommandExecutor::finish(Context &, RecordPtr rec)
{
  PropertyBag outputs = rec->outputs();
  const CommandDef &def = rec->def();
  rt_.ext<LastUsedStore>().remember(def, rec->inputs());
  {
    SlotScope slot(slotDepth_);
    if (!history_ || def.has(CommandFlags::NoUndo)) {
      rec->discard();
    } else if (def.has(CommandFlags::UndoBarrier)) {
      rec->discard();
      history_->pushBarrier();
    } else if (group_) {
      addToGroup(std::move(rec));
    } else {
      rec->historyId_ = std::exchange(keepId_, 0); /* 0: the history gives one */
      history_->push(std::move(rec));
    }
  }
  if (rt_.hasStickyError()) {
    /* From the history's upkeep (byteSize, folding, discarding old entries). */
    Status s = rt_.takeStickyError();
    return Status::error(s.code(),
                         ("'" + std::string(def.name().c_str()) +
                          "' ran and was recorded, but the history's upkeep "
                          "failed: " +
                          s.message())
                             .c_str());
  }
  return outputs;
}

Result<PropertyBag> CommandExecutor::runInstance(Context &ctx,
                                                 const CommandDef &def,
                                                 Owned<Command> cmd,
                                                 PropertyBag inputs)
{
  return runTop(ctx, def, std::move(cmd), std::move(inputs), 0);
}

Result<PropertyBag> CommandExecutor::runUndoable(Context &ctx,
                                                 const CommandDef &def,
                                                 Owned<Command> cmd,
                                                 uint64_t gestureId,
                                                 PropertyBag inputs)
{
  return running() ? subRun(ctx, def, std::move(cmd), std::move(inputs), gestureId)
                   : runTop(ctx, def, std::move(cmd), std::move(inputs), gestureId);
}

Result<PropertyBag> CommandExecutor::runTop(Context &ctx,
                                            const CommandDef &def,
                                            Owned<Command> cmd,
                                            PropertyBag inputs,
                                            uint64_t gesture)
{
  const std::string what = "run(" + std::string(def.name().c_str()) + ")";
  CDCC_TRY(rt_.busyIfEvaluating(what.c_str()));
  CDCC_TRY(refuseNested(what.c_str()));
  if (open_) {
    return busy(def.name().c_str());
  }
  if (def.has(CommandFlags::Interactive)) {
    return Status::error(
        StatusCode::FailedPrecondition,
        ("'" + std::string(def.name().c_str()) + "' is interactive: use beginInteractive")
            .c_str());
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  Result<RecordPtr> rec = start(ctx, def, std::move(cmd), std::move(inputs), gesture);
  if (!rec.ok()) {
    return rec.status();
  }
  CDCC_TRY(execRecord(ctx, **rec));
  return finish(ctx, std::move(rec).value());
}

Result<PropertyBag>
CommandExecutor::run(Context &ctx, const CommandDef &def, PropertyBag inputs)
{
  return runInstance(ctx, def, Owned<Command>(), std::move(inputs));
}

Result<PropertyBag>
CommandExecutor::run(Context &ctx, std::string_view id, PropertyBag inputs)
{
  const CommandDef *def = rt_.ext<CommandRegistry>().find(id);
  if (!def) {
    return rt_.ext<CommandRegistry>().unknown(id);
  }
  return run(ctx, *def, std::move(inputs));
}

Status CommandExecutor::canRun(Context &ctx, const CommandDef &def, PropertyBag inputs)
{
  CDCC_TRY(rt_.busyIfEvaluating("canRun"));
  if (running() || slotDepth_ > 0) {
    return Status::error(StatusCode::FailedPrecondition, "canRun inside a command");
  }
  if (rt_.hasStickyError()) {
    return Status::error(StatusCode::FailedPrecondition,
                         "canRun: an earlier error was never collected");
  }
  if (open_) {
    return busy(def.name().c_str());
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  Result<RecordPtr> rec = start(ctx, def, Owned<Command>(), std::move(inputs));
  if (!rec.ok()) {
    return rec.status();
  }
  discardRecord(**rec);
  return collect(Status());
}

Result<PropertyBag>
CommandExecutor::runSub(Context &ctx, Owned<Command> cmd, const CommandDef &def)
{
  return subRun(ctx, def, std::move(cmd), def.newInputs());
}

Result<PropertyBag>
CommandExecutor::runSub(Context &ctx, const CommandDef &def, PropertyBag inputs)
{
  return subRun(ctx, def, Owned<Command>(), std::move(inputs));
}

Result<PropertyBag> CommandExecutor::subRun(Context &ctx,
                                            const CommandDef &def,
                                            Owned<Command> cmd,
                                            PropertyBag inputs,
                                            uint64_t gesture)
{
  CDCC_TRY(rt_.busyIfEvaluating("runSub"));
  if (!running() || slotDepth_ > 0) {
    return Status::error(
        StatusCode::FailedPrecondition,
        ("runSub(" + std::string(def.name().c_str()) + ") outside a command's exec")
            .c_str());
  }
  if (int(stack_.size()) >= kMaxNesting) {
    return Status::error(StatusCode::OutOfRange,
                         ("runSub(" + std::string(def.name().c_str()) +
                          "): commands nested deeper than " + std::to_string(kMaxNesting))
                             .c_str());
  }
  /* The parent's drift hash: which sub-command, given what, and how it went (§4.3). */
  CommandRecord *parent = stack_.last();
  const uint32_t position = parent->reads_.subs++;
  if (rt_.readsNoted()) {
    rt_.noteRead(ReadKind::SubStart, detail::subStartHash(position, def, inputs));
  }
  Result<RecordPtr> rec = start(ctx, def, std::move(cmd), std::move(inputs), gesture);
  if (!rec.ok()) {
    rt_.noteRead(ReadKind::SubEnd, detail::statusHash(rec.status()));
    return rec.status();
  }
  auditor_->pause(ctx);
  const Status ran = execRecord(ctx, **rec);
  auditor_->resume(ctx);
  rt_.noteRead(ReadKind::SubEnd, ran.ok() ? (*rec)->reads_.h : detail::statusHash(ran));
  CDCC_TRY(ran);
  PropertyBag outputs = (*rec)->outputs();
  parent->subs_.append(rec->release());
  return outputs;
}

Status CommandExecutor::undo(Context &ctx)
{
  CDCC_TRY(rt_.busyIfEvaluating("undo"));
  if (pendingEnds_ > 0) {
    /* The drag stays open: cancelling or committing it ends the group. */
    return Status::error(StatusCode::FailedPrecondition,
                         "undo: a group is open until the interactive command ends");
  }
  if (open_ && !running() && slotDepth_ == 0) {
    return cancel(
        ctx); /* before the stray-error check: cancel collects the live phase's */
  }
  CDCC_TRY(refuseNested("undo"));
  if (group_) {
    return Status::error(StatusCode::FailedPrecondition, "undo: a group is open");
  }
  if (!history_) {
    return Status::error(StatusCode::FailedPrecondition, "no undo history");
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  Status s;
  {
    SlotScope slot(slotDepth_);
    s = history_->undo(ctx);
  }
  return collect(s);
}

Status CommandExecutor::redo(Context &ctx)
{
  CDCC_TRY(rt_.busyIfEvaluating("redo"));
  if (pendingEnds_ > 0) {
    /* The drag stays open: cancelling or committing it ends the group. */
    return Status::error(StatusCode::FailedPrecondition,
                         "redo: a group is open until the interactive command ends");
  }
  if (open_ && !running() && slotDepth_ == 0) {
    return cancel(
        ctx); /* before the stray-error check: cancel collects the live phase's */
  }
  CDCC_TRY(refuseNested("redo"));
  if (group_) {
    return Status::error(StatusCode::FailedPrecondition, "redo: a group is open");
  }
  if (!history_) {
    return Status::error(StatusCode::FailedPrecondition, "no undo history");
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  Status s;
  {
    SlotScope slot(slotDepth_);
    s = history_->redo(ctx);
  }
  return collect(s);
}

Status CommandExecutor::rerunHead(Context &ctx,
                                  PropertyBag newInputs,
                                  const std::vector<std::string> &recapture)
{
  CDCC_TRY(rt_.busyIfEvaluating("rerunHead"));
  CDCC_TRY(refuseNested("rerunHead"));
  if (open_) {
    return busy("rerunHead");
  }
  if (group_) {
    return Status::error(StatusCode::FailedPrecondition, "rerunHead: a group is open");
  }
  CommandRecord *head = history_ ? history_->head() : nullptr;
  if (!head) {
    return Status::error(StatusCode::FailedPrecondition,
                         "rerunHead: no command to re-run (or one was undone since)");
  }
  const CommandDef &def = head->def();
  const std::string id = def.name().c_str();
  if (def.has(CommandFlags::Interactive)) {
    return Status::error(
        StatusCode::FailedPrecondition,
        ("rerunHead: '" + id + "' is interactive; its values came from the drag")
            .c_str());
  }
  if (!head->fromFactory()) {
    return Status::error(StatusCode::FailedPrecondition,
                         ("rerunHead: '" + id +
                          "' was run from an instance, so its inputs can't re-run it")
                             .c_str());
  }
  if (head->folded()) {
    return Status::error(StatusCode::FailedPrecondition,
                         ("rerunHead: '" + id +
                          "' folded several runs into one step: re-running it would undo "
                          "them all and run once")
                             .c_str());
  }
  Result<PropertyBag> fresh = conformInputs(rt_, def, newInputs);
  if (!fresh.ok()) {
    return fresh.status();
  }
  for (const std::string &name : recapture) {
    const int i = fresh->indexOf(name);
    if (i < 0 || !fresh->def(i).isFromContext()) {
      return Status::error(StatusCode::InvalidArgument,
                           ("rerunHead: '" + id + "' has no fromContext input '" + name +
                            "' to capture again")
                               .c_str());
    }
    if (fresh->givenUnset(i) || (fresh->wasSet(i) && !fresh->captured(i))) {
      return Status::error(StatusCode::InvalidArgument,
                           ("rerunHead: '" + id + "' input '" + name +
                            "' is given a value and named to capture again")
                               .c_str());
    }
    fresh->reset(name).ignore();
  }
  /* Before the undo: refused there, the old run would have to be redone. The run
   * captures what wasn't given, after the undo. */
  if (Status m = missingInput(def, *fresh, true); !m.ok()) {
    return Status::error(m.code(), ("rerunHead: " + std::string(m.message())).c_str());
  }
  /* The new run goes in the head's scene, which must be there to put back; a recapture
   * reads the context as it is now, scene and all. */
  const bool lockScene = recapture.empty();
  if (Status sc = lockScene ? head->checkScene(ctx) : Status(); !sc.ok()) {
    return Status::error(
        sc.code() == StatusCode::HistoryLost ? StatusCode::FailedPrecondition : sc.code(),
        ("rerunHead: '" + id + "': " + sc.message()).c_str());
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  Status pre;
  {
    SlotScope slot(slotDepth_);
    pre = head->preflightUndo(ctx);
  }
  if (!pre.ok()) {
    return Status::error(pre.code(),
                         ("rerunHead: " + std::string(pre.message())).c_str());
  }

  UndoReport undone;
  {
    SlotScope slot(slotDepth_);
    undone = head->undo(ctx); /* in place: a roll-forward leaves it in the history */
  }
  if (Status u = withWarnings(collect(Status()), *head); !u.ok()) {
    if (undone.outcome == UndoOutcome::RolledForward) {
      return Status::error(u.code(),
                           ("rerunHead: undoing the previous run failed, so it was "
                            "redone and kept: " +
                            std::string(u.message()))
                               .c_str());
    }
    discardRecord(*history_->popHead());
    return Status::error(u.code(),
                         ("rerunHead: undoing the previous run failed, and it was "
                          "dropped: " +
                          std::string(u.message()))
                             .c_str());
  }
  RecordPtr old = history_->popHead();
  /* Both runs exist until the old one goes, which could push out steps that fit. */
  {
    SlotScope slot(slotDepth_);
    history_->holdBudget(true);
  }
  const auto releaseBudget = [this] {
    SlotScope slot(slotDepth_);
    history_->holdBudget(false);
  };

  Result<PropertyBag> out = [&] {
    PrefixScope prefix(ctx, old->prefix());
    SceneScope scene(ctx, lockScene ? old->scene_ : detail::SceneLock());
    keepId_ = old->historyId_; /* the new record stands for the old one */
    Result<PropertyBag> ran = run(ctx, def, std::move(fresh).value());
    keepId_ = 0;
    return ran;
  }();
  if (out.ok()) {
    discardRecord(*old);
    old.reset();
    releaseBudget();
    if (rt_.hasStickyError()) {
      Status up = rt_.takeStickyError();
      return Status::error(up.code(),
                           ("rerunHead: '" + id +
                            "' ran again and was recorded, but discarding old runs "
                            "failed: " +
                            up.message())
                               .c_str());
    }
    return Status();
  }
  Status r;
  {
    SlotScope slot(slotDepth_);
    r = old->redo(ctx);
  }
  r = collect(r);
  if (!r.ok()) {
    old->takeWarnings();
    discardRecord(*old);
    old.reset();
    releaseBudget();
    return collect(combine(out.status(), "; restoring the previous run also failed: ", r));
  }
  const Status failed = withWarnings(out.status(), *old);
  {
    SlotScope slot(slotDepth_);
    history_->push(std::move(old));
  }
  releaseBudget();
  return collect(failed);
}

Status
CommandExecutor::revertHead(Context &ctx,
                            litestl::util::function_ref<bool(CommandRecord &rec)> which)
{
  CDCC_TRY(rt_.busyIfEvaluating("revertHead"));
  CDCC_TRY(refuseNested("revertHead"));
  if (open_) {
    return busy("revertHead");
  }
  Binding bind(ctx, this);
  CDCC_TRY(bind.status());
  while (CommandRecord *head = revertTarget()) {
    if (!which(*head)) {
      break;
    }
    Status pre;
    {
      SlotScope slot(slotDepth_);
      pre = head->preflightUndo(ctx);
    }
    if (!pre.ok()) {
      return Status::error(pre.code(),
                           ("revertHead: " + std::string(pre.message())).c_str());
    }
    UndoReport undone;
    {
      SlotScope slot(slotDepth_);
      undone = head->undo(ctx); /* in place: a roll-forward leaves it where it is */
    }
    Status u = withWarnings(collect(Status()), *head);
    if (undone.outcome == UndoOutcome::RolledForward) {
      return Status::error(u.code(),
                           ("revertHead: undoing '" +
                            std::string(head->def().name().c_str()) +
                            "' failed, so it was redone and kept: " + u.message())
                               .c_str());
    }
    RecordPtr rec;
    if (group_ && group_->subCount() > 0) {
      rec.reset(group_->subs_.last());
      group_->subs_.pop_back();
      for (int &mark : groupMarks_) {
        mark = mark < group_->subCount() ? mark : group_->subCount();
      }
      groupFoldable_ = false;
    } else {
      rec = history_->popHead();
    }
    discardRecord(*rec);
    CDCC_TRY(collect(u));
  }
  return Status();
}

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
