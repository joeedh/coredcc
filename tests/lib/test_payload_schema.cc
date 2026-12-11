/* Payloads with a schema in files and in every carrier of a payload (plan A5, stage F1):
 * format version 2, SCHM, the kFieldSchemas field, placeholders, opaque attachments,
 * duplicates and adopted blocks. Damaged files are in test_payload_schema_hostile.cc. */
#include "schema_files.h"

#include "coredcc/lib/duplicate.h"

test_init;

using namespace schema_test;

namespace {

const std::vector<uint32_t> kThreeChunks = {kTagName, kTagBlocks, kTagData};
const std::vector<uint32_t> kFourChunks = {kTagName, kTagSchemas, kTagBlocks, kTagData};

BlockHandle copyOf(World &w, BlockHandle h)
{
  const BlockHandle from[] = {h};
  Result<IdMap> ids = duplicateBlocks(w.lib, from);
  test_assert(ids.ok() && ids->size() == 1);
  return ids.ok() ? w.lib.find(ids->find(w.lib.get(h)->id())) : BlockHandle();
}

/* Blocks 1 to 4; schemas A, B, C, shared by blocks and attachments. */
struct Sample {
  SchemaPtr a = schemaOf("A"), b = schemaOf("B", 2), c = schemaOf("C", 3);
};

void makeSample(World &w, const Sample &s, bool reversed = false)
{
  const auto one = [&]() {
    const BlockHandle h = w.rec(1, "one", s.a, 1);
    w.tag(h, s.c, 10);
  };
  const auto rest = [&]() {
    w.rec(2, "two", s.a, 2);
    w.tag(w.rec(3, "three", s.b, 3), s.a, 30);
    /* Another object with A's bytes. */
    w.tag(w.rec(4, "four", nullptr, 4), schemaOf("A"), 40);
  };
  if (reversed) {
    rest();
    one();
  } else {
    one();
    rest();
  }
  test_assert(w.lib.writeRef(w.at(2), w.data(w.at(2)).link, cid(1)).ok());
}

} // namespace

static void test_without_schemas()
{
  World w;
  w.tag(w.rec(1, "a", nullptr, 5), nullptr, 3);
  w.rec(2, "b", nullptr, 6);
  const Bytes f = w.save();
  const Header h = header(f);
  test_assert(h.version == 2 && h.minReader == 1 && h.tags == kThreeChunks);
  /* What this build reads as version 1, strictly, takes it whole. */
  World v;
  test_assert(v.load(withVersion(f, 1)).issues.total == 0);
  test_assert(!v.data(v.at(1)).schema && !v.tagOf(v.at(1))->schema);
  test_assert(sameBytes(v.save(), f));
}

static void test_round_trip()
{
  const Sample s;
  World w;
  makeSample(w, s);
  SaveReport report;
  const Bytes f = w.save(&report);
  const Header h = header(f);
  test_assert(h.version == 2 && h.minReader == 2 && h.tags == kFourChunks);
  /* Each once, in the order of first use: block 1, its attachment, block 3. */
  const std::vector<Bytes> table = schemasIn(f);
  test_assert(table.size() == 3 && isSchema(table[0], s.a) && isSchema(table[1], s.c) &&
              isSchema(table[2], s.b));

  World v;
  LoadOptions tight;
  tight.limits.maxBytes = report.loadBytes;
  test_assert(v.load(f, tight).issues.total == 0);
  const SchemaPtr &a = v.data(v.at(1)).schema;
  test_assert(sameSchema(a, s.a) && sameSchema(v.tagOf(v.at(1))->schema, s.c));
  test_assert(sameSchema(v.data(v.at(3)).schema, s.b) && !v.data(v.at(4)).schema);
  /* Two payloads of one type, two schemas; and one object for A's payloads. */
  test_assert(!sameSchema(v.data(v.at(1)).schema, v.data(v.at(3)).schema));
  test_assert(v.data(v.at(2)).schema == a && v.tagOf(v.at(3))->schema == a &&
              v.tagOf(v.at(4))->schema == a);
  test_assert(v.data(v.at(2)).link.target == cid(1) && v.tagOf(v.at(4))->n == 40);
  for (uint64_t n = 1; n <= 4; n++) {
    test_assert(v.lib.get(v.at(n))->fileExtension().empty());
  }
  test_assert(sameBytes(v.save(), f));

  /* Equal libraries, made in another order with other schema objects. */
  const Sample t;
  World x;
  makeSample(x, t, true);
  test_assert(sameBytes(x.save(), f));
}

