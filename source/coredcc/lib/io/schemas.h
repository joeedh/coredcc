#pragma once

/** \file
 * Schemas in the library section (format.h): the SCHM table a save writes, and the
 * kFieldSchemas field of a record's extension, which a load takes out and a save puts in.
 */

#include "coredcc/base/bytes.h"
#include "coredcc/lib/io/format.h"
#include "coredcc/lib/payload_schema.h"

#include "litestl/util/vector.h"

#include <cstdint>
#include <map>
#include <span>
#include <string_view>
#include <unordered_map>

namespace coredcc::detail::libio {

/** Where a field is in a record's extension: all its bytes (tag and length too), and its
 * body. */
struct FieldAt {
  bool found = false;
  size_t begin = 0;
  size_t size = 0;
  std::span<const uint8_t> body;
};

/** The field with `tag` in an extension that was checked (readExtension). */
FieldAt findField(std::span<const uint8_t> extension, uint32_t tag);

/** `kept`, a checked extension, with a field of `tag` and `body` in its place by tag. A
 * field of `tag` that `kept` has is dropped. */
litestl::util::Vector<uint8_t>
withField(std::span<const uint8_t> kept, uint32_t tag, std::span<const uint8_t> body);

/** `extension` without the `size` bytes at `begin`. */
litestl::util::Vector<uint8_t>
withoutBytes(std::span<const uint8_t> extension, size_t begin, size_t size);

/** The schemas a save writes: each once, by its bytes, in the order of first use. */
class SchemaTable {
public:
  /**
   * 0 for none, else its index plus 1. A schema not seen yet is added once it reads back as a
   * load would read it: InvalidArgument otherwise, so a save never writes a file this build
   * refuses.
   */
  Result<uint32_t> index(const SchemaPtr &schema);
  int size() const
  {
    return int(order_.size());
  }
  /** SCHM's contents. */
  void write(BytesWriter &out) const;
  /** What a load of them charges against LoadLimits::maxBytes, SCHM's bytes aside. */
  uint64_t loadCost() const
  {
    return loadCost_;
  }

private:
  uint64_t loadCost_ = 0;
  litestl::util::Vector<SchemaPtr> order_;
  /* The views are into the schemas order_ holds. Ordered: a file chooses the bytes. */
  std::map<std::string_view, uint32_t> byBytes_;
  std::unordered_map<const PayloadSchema *, uint32_t> byPointer_;
  /* byPointer_'s keys that order_ doesn't hold. */
  litestl::util::Vector<SchemaPtr> held_;
};

} // namespace coredcc::detail::libio
