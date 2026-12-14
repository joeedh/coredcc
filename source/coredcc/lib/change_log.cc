/* The Library's change log (lib/change_log.h). */
#include "coredcc/lib/change_log.h"

namespace coredcc::detail {

namespace {

/* One cell's change, which may coalesce with others like it. */
bool isDelta(const ChangeEntry &e)
{
  return !e.unnamed && e.kinds == ChangeKinds::Refs && !e.delta.rescan;
}

/* Of the same owner, reference kind and `members` flag. */
bool sameGroup(const ChangeEntry &a, const ChangeEntry &b)
{
  return a.h == b.h && a.id == b.id && a.delta.members == b.delta.members &&
         a.delta.anyKind == b.delta.anyKind &&
         (a.delta.anyKind || a.delta.kind == b.delta.kind);
}

} // namespace

bool ChangeLog::absorbs(const ChangeEntry &head, const ChangeEntry &e) const
{
  return !head.unnamed && !e.unnamed && head.kinds == ChangeKinds::Refs &&
         e.kinds == ChangeKinds::Refs && head.delta.rescan && sameGroup(head, e);
}

ChangeLog::ChangeLog(uint64_t epoch) : lastEpoch_(epoch)
{
  ring_.resize(kCapacity);
}

void ChangeLog::push(const ChangeEntry &e)
{
  if (count_ < kCapacity) {
    ring_[(start_ + count_) % kCapacity] = e;
    count_++;
  } else {
    dropped_ = ring_[start_].seq;
    ring_[start_] = e;
    start_ = (start_ + 1) % kCapacity;
  }
}

void ChangeLog::add(uint64_t epoch,
                    BlockHandle h,
                    const BlockId &id,
                    ChangeKinds kinds,
                    const RefDelta &delta)
{
  CDCC_ASSERT(!visiting_, "a change-log visitor reported a change");
  CDCC_ASSERT(epoch >= lastEpoch_, "change-log entries out of epoch order");
  lastEpoch_ = epoch;
  ChangeEntry e;
  e.firstEpoch = epoch;
  e.epoch = epoch;
  e.h = h;
  e.id = id;
  e.kinds = kinds;
  e.delta = delta;
  if (count_ > 0 && absorbs(back(), e)) {
    ChangeEntry &head = back();
    head.seq = nextSeq_++;
    head.epoch = epoch;
    return;
  }
  if (!isDelta(e)) {
    run_ = 0;
  } else if (run_ > 0 && sameGroup(back(), e)) {
    run_++;
  } else {
    run_ = 1;
  }
  if (run_ == kCoalesceAfter) {
    /* The other deltas of the run go, and one rescan stands for all of them. */
    count_ -= kCoalesceAfter - 1;
    e.firstEpoch = ring_[(start_ + count_) % kCapacity].firstEpoch;
    e.delta.from = BlockId();
    e.delta.to = BlockId();
    e.delta.rescan = true;
    run_ = 0;
  }
  e.seq = nextSeq_++;
  push(e);
}

void ChangeLog::addUnnamed(uint64_t epoch)
{
  CDCC_ASSERT(!visiting_, "a change-log visitor reported a change");
  CDCC_ASSERT(epoch >= lastEpoch_, "change-log entries out of epoch order");
  lastEpoch_ = epoch;
  ChangeEntry e;
  e.firstEpoch = epoch;
  e.epoch = epoch;
  e.unnamed = true;
  e.seq = nextSeq_++;
  unnamedSeq_ = e.seq;
  run_ = 0;
  push(e);
}

} // namespace coredcc::detail
