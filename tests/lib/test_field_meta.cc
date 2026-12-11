/* A field's meta is its def as data (plan A5, stage F4): two layouts whose defs differ only
 * in a part that isn't the type have different schemas, a load reads across them through
 * matchFields with sameMeta false and the values unchanged, and FieldLayout::make refuses
 * a def nested too deep or whose data is too large for a meta. */
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/field_map.h"
#include "coredcc/lib/payload_access.h"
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

} // namespace

int main()
{
  test_meta_is_the_def();
  test_other_meta_reads_the_same();
  test_refused();
  test_newer_data_kept();
  return test_end();
}
