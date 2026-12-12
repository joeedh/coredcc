#pragma once

/* Internal to lib/: the way into an UnreadFields (lib/block_io.h). A provider never needs
 * it; tests and benchmarks that build hostile or large unread fields include it by name. */

#include "coredcc/lib/block_io.h"
#include "coredcc/lib/payload_schema.h"

#include <span>

namespace coredcc::detail {

/** lib/'s way in: the reads that fill an UnreadFields and the writes that use it. */
struct UnreadAccess {
  /** To change the fields: the schema kept with them goes. */
  static litestl::util::Vector<BlockEntry> &entries(UnreadFields &u)
  {
    u.schema_.reset();
    u.layout_.reset();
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
  /** The schema of the fields followed by the layout of schema `layout`, if one is kept. */
  static const SchemaPtr *schemaFor(const UnreadFields &u, const SchemaPtr &layout)
  {
    return u.schema_ && u.layout_ == layout ? &u.schema_ : nullptr;
  }
  static void keepSchema(const UnreadFields &u, SchemaPtr schema, SchemaPtr layout)
  {
    u.schema_ = std::move(schema);
    u.layout_ = std::move(layout);
  }
};

} // namespace coredcc::detail
