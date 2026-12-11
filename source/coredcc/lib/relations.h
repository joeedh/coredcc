#pragma once

/** \file
 * The relations index: who references each block, and with how many cells of each kind,
 * kept current as references change instead of rebuilt after each change. The design is
 * docs/plans/2026-12-08-relations-index.md (§4).
 */

#include "coredcc/base/status.h"
#include "coredcc/lib/block.h"
#include "coredcc/lib/id_key.h"

#include "litestl/util/map.h"
#include "litestl/util/set.h"
#include "litestl/util/vector.h"

#include <cstdint>
#include <utility>

namespace coredcc {

class Library;

/** How many cells of each kind one block reports for one target. */
struct RefCounts {
  uint32_t strong = 0;
  uint32_t optStrong = 0;
  uint32_t weak = 0;

  uint32_t &of(RefKind kind)
  {
    return kind == RefKind::Strong ? strong
                                   : (kind == RefKind::OptStrong ? optStrong : weak);
  }
  uint32_t total() const
  {
    return strong + optStrong + weak;
  }
  bool operator==(const RefCounts &) const = default;
};

/** One block that references a target, and with how many cells of each kind
 * (Library::usesOf). */
struct RefUse {
  BlockHandle user;
  RefCounts counts;
};

/** What the relations index did since the Library was made, for tests and benchmarks.
 * Audits are not counted. */
struct RelationsStats {
  /** Rebuilds of the whole index (noteRefsChanged(), the two-argument writeRef, a new
   * client alias). */
  uint64_t fullBuilds = 0;
  /** Blocks enumerated one at a time, because they were marked dirty. */
  uint64_t rescans = 0;
  /** Cells enumerated by full builds and rescans. */
  uint64_t cells = 0;
  /** Changes of one cell applied without an enumeration. */
  uint64_t deltas = 0;
};

namespace detail {

/**
 * The Library's relations (plan §4.1). A forward table per indexed block (every record
 * that isn't Doomed) counts its cells by canonical target and kind; the reverse table,
 * derived from it, says who uses each target. Changes arrive as deltas of one cell, as
 * dirty marks (the block is enumerated again at the next settle) or as a request to
 * rebuild everything. Main thread only.
 */
class RelationsIndex {
public:
  /** One side of a cell change: a null target is "no cell". */
  struct Cell {
    BlockId target;
    RefKind kind = RefKind::Strong;
  };

  explicit RelationsIndex(Library &lib);
  RelationsIndex(const RelationsIndex &) = delete;
  RelationsIndex &operator=(const RelationsIndex &) = delete;

  /* ---- reports ---- */

  /** `h`'s references changed in ways nobody itemizes: enumerate it at the next settle.
   */
  void markDirty(BlockHandle h);
  /** One cell of `owner` went from `out` to `in` (either may be null). */
  void change(BlockHandle owner, Cell out, Cell in);
  /** Anything may have changed: rebuild everything at the next settle. */
  void setFull();
  /** `h` leaves the index (destroyed, or Doomed). Uses its forward table, not its cells,
   * which may be severed by now. */
  void remove(BlockHandle h);
  /** Off for good: the Library is being destroyed. */
  void disable()
  {
    off_ = true;
  }

  /* ---- settling and reading ---- */

  /** Brings the index up to date, unless a settle is running. Calls providers: the
   * Library calls it only while its data is whole (not during a load or a sweep). */
  void settle();
  bool settling() const
  {
    return settling_;
  }
  /** Library::releaseDoomed was asked for during a settle; it runs when the settle ends.
   */
  void releaseLater()
  {
    releaseLater_ = true;
  }
  /** The users of a canonical target key, by ascending handle index (pool order). */
  litestl::util::Vector<BlockHandle> usersOf(const BlockIdKey &target) const;
  /** The same with their counts. `clean`: leave out the blocks still marked dirty, whose
   * counts may be old. */
  litestl::util::Vector<RefUse> usesOf(const BlockIdKey &target, bool clean) const;
  /** Whether the tables answer for every indexed block but the dirty ones: nothing is to
   * be rebuilt, no settle runs and nothing is queued. */
  bool whole() const;
  /** The blocks whose counts aren't known until they are enumerated again, each once. */
  litestl::util::Vector<BlockHandle> dirtyBlocks() const;
  /** Compares the index with a fresh enumeration of every record. Doesn't settle. A
   * remembered underflow is returned first, and forgotten. */
  Status audit();

  const RelationsStats &stats() const
  {
    return stats_;
  }

private:
  using Targets = litestl::util::Map<BlockIdKey, RefCounts, 4>;
  struct Entry {
    /** The handle generation of the block this entry is for; 0 for none. */
    uint32_t generation = 0;
    bool dirty = false;
    Targets targets;
  };
  /** A report made during a settle, applied when it ends. A change is queued as a dirty
   * mark. */
  struct Queued {
    enum class Op : uint8_t { Dirty, Full, Remove } op;
    BlockHandle h;
  };

  Entry *entryOf(BlockHandle h);
  const Entry *entryOf(BlockHandle h) const;
  BlockIdKey keyOf(const BlockId &target) const;
  /** The block's cells, counted. False if a provider failed. */
  bool enumerate(BlockHandle h, Targets &out, bool counted);
  void rebuild();
  void rescanDirty();
  void rescan(BlockHandle h, Entry &e);
  void addUser(const BlockIdKey &key, BlockHandle h);
  void dropUser(const BlockIdKey &key, BlockHandle h);
  void dropEntry(uint32_t index);
  void underflow(BlockHandle owner, const BlockId &target);
  void applyQueue();
  bool pending() const;
  Status stale(BlockHandle owner, const BlockIdKey *target) const;

  Library &lib_;
  litestl::util::Vector<Entry> forward_;
  litestl::util::Map<BlockIdKey, litestl::util::Set<BlockHandle>> reverse_;
  litestl::util::Vector<BlockHandle> dirty_;
  /** Rescans that failed this settle; dirty again after it. */
  litestl::util::Vector<BlockHandle> failed_;
  litestl::util::Vector<Queued> queue_;
  /** The ClientRegistry generation the keys were made under. */
  uint64_t generation_ = 0;
  bool full_ = false;
  bool settling_ = false;
  bool releaseLater_ = false;
  bool off_ = false;
  RelationsStats stats_;
  /** The first delta that would have taken a count below zero, with the audit on. */
  Status underflow_;
};

} // namespace detail
} // namespace coredcc
