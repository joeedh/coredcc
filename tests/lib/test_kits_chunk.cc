/* The KITS chunk (lib/io/kits.h; plan A5 §4.3, stage F4): written when a saved type comes
 * from a kit other than core, not critical, read into Library::fileKits, and a damaged one
 * an issue that the load survives. */
#include "coredcc/lib/io/kits.h"
#include "coredcc/lib/io/load.h"
#include "coredcc/lib/io/pack.h"

#include "kit_fields_fixture.h"

#include <cstring>
#include <set>
#include <tuple>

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

/* KITS of sections given whole: the layout byte, the count, each kind and its body. */
Bytes kitsOf(std::initializer_list<std::pair<uint8_t, Bytes>> sections, uint8_t layout = kKitsLayout)
{
  BytesWriter w;
  w.u8(layout);
  w.u32(uint32_t(sections.size()));
  for (const auto &[kind, body] : sections) {
    w.u8(kind);
    w.blob(view(body));
  }
  return w.take();
}

/* KITS with a section per kind (ascending), each row a kit of one type, in the order given
 * within its kind. */
Bytes kitsBody(std::initializer_list<std::tuple<const char *, uint32_t, uint8_t, const char *>> rows)
{
  std::set<uint8_t> kinds;
  for (const auto &row : rows) {
    kinds.insert(std::get<2>(row));
  }
  BytesWriter w;
  w.u8(kKitsLayout);
  w.u32(uint32_t(kinds.size()));
  for (uint8_t kind : kinds) {
    w.u8(kind);
    const size_t s = w.beginSection();
    uint32_t n = 0;
    for (const auto &row : rows) {
      n += std::get<2>(row) == kind ? 1 : 0;
    }
    w.u32(n);
    for (const auto &[kit, version, k, type] : rows) {
      if (k == kind) {
        w.str(kit);
        w.u32(version);
        w.u32(1);
        w.str(type);
      }
    }
    w.endSection(s);
  }
  return w.take();
}

