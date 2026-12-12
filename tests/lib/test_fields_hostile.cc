/* Damaged payloads of fields (plan A5 §5, stage F2): truncated at every byte and with
 * each bit flipped, a payload's read fails cleanly or reads, and never crashes or passes
 * its budget; in a file, the block stays a placeholder with an issue. So for a damaged
 * schema, a ref table of the wrong size in a file, and a kept field damaged before a save;
 * and the names a payload adds to the Library's table are charged. */
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/io/format.h"
#include "coredcc/lib/payload_access.h"

#include "fields_fixture.h"

#include <cstring>

test_init;

using namespace fields_test;
using coredcc::detail::PayloadAccess;

namespace {

/* A block with every kind set, a field kept unread from a schema, and an entry kept in a
 * field of its own (a list whose items have no one type). */
BlockHandle hostileBlock(FldWorld &w, BlockHandle a)
{
  const BlockHandle h = w.make("h");
  w.root(h);
  const uint8_t blob[3] = {1, 2, 3};
  w.set(h, "count", PropValue::ofInt(7));
  w.set(h, "size", PropValue::ofFloat(1.5));
  w.set(h, "label", PropValue::ofString("label"));
  w.set(h, "blob", PropValue::ofBytes(blob));
  w.set(h, "pos", PropValue::ofVec3(1, 2, 3));
  w.set(h, "mode", PropValue::ofEnum(1));
  w.set(h, "bits", PropValue::ofFlags(5));
  w.set(h, "kind", PropValue::ofEnum(7));
  w.set(h, "target", pointerTo(w.id(a)));
  w.set(h, "ints", list({PropValue::ofInt(1), PropValue::ofInt(2)}));
  w.set(h, "links", list({pointerTo(w.id(a)), PropValue()}));
  w.set(h,
        "pair",
        structOf({{"n", PropValue::ofInt(4)},
                  {"inner", structOf({{"x", PropValue::ofFloat(2)}})}}));
  unreadOf(w.f(h)).append(entryOf("mixed", list({PropValue::ofInt(1), PropValue::ofString("s")})));
  unreadOf(w.f(h)).append(entryOf("gone", pointerTo(w.id(a))));
  w.lib.noteRefsChanged();
  return h;
}

} // namespace

static void test_payload_damage()
{
  FldWorld w;
  const BlockHandle a = w.doc(1, "a");
  const BlockHandle h = hostileBlock(w, a);
  Result<BlockPayload> good = writePayload(w.lib, h);
  test_assert(good.ok() && good->schema);
  /* It reads, as it is. */
  Result<BlockHandle> whole = w.lib.create(kFld, "whole", nullptr);
  test_assert(readPayload(w.lib, *whole, *good).ok());

  const uint64_t kBudget = 1u << 20;
  uint64_t left = kBudget;
  w.fld.onDeserialize = [&left](BlockReader &in) { PayloadAccess::setBudget(in, &left); };
  int n = 0, failed = 0, read = 0;
  const auto tryRead = [&](const BlockPayload &p) {
    left = kBudget;
    Result<BlockHandle> x = w.lib.create(kFld, ("x" + std::to_string(n++)).c_str(), nullptr);
    test_assert(x.ok());
    const Status s = readPayload(w.lib, *x, p);
    test_assert(left <= kBudget);
    (s.ok() ? read : failed)++;
    return s;
  };
  const size_t size = size_t(good->bytes.size());
  for (size_t cut = 0; cut < size; cut++) {
    BlockPayload p = *good;
    p.bytes.resize(cut);
    test_assert(!tryRead(p).ok());
  }
  for (size_t at = 0; at < size; at++) {
    for (int bit = 0; bit < 8; bit++) {
      BlockPayload p = *good;
      p.bytes[int(at)] ^= uint8_t(1 << bit);
      tryRead(p).ignore();
    }
  }
  /* Bytes past the record. */
  BlockPayload longer = *good;
  longer.bytes.append(0);
  test_assert(!tryRead(longer).ok());
  fprintf(stderr, "%d payloads: %d failed, %d read\n", n, failed, read);
  test_assert(failed > int(size) && w.valid());
  w.fld.onDeserialize = nullptr;
}

