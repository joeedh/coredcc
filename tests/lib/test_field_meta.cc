/* A field's meta is its def as data (plan A5, stage F4): two layouts whose defs differ only
 * in a part that isn't the type have different schemas, a load reads across them through
 * matchFields with sameMeta false and the values unchanged, and FieldLayout::make refuses
 * a def nested too deep or whose data is too large for a meta. */
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/field_map.h"
#include "coredcc/lib/payload_access.h"
#include "coredcc/lib/read_fields.h"
#include "coredcc/props/def_data.h"

#include "litestl/io/record_value.h"

#include "fields_fixture.h"

#include <cstring>
#include <string>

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

Vector<PropertyDef> relabeled()
{
  Vector<PropertyDef> d = everyKind();
  d[2].uiName("Size In Metres").description("changed");
  d[10].item("D", 9); /* mode: a new item changes its enum type too */
  return d;
}

void test_meta_is_the_def()
{
  FldWorld w;
  const FieldLayout &l = w.fld.layout;
  const io::RecordType &type = l.schema()->type();
  for (int i = 0; i < l.size(); i++) {
    const std::span<const uint8_t> meta = type.field(i).meta();
    test_assert(!meta.empty());
    Result<PropValue> v = defValueFromBytes(meta, w.rt, nullptr);
    test_assert(v.ok());
    Result<PropValue> want = defToValue(l.def(i), w.rt, nullptr);
    test_assert(want.ok() && *v == *want);
  }
}

void test_other_meta_reads_the_same()
{
  FldWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b");
  const BlockHandle h = w.make("h");
  w.set(h, "size", PropValue::ofFloat(2.5));
  w.set(h, "count", PropValue::ofInt(7));
  w.set(h, "mode", PropValue::ofEnum(5));
  w.set(h, "links", list({pointerTo(w.id(a)), pointerTo(w.id(b))}));
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok());

  /* The same types, other meta: the schemas differ, so the fast path isn't taken. */
  const FieldLayout other = layoutOf(w.rt, relabeled());
  test_assert(!sameSchema(p->schema, other.schema()));
  Vector<io::FieldMatch> m;
  m.resize(size_t(p->schema->type().fieldCount()));
  test_assert(io::matchFields(p->schema->type(), other.schema()->type(), {}, {m.data(), size_t(m.size())}));
  test_assert(m[2].field == 2 && m[2].sameType && !m[2].sameMeta); /* size: meta only */
  test_assert(m[1].field == 1 && m[1].sameType && m[1].sameMeta);  /* count: unchanged */
  test_assert(m[10].field == 10 && !m[10].sameType);               /* mode: a new item */
  Vector<detail::FieldPlan> plans;
  test_assert(detail::planFields(*p->schema, other, plans));
  test_assert(plans[2].def == 2 && plans[2].sameType && plans[1].sameType && !plans[10].sameType);

  /* Read through the other layout: every value as written. */
  w.fld.layout = layoutOf(w.rt, relabeled());
  Result<BlockHandle> back = w.lib.create(kFld, "back", nullptr);
  test_assert(back.ok() && readPayload(w.lib, *back, *p).ok());
  test_assert(w.get(*back, "size") == PropValue::ofFloat(2.5));
  test_assert(w.get(*back, "count") == PropValue::ofInt(7));
  test_assert(w.get(*back, "mode") == PropValue::ofEnum(5));
  test_assert(w.get(*back, "links") == list({pointerTo(w.id(a)), pointerTo(w.id(b))}));
  test_assert(w.f(*back).unread.size() == 0);
  /* And written again, with the new layout's meta. */
  Result<BlockPayload> again = writePayload(w.lib, *back);
  test_assert(again.ok() && sameSchema(again->schema, w.fld.layout.schema()));
}

PropertyDef nestedDef(int levels)
{
  PropertyDef d = PropertyDef::intProp("leaf");
  for (int i = 0; i < levels; i++) {
    d = PropertyDef::listProp("l" + std::to_string(i), std::move(d));
  }
  return d;
}

void test_refused()
{
  Runtime rt;
  {
    Vector<PropertyDef> d;
    d.append(nestedDef(kDefMaxNesting));
    test_assert(FieldLayout::make(rt, "t.Deep", std::move(d)).ok());
  }
  {
    Vector<PropertyDef> d;
    d.append(nestedDef(kDefMaxNesting + 1));
    Result<FieldLayout> l = FieldLayout::make(rt, "t.Deep", std::move(d));
    test_assert(!l.ok() && l.status().code() == StatusCode::InvalidArgument);
    test_assert(hasMsg(l.status(), "'l12'") && hasMsg(l.status(), "nests deeper"));
  }
  /* A def whose data passes 64 KiB: many items with long descriptions. */
  const auto bigEnum = [](int items) {
    PropertyDef e = PropertyDef::enumProp("big");
    for (int i = 0; i < items; i++) {
      e.item("K" + std::to_string(i), i, "", std::string(100, 'x'));
    }
    return e;
  };
  {
    Vector<PropertyDef> d;
    d.append(bigEnum(400)); /* about 50 KB */
    test_assert(FieldLayout::make(rt, "t.Big", std::move(d)).ok());
  }
  {
    Vector<PropertyDef> d;
    d.append(bigEnum(700));
    Result<FieldLayout> l = FieldLayout::make(rt, "t.Big", std::move(d));
    test_assert(!l.ok() && l.status().code() == StatusCode::InvalidArgument);
    test_assert(hasMsg(l.status(), "'big': its definition as data is") &&
                hasMsg(l.status(), "65536"));
  }
}

