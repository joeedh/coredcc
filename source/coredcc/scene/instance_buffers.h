#pragma once

/** \file
 * InstanceBuffers: what a caller of the render-instances capability keeps for one block
 * (docs/render-instances.md).
 */

#include "coredcc/scene/render_instances.h"

#include "litestl/util/map.h"

#include <cstdint>
#include <string>

namespace coredcc {

class Context;

/**
 * The instances of one block, kept up to date with `update`.
 *
 * - `update` asks the block for its version, and reads the list when that changed.
 * - It refuses a list that can't be drawn: arrays of different lengths, an index outside
 * its table, a number that isn't finite, a key that is 0, two instances with one key,
 * more than kInstancesMax instances. The error names the place.
 * - A failed update empties the list. The block isn't asked for it again until its
 * version changes.
 * - It is for one block of one Library. Given another block, another Library, or a block
 * whose implementation changed, it reads the list again.
 *
 * The meshes are kept apart, in one GeometryBuffers for each combination of table(),
 * prototype key and attribute names: GeometryBuffers::update takes this and a prototype.
 *
 * `update` runs on the thread that owns the Library.
 */
class InstanceBuffers {
public:
  InstanceBuffers() = default;
  InstanceBuffers(const InstanceBuffers &) = delete;
  InstanceBuffers &operator=(const InstanceBuffers &) = delete;

  /**
   * Brings the list up to date with `block`, which instanceOwner named.
   *
   * - FailedPrecondition, with nothing touched, while a sticky error is pending.
   * - NotFound, and an empty list, for a block without the capability.
   * - The error of a list that was refused, again, while the block's version is the one
   * that failed.
   */
  Status update(Context &ctx, BlockHandle block);

  /** Whether the last update left a list (which may have no instances). */
  bool valid() const
  {
    return valid_;
  }
  /** Why not. */
  const Status &error() const
  {
    return error_;
  }
  /** Empty when it isn't valid. */
  const InstanceList &list() const
  {
    return list_;
  }
  /** The place in list() of the instance with this key, or -1. */
  int32_t find(const Hash128 &key) const;

  /** The version of list(), or 0 when the list isn't valid. */
  double version() const
  {
    return version_;
  }
  /** What the list was read from. */
  const Library *library() const
  {
    return library_;
  }
  BlockHandle block() const
  {
    return block_;
  }
  /** The block type's implementation. Together with a prototype's key it stands for one
   * mesh. Null after an update of a block without the capability. */
  const IfaceTable *table() const
  {
    return table_;
  }

  /** Whether an update since clearChanged() read a list, or dropped one. */
  bool changed() const
  {
    return changed_;
  }
  void clearChanged()
  {
    changed_ = false;
  }

private:
  /* An instance's key, hashed with both halves: a block may count in one of them. */
  struct PlaceKey {
    Hash128 key;

    bool operator==(const PlaceKey &b) const = default;
    uint64_t computeHash() const
    {
      return key.hi * 0x9E3779B97F4A7C15ull ^ key.lo;
    }
  };

  void clear();
  /* Empties, and remembers `status` and the version that failed (0 for none). */
  Status fail(Status status, double version);
  /* What is wrong with the list, or nothing. Fills places_ if nothing is. */
  std::string problem();

  bool valid_ = false;
  bool changed_ = false;
  Status error_;
  const Library *library_ = nullptr;
  BlockHandle block_;
  const IfaceTable *table_ = nullptr;
  double version_ = 0.0;
  double failedVersion_ = 0.0;
  InstanceList list_;
  litestl::util::Map<PlaceKey, int32_t, 1> places_;
};

} // namespace coredcc
