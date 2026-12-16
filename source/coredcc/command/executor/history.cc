#include "coredcc/command/executor/internal.h"

#include "coredcc/command/block_commands.h"
#include "coredcc/command/snapshot_store.h"

#include <string>

namespace coredcc {

using detail::combine;

namespace {

/* Marks the history as inside a record's slot; nested calls are refused. */
class HistoryCall {
public:
  explicit HistoryCall(bool &flag) : flag_(flag)
  {
    CDCC_CHECK(!flag_, "LinearHistory called from inside one of its records' slots");
    flag_ = true;
  }
  ~HistoryCall()
  {
    flag_ = false;
  }

private:
  bool &flag_;
};

} // namespace

void LinearHistory::addNotice(const std::string &note)
{
  if (!note.empty()) {
    notice_ = notice_.empty() ? note : notice_ + "; " + note;
  }
}

LinearHistory::~LinearHistory()
{
  clear();
}

std::shared_ptr<SnapshotStore> LinearHistory::snapshotStore(Runtime &rt)
{
  if (!store_) {
    store_ = std::make_shared<SnapshotStore>(rt.secretKey());
  }
  return store_;
}

void LinearHistory::drop(CommandRecord *r)
{
  used_ -= r->cachedSize_;
  r->discard();
  litestl::alloc::Delete(r);
}

void LinearHistory::truncateRedo()
{
  if (int(entries_.size()) == cursor_) {
    return;
  }
  const detail::HistoryDestroysScope together(*entries_.last()->rt_);
  while (int(entries_.size()) > cursor_) {
    CommandRecord *r = entries_.last();
    entries_.pop_back();
    drop(r);
  }
}

void LinearHistory::push(RecordPtr rec)
{
  HistoryCall call(inCall_);
  notice_.clear();
  rolledForward_ = 0;
  truncateRedo();
  if (headFoldable_ && cursor_ > floor_) {
    CommandRecord *head = entries_[cursor_ - 1];
    if (head->tryFold(*rec)) {
      used_ -= head->cachedSize_;
      head->cachedSize_ = head->byteSize();
      used_ += head->cachedSize_;
      serial_++;
      enforceBudget();
      return;
    }
  }
  rec->cachedSize_ = rec->byteSize();
  used_ += rec->cachedSize_;
  if (rec->historyId_ == 0) {
    rec->historyId_ = ++lastId_; /* a popped record pushed back keeps its id */
  }
  serial_++;
  entries_.append(rec.release());
  cursor_ = int(entries_.size());
  headValid_ = headFoldable_ = true;
  enforceBudget();
}

void LinearHistory::pushBarrier()
{
  HistoryCall call(inCall_);
  notice_.clear();
  rolledForward_ = 0;
  truncateRedo();
  floor_ = cursor_;
  headFoldable_ = false;
  serial_++;
}

void LinearHistory::enforceBudget()
{
  if (held_ > 0 || cursor_ <= 1 || memoryUsed() <= budget_) {
    return; /* the newest stays */
  }
  const detail::HistoryDestroysScope together(*entries_.last()->rt_);
  /* Drop the oldest, one at a time: what one frees in the snapshot store, which shares
   * bytes, shows only once it is gone. The list is shifted once, at the end; one shift
   * each made a large eviction quadratic. `floor_` keeps the history's answers right
   * meanwhile. */
  const int size = int(entries_.size());
  int n = 0;
  while (memoryUsed() > budget_ && cursor_ - n > 1) {
    CommandRecord *r = entries_[n];
    entries_[n++] = nullptr;
    floor_ = floor_ > n ? floor_ : n;
    serial_++;
    drop(r);
  }
  for (int i = n; i < size; i++) {
    entries_[i - n] = entries_[i];
  }
  for (int i = 0; i < n; i++) {
    entries_.pop_back();
  }
  cursor_ -= n;
  floor_ -= n;
}

void LinearHistory::holdBudget(bool hold)
{
  HistoryCall call(inCall_);
  held_ += hold ? 1 : -1;
  CDCC_CHECK(held_ >= 0, "LinearHistory::holdBudget: released more than it was held");
  enforceBudget();
}

void LinearHistory::measure(CommandRecord &rec)
{
  used_ -= rec.cachedSize_;
  rec.cachedSize_ = rec.byteSize();
  used_ += rec.cachedSize_;
}

bool LinearHistory::canUndo() const
{
  return cursor_ > floor_;
}

bool LinearHistory::canRedo() const
{
  return cursor_ < int(entries_.size());
}

Status LinearHistory::undo(Context &ctx)
{
  CDCC_TRY(ctx.runtime().busyIfEvaluating("LinearHistory::undo"));
  if (inCall_) {
    return Status::error(StatusCode::Busy, "LinearHistory::undo from inside a slot");
  }
  notice_.clear();
  if (!canUndo()) {
    return Status::error(StatusCode::FailedPrecondition, "nothing to undo");
  }
  HistoryCall call(inCall_);
  if (Status pre = entries_[cursor_ - 1]->preflightUndo(ctx); !pre.ok()) {
    if (pre.code() != StatusCode::HistoryLost) {
      return pre; /* nothing changed */
    }
    loseBelowCursor(pre);
    return Status();
  }
  const bool wasValid = headValid_;
  headValid_ = headFoldable_ = false;
  serial_++;
  Runtime &rt = ctx.runtime();
  const Status stray = rt.takeStickyError();
  CommandRecord *rec = entries_[--cursor_];
  const UndoReport report = rec->undo(ctx);
  Status failure = rt.takeStickyError();
  if (!stray.ok()) {
    rt.setStickyError(stray);
  }
  measure(*rec);
  /* A roll-forward's re-runs; taken now, since afterFailedUndo may free the record. */
  const std::string warnings = rec->takeWarnings();
  if (report.outcome == UndoOutcome::Done) {
    rolledForward_ = 0;
    return Status();
  }
  if (report.outcome == UndoOutcome::RolledForward) {
    cursor_++; /* applied again: the cursor and the redo side stay */
    headValid_ = wasValid;
  }
  Status s = afterFailedUndo(*rec, report, std::move(failure));
  addNotice(warnings);
  return s;
}

Status LinearHistory::afterFailedUndo(CommandRecord &rec,
                                      const UndoReport &report,
                                      Status failure)
{
  const std::string name = rec.def().name().c_str();
  if (report.outcome != UndoOutcome::RolledForward) {
    /* What it left is unknown: redoing over it isn't safe. */
    rolledForward_ = 0;
    truncateRedo();
    const std::string note =
        "undo of '" + name + "' failed, so it and the commands after it were dropped";
    return combine(failure, "; ", Status::error(failure.code(), note.c_str()));
  }
  const bool again = rolledForward_ == rec.historyId_;
  if (report.checked && !again) {
    rolledForward_ = rec.historyId_;
    const std::string note =
        "undo of '" + name + "' failed and was redone; undo can try again";
    return combine(failure, "; ", Status::error(failure.code(), note.c_str()));
  }
  rolledForward_ = 0;
  const std::string why = "undo of '" + name + "' failed" + (again ? " again" : "") +
                          ": " + failure.message();
  loseBelowCursor(Status::error(failure.code(), why.c_str()));
  const std::string note =
      "undo of '" + name + "' failed and was redone; nothing before it can be undone";
  return combine(failure, "; ", Status::error(failure.code(), note.c_str()));
}

Status LinearHistory::redo(Context &ctx)
{
  CDCC_TRY(ctx.runtime().busyIfEvaluating("LinearHistory::redo"));
  if (inCall_) {
    return Status::error(StatusCode::Busy, "LinearHistory::redo from inside a slot");
  }
  notice_.clear();
  if (!canRedo()) {
    return Status::error(StatusCode::FailedPrecondition, "nothing to redo");
  }
  HistoryCall call(inCall_);
  if (Status pre = entries_[cursor_]->preflightRedo(ctx); !pre.ok()) {
    if (pre.code() != StatusCode::HistoryLost) {
      return pre; /* nothing changed */
    }
    /* It can never be redone, nor can what depends on it: drop them, as a failed redo
     * does. */
    notice_ = std::string("nothing more to redo: ") + pre.message();
    truncateRedo();
    serial_++;
    return Status();
  }
  headValid_ = headFoldable_ = false;
  serial_++;
  rolledForward_ = 0;
  UndoOutcome outcome = UndoOutcome::Done;
  Status s = entries_[cursor_]->redo(ctx, &outcome);
  measure(*entries_[cursor_]);
  addNotice(entries_[cursor_]->takeWarnings());
  if (!s.ok()) {
    if (outcome == UndoOutcome::Partial) {
      truncateRedo(); /* what it left is unknown, and what depends on it */
    }
    return s; /* else it undid its own partial work: the record and the redo side stay */
  }
  cursor_++;
  return Status();
}

void LinearHistory::loseBelowCursor(const Status &why)
{
  notice_ = std::string("nothing more to undo: ") + why.message();
  rolledForward_ = 0;
  const int lost = cursor_;
  {
    /* Released now, oldest first as eviction does, so their pins and journal steps
     * don't wait for the budget. */
    const detail::HistoryDestroysScope together(*entries_[0]->rt_);
    for (int i = 0; i < lost; i++) {
      drop(entries_[i]);
    }
  }
  const int keep = int(entries_.size()) - lost;
  for (int i = 0; i < keep; i++) {
    entries_[i] = entries_[i + lost];
  }
  for (int i = 0; i < lost; i++) {
    entries_.pop_back();
  }
  cursor_ = floor_ = 0;
  headValid_ = headFoldable_ = false;
  serial_++;
}

CommandRecord *LinearHistory::head()
{
  return headValid_ && cursor_ > floor_ ? entries_[cursor_ - 1] : nullptr;
}

RecordPtr LinearHistory::popHead()
{
  CommandRecord *h = head();
  if (!h) {
    return RecordPtr();
  }
  entries_.pop_back();
  rolledForward_ = 0;
  used_ -= h->cachedSize_;
  h->cachedSize_ = 0;
  cursor_--;
  headFoldable_ = false;
  serial_++;
  return RecordPtr(h);
}

void LinearHistory::clear()
{
  HistoryCall call(inCall_);
  notice_.clear();
  rolledForward_ = 0;
  cursor_ = 0;
  truncateRedo();
  floor_ = 0;
  headValid_ = headFoldable_ = false;
  serial_++;
}

HistoryState LinearHistory::state() const
{
  HistoryState s;
  s.serial = serial_;
  s.undoId = canUndo() ? entries_[cursor_ - 1]->historyId_ : 0;
  s.redoId = canRedo() ? entries_[cursor_]->historyId_ : 0;
  s.oldestId = floor_ < int(entries_.size()) ? entries_[floor_]->historyId_ : 0;
  return s;
}

void LinearHistory::setMemoryBudget(uint64_t bytes)
{
  HistoryCall call(inCall_);
  budget_ = bytes;
  enforceBudget();
}

uint64_t LinearHistory::memoryUsed() const
{
  return used_ + (store_ ? store_->total() : 0);
}

Status LinearHistory::validate() const
{
  if (cursor_ < 0 || cursor_ > int(entries_.size()) || floor_ < 0 || floor_ > cursor_) {
    return Status::error(StatusCode::Internal,
                         "LinearHistory: cursor or floor out of range");
  }
  uint64_t total = 0;
  for (const CommandRecord *r : entries_) {
    if (!r) {
      return Status::error(StatusCode::Internal, "LinearHistory: a null entry");
    }
    total += r->cachedSize_;
  }
  if (total != used_) {
    return Status::error(StatusCode::Internal, "LinearHistory: the memory total drifted");
  }
  return Status();
}

} // namespace coredcc