/* A def from a newer build's data: what this build doesn't know is written back. */
void test_newer_data_kept()
{
  Runtime rt;
  PropertyDef size = PropertyDef::floatProp("size").range(0, 10);
  Result<PropValue> v = defToValue(size, rt, nullptr);
  Vector<PropValue::Field> f;
  for (size_t i = 0; i < v->structSize(); i++) {
    f.append({v->structName(i), v->structValue(i)});
  }
  f.append({ls("laterPart"), PropValue::ofInt(3)});
  const PropValue newer = PropValue::ofStruct(std::move(f));
  bool ignored = false;
  Result<PropertyDef> d = defFromValue(newer, rt, nullptr, &ignored);
  test_assert(d.ok() && ignored);
  Vector<PropertyDef> defs;
  defs.append(*d);
  const PropValue data[] = {newer};
  Result<FieldLayout> l = FieldLayout::make(rt, "t.Newer", std::move(defs), data);
  test_assert(l.ok());
  Result<PropValue> meta = defValueFromBytes(l->schema()->type().field(0).meta(), rt, nullptr);
  test_assert(meta.ok() && *meta == newer);
  /* Without it, the def's own data, which lacks the part. */
  Vector<PropertyDef> plain;
  plain.append(*d);
  Result<FieldLayout> p = FieldLayout::make(rt, "t.Newer", std::move(plain));
  Result<PropValue> own = defValueFromBytes(p->schema()->type().field(0).meta(), rt, nullptr);
  test_assert(own.ok() && !own->field("laterPart"));
}


/* make's `data` must be def data of the def's kind and name. */
void test_data_checked()
{
  Runtime rt;
  const auto make = [&](const PropValue &data) {
    Vector<PropertyDef> defs;
    defs.append(PropertyDef::floatProp("size"));
    const PropValue one[] = {data};
    return FieldLayout::make(rt, "t.Data", std::move(defs), one);
  };
  test_assert(make(*defToValue(PropertyDef::floatProp("size").range(0, 3), rt, nullptr)).ok());
  Result<FieldLayout> kind = make(*defToValue(PropertyDef::intProp("size"), rt, nullptr));
  test_assert(!kind.ok() && kind.status().code() == StatusCode::InvalidArgument &&
              hasMsg(kind.status(), "FieldLayout: 'size': its data is the definition of Int 'size'"));
  Result<FieldLayout> name = make(*defToValue(PropertyDef::floatProp("width"), rt, nullptr));
  test_assert(!name.ok() && hasMsg(name.status(), "'size': its data is the definition of Float 'width'"));
  Result<FieldLayout> junk = make(PropValue::ofInt(3));
  test_assert(!junk.ok() && hasMsg(junk.status(), "'size': its data isn't a definition"));
}

/* make's `names`: a target the Runtime doesn't know, but the table does, is written by its
 * name, in the field's meta and in its pointer's `type` meta, and reads back by name. */
void test_names_source()
{
  const StructId mesh = StructId::of("acme.Mesh");
  const auto defs = [&] {
    Vector<PropertyDef> d;
    d.append(PropertyDef::pointerProp("to", mesh));
    d.append(PropertyDef::listProp(
        "all", PropertyDef::pointerProp("item", mesh).access(PropAccess::Optional)));
    return d;
  };
  Runtime rt;
  NameTable names;
  test_assert(names.add(IdDomain::Struct, "acme.Mesh"));
  Result<FieldLayout> byTable = FieldLayout::make(rt, "t.P", defs(), {}, &names);
  Result<FieldLayout> byId = FieldLayout::make(rt, "t.P", defs());
  Runtime knows;
  test_assert(knows.registerId<IdDomain::Struct>("acme.Mesh").ok());
  Result<FieldLayout> byRuntime = FieldLayout::make(knows, "t.P", defs());
  for (const Result<FieldLayout> *l : {&byTable, &byId, &byRuntime}) {
    if (!l->ok()) {
      fprintf(stderr, "make: %s\n", l->status().message());
    }
  }
  test_assert(byTable.ok() && byId.ok() && byRuntime.ok());
  if (!byTable.ok() || !byId.ok() || !byRuntime.ok()) {
    return;
  }
  /* The table's layout is the one a Runtime that knows the name makes. */
  test_assert(sameSchema(byTable->schema(), byRuntime->schema()));
  test_assert(!sameSchema(byTable->schema(), byId->schema()));
  /* sameType sees the pointer's `type` meta: by name and by id are two types. */
  test_assert(!io::sameType(byTable->schema()->type().field(0).type(),
                            byId->schema()->type().field(0).type()));
  /* Read back in a Runtime that knows it, by name; in one that doesn't, the name kept. */
  Vector<FieldDefInfo> read = fieldDefs(knows, *byTable->schema());
  test_assert(read.size() == 2 && read[0].def && read[0].def->target()->target == mesh);
  test_assert(read[1].def && read[1].why.ok());
  NameTable kept;
  Vector<FieldDefInfo> elsewhere = fieldDefs(rt, *byTable->schema(), &kept);
  test_assert(elsewhere[0].def && kept.nameOf(IdDomain::Struct, mesh.value));
  /* Without either, by id: no name to keep. */
  NameTable none;
  Vector<FieldDefInfo> raw = fieldDefs(rt, *byId->schema(), &none);
  test_assert(raw[0].def && raw[0].def->target()->target == mesh &&
              !none.nameOf(IdDomain::Struct, mesh.value));
}

} // namespace

int main()
{
  test_meta_is_the_def();
  test_other_meta_reads_the_same();
  test_refused();
  test_newer_data_kept();
  test_data_checked();
  test_names_source();
  return test_end();
}
