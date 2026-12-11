/* Damaged and hostile files with schemas (plan A5, stage F1): SCHM, the kFieldSchemas
 * field, versions, the load's limits, and fuzzing, in the manner of
 * test_library_hostile.cc. */
#include "fuzz.h"
#include "schema_files.h"

#include <chrono>

test_init;

using namespace schema_test;

namespace {

constexpr StatusCode kBad = StatusCode::InvalidArgument;
constexpr StatusCode kRange = StatusCode::OutOfRange;
constexpr StatusCode kUnsupported = StatusCode::Unsupported;

/* Loading fails with `code` and a message that has `what`, and changes nothing. */
bool refused(const Bytes &file,
             StatusCode code,
             const char *what,
             const LoadOptions &options = {})
{
  World w;
  const uint64_t epoch = w.lib.epoch();
  Result<LoadReport> r = detail::loadLibrary(w.lib, view(file), options);
  if (r.ok() || r.status().code() != code || !hasMsg(r.status(), what)) {
    fprintf(stderr,
            "%s: %s, wanted %s\n",
            r.ok() ? "Ok" : statusCodeName(r.status().code()),
            r.ok() ? "" : r.status().message(),
            what);
    return false;
  }
  return w.lib.size() == 0 && w.lib.epoch() == epoch && !w.rt.hasStickyError();
}

/* Two schemas; a block with the second, whose attachment has the first. */
SchemaFile good()
{
  SchemaFile f;
  f.schemas = {bytesOfSchema(schemaOf("A")), bytesOfSchema(schemaOf("B", 2))};
  RawRecord r = f.record(1, 1);
  r.attachments = SchemaFile::tags(2);
  r.extension = field(kFieldSchemas, {2, 1});
  f.records = {r};
  f.blobs = {recBytes(1), recBytes(2)};
  return f;
}

bool loads(const Bytes &file)
{
  World w;
  return detail::loadLibrary(w.lib, view(file), {}).ok() && w.lib.size() == 1;
}

double seconds(std::chrono::steady_clock::time_point from)
{
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
}

} // namespace

static void test_field_and_versions()
{
  test_assert(loads(good().build()));
  const auto bad = [](StatusCode code,
                      const char *what,
                      litestl::util::function<void(SchemaFile &)> change) {
    SchemaFile f = good();
    change(f);
    return refused(f.build(), code, what);
  };
  /* A file a version 1 reader would take, with a schema. */
  test_assert(bad(kBad, "SCHM, in a file that says a version 1", [](SchemaFile &f) {
    f.minReader = 1;
  }));
  test_assert(bad(kBad, "a schema, in a file that says a version 1", [](SchemaFile &f) {
    f.minReader = 1;
    f.withSchemaChunk = false;
  }));
  test_assert(bad(kBad, "a schema, in a file that says a version 1", [](SchemaFile &f) {
    f.version = f.minReader = 1;
    f.withSchemaChunk = false;
  }));
  test_assert(bad(kUnsupported, "needs a newer build (format 3)", [](SchemaFile &f) {
    f.version = f.minReader = 3;
  }));
  /* The field, against SCHM and the record. */
  test_assert(bad(kBad, "a schema, but the file has no SCHM", [](SchemaFile &f) {
    f.withSchemaChunk = false;
  }));
  test_assert(bad(kBad, "a schema index outside SCHM", [](SchemaFile &f) {
    f.records[0].extension = field(kFieldSchemas, {3, 1});
  }));
  test_assert(bad(kBad, "a schema index outside SCHM", [](SchemaFile &f) {
    f.records[0].extension = field(kFieldSchemas, {1, 0xffffffffu});
  }));
  test_assert(bad(kBad, "don't match its payloads", [](SchemaFile &f) {
    f.records[0].extension = field(kFieldSchemas, {1});
  }));
  test_assert(bad(kBad, "don't match its payloads", [](SchemaFile &f) {
    f.records[0].extension = field(kFieldSchemas, {1, 1, 1});
  }));
  test_assert(bad(kBad, "without a payload has a schema", [](SchemaFile &f) {
    f.records[0].as = 1;
    f.records[0].blob = 0;
    f.blobs.erase(f.blobs.begin());
    f.records[0].attachments = SchemaFile::tags(1);
  }));
  test_assert(bad(kBad, "out of order", [](SchemaFile &f) {
    f.records[0].extension = field(kFieldSchemas, {2, 1}) + unknownField();
  }));
  /* The chunk: twice, with flags this build doesn't know, not critical. */
  {
    SchemaFile f = good();
    Bytes once = f.build();
    f.chunks.insert(f.chunks.begin() + 1, f.chunks[1]);
    test_assert(refused(f.FileBuilder::build(), kBad, "two chunks 'SCHM'"));
    f.chunks.erase(f.chunks.begin() + 1);
    f.chunks[1].flags |= 4;
    test_assert(refused(f.FileBuilder::build(), kUnsupported, "has flags"));
    f.chunks[1].flags = 0; /* not critical: still read */
    test_assert(loads(f.FileBuilder::build()));
    test_assert(loads(once));
  }
}

