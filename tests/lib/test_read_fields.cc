/* A payload's fields read without the kit that wrote them (lib/read_fields.h; plan A5,
 * stage F4): a file saved with a kit loads without it, readFields and fieldDefs give the
 * fields, their values and defs, a save writes the payload back byte for byte, and
 * registering the kit then resolves the block. */
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/io/load.h"
#include "coredcc/lib/payload_access.h"
#include "coredcc/props/def_data.h"

#include "kit_fields_fixture.h"

#include <cstring>

test_init;

using namespace fields_test;
namespace io = litestl::io;

namespace {

bool hasMsg(const Status &s, const char *needle)
{
  if (strstr(s.message(), needle)) {
    return true;
  }
  fprintf(stderr, "message was: %s\n", s.message());
  return false;
}

bool samePayload(const BlockPayload &a, const BlockPayload &b)
{
  return a.version == b.version && a.bytes.size() == b.bytes.size() &&
         memcmp(a.bytes.data(), b.bytes.data(), size_t(a.bytes.size())) == 0 &&
         a.refs.size() == b.refs.size() && a.schema && b.schema &&
         sameSchema(a.schema, b.schema);
}

/* What readFields gives for `name`, or Undefined. */
PropValue member(const PropValue &fields, const char *name)
{
  std::optional<PropValue> v = fields.field(name);
  return v ? *v : PropValue();
}

/* A file saved with the kit, its Fld block's payload, and the values it holds. */
struct Saved {
  Bytes file;
  BlockPayload payload;
  std::vector<std::pair<std::string, PropValue>> values;
};

Saved saveWithKit()
{
  KitWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b");
  w.root(a);
  w.root(b);
  const BlockHandle h = fillEveryKind(w, a, b);
  Saved s;
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok());
  s.payload = std::move(p).value();
  for (const char *name : kEveryName) {
    s.values.emplace_back(name, w.get(h, name));
  }
  s.file = w.save();
  return s;
}

void test_loads_without_the_kit()
{
  const Saved s = saveWithKit();
  KitWorld w(false);
  LoadReport report;
  test_assert(w.load(s.file, &report).ok());
  const std::string issues = issueText(report.issues);
  test_assert(has(issues, "no block type 'test.Fld' is registered"));
  test_assert(has(issues, "from the kit 'acme', version 3, which isn't loaded"));
  const BlockHandle h = w.fldBlock();
  test_assert(h && w.lib.get(h)->state() == BlockState::Placeholder);
  const KitNeed *need = w.lib.fileKits().find(PayloadKind::Block, "test.Fld");
  test_assert(need && std::string_view(need->kit.c_str()) == "acme" && need->version == kAcmeVersion);
  KitNeed via;
  test_assert(kitOfType(w.lib, PayloadKind::Block, "test.Fld", via) && std::string_view(via.kit.c_str()) == "acme");
  /* Doc's types are coredcc's own: no kit. */
  test_assert(!kitOfType(w.lib, PayloadKind::Block, "test.Doc", via));
  test_assert(samePayload(w.lib.get(h)->placeholderData(), s.payload));

  /* fieldDefs: the writer's defs, from the schema's meta. */
  Result<Vector<FieldDefInfo>> defs = fieldDefs(w.lib, h);
  test_assert(defs.ok() && defs->size() == 19);
  const Vector<PropertyDef> every = everyKind();
  for (int i = 0; i < int(every.size()); i++) {
    const FieldDefInfo &d = (*defs)[i];
    test_assert(d.why.ok() && d.def && !d.ignored && !d.isLaterType);
    if (!d.def) {
      continue;
    }
    test_assert(d.name == every[i].apiName());
    if (every[i].isDynamic()) {
      test_assert(d.def->hasItemsAtRunTime() && !d.def->isDynamic());
    } else if (!d.def->sameAs(every[i])) {
      fprintf(stderr, "def '%s' differs\n", d.name.c_str());
      test_assert(false);
    }
  }

  /* readFields: what was written, field by field. */
  Result<FieldValues> read = readFields(w.lib, h);
  test_assert(read.ok());
  const PropValue *fields = read.ok() ? &read->fields : nullptr;
  if (!fields) {
    return;
  }
  test_assert(!fields->field("label")); /* never set */
  test_assert(int(read->typed.size()) == int(fields->structSize()));
  for (size_t i = 0; i < fields->structSize(); i++) {
    /* Each typed by its def, but the hook's item, which the static def lacks. */
    test_assert(read->typed[int(i)] == (std::string_view(fields->structName(i).c_str()) != "kind"));
  }
  for (const auto &[name, value] : s.values) {
    const PropValue got = member(*fields, name.c_str());
    if (name == "kind") {
      /* The hook's item, which the static def lacks: the key, as stored. */
      test_assert(got == PropValue::ofString("RUN"));
      continue;
    }
    if (!(got == value)) {
      fprintf(stderr, "'%s' differs (%s, %s)\n", name.c_str(), propValueTypeName(got.type()),
              propValueTypeName(value.type()));
      test_assert(false);
    }
  }

  /* BlockReader::fieldDefs: the same, from the reader. */
  BlockReader in(w.lib, w.lib.get(h)->placeholderData());
  Vector<FieldDefInfo> fromReader = in.fieldDefs();
  test_assert(fromReader.size() == 19 && fromReader[2].def &&
              fromReader[2].def->numeric()->hardMax == 10);

  /* Saved again without the kit: the payload byte for byte, and the kit still named. */
  const Bytes again = w.save();
  KitWorld w2(false);
  LoadReport r2;
  test_assert(w2.load(again, &r2).ok());
  const BlockHandle h2 = w2.fldBlock();
  test_assert(h2 && samePayload(w2.lib.get(h2)->placeholderData(), s.payload));
  test_assert(has(issueText(r2.issues), "from the kit 'acme', version 3"));

  /* The kit, registered: resolvePlaceholders gives the block, with every value. */
  w2.addKit();
  Result<LoadReport> resolved = detail::resolvePlaceholders(w2.lib);
  test_assert(resolved.ok());
  test_assert(w2.lib.get(h2)->state() == BlockState::Live);
  if (w2.lib.get(h2)->state() != BlockState::Live) {
    return;
  }
  for (const auto &[name, value] : s.values) {
    test_assert(w2.get(h2, name.c_str()) == value);
  }
  /* A live block reads the same through readFields. */
  Result<FieldValues> live = readFields(w2.lib, h2);
  test_assert(live.ok() && member(live->fields, "size") == PropValue::ofFloat(2.5));
}

