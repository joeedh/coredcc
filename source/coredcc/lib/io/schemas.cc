#include "coredcc/lib/io/schemas.h"

#include <cstring>

namespace coredcc::detail::libio {

using litestl::util::Vector;

FieldAt findField(std::span<const uint8_t> extension, uint32_t tag)
{
  BytesReader in(extension);
  while (in.ok() && !in.atEnd()) {
    const size_t begin = in.offset();
    const uint32_t t = in.u32();
    const std::span<const uint8_t> body = in.blob();
    if (in.ok() && t == tag) {
      return FieldAt{true, begin, in.offset() - begin, body};
    }
  }
  return FieldAt();
}

Vector<uint8_t>
withField(std::span<const uint8_t> kept, uint32_t tag, std::span<const uint8_t> body)
{
  BytesWriter out;
  bool written = false;
  const auto mine = [&]() {
    out.u32(tag);
    out.blob(body);
    written = true;
  };
  BytesReader in(kept);
  while (in.ok() && !in.atEnd()) {
    const uint32_t t = in.u32();
    const std::span<const uint8_t> b = in.blob();
    if (!in.ok() || t == tag) {
      continue;
    }
    if (!written && t > tag) {
      mine();
    }
    out.u32(t);
    out.blob(b);
  }
  if (!written) {
    mine();
  }
  return out.take();
}

Vector<uint8_t> withoutBytes(std::span<const uint8_t> extension, size_t begin, size_t size)
{
  Vector<uint8_t> out;
  out.resize<false>(extension.size() - size);
  if (begin > 0) {
    memcpy(out.data(), extension.data(), begin);
  }
  const size_t rest = extension.size() - begin - size;
  if (rest > 0) {
    memcpy(out.data() + begin, extension.data() + begin + size, rest);
  }
  return out;
}

uint32_t SchemaTable::index(const SchemaPtr &schema)
{
  if (!schema) {
    return 0;
  }
  const auto known = byPointer_.find(schema.get());
  if (known != byPointer_.end()) {
    return known->second;
  }
  const std::span<const uint8_t> bytes = schema->bytes();
  const std::string_view key(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  const auto [it, fresh] = byBytes_.emplace(key, uint32_t(order_.size()) + 1);
  if (fresh) {
    order_.append(schema);
  }
  byPointer_.emplace(schema.get(), it->second);
  if (!fresh) {
    held_.append(schema); /* its address stays its own while it is a key */
  }
  return it->second;
}

void SchemaTable::write(BytesWriter &out) const
{
  out.u32(uint32_t(order_.size()));
  for (const SchemaPtr &s : order_) {
    out.blob(s->bytes());
  }
}

uint64_t SchemaTable::loadCost() const
{
  uint64_t n = 0;
  for (const SchemaPtr &s : order_) {
    uint64_t charged = 0;
    const litestl::io::ChargeFn count = [&charged](uint64_t bytes) {
      charged += bytes;
      return true;
    };
    const Result<SchemaPtr> again = PayloadSchema::read(s->bytes(), &count);
    (void)again;
    n += kSchemaCost + charged;
  }
  return n;
}

} // namespace coredcc::detail::libio