/* One kit's section: the kit, its version, and its types as given. */
Bytes kitSection(const char *kit, uint32_t version, std::initializer_list<const char *> types,
                 uint32_t count = UINT32_MAX)
{
  BytesWriter w;
  w.u32(1);
  w.str(kit);
  w.u32(version);
  w.u32(count == UINT32_MAX ? uint32_t(types.size()) : count);
  for (const char *t : types) {
    w.str(t);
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
  out.noted = w.lib.fileKits().find(PayloadKind::Block, "test.Fld") != nullptr;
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
  Vector<ParsedKitSection> kept;
  test_assert(readKits(in, budget, kits, kept).ok() && in.atEnd() && kept.size() == 0);
  test_assert(k->bytes[0] == kKitsLayout);
  test_assert(kits.size() == 1 && kits[0].kit == "acme" && kits[0].version == kAcmeVersion &&
              kits[0].kind == PayloadKind::Block && kits[0].type == "test.Fld");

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
      kitsOf({{0, kitSection("acme", 1, {"test.Fld"})}, {0, kitSection("b", 1, {"test.Doc"})}}),
      kitsOf({{1, kitSection("acme", 1, {"test.Note"})}, {0, kitSection("b", 1, {"test.Fld"})}}),
      kitsBody({{"acme", 1, 0, ""}}),
      kitsBody({{"b", 1, 0, "test.Fld"}, {"a", 1, 0, "test.Doc"}}),
      kitsBody({{"a", 1, 0, "test.Fld"}, {"a", 1, 0, "test.Doc"}}),
  };
  for (const Bytes &b : bad) {
    const Loaded l = loadWithout(withBody(b));
    test_assert(l.ok && !l.noted && has(l.issues, "KITS:"));
  }
  /* A type twice in one kit, and out of order. */
  test_assert(!loadWithout(withBody(kitsOf({{0, kitSection("acme", 1, {"test.Fld", "test.Fld"})}}))).noted);
  test_assert(!loadWithout(withBody(kitsOf({{0, kitSection("acme", 1, {"test.Fld", "test.Doc"})}}))).noted);
  /* Counts that lie: more sections, kits, or types, than the bytes hold. */
  BytesWriter lies;
  lies.u8(kKitsLayout);
  lies.u32(0x7fffffff);
  test_assert(has(loadWithout(withBody(lies.take())).issues, "KITS:"));
  test_assert(has(loadWithout(withBody(kitsOf({{0, kitSection("acme", 1, {"test.Fld"}, 0x7fffffff)}}))).issues,
                  "KITS:"));
  /* Bytes after a section's kits, inside its length. */
  Bytes trailing = kitSection("acme", 1, {"test.Fld"});
  trailing.append(0);
  test_assert(has(loadWithout(withBody(kitsOf({{0, trailing}}))).issues, "KITS:"));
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
  const Status why = annotateWithKit(w.lib, PayloadKind::Block, "test.Fld",
                             Status::error(StatusCode::Unsupported, "it needs a newer build"));
  test_assert(has(why.message(), "from the kit 'acme', version 3, of which version 1 is loaded"));
  test_assert(why.code() == StatusCode::Unsupported);
  test_assert(annotateWithKit(w.lib, PayloadKind::Block, "test.Fld", Status()).ok());
  test_assert(strcmp(annotateWithKit(w.lib, PayloadKind::Block, "test.Other",
                             Status::error(StatusCode::NotFound, "x"))
                         .message(),
                     "x") == 0);
  /* An attachment type a file names. */
  FileKits kits;
  kits.note(PayloadKind::Attachment, "acme.Tag", "acme", 2);
  kits.note(PayloadKind::Attachment, "acme.Tag", "acme", 1); /* an older file: kept at 2 */
  test_assert(kits.find(PayloadKind::Attachment, "acme.Tag")->version == 2);
  test_assert(!kits.find(PayloadKind::Block, "acme.Tag"));
  kits.note(PayloadKind::Attachment, "acme.Tag", "other", 1); /* another kit: replaced */
  test_assert(kits.find(PayloadKind::Attachment, "acme.Tag")->kit.c_str() == std::string_view("other"));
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
  Vector<ParsedKitSection> kept;
  test_assert(readKits(in, budget, kits, kept).ok() && kits.size() == 1 && kits[0].version == kAcmeVersion);
  /* A budget too small for the entries. */
  BytesReader in2(view(k->bytes));
  Budget tiny{8};
  Vector<ParsedKitType> none;
  test_assert(readKits(in2, tiny, none, kept).code() == StatusCode::OutOfRange);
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
  /* test.Doc is core's, test.Fld nobody's here, test.Note the host's. */
  return kitsOf({{0, kitSection("evil", 9, {"test.Doc", "test.Fld"})}, {1, kitSection("evil", 9, {"test.Note"})}});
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
  test_assert(w.lib.fileKits().find(PayloadKind::Block, "test.Doc"));
  test_assert(!fileKitOf(w.lib, PayloadKind::Block, "test.Doc"));
  test_assert(!fileKitOf(w.lib, PayloadKind::Attachment, "test.Note"));
  test_assert(fileKitOf(w.lib, PayloadKind::Block, "test.Fld"));
  KitNeed need;
  test_assert(!kitOfType(w.lib, PayloadKind::Block, "test.Doc", need));
  test_assert(!kitOfType(w.lib, PayloadKind::Attachment, "test.Note", need));
  test_assert(kitOfType(w.lib, PayloadKind::Block, "test.Fld", need) && std::string_view(need.kit.c_str()) == "evil");
  const Status why = Status::error(StatusCode::NotFound, "x");
  test_assert(strcmp(annotateWithKit(w.lib, PayloadKind::Block, "test.Doc", why).message(), "x") == 0);
  test_assert(strcmp(annotateWithKit(w.lib, PayloadKind::Attachment, "test.Note", why).message(), "x") == 0);
  test_assert(has(annotateWithKit(w.lib, PayloadKind::Block, "test.Fld", why).message(), "'evil'"));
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
  test_assert(kitOfType(k.lib, PayloadKind::Block, "test.Fld", need) && std::string_view(need.kit.c_str()) == "acme" &&
              need.version == kAcmeVersion);
  test_assert(!fileKitOf(k.lib, PayloadKind::Block, "test.Fld"));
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
  test_assert(w.lib.fileKits().find(PayloadKind::Block, "test.Fld")->kit.c_str() == std::string_view("acme"));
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
  test_assert(!fileKitOf(w.lib, PayloadKind::Block, "test.Fld"));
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
    w.str(name);
  }
  w.str("test.Fld");
  return kitsOf({{0, w.take()}});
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

