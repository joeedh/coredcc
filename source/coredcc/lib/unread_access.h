#pragma once

/* Internal to lib/: the way into an UnreadFields (lib/block_io.h). A provider never needs
 * it; tests and benchmarks that build hostile or large unread fields include it by name. */

#include "coredcc/lib/block_io.h"

#include <span>

namespace coredcc::detail {

/** lib/'s way in: the reads that fill an UnreadFields and the writes that use it. */
struct UnreadAccess {
  static litestl::util::Vector<BlockEntry> &entries(UnreadFields &u)
  {
    return u.entries_;
  }
  static const litestl::util::Vector<BlockEntry> &entries(const UnreadFields &u)
  {
    return u.entries_;
  }
  static std::span<const BlockEntry> view(const UnreadFields &u)
  {
    return {u.entries_.data(), size_t(u.entries_.size())};
  }
};

} // namespace coredcc::detail
