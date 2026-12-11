#include "coredcc/lib/payload_schema.h"

#include <cstring>
#include <string>

namespace coredcc {

SchemaPtr PayloadSchema::of(litestl::io::RecordType type)
{
  if (!type.valid()) {
    return nullptr;
  }
  return std::make_shared<const PayloadSchema>(Key(), std::move(type));
}

Result<SchemaPtr> PayloadSchema::read(std::span<const uint8_t> bytes,
                                      const litestl::io::ChargeFn *charge)
{
  bool refused = false;
  litestl::io::ChargeFn counted;
  if (charge && *charge) {
    counted = [&](uint64_t n) {
      const bool ok = (*charge)(n);
      refused |= !ok;
      return ok;
    };
  }
  litestl::io::RecordType type;
  const char *err = nullptr;
  if (!litestl::io::RecordType::read(litestl::util::span<const uint8_t>(bytes.data(), bytes.size()),
                                     type,
                                     counted ? &counted : nullptr,
                                     &err))
  {
    return Status::error(refused ? StatusCode::OutOfRange : StatusCode::InvalidArgument,
                         err ? err : "a schema that can't be read");
  }
  return of(std::move(type));
}

bool sameSchema(const SchemaPtr &a, const SchemaPtr &b)
{
  if (a == b) {
    return true;
  }
  if (!a || !b) {
    return false;
  }
  const std::span<const uint8_t> x = a->bytes(), y = b->bytes();
  return x.size() == y.size() && (x.empty() || memcmp(x.data(), y.data(), x.size()) == 0);
}

} // namespace coredcc
