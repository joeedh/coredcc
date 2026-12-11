/* The KITS chunk (lib/io/kits.h; plan A5 §4.3, stage F4): written when a saved type comes
 * from a kit other than core, not critical, read into Library::fileKits, and a damaged one
 * an issue that the load survives. */
#include "coredcc/lib/io/kits.h"
#include "coredcc/lib/io/load.h"
#include "coredcc/lib/io/pack.h"

#include "kit_fields_fixture.h"

#include <cstring>

test_init;

using namespace fields_test;
using namespace coredcc::detail::libio;

namespace {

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


/* test.Doc registered by core, test.Note (an attachment) and test.Thing by the host with no
 * kit, test.Fld not at all. */
struct CoreWorld : IoWorld {
  CoreWorld() : IoWorld(Knows{.doc = false})
  {
    KitScope scope(rt, rt.kits().core());
    registerDoc(rt, docs, 3);
  }
};

Bytes savedByCore()
{
  CoreWorld w;
  const BlockHandle a = w.doc(1, "a");
  w.root(a);
  w.note(a, 4, BlockId());
  return w.save();
}

/* `file` with a KITS chunk of `body` in place of its own, or added. */
Bytes withKits(const Bytes &file, Bytes body, uint32_t flags = 0, uint64_t raw = UINT64_MAX)
{
  FileBuilder f = split(file);
  FileBuilder::Chunk *k = chunkOf(f, kTagKits);
  if (!k) {
    f.chunks.push_back(FileBuilder::Chunk{});
    k = &f.chunks.back();
    k->tag = kTagKits;
  }
  k->flags = flags;
  k->raw = raw == UINT64_MAX ? uint64_t(body.size()) : raw;
  k->bytes = std::move(body);
  return f.build();
}

Bytes evilKits()
{
  BytesWriter w;
  w.u32(1);
  w.str("evil");
  w.u32(9);
  w.u32(3);
  w.u8(0);
  w.str("test.Doc"); /* core's */
  w.u8(0);
  w.str("test.Fld"); /* nobody's here */
  w.u8(1);
  w.str("test.Note"); /* the host's */
  return w.take();
}

/* A file can't say which kit a type comes from when the Runtime registers it, by core, by
 * a host with no kit, or by a kit: only for a type it doesn't have. */
void test_registered_types_keep_their_kit()
{
  const Bytes plain = savedByCore();
  FileBuilder plainSplit = split(plain);
  test_assert(!chunkOf(plainSplit, kTagKits));
  const Bytes evil = withKits(plain, evilKits());
  CoreWorld w;
  LoadReport report;
  test_assert(w.load(evil, &report).ok());
  /* What the file said is kept, but used only for test.Fld. */
  test_assert(w.lib.fileKits().find(FileTypeKind::Block, "test.Doc"));
  test_assert(!fileKitOf(w.lib, FileTypeKind::Block, "test.Doc"));
  test_assert(!fileKitOf(w.lib, FileTypeKind::Attachment, "test.Note"));
  test_assert(fileKitOf(w.lib, FileTypeKind::Block, "test.Fld"));
  KitNeed need;
  test_assert(!kitOfType(w.lib, FileTypeKind::Block, "test.Doc", need));
  test_assert(!kitOfType(w.lib, FileTypeKind::Attachment, "test.Note", need));
  test_assert(kitOfType(w.lib, FileTypeKind::Block, "test.Fld", need) && std::string_view(need.kit.c_str()) == "evil");
  const Status why = Status::error(StatusCode::NotFound, "x");
  test_assert(strcmp(withKit(w.lib, FileTypeKind::Block, "test.Doc", why).message(), "x") == 0);
  test_assert(strcmp(withKit(w.lib, FileTypeKind::Attachment, "test.Note", why).message(), "x") == 0);
  test_assert(has(withKit(w.lib, FileTypeKind::Block, "test.Fld", why).message(), "'evil'"));
  /* Saved again: no KITS, the same bytes as the file without it saved again. */
  CoreWorld v;
  test_assert(v.load(plain).ok());
  const Bytes again = w.save();
  FileBuilder againSplit = split(again);
  test_assert(!chunkOf(againSplit, kTagKits));
  test_assert(sameBytes(again, v.save()));
  /* A type a kit registers: that kit, whatever the file says. */
  KitWorld k;
  test_assert(k.load(withKits(plain, evilKits())).ok());
  test_assert(kitOfType(k.lib, FileTypeKind::Block, "test.Fld", need) && std::string_view(need.kit.c_str()) == "acme" &&
              need.version == kAcmeVersion);
  test_assert(!fileKitOf(k.lib, FileTypeKind::Block, "test.Fld"));
}

/* A type under two kits in one file: an issue, and the first kit kept. */
void test_type_under_two_kits()
{
  const Loaded l = loadWithout(withKits(
      savedWithKit(), kitsBody({{"acme", 3, 0, "test.Fld"}, {"zeta", 5, 0, "test.Fld"}})));
  test_assert(l.ok && l.noted && has(l.issues, "'test.Fld' is under two kits; the first, 'acme'"));
  KitWorld w(false);
  test_assert(w.load(withKits(savedWithKit(),
                              kitsBody({{"acme", 3, 0, "test.Fld"}, {"zeta", 5, 0, "test.Fld"}})))
                  .ok());
  test_assert(w.lib.fileKits().find(FileTypeKind::Block, "test.Fld")->kit.c_str() == std::string_view("acme"));
}

/* A reused library: an earlier file's kits don't stay. */
void test_cleared_on_load()
{
  KitWorld w(false);
  test_assert(w.load(savedWithKit()).ok());
  test_assert(w.lib.fileKits().size() == 1);
  Vector<BlockHandle> all;
  w.lib.forEach([&](BlockHandle h, const Datablock &) { all.append(h); });
  for (BlockHandle h : all) {
    test_assert(w.lib.markDeleted(h).ok());
  }
  test_assert(w.lib.destroyFromHistory(std::span<const BlockHandle>(all.data(), all.size())).ok());
  test_assert(w.lib.size() == 0);
  test_assert(w.load(savedByCore()).ok());
  test_assert(w.lib.fileKits().size() == 0);
  test_assert(!fileKitOf(w.lib, FileTypeKind::Block, "test.Fld"));
}

/* A KITS chunk big enough to be compressed, with test.Fld among its types. */
Bytes bigKits()
{
  BytesWriter w;
  w.u32(1);
  w.str("acme");
  w.u32(kAcmeVersion);
  w.u32(81);
  for (int i = 0; i < 80; i++) {
    char name[32];
    snprintf(name, sizeof(name), "acme.Type%02d", i);
    w.u8(0);
    w.str(name);
  }
  w.u8(0);
  w.str("test.Fld");
  return w.take();
}

/* Damage to a compressed KITS, in its chunk header or its body, is an issue: the file
 * loads. */
void test_damaged_compressed()
{
  const Bytes file = savedWithKit();
  const Bytes body = bigKits();
  test_assert(size_t(body.size()) >= kCompressFrom);
  const Stored packed = pack(view(body));
  test_assert(packed.lz4);
  const auto load = [&](const Bytes &bytes, uint64_t raw) {
    return loadWithout(withKits(file, bytes, kChunkLz4, raw));
  };
  test_assert(load(packed.bytes, packed.raw).noted);
  /* The size it says, each bit flipped: the high ones past any limit. */
  for (int bit = 0; bit < 64; bit++) {
    const Loaded l = load(packed.bytes, packed.raw ^ (uint64_t(1) << bit));
    test_assert(l.ok && has(l.issues, "loads without saying which kits"));
  }
  test_assert(load(packed.bytes, 0).ok);
  /* The body truncated, and each bit of it flipped. */
  for (int n = 0; n < int(packed.bytes.size()); n++) {
    Bytes cut;
    for (int i = 0; i < n; i++) {
      cut.append(packed.bytes[i]);
    }
    test_assert(load(cut, packed.raw).ok);
  }
  for (int i = 0; i < int(packed.bytes.size()); i++) {
    for (int bit = 0; bit < 8; bit++) {
      Bytes b = packed.bytes;
      b[i] ^= uint8_t(1 << bit);
      test_assert(load(b, packed.raw).ok);
    }
  }
}

} // namespace

int main()
{
  test_written();
  test_reader_without_kits();
  test_damaged();
  test_messages();
  test_kept_through_a_save();
  test_registered_types_keep_their_kit();
  test_type_under_two_kits();
  test_cleared_on_load();
  test_damaged_compressed();
  return test_end();
}
