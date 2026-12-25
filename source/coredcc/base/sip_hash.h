#pragma once

/** \file
 * SipHash-2-4 with its 128-bit output: a keyed hash for content addressing, where an
 * attacker who doesn't know the key can't make two inputs collide.
 */

#include "coredcc/base/block_id.h"

#include <cstdint>
#include <span>

namespace coredcc {

/** A 128-bit hash: `lo` holds the first 8 bytes of the reference output, little-endian,
 * and `hi` the last 8. */
struct Hash128 {
  uint64_t lo = 0;
  uint64_t hi = 0;

  bool operator==(const Hash128 &b) const = default;
  /** For hash maps: already a keyed hash, so half of it will do. */
  uint64_t computeHash() const
  {
    return lo;
  }
  static const litestl::binding::types::Struct<Hash128> *defineBindings();
};

/** SipHash-2-4-128 of `bytes`. The key's `lo` is the reference's first 8 key bytes
 * (little-endian), `hi` the last 8. */
Hash128 sipHash128(const LocalId &key, std::span<const uint8_t> bytes);

} // namespace coredcc