static void test_table()
{
  const auto chunk = [](litestl::util::function<void(BytesWriter &)> write) {
    SchemaFile f = good();
    BytesWriter out;
    write(out);
    f.schemaChunk = out.take();
    return f.build();
  };
  const Bytes a = bytesOfSchema(schemaOf("A")), b = bytesOfSchema(schemaOf("B", 2));
  /* Counts that lie. */
  test_assert(refused(chunk([&](BytesWriter &o) {
                        o.u32(3);
                        o.blob(view(a));
                        o.blob(view(b));
                      }),
                      kBad,
                      "SCHM: "));
  test_assert(refused(chunk([&](BytesWriter &o) {
                        o.u32(1);
                        o.blob(view(a));
                        o.blob(view(b));
                      }),
                      kBad,
                      "bytes after what SCHM should hold"));
  test_assert(refused(
      chunk([&](BytesWriter &o) { o.u32(0xffffffffu); }), kBad, "a count of more"));
  test_assert(refused(chunk([&](BytesWriter &o) {
                        o.u32(2);
                        o.blob(view(a));
                        o.u32(1000);
                        o.raw(view(b));
                      }),
                      kBad,
                      "SCHM: "));
  /* Bytes that aren't a record type. */
  test_assert(refused(chunk([&](BytesWriter &o) {
                        o.u32(2);
                        o.blob(view(a));
                        o.blob(view(bytesOf({9, 9, 9, 9, 9})));
                      }),
                      kBad,
                      "SCHM: the library section: schema 1: record: "));
  test_assert(refused(chunk([&](BytesWriter &o) {
                        o.u32(2);
                        Bytes more = a;
                        more.append(0);
                        o.blob(view(more));
                        o.blob(view(b));
                      }),
                      kBad,
                      "schema 0: record: bytes after"));

  /* Cut at every byte: refused, never read past. */
  SchemaFile f = good();
  const Bytes whole = f.schemaBytes();
  for (int n = 0; n < int(whole.size()); n++) {
    Bytes cut = whole;
    cut.resize(n);
    f.schemaChunk = cut;
    World w;
    test_assert(!detail::loadLibrary(w.lib, view(f.build()), {}).ok() && w.lib.size() == 0);
  }
  /* Bit flips: refused, or loaded and saved again. */
  int loaded = 0;
  for (int i = 0; i < int(whole.size()) * 8; i++) {
    Bytes flipped = whole;
    flipped[i / 8] ^= uint8_t(1 << (i % 8));
    f.schemaChunk = flipped;
    World w;
    Result<LoadReport> r = detail::loadLibrary(w.lib, view(f.build()), {});
    if (!r.ok()) {
      test_assert(w.lib.size() == 0);
      continue;
    }
    loaded++;
    const Bytes saved = w.save();
    World again;
    again.load(saved);
    test_assert(sameBytes(again.save(), saved));
  }
  test_assert(loaded > 0); /* a flip in a name is a schema still */
}

/* A load charges the schemas: a large one costs what its bytes don't show. */
static void test_limit()
{
  const SchemaPtr big = schemaOf("S", 3000);
  uint64_t charged = 0;
  const litestl::io::ChargeFn count = [&](uint64_t n) {
    charged += n;
    return true;
  };
  test_assert(PayloadSchema::read(big->bytes(), &count).ok());
  test_assert(charged > 50000);
  World large;
  large.rec(1, "a", big, 1);
  SaveReport report;
  const Bytes l = large.save(&report);
  LoadOptions options;
  options.limits.maxBytes = report.loadBytes;
  {
    World w;
    test_assert(w.load(l, options).issues.total == 0);
  }
  /* Short by half of what litestl allocates to read it. */
  options.limits.maxBytes = report.loadBytes - charged / 2;
  test_assert(refused(l, kRange, "more memory than allowed", options));
  /* And by what a schema costs on top. */
  options.limits.maxBytes = report.loadBytes - detail::libio::kSchemaCost / 2;
  test_assert(refused(l, kRange, "more memory than allowed", options));
}

static void test_fuzz()
{
  /* Schemas on blocks, attachments and a placeholder, and a block without one. */
  Bytes sample;
  {
    World w;
    const SchemaPtr a = schemaOf("A", 2), b = schemaOf("B", 3);
    w.tag(w.rec(1, "one", a, 1), b, 2);
    w.tag(w.rec(2, "two", b, 3), a, 4);
    w.rec(3, "three", nullptr, 5);
    test_assert(w.lib.writeRef(w.at(2), w.data(w.at(2)).link, cid(1)).ok());
    sample = w.save();
  }
  const auto t0 = std::chrono::steady_clock::now();
  SplitMix64 rng(1211);
  World known, unknown(false, false);
  int loaded = 0;
  for (int i = 0; i < 4000 * testScale(); i++) {
    Bytes b = sample;
    for (uint32_t n = 1 + rng.below(3); n > 0; n--) {
      const int at = 28 + int(rng.below(uint32_t(b.size()) - 36));
      b[at] = rng.below(2) ? uint8_t(rng.next()) : uint8_t(b[at] ^ (1 << rng.below(8)));
    }
    fixUp(b);
    World &w = (i & 1) ? known : unknown;
    Library lib(&w.rt);
    lib.setAuditRelations(true);
    Result<LoadReport> r = detail::loadLibrary(lib, view(b), {});
    if (r.ok()) {
      loaded++;
      Result<Bytes> saved = saveLibrary(lib);
      test_assert(saved.ok());
      if (saved.ok()) {
        Library again(&w.rt);
        test_assert(detail::loadLibrary(again, view(*saved), {}).ok());
        test_assert(again.validate().ok());
      }
    } else {
      test_assert(lib.size() == 0);
    }
    test_assert(lib.validate().ok() && !w.rt.hasStickyError());
    lib.setAuditRelations(false);
  }
  test_assert(loaded > 100);
  fprintf(stderr, "fuzz: %d loaded, %.1f s\n", loaded, seconds(t0));
}

int main()
{
  test_field_and_versions();
  test_table();
  test_limit();
  test_fuzz();
  return test_end();
}
