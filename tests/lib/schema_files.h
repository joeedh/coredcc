#pragma once

/* For the lib tests of payloads with a schema: a world with test.Rec and test.RecTag
 * (schema_fixture.h), a look into a saved file's header and chunks, and files with SCHM
 * built by hand. */

#include "io_fixture.h"
#include "schema_fixture.h"

#include "coredcc/lib/io/schemas.h"

#include <optional>
#include <vector>

namespace schema_test {

using namespace coredcc_test;
using coredcc::detail::libio::kFieldSchemas;
using coredcc::detail::libio::kTagBlocks;
using coredcc::detail::libio::kTagData;
using coredcc::detail::libio::kTagName;
using coredcc::detail::libio::kTagSchemas;

inline BlockId cid(uint64_t n)
{
  return BlockId{ClientId::of(kCoredccClient), LocalId{7, n}};
}

struct World {
  Runtime rt;
  Library lib{&rt};

  explicit World(bool rec = true, bool tag = true)
  {
    if (rec) {
      registerRec(rt);
    }
    if (tag) {
      registerRecTag(rt);
    }
    lib.setAuditRelations(true);
  }
  ~World()
  {
    test_assert(lib.validate().ok() && rt.validateAll().ok() && !rt.hasStickyError());
  }
  BlockHandle at(uint64_t n) const
  {
    return lib.find(cid(n));
  }
  /* A root test.Rec with id `n`. */
  BlockHandle rec(uint64_t n, const char *name, SchemaPtr schema, int64_t value = 0)
  {
    Rec *r = litestl::alloc::New<Rec>("Rec");
    r->value = value;
    r->schema = std::move(schema);
    Result<BlockHandle> h = lib.createWithId(kRec, cid(n), name, r);
    test_assert(h.ok());
    lib.setFlag(*h, BlockFlags::Root, true);
    return h.ok() ? *h : BlockHandle();
  }
  RecTag *tag(BlockHandle h, SchemaPtr schema, int64_t n = 0)
  {
    RecTag *t = litestl::alloc::New<RecTag>("RecTag");
    t->n = n;
    t->schema = std::move(schema);
    test_assert(lib.attach(h, kRecTag, t).ok());
    return t;
  }
  Rec &data(BlockHandle h) const
  {
    return *static_cast<Rec *>(lib.get(h)->clientData());
  }
  RecTag *tagOf(BlockHandle h) const
  {
    return static_cast<RecTag *>(lib.attachment(h, kRecTag));
  }
  /* The block's opaque attachment of that type, or null. */
  const OpaqueAttachment *opaque(BlockHandle h, const char *type = "test.RecTag") const
  {
    const OpaqueAttachment *found = nullptr;
    lib.forEachOpaqueAttachment(h, [&](const OpaqueAttachment &o) {
      found = strcmp(o.typeName.c_str(), type) == 0 ? &o : found;
    });
    return found;
  }
  Bytes save(SaveReport *report = nullptr) const
  {
    SaveReport own;
    Result<Bytes> r = saveLibrary(lib, report ? report : &own);
    if (!r.ok()) {
      fprintf(stderr, "save: %s\n", r.status().message());
    }
    test_assert(r.ok());
    return r.ok() ? std::move(r).value() : Bytes();
  }
  LoadReport load(const Bytes &bytes, const LoadOptions &options = {})
  {
    Result<LoadReport> r = detail::loadLibrary(lib, view(bytes), options);
    if (!r.ok()) {
      fprintf(stderr, "load: %s\n", r.status().message());
    }
    test_assert(r.ok());
    return r.ok() ? std::move(r).value() : LoadReport();
  }
};

/* ---- a file's header and chunks ---- */

struct Header {
  uint32_t version = 0;
  uint32_t minReader = 0;
  std::vector<uint32_t> tags;
};

inline Header header(const Bytes &file)
{
  BytesReader in(view(file).subspan(8));
  Header h;
  h.version = in.u32();
  h.minReader = in.u32();
  in.u64();
  const uint32_t n = in.u32();
  for (uint32_t i = 0; i < n && in.ok(); i++) {
    h.tags.push_back(in.u32());
    in.u32();
    in.u64();
    in.raw(size_t(in.u64()));
  }
  test_assert(in.ok());
  return h;
}

/* SCHM's schemas, as bytes; it must be stored uncompressed. */
inline std::vector<Bytes> schemasIn(const Bytes &file)
{
  BytesReader in(view(file).subspan(24));
  const uint32_t n = in.u32();
  std::vector<Bytes> out;
  for (uint32_t i = 0; i < n && in.ok(); i++) {
    const uint32_t tag = in.u32();
    const uint32_t flags = in.u32();
    in.u64();
    const std::span<const uint8_t> bytes = in.raw(size_t(in.u64()));
    if (tag != kTagSchemas) {
      continue;
    }
    test_assert((flags & 2) == 0);
    BytesReader s(bytes);
    for (uint32_t k = s.u32(); k > 0 && s.ok(); k--) {
      const std::span<const uint8_t> one = s.blob();
      Bytes b;
      b.resize<false>(one.size());
      if (!one.empty()) {
        memcpy(b.data(), one.data(), one.size());
      }
      out.push_back(std::move(b));
    }
  }
  return out;
}

inline bool isSchema(const Bytes &bytes, const SchemaPtr &schema)
{
  const std::span<const uint8_t> s = schema->bytes();
  return size_t(bytes.size()) == s.size() && memcmp(bytes.data(), s.data(), s.size()) == 0;
}

/* `file` with another version number in its header. */
inline Bytes withVersion(const Bytes &file, uint32_t version)
{
  Bytes b = file;
  for (int i = 0; i < 4; i++) {
    b[8 + i] = uint8_t(version >> (8 * i));
  }
  fixUp(b);
  return b;
}

/* ---- files by hand ---- */

/* One extension field. */
inline std::string field(uint32_t tag, std::span<const uint8_t> body)
{
  BytesWriter w;
  w.u32(tag);
  w.blob(body);
  const Bytes b = w.take();
  return std::string(reinterpret_cast<const char *>(b.data()), size_t(b.size()));
}
inline std::string field(uint32_t tag, std::initializer_list<uint32_t> words)
{
  BytesWriter w;
  for (uint32_t v : words) {
    w.u32(v);
  }
  return field(tag, view(w.take()));
}
/* The unknown field a newer build might write: tag 7, not critical. */
inline std::string unknownField()
{
  const uint8_t body[] = {'F', '1', 'e', 'x'};
  return field(7, body);
}
inline bool isUnknownField(std::span<const uint8_t> extension)
{
  const std::string f = unknownField();
  return extension.size() == f.size() && memcmp(extension.data(), f.data(), f.size()) == 0;
}

/* test.Rec's and test.RecTag's bytes: a number and the index of row 0. */
inline Bytes recBytes(int64_t value)
{
  BytesWriter w;
  w.i64(value);
  w.u32(0);
  return w.take();
}

/* A RawFile with SCHM: names are "coredcc", "test.Rec" and "test.RecTag". */
struct SchemaFile : RawFile {
  std::vector<Bytes> schemas;
  /* SCHM's contents as they are, when set. */
  std::optional<Bytes> schemaChunk;
  bool withSchemaChunk = true;
  /* Where SCHM goes among NAME, BLCK and DATA: 1 is where a save puts it. */
  int schemaChunkAt = 1;