/* In a file: each byte of the payload with a bit flipped. The load goes on; the block is
 * either read or a placeholder with an issue. */
static void test_file_damage()
{
  FldWorld w;
  const BlockHandle a = w.doc(1, "a");
  const BlockHandle h = hostileBlock(w, a);
  Result<BlockPayload> payload = writePayload(w.lib, h);
  const Bytes file = w.save();
  test_assert(payload.ok());
  const size_t size = size_t(payload->bytes.size());
  size_t at = 0;
  bool found = false;
  for (; !found && at + size <= size_t(file.size()); at++) {
    found = memcmp(file.data() + at, payload->bytes.data(), size) == 0;
  }
  test_assert(found);
  at--;
  int placeholders = 0;
  for (size_t i = 0; i < size; i++) {
    Bytes bad = file;
    bad[int(at + i)] ^= uint8_t(1 << (i % 8));
    fixUp(bad);
    FldWorld r;
    LoadReport report;
    LoadOptions options;
    options.limits.maxBytes = 64u << 20;
    test_assert(r.load(bad, &report, options).ok());
    const BlockHandle x = r.lib.find(w.id(h));
    test_assert(x);
    if (r.lib.get(x)->state() == BlockState::Placeholder) {
      placeholders++;
      test_assert(report.issues.total >= 1);
      test_assert(r.lib.get(x)->placeholderData().schema);
    } else {
      test_assert(r.lib.get(x)->state() == BlockState::Live);
    }
  }
  fprintf(stderr, "%d of %d flips left a placeholder\n", placeholders, int(size));
  test_assert(placeholders > 0);
}

/* litestl allows a NUL in a name; a coredcc string doesn't. Such a schema fails the read,
 * as a field's name, a struct value's and an enum's item. */
static void test_nul_names()
{
  FldWorld w;
  struct Sink final : litestl::io::RecordSink {
    Bytes out;
    bool write(const uint8_t *data, size_t size) override
    {
      for (size_t i = 0; i < size; i++) {
        out.append(data[i]);
      }
      return true;
    }
  };
  const std::string nul("x\0y", 3);
  for (int where = 0; where < 3; where++) {
    litestl::io::TypeBuilder b("test.Fld");
    if (where == 0) {
      b.field(nul).scalar(litestl::io::FieldKind::I64);
    } else if (where == 1) {
      b.field("pair").beginStruct();
      b.field(nul).scalar(litestl::io::FieldKind::I64);
      b.endStruct();
    } else {
      const std::string_view items[] = {"A", nul};
      b.field("mode").enumOf(items);
    }
    litestl::io::RecordType type;
    test_assert(b.finish(type));
    Sink sink;
    const bool present[] = {true};
    litestl::io::RecordWriter rw(type, sink, present);
    if (where == 1) {
      const bool inner[] = {true};
      rw.beginStruct(inner);
      rw.writeI64(1);
      rw.endStruct();
    } else if (where == 0) {
      rw.writeI64(1);
    } else {
      rw.writeEnumItem(1);
    }
    test_assert(rw.finish());
    BlockPayload p;
    p.version = 2;
    p.bytes = sink.out;
    p.schema = PayloadSchema::of(std::move(type));
    Result<BlockHandle> x = w.lib.create(kFld, ("nul" + std::to_string(where)).c_str(), nullptr);
    const Status s = readPayload(w.lib, *x, p);
    test_assert(!s.ok() && hasMsg(s, "NUL"));
  }
}

/* A kept field damaged between load and save, as a provider's bug might: its value's bytes
 * cut, its type's bytes cut, a ref lost. The save fails with InvalidArgument naming it. */
