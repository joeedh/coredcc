#pragma once

/* Custom properties in files (A5 plan, stage U2): a document with an object O in the scene,
 * whose custom properties are saved and loaded, and the helpers the U2 tests share. */

#include "io_doc.h"

#include "coredcc/lib/io/format.h"
#include "coredcc/lib/io/pack.h"
#include "coredcc/scene/custom/internal.h"

#include <string>

namespace scene_test {

inline const TypeId kCustomType = TypeId::of(kCustomPropertiesType);

inline PropValue text(const char *s)
{
  return PropValue::ofString(s);
}

/** The path of `name`'s value on the object `object`. */
inline std::string customAt(const char *object, const std::string &name)
{
  return std::string("scene.objects[\"") + object + "\"].custom[\"" + name + "\"].value";
}

struct CustomIoDoc : IoDoc {
  BlockHandle o;

  CustomIoDoc()
  {
    o = object("O", 1.0);
  }
  void add(BlockHandle h, const PropertyDef &def)
  {
    must(CustomProperties::add(*lib, h, def));
  }
  /** A write outside the history, by path. */
  void put(const char *object, const char *name, const PropValue &v)
  {
    must(setValue(*ctx, customAt(object, name), v));
  }
  custom::Data *data(BlockHandle h)
  {
    return custom::dataOf(*lib, h);
  }
};

/** The block's attachment's data, in another library. */
inline custom::Data *customData(const Library &lib, BlockHandle h)
{
  return custom::dataOf(lib, h);
}

/** The schemas of a file's objects, which are all of one layout in these tests (the TRS
 * type's): schemaCount less this is the custom properties'. */
inline constexpr int kObjectSchemas = 1;

/** How many schemas a file's SCHM holds; 0 for no SCHM. */
inline int schemaCount(const Bytes &file)
{
  BytesReader in(view(file).subspan(sizeof(detail::libio::kMagic)));
  in.u32();
  in.u32();
  in.u64();
  const uint32_t n = in.u32();
  for (uint32_t i = 0; i < n && in.ok(); i++) {
    const uint32_t tag = in.u32();
    const uint32_t flags = in.u32();
    const uint64_t raw = in.u64();
    const uint64_t stored = in.u64();
    const std::span<const uint8_t> b = in.raw(size_t(stored));
    if (tag != detail::libio::kTagSchemas) {
      continue;
    }
    detail::libio::Budget budget{uint64_t(1) << 30};
    Bytes out;
    must(detail::libio::unpack(b, (flags & detail::libio::kChunkLz4) != 0, raw, budget, out));
    BytesReader r(view(out));
    return int(r.u32());
  }
  test_assert(in.ok());
  return 0;
}

/** Sets the size and the checksum of a file changed by hand. */
inline void resealFile(Bytes &file)
{
  const auto put = [&](size_t at, uint64_t v) {
    for (int i = 0; i < 8; i++) {
      file[int(at) + i] = uint8_t(v >> (8 * i));
    }
  };
  put(16, uint64_t(file.size()));
  const std::string_view all(reinterpret_cast<const char *>(file.data()), file.size() - 8);
  put(size_t(file.size()) - 8, coredcc::detail::fnv1a64(all));
}

/** The file with chunk `tag`'s contents, stored uncompressed, changed by `edit`. */
template <class Edit> Bytes withChunk(const Bytes &file, uint32_t tag, Edit edit)
{
  const size_t head = sizeof(detail::libio::kMagic) + 4 + 4 + 8;
  BytesReader in(view(file).subspan(head));
  const uint32_t n = in.u32();
  Bytes out;
  for (size_t i = 0; i < head; i++) {
    out.append(file[int(i)]);
  }
  const auto u32 = [&](uint32_t v) {
    for (int k = 0; k < 4; k++) {
      out.append(uint8_t(v >> (8 * k)));
    }
  };
  const auto u64 = [&](uint64_t v) {
    for (int k = 0; k < 8; k++) {
      out.append(uint8_t(v >> (8 * k)));
    }
  };
  u32(n);
  for (uint32_t i = 0; i < n; i++) {
    const uint32_t t = in.u32();
    uint32_t flags = in.u32();
    const uint64_t raw = in.u64();
    const uint64_t stored = in.u64();
    const std::span<const uint8_t> b = in.raw(size_t(stored));
    Bytes body;
    if (t == tag) {
      detail::libio::Budget budget{uint64_t(1) << 30};
      must(detail::libio::unpack(b, (flags & detail::libio::kChunkLz4) != 0, raw, budget, body));
      edit(body);
      flags &= ~detail::libio::kChunkLz4;
    } else {
      for (uint8_t x : b) {
        body.append(x);
      }
    }
    u32(t);
    u32(flags);
    u64(t == tag ? uint64_t(body.size()) : raw);
    u64(uint64_t(body.size()));
    for (uint8_t x : body) {
      out.append(x);
    }
  }
  for (int k = 0; k < 8; k++) {
    out.append(0); /* the checksum */
  }
  test_assert(in.ok());
  resealFile(out);
  return out;
}

/** Where `part` first starts in `file`, or -1. */
inline int64_t findIn(const Bytes &file, std::span<const uint8_t> part)
{
  for (size_t at = 0; part.size() > 0 && at + part.size() <= size_t(file.size()); at++) {
    if (memcmp(file.data() + at, part.data(), part.size()) == 0) {
      return int64_t(at);
    }
  }
  return -1;
}

/** Whether two kept fields are the same, byte for byte, with the same rows. */
inline bool sameEntries(const Vector<BlockEntry> &a, const Vector<BlockEntry> &b)
{
  if (a.size() != b.size()) {
    return false;
  }
  for (int i = 0; i < int(a.size()); i++) {
    const BlockEntry &x = a[i], &y = b[i];
    bool same = x.name == y.name && x.unknownTag == y.unknownTag && x.value == y.value &&
                x.raw.size() == y.raw.size() && x.refs.size() == y.refs.size() &&
                memcmp(x.raw.data(), y.raw.data(), size_t(x.raw.size())) == 0;
    for (int k = 0; same && k < int(x.refs.size()); k++) {
      same = x.refs[k].target == y.refs[k].target && x.refs[k].kind == y.refs[k].kind;
    }
    if (!same) {
      fprintf(stderr, "kept field %d ('%s') differs\n", i, x.name.c_str());
      return false;
    }
  }
  return true;
}

} // namespace scene_test