void test_older_kit_named()
{
  const Saved s = saveWithKit();
  KitWorld w(true, 2);
  LoadReport report;
  test_assert(w.load(s.file, &report).ok());
  /* test.Fld's payload version is 2 in both, so the block reads; the kit's age is only
   * what KITS records. */
  test_assert(w.lib.get(w.fldBlock())->state() == BlockState::Live);
  const KitNeed *need = w.lib.fileKits().find(PayloadKind::Block, "test.Fld");
  test_assert(need && need->version == 3);
}

void test_refused()
{
  KitWorld w;
  /* A payload of named entries: no schema. */
  w.fld.write = Shape::Entries;
  const BlockHandle h = w.make("e");
  w.set(h, "count", PropValue::ofInt(3));
  Result<FieldValues> v = readFields(w.lib, h);
  test_assert(!v.ok() && v.status().code() == StatusCode::Unsupported);
  test_assert(fieldDefs(w.lib, h).status().code() == StatusCode::Unsupported);
  w.fld.write = Shape::Fields;
  /* A bare placeholder: nothing to read. */
  const BlockId missing{ClientId::of(kCoredccClient), LocalId{9, 9}};
  PlaceholderInfo bare;
  bare.reason = PlaceholderReason::MissingBlock;
  test_assert(w.lib.addPlaceholder(missing, std::move(bare)).ok());
  test_assert(readFields(w.lib, w.lib.find(missing)).status().code() == StatusCode::FailedPrecondition);
  test_assert(readFields(w.lib, BlockHandle()).status().code() == StatusCode::NotFound);
  /* An attachment the block doesn't have. */
  test_assert(readAttachmentFields(w.lib, h, "test.Nope").status().code() == StatusCode::NotFound);
}

/* A schema built by hand: fields without meta, with meta that isn't a def, with a def of
 * another name, and of a later type. */
