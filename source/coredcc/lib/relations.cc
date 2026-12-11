/* The relations index (docs/plans/2026-12-08-relations-index.md §4). */
#include "coredcc/lib/relations.h"

#include "coredcc/lib/library.h"

#include <algorithm>
#include <string>

namespace coredcc::detail {

using litestl::util::Vector;

namespace {
/* A settle applies what providers reported during it, then settles again; this many
 * rounds at most, so a provider that reports on every enumeration can't loop forever. */
constexpr int kMaxSettleRounds = 4;
} // namespace

RelationsIndex::RelationsIndex(Library &lib)
    : lib_(lib), generation_(lib.clients_.generation())
{
}

BlockIdKey RelationsIndex::keyOf(const BlockId &target) const
{
  return lib_.keyOf(lib_.clients_.canonical(target));
}

RelationsIndex::Entry *RelationsIndex::entryOf(BlockHandle h)
{
  if (h.isNull() || h.index >= forward_.size()) {
    return nullptr;
  }
  Entry &e = forward_[h.index];
  return e.generation == h.generation ? &e : nullptr;
}

const RelationsIndex::Entry *RelationsIndex::entryOf(BlockHandle h) const
{
  return const_cast<RelationsIndex *>(this)->entryOf(h);
}

/* ---- reports ---- */

void RelationsIndex::markDirty(BlockHandle h)
{
  if (off_) {
    return;
  }
  if (settling_) {
    queue_.append(Queued{Queued::Op::Dirty, h});
    return;
  }
  const Datablock *b = lib_.rec(h);
  if (full_ || !b || b->state() == BlockState::Doomed) {
    return; /* a rebuild sees it, or it isn't indexed */
  }
  while (forward_.size() <= h.index) {
    forward_.append(Entry());
  }
  Entry &e = forward_[h.index];
  if (e.generation != h.generation) {
    dropEntry(h.index); /* a block that went without a removal */
    e.generation = h.generation;
  }
  if (!e.dirty) {
    e.dirty = true;
    dirty_.append(h);
  }
}

void RelationsIndex::change(BlockHandle owner, Cell out, Cell in)
{
  if (off_) {
    return;
  }
  if (settling_) {
    /* The settle may enumerate `owner` after the change, and count it already. */
    queue_.append(Queued{Queued::Op::Dirty, owner});
    return;
  }
  if (full_) {
    return;
  }
  /* Keys made after an alias appeared wouldn't match those in the tables. */
  if (lib_.clients_.generation() != generation_) {
    full_ = true;
    return;
  }
  const Datablock *b = lib_.rec(owner);
  if (!b || b->state() == BlockState::Doomed) {
    return;
  }
  Entry *e = entryOf(owner);
  if (!e) {
    markDirty(owner);
    return;
  }
  if (e->dirty) {
    return; /* the rescan sees the final state */
  }
  stats_.deltas++;
  if (!out.target.isNull()) {
    const BlockIdKey key = keyOf(out.target);
    RefCounts *c = e->targets.lookup_ptr(key);
    if (!c || c->of(out.kind) == 0) {
      underflow(owner, out.target);
      markDirty(owner);
      return;
    }
    c->of(out.kind)--;
    if (c->total() == 0) {
      e->targets.remove(key);
      dropUser(key, owner);
    }
  }
  if (!in.target.isNull()) {
    const BlockIdKey key = keyOf(in.target);
    RefCounts &c = e->targets[key];
    if (c.total() == 0) {
      addUser(key, owner);
    }
    c.of(in.kind)++;
  }
}

void RelationsIndex::setFull()
{
  if (off_) {
    return;
  }
  if (settling_) {
    queue_.append(Queued{Queued::Op::Full, {}});
    return;
  }
  full_ = true;
}

void RelationsIndex::remove(BlockHandle h)
{
  if (off_) {
    return;
  }
  if (settling_) {
    queue_.append(Queued{Queued::Op::Remove, h});
    return;
  }
  if (entryOf(h)) {
    dropEntry(h.index);
  }
}

void RelationsIndex::underflow(BlockHandle owner, const BlockId &target)
{
  if (lib_.audit_ && underflow_.ok()) {
    const BlockIdKey key = keyOf(target);
    underflow_ = stale(owner, &key);
  }
}

/* ---- the tables ---- */

void RelationsIndex::addUser(const BlockIdKey &key, BlockHandle h)
{
  reverse_[key].add(h);
}

void RelationsIndex::dropUser(const BlockIdKey &key, BlockHandle h)
{
  litestl::util::Set<BlockHandle> *users = reverse_.lookup_ptr(key);
  if (users) {
    users->remove(h);
    if (users->size() == 0) {
      reverse_.remove(key);
    }
  }
}

void RelationsIndex::dropEntry(uint32_t index)
{
  Entry &e = forward_[index];
  const BlockHandle h{index, e.generation};
  for (auto &pair : e.targets) {
    dropUser(pair.key, h);
  }
  e = Entry();
}

bool RelationsIndex::enumerate(BlockHandle h, Targets &out, bool counted)
{
  out.clear();
  uint64_t cells = 0;
  const Status s = lib_.forEachRef(h, [&](RefCell &cell) {
    cells++;
    if (!cell.target.isNull()) {
      out[keyOf(cell.target)].of(cell.kind)++;
    }
  });
  if (counted) {
    stats_.cells += cells;
  }
  return s.ok();
}

/* ---- settling ---- */

bool RelationsIndex::pending() const
{
  return full_ || lib_.clients_.generation() != generation_ || dirty_.size() > 0;
}

void RelationsIndex::settle()
{
  if (off_ || settling_) {
    return;
  }
  for (int round = 0; round < kMaxSettleRounds && pending(); round++) {
    settling_ = true;
    if (full_ || lib_.clients_.generation() != generation_) {
      rebuild();
    } else {
      rescanDirty();
    }
    settling_ = false;
    applyQueue();
  }
  /* Their rescans failed: try again at the next settle, not in this one, where the
   * provider would likely fail every round. */
  for (BlockHandle h : failed_) {
    dirty_.append(h);
  }
  failed_.clear();
  if (std::exchange(releaseLater_, false)) {
    lib_.releaseDoomed();
  }
}

void RelationsIndex::rebuild()
{
  stats_.fullBuilds++;
  generation_ = lib_.clients_.generation();
  full_ = false;
  lib_.renormalizeIds();
  /* Into new tables: a reader called back from a provider meanwhile gets the old ones. */
  Vector<Entry> forward;
  litestl::util::Map<BlockIdKey, litestl::util::Set<BlockHandle>> reverse;
  lib_.forEach([&](BlockHandle h, const Datablock &) {
    while (forward.size() <= h.index) {
      forward.append(Entry());
    }
    Entry &e = forward[h.index];
    e.generation = h.generation;
    if (!enumerate(h, e.targets, true)) {
      e.targets.clear();
      e.dirty = true;
      failed_.append(h);
      return;
    }
    for (auto &pair : e.targets) {
      reverse[pair.key].add(h);
    }
  });
  forward_ = std::move(forward);
  reverse_ = std::move(reverse);
  dirty_.clear();
  underflow_ = Status(); /* measured against the tables that are gone */
}

void RelationsIndex::rescanDirty()
{
  Vector<BlockHandle> todo = std::move(dirty_);
  dirty_.clear();
  for (BlockHandle h : todo) {
    Entry *e = entryOf(h);
    const Datablock *b = lib_.rec(h);
    if (e && e->dirty && b && b->state() != BlockState::Doomed) {
      rescan(h, *e);
    }
  }
}

void RelationsIndex::rescan(BlockHandle h, Entry &e)
{
  Targets fresh;
  if (!enumerate(h, fresh, true)) {
    failed_.append(h); /* the old table stays; the sticky error says why */
    return;
  }
  stats_.rescans++;
  for (auto &pair : e.targets) {
    if (!fresh.contains(pair.key)) {
      dropUser(pair.key, h);
    }
  }
  for (auto &pair : fresh) {
    if (!e.targets.contains(pair.key)) {
      addUser(pair.key, h);
    }
  }
  e.targets = std::move(fresh);
  e.dirty = false;
}

void RelationsIndex::applyQueue()
{
  Vector<Queued> later = std::move(queue_);
  queue_.clear();
  for (const Queued &q : later) {
    switch (q.op) {
    case Queued::Op::Dirty:
      markDirty(q.h);
      break;
    case Queued::Op::Full:
      setFull();
      break;
    case Queued::Op::Remove:
      remove(q.h);
      break;
    }
  }
}

/* ---- reading ---- */

Vector<BlockHandle> RelationsIndex::usersOf(const BlockIdKey &target) const
{
  Vector<BlockHandle> out;
  if (const litestl::util::Set<BlockHandle> *users = reverse_.lookup_ptr(target)) {
    for (const BlockHandle &h : *users) {
      out.append(h);
    }
  }
  std::sort(out.data(), out.data() + out.size(), [](BlockHandle a, BlockHandle b) {
    return a.index < b.index;
  });
  return out;
}

Vector<RefUse> RelationsIndex::usesOf(const BlockIdKey &target, bool clean) const
{
  Vector<RefUse> out;
  if (const litestl::util::Set<BlockHandle> *users = reverse_.lookup_ptr(target)) {
    for (const BlockHandle &h : *users) {
      const Entry *e = entryOf(h);
      const RefCounts *c = e ? e->targets.lookup_ptr(target) : nullptr;
      if (c && !(clean && e->dirty)) {
        out.append(RefUse{h, *c});
      }
    }
  }
  std::sort(out.data(), out.data() + out.size(), [](const RefUse &a, const RefUse &b) {
    return a.user.index < b.user.index;
  });
  return out;
}

Vector<BlockHandle> RelationsIndex::dirtyBlocks() const
{
  Vector<BlockHandle> out;
  litestl::util::Set<BlockHandle> seen;
  for (BlockHandle h : dirty_) {
    const Entry *e = entryOf(h);
    if (e && e->dirty && seen.add(h)) {
      out.append(h);
    }
  }
  return out;
}

bool RelationsIndex::whole() const
{
  return !off_ && !settling_ && !full_ && queue_.size() == 0 &&
         lib_.clients_.generation() == generation_;
}

/* ---- the audit ---- */

Status RelationsIndex::stale(BlockHandle owner, const BlockIdKey *target) const
{
  const Datablock *b = lib_.rec(owner);
  std::string to = "nothing";
  if (target) {
    const Datablock *t = lib_.rec(lib_.find(target->id));
    to = t ? std::string("'") + t->name().c_str() + "'" : "a block with no record";
  }
  return Status::error(StatusCode::Internal,
                       ("the relations index is stale: a reference of '" +
                        std::string(b ? b->name().c_str() : "?") + "' to " + to +
                        " changed without writeRef(owner, ...) or noteRefsChanged(owner)")
                           .c_str());
}

namespace {

/* A key where two tables differ, or null. */
const BlockIdKey *firstDifference(const litestl::util::Map<BlockIdKey, RefCounts, 4> &a,
                                  const litestl::util::Map<BlockIdKey, RefCounts, 4> &b)
{
  for (auto &pair : a) {
    const RefCounts *other = b.lookup_ptr(pair.key);
    if (!other || !(*other == pair.value)) {
      return &pair.key;
    }
  }
  for (auto &pair : b) {
    if (!a.contains(pair.key)) {
      return &pair.key;
    }
  }
  return nullptr;
}

} // namespace

Status RelationsIndex::audit()
{
  if (off_ || settling_) {
    return Status();
  }
  if (!underflow_.ok()) {
    return std::exchange(underflow_, Status());
  }
  /* Providers enumerate below: what they report meanwhile waits, as in a settle. */
  settling_ = true;
  Status out;
  int indexed = 0;
  Targets fresh;
  lib_.forEach([&](BlockHandle h, const Datablock &) {
    if (!out.ok()) {
      return;
    }
    indexed++;
    if (!enumerate(h, fresh, false)) {
      out = Status::error(StatusCode::Internal,
                          "the relations audit: a provider's forEachRef failed");
      return;
    }
    Entry *e = entryOf(h);
    if (!e) {
      const BlockIdKey *any = nullptr;
      for (auto &pair : fresh) {
        any = &pair.key;
        break;
      }
      out = stale(h, any);
    } else if (const BlockIdKey *key = firstDifference(e->targets, fresh)) {
      const BlockIdKey copy = *key;
      out = stale(h, &copy);
    }
  });
  /* No entry for a block that isn't indexed, and the reverse table is the forward one's.
   */
  uint64_t forwardPairs = 0;
  for (uint32_t i = 0; out.ok() && i < forward_.size(); i++) {
    const Entry &e = forward_[i];
    if (e.generation != 0) {
      indexed--;
      forwardPairs += e.targets.size();
    }
  }
  if (out.ok() && indexed != 0) {
    out =
        Status::error(StatusCode::Internal,
                      "the relations index has an entry for a block that isn't indexed");
  }
  uint64_t reversePairs = 0;
  for (auto &pair : reverse_) {
    for (const BlockHandle &h : pair.value) {
      reversePairs++;
      const Entry *e = out.ok() ? entryOf(h) : nullptr;
      if (out.ok() && (!e || !e->targets.contains(pair.key))) {
        out = Status::error(StatusCode::Internal,
                            "the relations index's reverse table names a user that its "
                            "forward table doesn't have");
      }
    }
  }
  if (out.ok() && reversePairs != forwardPairs) {
    out = Status::error(StatusCode::Internal,
                        "the relations index's reverse table misses users");
  }
  settling_ = false;
  applyQueue();
  return out;
}

} // namespace coredcc::detail
