/* Damaged payloads of fields (plan A5 §5, stage F2): truncated at every byte and with
 * each bit flipped, a payload's read fails cleanly or reads, and never crashes or passes
 * its budget; in a file, the block stays a placeholder with an issue. */
#include "coredcc/lib/block_io.h"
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
  w.f(h).unread.append(entryOf("mixed", list({PropValue::ofInt(1), PropValue::ofString("s")})));
  w.f(h).unread.append(entryOf("gone", pointerTo(w.id(a))));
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

int main()
{
  test_nul_names();
  test_payload_damage();
  test_file_damage();
  return test_end();
}
