#pragma once

/** \file
 * The Library's records by type, and the records with overrides, kept as records are
 * made, change type or overrides, are doomed and are destroyed. For readers that must
 * look at every block of some types without walking the library (the scene's search for
 * children, docs/plans/2026-12-08-relations-index.md §4.7).
 */

#include "coredcc/base/status.h"
#include "coredcc/lib/block.h"

#include "litestl/util/map.h"
#include "litestl/util/set.h"
#include "litestl/util/vector.h"

namespace coredcc {

class Library;

namespace detail {

/** Records that aren't Doomed, by type and by whether they have overrides. Main thread
 * only. */
class BlockKinds {
public:
  /** `h` (not Doomed) may have another type or other overrides than when it was last
   * seen. O(1). */
  void update(BlockHandle h, const Datablock &b);
  /** `h` is Doomed or destroyed. */
  void remove(BlockHandle h);

  template <class Fn> void forEachType(Fn &&fn) const
  {
    for (const auto &pair : byType_) {
      if (pair.value.size() > 0) {
        fn(pair.key);
      }
    }
  }
  template <class Fn> void forEachOfType(TypeId type, Fn &&fn) const
  {
    if (const litestl::util::Set<BlockHandle> *s = byType_.lookup_ptr(type)) {
      for (const BlockHandle &h : *s) {
        fn(h);
      }
    }
  }
  template <class Fn> void forEachOverridden(Fn &&fn) const
  {
    for (const BlockHandle &h : overridden_) {
      fn(h);
    }
  }
  /** Compares the sets with the records. */
  Status audit(const Library &lib) const;

private:
  struct Known {
    /** The handle generation; 0 when not indexed. */
    uint32_t generation = 0;
    TypeId type;
    bool overrides = false;
  };
  litestl::util::Vector<Known> known_;
  litestl::util::Map<TypeId, litestl::util::Set<BlockHandle>> byType_;
  litestl::util::Set<BlockHandle> overridden_;
};

} // namespace detail
} // namespace coredcc
