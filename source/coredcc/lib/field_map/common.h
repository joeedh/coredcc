#pragma once

/* Internal to lib/field_map/: what types.cc, write.cc and read.cc share. */

#include "coredcc/lib/field_map.h"

#include "litestl/util/alloc.h"

#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <utility>

namespace coredcc::detail::fmap {

namespace io = litestl::io;
using litestl::util::Vector;

/* The parts of the pointer's Struct, in its order, and of a key segment's. */
enum PointerPart { kBlock, kOwner, kOwnerId, kKey, kType, kTypeId, kPointerParts };
enum SegmentPart { kMember, kStringKey, kHandle, kSegmentParts };

/* The first byte of a pointer's `type` meta (field_map.h): the writer's target by name, or
 * by raw id. */
inline constexpr uint8_t kTargetName = 1;
inline constexpr uint8_t kTargetId = 2;

/* alloc::New, with its arguments by reference (a sink is abstract). */
template <class T, class... A> T *heapNew(A &&...args)
{
  void *mem = litestl::alloc::alloc("fields", sizeof(T));
  return new (mem) T(std::forward<A>(args)...);
}

inline std::span<const uint8_t> view(const Vector<uint8_t> &v)
{
  return std::span<const uint8_t>(v.data(), v.size());
}

inline bool itemsAtRunTime(const PropertyDef &def)
{
  return def.isDynamic() || def.hasItemsAtRunTime();
}

/** A top-level field's meta (meta.cc): `def` as data (props/def_data.h), its targets named by
 * the Runtime or else `names`, or `data` when it isn't Undefined (a def read from a newer
 * build's meta, written back as it was). A field of a struct value has none: its def is
 * inside its struct's. InvalidArgument, naming the def, when it nests too deep, its bytes
 * pass litestl's kMaxMetaBytes, or `data` isn't def data of the def's kind and name. */
Status fieldMeta(const Runtime &rt,
                 const NameTable *names,
                 const PropertyDef &def,
                 const PropValue &data,
                 Vector<uint8_t> &out);

inline void putVarint(Vector<uint8_t> &out, uint64_t v)
{
  while (v >= 0x80) {
    out.append(uint8_t(v | 0x80));
    v >>= 7;
  }
  out.append(uint8_t(v));
}

/* An unsigned LEB128 from the front of `in`, which it advances. */
inline bool takeVarint(std::span<const uint8_t> &in, uint64_t &v)
{
  v = 0;
  for (int i = 0; i < 10 && !in.empty(); i++) {
    const uint8_t b = in[0];
    in = in.subspan(1);
    v |= uint64_t(b & 0x7f) << (7 * i);
    if (!(b & 0x80)) {
      return true;
    }
  }
  return false;
}

inline void putU32(Vector<uint8_t> &out, uint32_t v)
{
  for (int i = 0; i < 4; i++) {
    out.append(uint8_t(v >> (8 * i)));
  }
}

inline void putBytes(Vector<uint8_t> &out, std::span<const uint8_t> b)
{
  const size_t at = out.size();
  out.resize<false>(at + b.size());
  if (!b.empty()) {
    memcpy(out.data() + at, b.data(), b.size());
  }
}

/* A kept field's raw: its one-field type after a u32 length, then its value's bytes. */
inline bool splitKept(std::span<const uint8_t> raw,
               std::span<const uint8_t> &type,
               std::span<const uint8_t> &value)
{
  if (raw.size() < 4) {
    return false;
  }
  const uint32_t n = uint32_t(raw[0]) | uint32_t(raw[1]) << 8 | uint32_t(raw[2]) << 16 |
                     uint32_t(raw[3]) << 24;
  if (raw.size() - 4 < n) {
    return false;
  }
  type = raw.subspan(4, n);
  value = raw.subspan(4 + n);
  return true;
}

/* An unread field that BlockReader::fields kept (kKeptFieldTag, marked by its value). */
inline bool isKeptField(const BlockEntry &e)
{
  return e.unknownTag == kKeptFieldTag && e.value.type() == PropValue::Type::Bool;
}

/* The name of `id` that hashes back to it, or null: then a raw id is written. */
inline const char *
knownName(const Runtime &rt, const NameTable *names, IdDomain domain, uint64_t id)
{
  const char *name = rt.nameOf(domain, id);
  if (!name && names) {
    name = names->nameOf(domain, id);
  }
  return name && hashId(domain, name) == id ? name : nullptr;
}

inline bool containsUnknown(io::FieldType t)
{
  switch (t.kind()) {
  case io::FieldKind::Unknown:
    return true;
  case io::FieldKind::Array:
    return containsUnknown(t.item());
  case io::FieldKind::Struct:
    for (int i = 0; i < t.fieldCount(); i++) {
      if (containsUnknown(t.field(i).type())) {
        return true;
      }
    }
    return false;
  default:
    return false;
  }
}

inline uint8_t formOf(io::FieldType t)
{
  if (t.kind() == io::FieldKind::Unknown) {
    return t.tag() == kEntryFieldTag && t.body().size() == 1 ? 2 : 1;
  }
  return containsUnknown(t) ? 1 : 0;
}
} // namespace coredcc::detail::fmap