/* A section of a kind this build doesn't know (a later build's node types, say) is kept
 * unread and written back unchanged, whether the kit is loaded or not; its bytes aren't
 * looked at, so any bytes inside it are fine. */
void test_later_kind_kept()
{
  const Bytes known = kitSection("acme", kAcmeVersion, {"test.Fld"});
  const Bytes later = {0xff, 0x00, 0x13, 0x37}; /* not a kit list: never read */
  const Bytes empty;
  const Bytes body = kitsOf({{0, known}, {7, later}, {200, empty}});
  const Bytes file = withKits(savedWithKit(), body);
  for (const bool withKit : {false, true}) {
    KitWorld w(withKit);
    LoadReport report;
    test_assert(w.load(file, &report).ok());
    test_assert(!has(issueText(report.issues), "KITS"));
    test_assert(w.lib.fileKits().keptSections().size() == 2);
    test_assert(w.lib.fileKits().keptSections()[0].kind == 7);
    if (!withKit) {
      test_assert(w.lib.fileKits().find(PayloadKind::Block, "test.Fld"));
    }
    FileBuilder again = split(w.save());
    FileBuilder::Chunk *k = chunkOf(again, kTagKits);
    test_assert(k && sameBytes(k->bytes, body)); /* byte for byte */
  }
  /* Only a later kind: kept and written back, though no type here names a kit. */
  const Bytes alone = kitsOf({{9, later}});
  CoreWorld c;
  test_assert(c.load(withKits(savedByCore(), alone)).ok());
  FileBuilder again = split(c.save());
  test_assert(chunkOf(again, kTagKits) && sameBytes(chunkOf(again, kTagKits)->bytes, alone));
  /* Reused for a load: an earlier file's sections go. */
  KitWorld w(false);
  test_assert(w.load(file).ok() && w.lib.fileKits().keptSections().size() == 2);
  w.lib.fileKits().clear();
  test_assert(w.lib.fileKits().keptSections().empty());
}

/* A section whose length passes the chunk, kinds twice, and the budget. */
void test_later_kind_damaged()
{
  const Bytes file = savedWithKit();
  BytesWriter over;
  over.u8(kKitsLayout);
  over.u32(1);
  over.u8(7);
  over.u32(100); /* the length */
  over.u8(1);
  Loaded l = loadWithout(withKits(file, over.take()));
  test_assert(l.ok && !l.noted && has(l.issues, "loads without saying which kits"));
  l = loadWithout(withKits(file, kitsOf({{7, Bytes{1}}, {7, Bytes{2}}})));
  test_assert(l.ok && has(l.issues, "KITS:"));
  /* Each kept section is charged. */
  const Bytes many = kitsOf({{5, Bytes{}}, {6, Bytes{}}, {7, Bytes{}}});
  BytesReader in(view(many));
  Budget tiny{kKitSectionCost * 2};
  Vector<ParsedKitType> kits;
  Vector<ParsedKitSection> kept;
  test_assert(readKits(in, tiny, kits, kept).code() == StatusCode::OutOfRange);
  BytesReader in2(view(many));
  Budget enough{kKitSectionCost * 3};
  kept.clear();
  test_assert(readKits(in2, enough, kits, kept).ok() && kept.size() == 3);
}