  SchemaFile()
  {
    names = {"coredcc", "test.Rec", "test.RecTag"};
    version = 2;
    minReader = 2;
  }
  /* Attachments of `n` test.RecTag, the i-th with blob `blob + i` and one null row. */
  static litestl::util::function<void(BytesWriter &)> tags(uint32_t blob, int n = 1)
  {
    return [blob, n](BytesWriter &out) {
      out.u32(uint32_t(n));
      for (int i = 0; i < n; i++) {
        out.u32(3);
        out.u32(1);
        out.u32(blob + uint32_t(i));
        out.u32(1);
        RawRecord::row(out, kRowOptStrong(), LocalId());
      }
    };
  }
  static constexpr uint8_t kRowOptStrong()
  {
    return 1;
  }
  /* A test.Rec record with a payload and one null row. */
  RawRecord record(uint64_t n, uint32_t blob)
  {
    RawRecord r;
    r.local = LocalId{7, n};
    r.blob = blob;
    r.rows = {{kRowOptStrong(), LocalId()}};
    return r;
  }
  Bytes schemaBytes() const
  {
    if (schemaChunk) {
      return *schemaChunk;
    }
    BytesWriter w;
    w.u32(uint32_t(schemas.size()));
    for (const Bytes &s : schemas) {
      w.blob(view(s));
    }
    return w.take();
  }
  Bytes build()
  {
    const uint32_t v = version, m = minReader;
    file(); /* the three chunks */
    if (withSchemaChunk) {
      const Bytes s = schemaBytes();
      chunks.insert(chunks.begin() + schemaChunkAt, Chunk{kTagSchemas, 1, s, uint64_t(s.size())});
    }
    version = v;
    minReader = m;
    return FileBuilder::build();
  }
};

inline Bytes bytesOfSchema(const SchemaPtr &s)
{
  Bytes b;
  b.resize<false>(s->bytes().size());
  memcpy(b.data(), s->bytes().data(), s->bytes().size());
  return b;
}

} // namespace schema_test
