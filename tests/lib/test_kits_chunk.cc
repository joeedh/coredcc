/* The KITS chunk (lib/io/kits.h; plan A5 §4.3, stage F4): written when a saved type comes
 * from a kit other than core, not critical, read into Library::fileKits, and a damaged one
 * an issue that the load survives. */
#include "coredcc/lib/io/kits.h"
#include "coredcc/lib/io/load.h"

#include "kit_fields_fixture.h"

#include <cstring>

test_init;

using namespace fields_test;
using namespace coredcc::detail::libio;

namespace {

/* A saved file's header and chunks, to change one and build it again. */
FileBuilder split(const Bytes &file)
{
  FileBuilder out;
  BytesReader in(view(file).subspan(sizeof(kMagic)));
  out.version = in.u32();
  out.minReader = in.u32();
  in.u64();
  const uint32_t n = in.u32();
  for (uint32_t i = 0; i < n; i++) {
    FileBuilder::Chunk c;
    c.tag = in.u32();
    c.flags = in.u32();
    c.raw = in.u64();
    const uint64_t stored = in.u64();
    const std::span<const uint8_t> b = in.raw(size_t(stored));
    c.bytes.resize(b.size());
    memcpy(c.bytes.data(), b.data(), b.size());
    out.chunks.push_back(std::move(c));
  }
  test_assert(in.ok());
  return out;
}

FileBuilder::Chunk *chunkOf(FileBuilder &f, uint32_t tag)
{
  for (FileBuilder::Chunk &c : f.chunks) {
    if (c.tag == tag) {
      return &c;
    }
  }
  return nullptr;
}

Bytes savedWithKit()
{
  KitWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b");
  w.root(a);
  w.root(b);
  fillEveryKind(w, a, b);
  return w.save();
}

Bytes kitsBody(std::initializer_list<std::tuple<const char *, uint32_t, uint8_t, const char *>> rows)
{
  BytesWriter w;
  w.u32(uint32_t(rows.size()));
  for (const auto &[kit, version, kind, type] : rows) {
    w.str(kit);
    w.u32(version);
    w.u32(1);
    w.u8(kind);
    w.str(type);
  }
  return w.take();
}

/* Loads `file` without the kit: whether it loaded, the issues, and the kit noted. */
struct Loaded {
  bool ok = false;
  std::string issues;
  bool noted = false;
};

Loaded loadWithout(const Bytes &file)
{
  KitWorld w(false);
  LoadReport report;
  Loaded out;
  out.ok = w.load(file, &report).ok();
  out.issues = issueText(report.issues);
  out.noted = w.lib.fileKits().find(FileTypeKind::Block, "test.Fld") != nullptr;
  return out;
}

void test_written()
{
  const Bytes file = savedWithKit();
  FileBuilder f = split(file);
  test_assert(f.version == 2 && f.minReader == 2 && f.chunks.size() == 5);
  FileBuilder::Chunk *k = chunkOf(f, kTagKits);
  test_assert(k && k->flags == 0); /* not critical, not compressed */
  BytesReader in(view(k->bytes));
  Budget budget{1 << 20};
  Vector<ParsedKitType> kits;
  test_assert(readKits(in, budget, kits).ok() && in.atEnd());
  test_assert(kits.size() == 1 && kits[0].kit == "acme" && kits[0].version == kAcmeVersion &&
              kits[0].kind == FileTypeKind::Block && kits[0].type == "test.Fld");

  /* A library of types without a kit, or core's: no KITS, as before stage F4. */
  KitWorld none(false);
  none.root(none.doc(1, "a"));
  FileBuilder plain = split(none.save());
  test_assert(!chunkOf(plain, kTagKits) && plain.chunks.size() == 3);
}

/* A reader of version 2 from before stage F4 doesn't know KITS: it loads the file with an
 * issue. That reader treats it as any chunk it doesn't know, which this one does too. */
void test_reader_without_kits()
{
  FileBuilder f = split(savedWithKit());
  chunkOf(f, kTagKits)->tag = chunkTag('K', 'I', 'T', 'Z');
  const Loaded l = loadWithout(f.build());
  test_assert(l.ok && has(l.issues, "a chunk 'KITZ' this build doesn't know") && !l.noted);
  test_assert(has(l.issues, "no block type 'test.Fld' is registered") &&
              !has(l.issues, "from the kit"));
  /* Marked critical, a chunk it doesn't know fails the load: KITS isn't. */
  chunkOf(f, chunkTag('K', 'I', 'T', 'Z'))->flags = kChunkCritical;
  test_assert(!loadWithout(f.build()).ok);
}

void test_damaged()
{
  const Bytes file = savedWithKit();
  const FileBuilder f = split(file);
  const Bytes body = [&] {
    FileBuilder copy = f;
    return chunkOf(copy, kTagKits)->bytes;
  }();
  const auto withBody = [&](Bytes b) {
    FileBuilder copy = f;
    FileBuilder::Chunk *k = chunkOf(copy, kTagKits);
    k->raw = uint64_t(b.size());
    k->bytes = std::move(b);
    return copy.build();
  };
  /* Truncated at every byte: an issue, and the file loads without the kit noted. */
  for (size_t n = 0; n < size_t(body.size()); n++) {
    Bytes cut;
    for (size_t i = 0; i < n; i++) {
      cut.append(body[int(i)]);
    }
    const Loaded l = loadWithout(withBody(cut));
    test_assert(l.ok && !l.noted && has(l.issues, "loads without saying which kits"));
  }
  /* Every bit flipped: loads, noted or not. */
  for (size_t i = 0; i < size_t(body.size()); i++) {
    for (int bit = 0; bit < 8; bit++) {
      Bytes b = body;
      b[int(i)] ^= uint8_t(1 << bit);
      test_assert(loadWithout(withBody(b)).ok);
    }
  }
  /* Entries that can't be: each an issue. */
  const Bytes bad[] = {
      kitsBody({{"", 1, 0, "test.Fld"}}),
      kitsBody({{"acme", 1, 2, "test.Fld"}}),
      kitsBody({{"acme", 1, 0, ""}}),
      kitsBody({{"b", 1, 0, "test.Fld"}, {"a", 1, 0, "test.Doc"}}),
      kitsBody({{"a", 1, 0, "test.Fld"}, {"a", 1, 0, "test.Doc"}}),
  };
  for (const Bytes &b : bad) {
    const Loaded l = loadWithout(withBody(b));
    test_assert(l.ok && !l.noted && has(l.issues, "KITS:"));
  }
  /* A type twice in one kit, and out of order. */
  BytesWriter twice;
  twice.u32(1);
  twice.str("acme");
  twice.u32(1);
  twice.u32(2);
  twice.u8(0);
  twice.str("test.Fld");
  twice.u8(0);
  twice.str("test.Fld");
  test_assert(!loadWithout(withBody(twice.take())).noted);
  /* Counts that lie: more kits, or types, than the bytes hold. */
  BytesWriter lies;
  lies.u32(0x7fffffff);
  test_assert(has(loadWithout(withBody(lies.take())).issues, "KITS:"));
  BytesWriter typesLie;
  typesLie.u32(1);
  typesLie.str("acme");
  typesLie.u32(1);
  typesLie.u32(0x7fffffff);
  test_assert(has(loadWithout(withBody(typesLie.take())).issues, "KITS:"));
  /* Bytes after the body. */
  Bytes extra = body;
  extra.append(0);
  test_assert(has(loadWithout(withBody(extra)).issues, "KITS:"));
  /* And a valid body by hand: noted. */
  test_assert(loadWithout(withBody(kitsBody({{"acme", 7, 0, "test.Fld"}}))).noted);
}

void test_messages()
{
  const Bytes file = savedWithKit();
  /* The kit at another version: the message says which is loaded. */
  KitWorld w(true, 1);
  LoadReport report;
  test_assert(w.load(file, &report).ok());
  const Status why = withKit(w.lib, FileTypeKind::Block, "test.Fld",
                             Status::error(StatusCode::Unsupported, "it needs a newer build"));
  test_assert(has(why.message(), "from the kit 'acme', version 3, of which version 1 is loaded"));
  test_assert(why.code() == StatusCode::Unsupported);
  test_assert(withKit(w.lib, FileTypeKind::Block, "test.Fld", Status()).ok());
  test_assert(strcmp(withKit(w.lib, FileTypeKind::Block, "test.Other",
                             Status::error(StatusCode::NotFound, "x"))
                         .message(),
                     "x") == 0);
  /* An attachment type a file names. */
  FileKits kits;
  kits.note(FileTypeKind::Attachment, "acme.Tag", "acme", 2);
  kits.note(FileTypeKind::Attachment, "acme.Tag", "acme", 1); /* an older file: kept at 2 */
  test_assert(kits.find(FileTypeKind::Attachment, "acme.Tag")->version == 2);
  test_assert(!kits.find(FileTypeKind::Block, "acme.Tag"));
  kits.note(FileTypeKind::Attachment, "acme.Tag", "other", 1); /* another kit: replaced */
  test_assert(kits.find(FileTypeKind::Attachment, "acme.Tag")->kit.c_str() == std::string_view("other"));
}

/* Saved again by a library that loaded the file without the kit: KITS again. */
void test_kept_through_a_save()
{
  KitWorld w(false);
  LoadReport report;
  test_assert(w.load(savedWithKit(), &report).ok());
  FileBuilder again = split(w.save());
  FileBuilder::Chunk *k = chunkOf(again, kTagKits);
  test_assert(k != nullptr);
  BytesReader in(view(k->bytes));
  Budget budget{1 << 20};
  Vector<ParsedKitType> kits;
  test_assert(readKits(in, budget, kits).ok() && kits.size() == 1 && kits[0].version == kAcmeVersion);
  /* A budget too small for the entries. */
  BytesReader in2(view(k->bytes));
  Budget tiny{8};
  Vector<ParsedKitType> none;
  test_assert(readKits(in2, tiny, none).code() == StatusCode::OutOfRange);
}

} // namespace

int main()
{
  test_written();
  test_reader_without_kits();
  test_damaged();
  test_messages();
  test_kept_through_a_save();
  return test_end();
}