/* A known section damaged inside an intact frame drops that section only: the other known
 * one and the kept one stand. */
void test_one_section_damaged()
{
  const Bytes file = savedWithKit();
  const Bytes outOfOrder = kitSection("acme", 1, {"b.T", "a.T"});
  const Bytes later{1, 2, 3};
  for (const bool blockDamaged : {false, true}) {
    const Bytes good = kitSection("acme", kAcmeVersion, {"test.Fld"});
    const Bytes body = blockDamaged ? kitsOf({{0, outOfOrder}, {1, good}, {7, later}})
                                    : kitsOf({{0, good}, {1, outOfOrder}, {7, later}});
    KitWorld w(false);
    LoadReport report;
    test_assert(w.load(withKits(file, body), &report).ok());
    const std::string issues = issueText(report.issues);
    test_assert(has(issues, blockDamaged ? "the section of kind 0" : "the section of kind 1"));
    test_assert(!has(issues, "loads without saying which kits"));
    test_assert((w.lib.fileKits().find(PayloadKind::Block, "test.Fld") != nullptr) == !blockDamaged);
    test_assert((w.lib.fileKits().find(PayloadKind::Attachment, "test.Fld") != nullptr) == blockDamaged);
    test_assert(w.lib.fileKits().keptSections().size() == 1 &&
                sameBytes(w.lib.fileKits().keptSections()[0].bytes, later));
  }
}

/* A kept section of a kind already kept: the later file's replaces it, as a later file's
 * entry for a known type does. */
void test_kept_section_later_wins()
{
  FileKits k;
  const Bytes first{1}, second{2, 2};
  k.keepSection(7, view(first));
  k.keepSection(5, view(first));
  k.keepSection(7, view(second));
  test_assert(k.keptSections().size() == 2 && k.keptSections()[0].kind == 5 && k.keptSections()[1].kind == 7);
  test_assert(sameBytes(k.keptSections()[1].bytes, second));
  k.note(PayloadKind::Block, "a.T", "acme", 1);
  k.note(PayloadKind::Block, "a.T", "other", 1);
  test_assert(strcmp(k.find(PayloadKind::Block, "a.T")->kit.c_str(), "other") == 0);
}

/* KITS in the layout before sections (its first byte the kit count), or a later layout: an
 * issue, the load goes on, and a save doesn't write it back. */
void test_other_layouts()
{
  BytesWriter old;
  old.u32(1);
  old.str("acme");
  old.u32(kAcmeVersion);
  old.u32(1);
  old.u8(0);
  old.str("test.Fld");
  const Bytes oldBody = old.take();
  for (const Bytes &body : {oldBody, kitsOf({{0, kitSection("acme", 1, {"test.Fld"})}}, 1)}) {
    KitWorld w(false);
    LoadReport report;
    test_assert(w.load(withKits(savedWithKit(), body), &report).ok());
    test_assert(has(issueText(report.issues), "loads without saying which kits"));
    test_assert(w.lib.fileKits().size() == 0 && w.lib.fileKits().keptSections().empty());
    FileBuilder again = split(w.save());
    test_assert(!chunkOf(again, kTagKits));
  }
}

} // namespace
int main()
{
  test_written();
  test_one_section_damaged();
  test_kept_section_later_wins();
  test_reader_without_kits();
  test_damaged();
  test_messages();
  test_kept_through_a_save();
  test_registered_types_keep_their_kit();
  test_type_under_two_kits();
  test_cleared_on_load();
  test_damaged_compressed();
  test_later_kind_kept();
  test_later_kind_damaged();
  test_other_layouts();
  return test_end();
}