static void test_placeholders_and_opaque()
{
  const Sample s;
  World w;
  makeSample(w, s);
  const Bytes f = w.save();

  World p(false, false);
  const LoadReport report = p.load(f);
  test_assert(report.missingType == 4);
  test_assert(sameSchema(p.lib.get(p.at(1))->placeholderData().schema, s.a));
  test_assert(sameSchema(p.lib.get(p.at(3))->placeholderData().schema, s.b));
  test_assert(!p.lib.get(p.at(4))->placeholderData().schema);
  test_assert(p.lib.get(p.at(2))->placeholderData().schema ==
              p.lib.get(p.at(1))->placeholderData().schema);
  test_assert(sameSchema(p.opaque(p.at(1))->payload.schema, s.c));
  test_assert(sameSchema(p.opaque(p.at(4))->payload.schema, s.a));
  /* Written again as they were read. */
  test_assert(sameBytes(p.save(), f));

  /* Copies of a placeholder and its opaque attachment keep them. */
  const BlockHandle copy = copyOf(p, p.at(1));
  test_assert(p.lib.get(copy)->placeholderData().schema ==
              p.lib.get(p.at(1))->placeholderData().schema);
  test_assert(p.opaque(copy)->payload.schema == p.opaque(p.at(1))->payload.schema);
  test_assert(p.lib.get(copy)->fileExtension().empty());

  /* The types come: the placeholders are read with their schemas. */
  registerRec(p.rt);
  registerRecTag(p.rt);
  Result<LoadReport> filled = detail::resolvePlaceholders(p.lib);
  test_assert(filled.ok() && filled->missingType == 0);
  test_assert(sameSchema(p.data(p.at(1)).schema, s.a) &&
              sameSchema(p.tagOf(p.at(1))->schema, s.c));
  test_assert(sameSchema(p.data(copy).schema, s.a) &&
              sameSchema(p.tagOf(copy)->schema, s.c));
  test_assert(sameSchema(p.tagOf(p.at(4))->schema, s.a) && p.data(p.at(1)).value == 1);
  p.lib.setFlag(copy, BlockFlags::Root, false);
  test_assert(*p.lib.collect() == 1 && sameBytes(p.save(), f));
}

static void test_duplicate()
{
  const Sample s;
  World w;
  makeSample(w, s);
  World v;
  v.load(w.save());
  /* No duplicate of its own: the payload is written and read. */
  const BlockHandle copy = copyOf(v, v.at(1));
  test_assert(v.data(copy).schema == v.data(v.at(1)).schema);
  test_assert(v.tagOf(copy)->schema == v.tagOf(v.at(1))->schema);
  test_assert(v.lib.get(copy)->fileExtension().empty());
}

/* A record with a field no build knows beside kFieldSchemas, and a record without a
 * payload whose attachment has a schema: what a load keeps of them, and what a duplicate
 * and an adopt carry. */
