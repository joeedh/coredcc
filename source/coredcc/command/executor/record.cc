#include "coredcc/command/executor/internal.h"

#include "coredcc/lib/library.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace coredcc {

using detail::BagScope;
using detail::combine;
using detail::SceneScope;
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
  Status s;
  if (cmd_.get().hasCheckUndo()) {
    BagScope scope(ctx, *this);
    s = withSticky(ctx, cmd_.get().checkUndo(ctx));
  }
  ctx.preflight()->countStep();
  return s.ok() ? s : named(*this, s, "undone");
}

namespace {

const char *stateName(BlockState s)
{
  switch (s) {
  case BlockState::Live:
    return "live";
  case BlockState::InHistory:
    return "deleted";
  case BlockState::Detached:
    return "detached";
  case BlockState::Placeholder:
    return "a placeholder";
  case BlockState::Doomed:
    return "dropped";
  }
  return "?";
}

} // namespace

Status CommandRecord::checkScene(Context &ctx) const
{
  Library *lib = scene_.lib.get();
  if (lib != ctx.library()) {
    return Status::error(StatusCode::FailedPrecondition,
                         "it ran in another document than the context's");
  }
  if (scene_.kind != detail::SceneLock::Kind::Block) {
    return Status();
  }
  if (!lib) {
    return Status::error(StatusCode::HistoryLost, "the document it ran in is gone");
  }
  const BlockHandle h = lib->find(scene_.id);
  const Datablock *b = h ? lib->get(h) : nullptr;
  if (!b || b->state() == BlockState::Doomed) {
    return Status::error(StatusCode::HistoryLost, "the scene it ran in is gone");
  }
  if (b->state() != scene_.state) {
    return Status::error(StatusCode::FailedPrecondition,
                         (std::string("the scene it ran in was ") +
                          stateName(scene_.state) + " then, and is " +
                          stateName(b->state()) + " now")
                             .c_str());
  }
  return Status();
}

const CommandDef *CommandRecord::retiredBelow() const
{
  for (const CommandDef *def : droppedDefs_) {
    if (def->retired()) {
      return def;
    }
  }
  for (const CommandRecord *s : subs_) {
    const CommandDef *def = s->def_->retired() ? s->def_ : s->retiredBelow();
    if (def) {
      return def;
    }
  }
  return nullptr;
}

const CommandDef *CommandRecord::retiredInRedo() const
{
  if (!cmd_.get().hasRedo()) {
    return retiredBelow();
  }
  for (const CommandRecord *s : subs_) {
    if (const CommandDef *def = s->retiredInRedo()) {
      return def;
    }
  }
  return nullptr;
}

Status CommandRecord::checkRerun(Context &ctx) const
{
  CDCC_TRY(checkScene(ctx));
  if (const CommandDef *gone = retiredBelow()) {
    return Status::error(
        StatusCode::FailedPrecondition,
        (ctx.runtime().ext<CommandRegistry>().whatBecameOf(*gone) +
         " since, and redoing this step would run it again, with another result")
            .c_str());
  }
  return Status();
}

void CommandRecord::noteDroppedSub(const Runtime &rt,
                                   const CommandDef &def,
                                   const CommandRecord *rec)
{
  const auto note = [this](const CommandDef *d) {
    if (std::find(droppedDefs_.begin(), droppedDefs_.end(), d) == droppedDefs_.end()) {
      droppedDefs_.push_back(d);
    }
  };
  /* Only a registered def lives as long as the history. */
  const CommandRegistry *reg = rt.findExt<CommandRegistry>();
  if (reg && reg->find(def.id()) == &def) {
    note(&def);
  }
  if (!rec) {
    return;
  }
  for (const CommandDef *d : rec->droppedDefs_) {
    note(d);
  }
  for (const CommandRecord *s : rec->subs_) {
    noteDroppedSub(rt, *s->def_, s);
  }
}

Status CommandRecord::checkRedoPass(Context &ctx)
{
  Command &cmd = cmd_.get();
  if (cmd.hasRedo()) { /* else redo drops the sub-commands and runs exec again */
    for (CommandRecord *s : subs_) {
      CDCC_TRY(s->checkRedoPass(ctx));
    }
  } else if (Status sc = checkRerun(ctx); !sc.ok()) {
    return named(*this, sc, "redone");
  }
  Status s;
  if (cmd.hasCheckRedo()) {
    BagScope scope(ctx, *this);
    s = withSticky(ctx, cmd.checkRedo(ctx));
  }
  ctx.preflight()->countStep();
  return s.ok() ? s : named(*this, s, "redone");
}

Status CommandRecord::exec(Context &ctx)
{
  reads_.reset();
  saidNothing_ = madeBlocks_ = false;
  Status s;
  {
    BagScope scope(ctx, *this, true);
    s = cmd_.get().exec(ctx);
    madeBlocks_ = latch_.made.size() > 0;
    /* An interactive command's edits come after its exec: commit reads its claim. */
    if (s.ok() && (sub_ || !def_->has(CommandFlags::Interactive))) {
      noteClaim(ctx);
    }
  }
  if (!ranOnce_ && s.ok() && !ctx.runtime().hasStickyError()) {
    /* The first run's reads, which every re-run compares with. */
    ranOnce_ = true;
    firstReads_ = reads_.h;
#ifndef NDEBUG
    firstTrace_ = reads_.trace;
#endif
  }
  return s;
}

void CommandRecord::noteClaim(Context &ctx)
{
  saidNothing_ = ctx.changedNothing();
  if (saidNothing_ && madeBlocks_) {
    ctx.runtime().warn("'" + std::string(def_->name().c_str()) +
                       "' said that it changed nothing, but it made blocks: the claim is "
                       "ignored");
  }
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
  if (self && report.outcome == UndoOutcome::RolledForward) {
    if (Status r = putBackOwn(ctx, true); !r.ok()) {
      failure =
          combine(failure, "; rolling forward, putting its own edits back failed: ", r);
      report = {UndoOutcome::Partial, false};
    }
  }
  rt.setStickyError(std::move(failure));
  return report;
}