void test_schema_by_hand()
{
  KitWorld w;
  const BlockHandle h = w.make("h");
  w.set(h, "count", PropValue::ofInt(42));
  w.set(h, "size", PropValue::ofFloat(1.5));
  /* A field of a type a later build writes (an entry of a tag this build doesn't know,
   * kept): no def, and no value. */
  BlockEntry later;
  later.name = ls("later");
  later.unknownTag = 0x33;
  for (int i : {1, 2, 3}) {
    later.raw.append(uint8_t(i));
  }
  unreadOf(w.f(h)).append(later);
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok());
  const io::RecordType &type = p->schema->type();
  Vector<uint8_t> label;
  test_assert(defToBytes(PropertyDef::stringProp("label"), w.rt, nullptr, label).ok());
  io::TypeBuilder b("test.Fld");
  for (int i = 0; i < type.fieldCount(); i++) {
    const io::Field f = type.field(i);
    const std::string name(f.name());
    std::span<const uint8_t> meta = f.meta();
    const uint8_t junk[3] = {0xde, 0xad, 0xbe};
    if (name == "on") {
      meta = {}; /* empty: no def */
    } else if (name == "count") {
      meta = junk; /* malformed */
    } else if (name == "size") {
      meta = std::span<const uint8_t>(label.data(), size_t(label.size())); /* another's */
    }
    b.field(f.name(), meta).type(f.type());
  }
  io::RecordType hand;
  test_assert(b.finish(hand));
  SchemaPtr schema = PayloadSchema::of(std::move(hand));
  test_assert(schema != nullptr);
  BlockPayload mine = *p;
  mine.schema = schema;
  Result<Vector<FieldDefInfo>> defs = payloadFieldDefs(w.lib, mine);
  test_assert(defs.ok());
  const auto named = [&](const char *name) -> const FieldDefInfo & {
    for (const FieldDefInfo &d : *defs) {
      if (std::string_view(d.name.c_str()) == name) {
        return d;
      }
    }
    test_assert(false);
    return (*defs)[0];
  };
  test_assert(named("on").why.code() == StatusCode::NotFound && !named("on").def);
  test_assert(named("count").why.code() == StatusCode::InvalidArgument && !named("count").def);
  test_assert(hasMsg(named("size").why, "another name"));
  test_assert(named("blob").def != nullptr);
  const FieldDefInfo &last = named("later");
  /* An entry kept whole is a named entry, not a later type. */
  test_assert(std::string_view(last.name.c_str()) == "later" && last.isNamedEntry &&
              !last.isLaterType && !last.def);
  test_assert(!named("blob").isNamedEntry && !named("blob").isLaterType);
  /* Values are still read, untyped where there is no def. */
  Result<FieldValues> v = readPayloadFields(w.lib, mine);
  test_assert(v.ok() && member(v->fields, "count") == PropValue::ofInt(42) &&
              member(v->fields, "size") == PropValue::ofFloat(1.5) && !v->fields.field("later"));
  test_assert(v.ok() && !v->typed[v->fields.fieldIndex("count")] &&
              !v->typed[v->fields.fieldIndex("size")]);
}

/* readFields joins fieldDefs by position: one entry per field, in order, a name stored
 * twice at each of its places, a field left out without a value. */
void test_joined_by_position()
{
  KitWorld w;
  const BlockHandle h = w.make("h");
  w.set(h, "count", PropValue::ofInt(42));
  BlockEntry earlier;
  earlier.name = ls("count");
  earlier.value = PropValue::ofString("seven"); /* a newer build's, kept: written first */
  unreadOf(w.f(h)).append(earlier);
  BlockEntry later;
  later.name = ls("later");
  later.unknownTag = 0x33;
  later.raw.append(1);
  unreadOf(w.f(h)).append(later);
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok() && p->schema);
  Result<Vector<FieldDefInfo>> defs = payloadFieldDefs(w.lib, *p);
  Result<FieldValues> v = readPayloadFields(w.lib, *p);
  test_assert(defs.ok() && v.ok() && v->byField.size() == defs->size());
  int counts = 0;
  for (int i = 0; i < int(defs->size()); i++) {
    const std::string_view name((*defs)[i].name.c_str());
    const FieldValues::Field &f = v->byField[i];
    if (name == "count") {
      test_assert(f.value == (counts == 0 ? PropValue::ofString("seven") : PropValue::ofInt(42)));
      test_assert(f.typed == (counts == 1)); /* an INT's def doesn't take "seven" */
      counts++;
    } else if (name == "later") {
      test_assert(f.value.isUndefined() && !f.typed && (*defs)[i].isNamedEntry);
    }
  }
  test_assert(counts == 2 && member(v->fields, "count") == PropValue::ofInt(42)); /* fields: the last */
}

} // namespace

int main()
{
  test_loads_without_the_kit();
  test_older_kit_named();
  test_refused();
  test_schema_by_hand();
  test_joined_by_position();
  return test_end();
}