static void test_extension()
{
  const SchemaPtr a = schemaOf("A");
  SchemaFile f;
  f.schemas = {bytesOfSchema(a)};
  RawRecord one = f.record(1, 1);
  one.attachments = SchemaFile::tags(2);
  one.extension = unknownField() + field(kFieldSchemas, {1, 1});
  RawRecord missing = f.record(2, 0);
  missing.as = 1;
  missing.rows.clear();
  missing.attachments = SchemaFile::tags(3);
  missing.extension = unknownField() + field(kFieldSchemas, {0, 1});
  f.records = {one, missing};
  f.blobs = {recBytes(5), recBytes(6), recBytes(7)};
  const Bytes bytes = f.build();

  for (bool tagKnown : {true, false}) {
    World v(true, tagKnown);
    test_assert(v.load(bytes).issues.total == (tagKnown ? 0 : 2));
    const BlockHandle h = v.at(1), m = v.at(2);
    const auto tagSchema = [&](BlockHandle b) {
      return tagKnown ? v.tagOf(b)->schema : v.opaque(b)->payload.schema;
    };
    test_assert(v.data(h).schema && sameSchema(v.data(h).schema, a));
    test_assert(tagSchema(h) == v.data(h).schema && v.data(h).value == 5);
    test_assert(isUnknownField(v.lib.get(h)->fileExtension()));
    test_assert(v.lib.get(m)->state() == BlockState::Placeholder &&
                v.lib.get(m)->placeholderReason() == PlaceholderReason::MissingBlock);
    test_assert(tagSchema(m) == v.data(h).schema);
    test_assert(isUnknownField(v.lib.get(m)->fileExtension()));

    /* A duplicate copies the kept field, and only that. */
    const BlockHandle copy = copyOf(v, h);
    test_assert(isUnknownField(v.lib.get(copy)->fileExtension()));
    test_assert(v.data(copy).schema == v.data(h).schema);
    test_assert(tagSchema(copy) == v.data(h).schema);

    /* An adopt: the record isn't refused for a critical field, and keeps the rest. */
    Rec *r = litestl::alloc::New<Rec>("Rec");
    test_assert(v.lib.createWithId(kRec, cid(2), "adopted", r).ok());
    test_assert(v.lib.get(m)->state() == BlockState::Live);
    test_assert(isUnknownField(v.lib.get(m)->fileExtension()));
    test_assert(tagSchema(m) == v.data(h).schema);
    v.lib.setFlag(copy, BlockFlags::Root, false);
    test_assert(*v.lib.collect() == 1);

    /* Saved: the field is written anew beside the kept one. */
    const Bytes saved = v.save();
    test_assert(header(saved).minReader == 2 && schemasIn(saved).size() == 1);
    World again(true, tagKnown);
    again.load(saved);
    test_assert(isUnknownField(again.lib.get(again.at(1))->fileExtension()));
    test_assert(sameSchema(again.data(again.at(1)).schema, a));
    test_assert(sameSchema(again.data(again.at(2)).schema, nullptr));
    test_assert(sameBytes(again.save(), saved));
  }
}

/* A schema that no payload names loads, and isn't written again. */
static void test_unused_schema()
{
  const SchemaPtr a = schemaOf("A"), b = schemaOf("B");
  SchemaFile f;
  f.schemas = {bytesOfSchema(a), bytesOfSchema(b)};
  RawRecord one = f.record(1, 1);
  one.extension = field(kFieldSchemas, {2});
  f.records = {one};
  f.blobs = {recBytes(1)};
  World v;
  test_assert(v.load(f.build()).issues.total == 0);
  test_assert(sameSchema(v.data(v.at(1)).schema, b));
  const std::vector<Bytes> table = schemasIn(v.save());
  test_assert(table.size() == 1 && isSchema(table[0], b));

  /* None is named: no SCHM, and a version 1 reader may read what is saved. */
  f.records[0].extension.clear();
  World none;
  test_assert(none.load(f.build()).issues.total == 0 && !none.data(none.at(1)).schema);
  const Bytes saved = none.save();
  test_assert(header(saved).minReader == 1 && header(saved).tags == kThreeChunks);
}

int main()
{
  test_without_schemas();
  test_round_trip();
  test_placeholders_and_opaque();
  test_duplicate();
  test_extension();
  test_unused_schema();
  return test_end();
}