Status CommandRecord::putBackOwn(Context &ctx, bool applied)
{
  if (subs_.size() == 0 || !cmd_.get().hasPutBack()) {
    return Status();
  }
  BagScope scope(ctx, *this);
  const bool outerPartial = ctx.leftPartial();
  Status s = detail::withSticky(ctx, cmd_.get().putBack(ctx, applied));
  ctx.setLeftPartial(outerPartial);
  return s;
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

Status CommandRecord::rerun(Context &ctx)
{
  /* Also checked by the preflight; D5's roll-forward and rerunHead's fallback skip it. */
  if (Status sc = checkRerun(ctx); !sc.ok()) {
    return named(*this, sc, "redone");
  }
  /* The old sub-commands go once the exec is done, as rerunHead's old record does. Their
   * pins hold what the first run's did, so a purge in the exec spares it (rerun plan
   * §12). They are undone, and a RerunSafe discard of an undone run doesn't change the
   * document. */
  litestl::util::Vector<CommandRecord *> old;
  std::swap(old, subs_);
  std::vector<const CommandDef *> oldDropped;
  std::swap(oldDropped, droppedDefs_);
  SceneScope scene(ctx, scene_);
  const bool compare = ranOnce_; /* else this exec sets the reads to compare with */
  /* exec runs its sub-commands again; ctx's executor must collect them. */
  CommandExecutor *ex = ctx.executor();
  Status s = withSticky(ctx, ex ? ex->execFrame(ctx, *this) : exec(ctx));
  latch_.made.clear(); /* without an executor nothing checks them */
  if (!s.ok()) {
    rollBackSubs(ctx);     /* in the scene they ran in */
    std::swap(old, subs_); /* the record as it was, undone, for the next redo */
    std::swap(oldDropped, droppedDefs_);
    return s;
  }
  const auto addWarning = [&](std::string w) {
    ctx.runtime().warn(w);
    warnings_ = warnings_.empty() ? std::move(w) : warnings_ + "; " + w;
  };
  for (CommandRecord *sub : old) {
    sub->discard();
    litestl::alloc::Delete(sub);
  }
  if (ctx.runtime().hasStickyError()) {
    /* The redo took effect, so the error can't fail it. */
    const Status e = ctx.runtime().takeStickyError();
    addWarning(
        "redo of '" + std::string(def_->name().c_str()) +
        "': discarding the sub-commands of its previous run failed: " + e.message());
  }
  if (!compare || reads_.h == firstReads_) {
    return s;
  }
  std::string w = "redo of '" + std::string(def_->name().c_str()) +
                  "' ran in a changed context: what it read from the context differs "
                  "from its first run";
#ifndef NDEBUG
  const int n = int(firstTrace_.size() < reads_.trace.size() ? firstTrace_.size()
                                                             : reads_.trace.size());
  int at = 0;
  while (at < n && firstTrace_[at].kind == reads_.trace[at].kind &&
         firstTrace_[at].hash == reads_.trace[at].hash)
  {
    at++;
  }
  if (at < n) {
    w += " (first at step " + std::to_string(at + 1) + ", " +
         readKindName(reads_.trace[at].kind) + ")";
  } else if (firstTrace_.size() != reads_.trace.size()) {
    w += " (it made " + std::to_string(reads_.trace.size()) + " reads, and " +
         std::to_string(firstTrace_.size()) + " the first time)";
  }
#endif
  addWarning(std::move(w));
  return s;
}

void CommandRecord::gatherWarnings(std::string &out)
{
  for (CommandRecord *sub : subs_) {
    sub->gatherWarnings(out);
  }
  if (!warnings_.empty()) {
    out += out.empty() ? "" : "; ";
    out += warnings_;
    warnings_.clear();
  }
}

std::string CommandRecord::takeWarnings()
{
  std::string out;
  gatherWarnings(out);
  return out;
}

Status CommandRecord::redo(Context &ctx, UndoOutcome *outcome)
{
  UndoOutcome ignored;
  UndoOutcome &how = outcome ? *outcome : ignored;
  how = UndoOutcome::Done;
  Status s;
  if (!cmd_.get().hasRedo()) {
    s = rerun(ctx);
    if (s.ok()) {
      return s;
    }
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
    } else if (!ctx.runtime().hasStickyError()) {
      if (Status back = putBackOwn(ctx, false); !back.ok()) {
        ctx.runtime().setStickyError(std::move(back)); /* Partial, below */
      }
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
    noteDroppedSub(ctx.runtime(), *subs_[i]->def_, subs_[i]);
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
  /* A re-run of the head runs these inputs from the state before its first run, so
   * neither run's reads are a redo's: the next exec sets those later ones compare with.
   * The scenes are equal (tryFold). */
  ranOnce_ = false;
  folded_ = true;
}

bool CommandRecord::tryFold(CommandRecord &next)
{
  Command &mine = cmd_.get();
  Command &theirs = next.command();
  if (subs_.size() > 0 || next.subCount() > 0 || !mine.hasFold() || !theirs.hasFold()) {
    return false;
  }
  /* Different gestures never fold, so cancelGesture finds every run it was given. */
  if (gesture_ != next.gesture_ || retiredFold(next)) {
    return false;
  }
  const uint64_t key = theirs.foldKey();
  if (key == 0 || mine.foldKey() != key || prefix_ != next.prefix_ ||
      !(scene_ == next.scene_) || !mine.foldFrom(theirs))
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
