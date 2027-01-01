#pragma once

/** \file
 * The Library's change log: which block each move of the epoch was about, so a reader
 * that remembers where it was can patch what those blocks changed instead of redoing
 * everything (retired plan 2026-12-13-evaluator-structural-changes §5.2).
 */

#include "coredcc/base/assert.h"
#include "coredcc/lib/block.h"

#include "litestl/util/vector.h"

#include <cstdint>

namespace coredcc {

class Scene;

namespace detail {

/** What a change did to its block. An entry may have several. */
enum class ChangeKinds : uint16_t {
  None = 0,
  /** setState: a new state, or a type when a placeholder was filled or unfilled. */
  State = 1 << 0,
  /** A record was made. */
  Made = 1 << 1,
  /** A sweep destroyed the record. The handle no longer works, so the id identifies the
   * block. */
  Destroyed = 1 << 2,
  /** References: see the entry's RefDelta. */
  Refs = 1 << 3,
  /** The record's data pointer (a payload read, a duplicate's copy). */
  Data = 1 << 4,
  Overrides = 1 << 5,
  Attachments = 1 << 6,
  Renamed = 1 << 7,
};

constexpr ChangeKinds operator|(ChangeKinds a, ChangeKinds b)
{
  return ChangeKinds(uint16_t(a) | uint16_t(b));
}
constexpr ChangeKinds operator&(ChangeKinds a, ChangeKinds b)
{
  return ChangeKinds(uint16_t(a) & uint16_t(b));
}
constexpr bool has(ChangeKinds set, ChangeKinds kind)
{
  return (set & kind) != ChangeKinds::None;
}

/**
 * How one report changed the owner's references. Either one cell (a kind, and the target
 * it had and the one it has: `from` is null for a cell that was added, `to` for one that
 * was removed), or a rescan: the owner's references changed in ways the report doesn't
 * itemize, of one kind (coalesced deltas) or of any (`noteRefsChanged(owner)`).
 */
struct RefDelta {
  /** Canonical ids. */
  BlockId from;
  BlockId to;
  RefKind kind = RefKind::Strong;
  bool rescan = false;
  /** A rescan of every kind; `kind` means nothing then. */
  bool anyKind = false;
  /** A report of a Scene's own member cells (Scene::add and the like, plan §5.3). */
  bool members = false;

  static RefDelta cell(RefKind kind, const BlockId &from, const BlockId &to)
  {
    RefDelta d;
    d.kind = kind;
    d.from = from;
    d.to = to;
    return d;
  }
  static RefDelta rescanAll()
  {
    RefDelta d;
    d.rescan = true;
    d.anyKind = true;
    return d;
  }
};

/** One entry of the log. */
struct ChangeEntry {
  /** Ascending in log order. An entry that absorbs a later report takes a new one. */
  uint64_t seq = 0;
  /** The epoch moves it stands for: `epoch` alone, or from `firstEpoch` once deltas
   * were coalesced into it. One move may have several entries (a sweep names each block
   * it destroyed). */
  uint64_t firstEpoch = 0;
  uint64_t epoch = 0;
  /** The block, and its id when it was reported. The handle may be dead by the time the
   * entry is read: check Library::get(h) and the id. */
  BlockHandle h;
  BlockId id;
  ChangeKinds kinds = ChangeKinds::None;
  RefDelta delta;
  /** Names no block: anything may have changed. */
  bool unnamed = false;
};

/**
 * Only Scene's member methods can make one: the tag of Library::noteRefAdded and
 * noteRefRemoved that sets RefDelta::members, so nothing else can claim a report is about
 * a scene's member cells (plan §5.3, C21).
 */
class MemberCell {
  friend class coredcc::Scene;
  MemberCell() = default;
};

/**
 * A ring of the last kCapacity entries, owned by a Library, which appends one or more for
 * each move of its epoch (Library::changed). Readers keep a cursor and read what came
 * after it with changesSince. Main thread only.
 *
 * Coalescing: a report of the same owner, reference kind and `members` flag as a rescan
 * at the head is absorbed into it, and the head takes a new seq, so a cursor that had
 * passed it sees it again. kCoalesceAfter such deltas in a row become one rescan. A
 * select-all is then one entry.
 */
class ChangeLog {
public:
  static constexpr int kCapacity = 1024;
  static constexpr int kCoalesceAfter = 16;

  /** Allocates the whole ring, once: 128 KB (128-byte entries, native 64-bit). */
  explicit ChangeLog(uint64_t epoch);

  /** An entry for move `epoch`, the newest one (Library::changed). */
  void add(uint64_t epoch,
           BlockHandle h,
           const BlockId &id,
           ChangeKinds kinds,
           const RefDelta &delta);
  /** An entry that names nothing, for move `epoch`. */
  void addUnnamed(uint64_t epoch);

  /** The seq of the newest entry: a new reader's cursor. */
  uint64_t newest() const
  {
    return nextSeq_ - 1;
  }
  /** The epoch of the newest entry; the Library's epoch when every move has one. */
  uint64_t lastEpoch() const
  {
    return lastEpoch_;
  }

  /**
   * Calls fn(const ChangeEntry &) for each entry after `cursor`, oldest first, and moves
   * `cursor` to the newest. False, without calling `fn`, when entries after `cursor` were
   * dropped (more than kCapacity) or one of them is unnamed: anything may have changed.
   * The cursor moves then too, since the caller goes over everything.
   *
   * `fn` must not report a change to the Library or call Library::find (which may
   * report): copy the entries and work after the visit. Debug builds assert both.
   */
  template <class Fn> bool changesSince(uint64_t &cursor, Fn &&fn) const
  {
    const uint64_t from = cursor;
    cursor = newest();
    if (from >= newest()) {
      return true;
    }
    if (dropped_ > from || unnamedSeq_ > from) {
      return false;
    }
    int i = count_;
    while (i > 0 && at(i - 1).seq > from) {
      i--;
    }
    visiting_ = true;
    for (; i < count_; i++) {
      fn(at(i));
    }
    visiting_ = false;
    return true;
  }

  /** Inside a changesSince visit. */
  bool visiting() const
  {
    return visiting_;
  }

  /** The entries the ring holds, oldest first: for tests. */
  int size() const
  {
    return count_;
  }
  const ChangeEntry &at(int i) const
  {
    CDCC_ASSERT(i >= 0 && i < count_, "ChangeLog::at: out of range");
    return ring_[(start_ + i) % kCapacity];
  }

private:
  ChangeEntry &back()
  {
    return ring_[(start_ + count_ - 1) % kCapacity];
  }
  void push(const ChangeEntry &e);
  /** Whether the head, a rescan, stands for `e` too. */
  bool absorbs(const ChangeEntry &head, const ChangeEntry &e) const;

  /** kCapacity entries from the start, so reports never allocate. */
  litestl::util::Vector<ChangeEntry> ring_;
  int start_ = 0;
  int count_ = 0;
  uint64_t nextSeq_ = 1;
  uint64_t lastEpoch_;
  /** The newest seq dropped from the ring, and of an unnamed entry. */
  uint64_t dropped_ = 0;
  uint64_t unnamedSeq_ = 0;
  /** How many deltas in a row at the head could coalesce. */
  int run_ = 0;
  mutable bool visiting_ = false;
};

} // namespace detail
} // namespace coredcc