static void test_kept_damaged()
{
  FldWorld w;
  const BlockHandle a = w.doc(1, "a");
  const BlockHandle h = w.make("h");
  w.set(h, "pair", structOf({{"a", pointerTo(w.id(a))}, {"n", PropValue::ofInt(4)}}));
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok());
  Vector<PropertyDef> without;
  for (const PropertyDef &d : everyKind()) {
    if (strcmp(d.apiName().c_str(), "pair") != 0) {
      without.append(d);
    }
  }
  w.fld.layout = layoutOf(w.rt, std::move(without));
  for (int damage = 0; damage < 4; damage++) {
    Result<BlockHandle> x = w.lib.create(kFld, ("x" + std::to_string(damage)).c_str(), nullptr);
    test_assert(x.ok() && readPayload(w.lib, *x, *p).ok());
    BlockEntry &e = unreadOf(w.f(*x))[0];
    test_assert(w.f(*x).unread.size() == 1 && e.unknownTag == kKeptFieldTag);
    if (damage == 0) {
      test_assert(writePayload(w.lib, *x).ok()); /* undamaged, it saves */
      continue;
    }
    if (damage == 1) {
      e.raw.resize(e.raw.size() - 1);
    } else if (damage == 2) {
      e.raw.resize(3);
    } else {
      e.refs.clear();
    }
    w.lib.noteRefsChanged();
    const Status s = writePayload(w.lib, *x).status();
    if (s.code() != StatusCode::InvalidArgument || !hasMsg(s, "'pair'")) {
      fprintf(stderr, "damage %d: %s\n", damage, s.message());
    }
    test_assert(s.code() == StatusCode::InvalidArgument && hasMsg(s, "'pair'"));
  }
}

/* The schema's bytes cut and with each bit flipped, against the payload written with the
 * schema whole. Those that still parse as a type read or fail cleanly, in the budget. */
static void test_schema_damage()
{
  FldWorld w;
  const BlockHandle a = w.doc(1, "a");
  const BlockHandle h = hostileBlock(w, a);
  Result<BlockPayload> good = writePayload(w.lib, h);
  test_assert(good.ok() && good->schema);
  const std::span<const uint8_t> bytes = good->schema->bytes();
  const uint64_t kBudget = 1u << 20;
  uint64_t left = kBudget;
  w.fld.onDeserialize = [&left](BlockReader &in) { PayloadAccess::setBudget(in, &left); };
  int n = 0, parsed = 0, failed = 0;
  const auto tryRead = [&](std::span<const uint8_t> schema) {
    litestl::io::RecordType type;
    if (!litestl::io::RecordType::read(schema, type)) {
      return;
    }
    parsed++;
    BlockPayload p = *good;
    p.schema = PayloadSchema::of(std::move(type));
    left = kBudget;
    Result<BlockHandle> x = w.lib.create(kFld, ("s" + std::to_string(n++)).c_str(), nullptr);
    test_assert(x.ok());
    failed += readPayload(w.lib, *x, p).ok() ? 0 : 1;
    test_assert(left <= kBudget);
  };
  for (size_t cut = 0; cut < bytes.size(); cut++) {
    tryRead(bytes.subspan(0, cut));
  }
  Bytes flipped;
  flipped.resize<false>(bytes.size());
  for (size_t at = 0; at < bytes.size(); at++) {
    for (int bit = 0; bit < 8; bit++) {
      memcpy(flipped.data(), bytes.data(), bytes.size());
      flipped[int(at)] ^= uint8_t(1 << bit);
      tryRead(view(flipped));
    }
  }
  fprintf(stderr, "%zu schema bytes: %d parsed, %d of them failed the read\n", bytes.size(),
          parsed, failed);
  test_assert(parsed > 0 && failed > 0 && w.valid());
  w.fld.onDeserialize = nullptr;
}

/* A saved file whose record has fewer or more rows than its payload's Refs: the block is a
 * placeholder with an issue, and the load goes on. */
