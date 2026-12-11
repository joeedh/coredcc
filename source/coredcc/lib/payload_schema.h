#pragma once

/** \file
 * A payload's schema: the litestl record type that says which fields a payload's bytes
 * hold (docs/plans/2026-12-11-a5-schemas-and-custom-props.md §4.4).
 *
 * A payload with a schema carries a shared pointer to one in BlockPayload::schema; a null
 * pointer is a payload without one. A schema never changes once made, and lives as long
 * as something holds it: nothing collects schemas, and nothing grows with a session.
 * Two schemas are the same schema when their bytes are equal (sameSchema).
 */

#include "coredcc/base/status.h"

#include "litestl/io/record.h"

#include <cstdint>
#include <memory>
#include <span>

namespace coredcc {

class PayloadSchema;
/** How payloads hold a schema: shared, never changed. Null for none. */
using SchemaPtr = std::shared_ptr<const PayloadSchema>;

/**
 * A schema is always of a valid record type, so a file it is saved in reads back. `of` and
 * `read` are the only ways to make one: the constructor takes a key only they can make.
 */
class PayloadSchema {
  struct Key {
    explicit Key() = default;
  };
  friend struct PayloadSchemaTestAccess; /* tests only: makes schemas that skip the check */

public:
  /** A schema of a valid record type; null for an invalid (default-constructed) one. */
  static SchemaPtr of(litestl::io::RecordType type);
  /**
   * Reads one from bytes that may be hostile, with litestl's own validation
   * (RecordType::read). What it allocates is charged to `charge` first, when given.
   * InvalidArgument for bytes that aren't a record type, OutOfRange when the charge
   * refuses.
   */
  static Result<SchemaPtr> read(std::span<const uint8_t> bytes,
                                const litestl::io::ChargeFn *charge = nullptr);

  const litestl::io::RecordType &type() const
  {
    return type_;
  }
  /** The record type's bytes, as a file stores them. */
  std::span<const uint8_t> bytes() const
  {
    const litestl::util::span<const uint8_t> b = type_.bytes();
    return std::span<const uint8_t>(b.data(), b.size());
  }

  /** Public for make_shared, but only `of` and `read` can make a Key. */
  PayloadSchema(Key, litestl::io::RecordType type) : type_(std::move(type))
  {
  }

private:
  litestl::io::RecordType type_;
};

/** Whether two payloads have the same schema: both none, or equal bytes. */
bool sameSchema(const SchemaPtr &a, const SchemaPtr &b);

} // namespace coredcc