static void test_ref_table_in_file()
{
  FldWorld w;
  const BlockHandle a = w.doc(1, "a");
  const BlockHandle h = w.make("h");
  w.set(h, "count", PropValue::ofInt(3));
  w.set(h, "target", pointerTo(w.id(a)));
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok() && p->refs.size() == 1 && p->schema);
  for (int rows = 0; rows < 3; rows++) {
    RawFile f;
    f.names = {"coredcc", "test.Fld"};
    RawRecord r;
    r.local = LocalId{7, 1};
    r.blob = 1;
    for (int i = 0; i < rows; i++) {
      r.rows.push_back({uint8_t(1), LocalId()}); /* OptStrong, null */
    }
    BytesWriter schemas;
    schemas.u32(1);
    schemas.blob(p->schema->bytes());
    BytesWriter field;
    field.u32(1);
    BytesWriter ext;
    ext.u32(detail::libio::kFieldSchemas);
    ext.blob(view(field.data()));
    r.extension.assign(reinterpret_cast<const char *>(ext.data().data()), ext.data().size());
    f.records = {r};
    f.blobs = {p->bytes};
    f.file();
    const Bytes s = schemas.take();
    f.chunks.insert(f.chunks.begin() + 1,
                    FileBuilder::Chunk{detail::libio::kTagSchemas, 1, s, uint64_t(s.size())});
    f.version = 2;
    f.minReader = 2;
    const Bytes file = f.build();
    FldWorld l;
    LoadReport report;
    const Status loaded = l.load(file, &report);
    if (!loaded.ok()) {
      fprintf(stderr, "rows %d: %s\n", rows, loaded.message());
    }
    test_assert(loaded.ok());
    const BlockHandle x = l.lib.find(BlockId{ClientId::of(kCoredccClient), LocalId{7, 1}});
    test_assert(x);
    if (rows == 1) {
      test_assert(l.lib.get(x)->state() == BlockState::Live && report.issues.total == 0);
      /* The row is null: the pointer reads as not set. */
      test_assert(l.get(x, "count") == PropValue::ofInt(3) && !l.isSet(x, "target"));
    } else {
      test_assert(l.lib.get(x)->state() == BlockState::Placeholder && report.issues.total >= 1);
    }
    test_assert(l.valid());
  }
}

/* A name a pointer gives that neither the Runtime nor the Library's table has is charged to
 * the load's budget as it is added to the table. */
static void test_names_charged()
{
  FldWorld w;
  const BlockHandle h = w.make("h");
  StableRef r;
  r.owner = OwnerKey::ofRuntime(TypeId::of("acme.Unregistered").value);
  r.type = kMesh;
  w.set(h, "target", PropValue::ofPointer(r));
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok());
  /* The writer's Runtime knows no such name: give the writer's table one. */
  test_assert(w.lib.fileNames().add(IdDomain::Type, "acme.Unregistered"));
  p = writePayload(w.lib, h);
  test_assert(p.ok());
  const auto used = [&](bool known) {
    FldWorld r2;
    if (known) {
      test_assert(r2.rt.registerName(IdDomain::Type, "acme.Unregistered").ok());
    }
    uint64_t left = 1u << 20;
    r2.fld.onDeserialize = [&left](BlockReader &in) { PayloadAccess::setBudget(in, &left); };
    Result<BlockHandle> x = r2.lib.create(kFld, "x", nullptr);
    test_assert(x.ok() && readPayload(r2.lib, *x, *p).ok());
    test_assert(r2.get(*x, "target") == PropValue::ofPointer(r));
    return (uint64_t(1) << 20) - left;
  };
  test_assert(used(false) >= used(true) + NameTable::kEntryBytes);
}

int main()
{
  test_nul_names();
  test_kept_damaged();
  test_schema_damage();
  test_ref_table_in_file();
  test_names_charged();
  test_payload_damage();
  test_file_damage();
  return test_end();
}
