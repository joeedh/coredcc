/* A PropertyDef as data and back (props/def_data.h; plan A5, stage F4): every part of
 * every kind round-trips, and data from a file that isn't a def fails cleanly. */
#include "coredcc/base/name_table.h"
#include "coredcc/base/runtime.h"
#include "coredcc/props/def.h"
#include "coredcc/props/def_data.h"
#include "coredcc/props/value_io.h"

#include "litestl/tests/test_util.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <string>

test_init;

using namespace coredcc;
using litestl::util::Vector;

namespace {

bool hasMsg(const Status &s, const char *needle)
{
  if (strstr(s.message(), needle)) {
    return true;
  }
  fprintf(stderr, "message was: %s\n", s.message());
  return false;
}

/* defFromValue(defToValue(d)): the same def, and the same data again. */
std::unique_ptr<PropertyDef> roundTrip(const Runtime &rt, const PropertyDef &d, NameTable *names = nullptr)
{
  Result<PropValue> v = defToValue(d, rt, names);
  if (!v.ok()) {
    fprintf(stderr, "defToValue '%s': %s\n", d.apiName().c_str(), v.status().message());
    return nullptr;
  }
  Vector<uint8_t> bytes;
  test_assert(defToBytes(d, rt, names, bytes).ok());
  Result<PropValue> read = defValueFromBytes({bytes.data(), size_t(bytes.size())}, rt, names);
  test_assert(read.ok() && *read == *v);
  bool ignored = true;
  Result<PropertyDef> back = defFromValue(*v, rt, names, &ignored);
  if (!back.ok()) {
    fprintf(stderr, "defFromValue '%s': %s\n", d.apiName().c_str(), back.status().message());
    return nullptr;
  }
  test_assert(!ignored);
  Result<PropValue> again = defToValue(*back, rt, names);
  test_assert(again.ok() && *again == *v);
  return std::make_unique<PropertyDef>(std::move(*back));
}

bool same(const Runtime &rt, const PropertyDef &d)
{
  std::unique_ptr<PropertyDef> back = roundTrip(rt, d);
  if (!back) {
    return false;
  }
  if (!back->sameAs(d) || back->hasExplicitDefault() != d.hasExplicitDefault()) {
    fprintf(stderr, "'%s' came back different\n", d.apiName().c_str());
    return false;
  }
  return true;
}

constexpr double kInf = std::numeric_limits<double>::infinity();

void test_scalars()
{
  Runtime rt;
  test_assert(same(rt, PropertyDef::boolProp("on")));
  test_assert(same(rt, PropertyDef::boolProp("on").defaultValue(PropValue::ofBool(true))));
  test_assert(same(rt, PropertyDef::intProp("count")));
  test_assert(same(rt, PropertyDef::intProp("count")
                           .range(-5, 100)
                           .softRange(0, 10)
                           .step(2)
                           .precision(1)
                           .defaultValue(PropValue::ofInt(3))));
  test_assert(same(rt, PropertyDef::floatProp("size")
                           .range(0, kInf)
                           .softRange(0.5, 2)
                           .precision(0)
                           .unit(UnitFamily::Length, "mm")
                           .subtype(PropSubtype::Distance)));
  test_assert(same(rt, PropertyDef::floatProp("neg").range(-kInf, -0.0).defaultValue(PropValue::ofFloat(-1))));
  test_assert(same(rt, PropertyDef::floatProp("angle").unit(UnitFamily::Angle)));
  test_assert(same(rt, PropertyDef::stringProp("label").maxLength(64).defaultValue(PropValue::ofString("x"))));
  test_assert(same(rt, PropertyDef::stringProp("path").subtype(PropSubtype::FilePath)));
  test_assert(same(rt, PropertyDef::bytesProp("blob").maxSize(1 << 16).format("png")));
  test_assert(same(rt, PropertyDef::vecProp("at", 2)));
  test_assert(same(rt, PropertyDef::vecProp("pos", 3).range(-1, 1).subtype(PropSubtype::Xyz)));
  test_assert(same(rt, PropertyDef::vecProp("color", 4).subtype(PropSubtype::Color)));
  test_assert(same(rt, PropertyDef::quatProp("rot")));
  test_assert(same(rt, PropertyDef::mat4Prop("xform")));
}

void test_common_parts()
{
  Runtime rt;
  PropertyDef d = PropertyDef::floatProp("strength");
  d.uiName("Power")
      .description("How strong, \"really\"")
      .icon("bolt")
      .access(PropAccess::ReadOnly)
      .access(PropAccess::NoUndo)
      .access(PropAccess::SaveLastValue)
      .ui(PropUi{true, true, SliderStyle::Slider, true});
  test_assert(same(rt, d));
  /* fromContext: only a command input's, which defFromValue validates for. */
  PropertyDef input = PropertyDef::pointerProp("object", StructId()).fromContext("scene.active");
  Result<PropValue> iv = defToValue(input, rt);
  test_assert(iv.ok() && !defFromValue(*iv, rt).ok());
  Result<PropertyDef> ib = defFromValue(*iv, rt, nullptr, nullptr, DefUse::CommandInput);
  test_assert(ib.ok() && ib->sameAs(input));
  PropertyDef n = PropertyDef::floatProp("level");
  n.ui(PropUi{false, false, SliderStyle::Number, false});
  test_assert(same(rt, n));
  /* A UI name is written unless it is the API name, which is what a left-out one means. */
  Result<PropValue> v = defToValue(PropertyDef::intProp("edgeCount"), rt);
  test_assert(v.ok() && v->field("uiName") && *v->field("uiName") == PropValue::ofString("Edge Count"));
  test_assert(v->structSize() == 3); /* kind, name and uiName: nothing else differs */
  PropertyDef plain = PropertyDef::intProp("edgeCount");
  plain.uiName("edgeCount");
  v = defToValue(plain, rt);
  test_assert(v.ok() && v->structSize() == 2);
}

/* Def data's format constants and spellings, pinned by value: a part left out means these,
 * whatever the code's defaults are (props/def_data.h, docs/file-format.md). */
void test_format_constants()
{
  test_assert(defdata::kHardMin == -kInf && defdata::kHardMax == kInf);
  test_assert(defdata::kSoftMin == -kInf && defdata::kSoftMax == kInf && defdata::kStep == 0.0);
  test_assert(!std::signbit(defdata::kStep));
  test_assert(defdata::kIntPrecision == 0 && defdata::kPrecision == 3);
  test_assert(defdata::kMaxLength == 0 && defdata::kMinCount == 0);
  test_assert(defdata::kMaxCount == 16777216 && defdata::kMaxSize == 67108864);
  const char *kinds[] = {"BOOL", "INT", "FLOAT", "STRING", "ENUM", "FLAGS", "VEC2", "VEC3",
                         "VEC4", "MAT4", "QUAT", "POINTER", "COLLECTION", "LIST", "STRUCT_VALUE",
                         "BYTES"};
  for (int k = 0; k <= int(PropKind::Bytes); k++) {
    test_assert(strcmp(defdata::kindKey(PropKind(k)), kinds[k]) == 0);
  }
  const char *subtypes[] = {"NONE", "COLOR", "COLOR_GAMMA", "ANGLE", "DISTANCE", "FACTOR", "PERCENTAGE",
                            "TIME", "DIRECTION", "EULER", "XYZ", "FILE_PATH", "PASSWORD"};
  for (int k = 0; k <= int(PropSubtype::Password); k++) {
    test_assert(strcmp(defdata::subtypeKey(PropSubtype(k)), subtypes[k]) == 0);
  }
  test_assert(strcmp(defdata::unitKey(UnitFamily::None), "NONE") == 0 &&
              strcmp(defdata::unitKey(UnitFamily::Length), "LENGTH") == 0 &&
              strcmp(defdata::unitKey(UnitFamily::Angle), "ANGLE") == 0 &&
              strcmp(defdata::unitKey(UnitFamily::Time), "TIME") == 0 &&
              strcmp(defdata::unitKey(UnitFamily::Mass), "MASS") == 0 &&
              strcmp(defdata::unitKey(UnitFamily::Factor), "FACTOR") == 0 &&
              strcmp(defdata::unitKey(UnitFamily::Illuminance), "ILLUMINANCE") == 0 &&
              strcmp(defdata::unitKey(UnitFamily::LuminousIntensity), "LUMINOUS_INTENSITY") ==
                  0 &&
              strcmp(defdata::unitKey(UnitFamily::Luminance), "LUMINANCE") == 0 &&
              strcmp(defdata::unitKey(UnitFamily::Exposure), "EXPOSURE") == 0);
  test_assert(strcmp(defdata::sliderKey(SliderStyle::Default), "DEFAULT") == 0 &&
              strcmp(defdata::sliderKey(SliderStyle::Slider), "SLIDER") == 0 &&
              strcmp(defdata::sliderKey(SliderStyle::Number), "NUMBER") == 0);
  const struct {
    PropAccess flag;
    uint64_t bit;
  } access[] = {{PropAccess::ReadOnly, 1},
                {PropAccess::Private, 2},
                {PropAccess::NoUndo, 4},
                {PropAccess::Optional, 8},
                {PropAccess::SaveLastValue, 16},
                {PropAccess::Animatable, 32},
                {PropAccess::NotRemembered, 64}};
  test_assert(std::size(defdata::kAccessBits) == std::size(access));
  for (size_t i = 0; i < std::size(access); i++) {
    test_assert(defdata::kAccessBits[i].flag == access[i].flag && defdata::kAccessBits[i].bit == access[i].bit);
  }

  /* `default`'s format constant, per kind, by literal value. */
  const auto fd = [](const PropertyDef &d) { return defdata::formatDefault(d); };
  test_assert(fd(PropertyDef::boolProp("x")) == PropValue::ofBool(false));
  test_assert(fd(PropertyDef::intProp("x")) == PropValue::ofInt(0));
  test_assert(fd(PropertyDef::floatProp("x")) == PropValue::ofFloat(0.0));
  test_assert(!std::signbit(fd(PropertyDef::floatProp("x")).asFloat()));
  test_assert(fd(PropertyDef::stringProp("x")) == PropValue::ofString(""));
  test_assert(fd(PropertyDef::vecProp("x", 2)) == PropValue::ofVec2(0, 0));
  test_assert(fd(PropertyDef::vecProp("x", 3)) == PropValue::ofVec3(0, 0, 0));
  test_assert(fd(PropertyDef::vecProp("x", 4)) == PropValue::ofVec4(0, 0, 0, 0));
  test_assert(fd(PropertyDef::quatProp("x")) == PropValue::ofQuat(0, 0, 0, 1)); /* x, y, z, w */
  const double identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  test_assert(fd(PropertyDef::mat4Prop("x")) == PropValue::ofComponents(PropValue::Type::Mat4, identity));
  test_assert(fd(PropertyDef::enumProp("x").item("A", 4).item("B", 2)) == PropValue::ofEnum(4));
  test_assert(fd(PropertyDef::enumProp("x")) == PropValue::ofEnum(0));
  test_assert(fd(PropertyDef::flagsProp("x").item("A", 4)) == PropValue::ofFlags(0));
  test_assert(fd(PropertyDef::pointerProp("x", StructId::of("acme.Mesh"))).isUndefined());
  test_assert(fd(PropertyDef::listProp("x", PropertyDef::intProp("i"))) == PropValue::ofList({}));
  test_assert(fd(PropertyDef::bytesProp("x")) == PropValue::ofBytes({}));
  Vector<PropertyDef> sf;
  sf.append(PropertyDef::intProp("n").defaultValue(PropValue::ofInt(3)));
  sf.append(PropertyDef::floatProp("o").access(PropAccess::Optional));
  sf.append(PropertyDef::stringProp("s"));
  Vector<PropValue::Field> sv;
  sv.append({litestl::util::string("n"), PropValue::ofInt(3)});
  sv.append({litestl::util::string("s"), PropValue::ofString("")});
  test_assert(fd(PropertyDef::structProp("x", std::move(sf))) == PropValue::ofStruct(std::move(sv)));

  /* Data of a kind and a name only: every other part is its format constant. */
  Runtime rt;
  const auto bare = [&](const char *kind, const char *name) {
    Vector<PropValue::Field> f;
    f.append({litestl::util::string("kind"), PropValue::ofString(kind)});
    f.append({litestl::util::string("name"), PropValue::ofString(name)});
    return defFromValue(PropValue::ofStruct(std::move(f)), rt);
  };
  Result<PropertyDef> fl = bare("FLOAT", "edgeCrease");
  test_assert(fl.ok() && strcmp(fl->uiName().c_str(), "edgeCrease") == 0); /* not "Edge Crease" */
  const NumericMeta *m = fl->numeric();
  test_assert(m && m->hardMin == -kInf && m->hardMax == kInf && m->softMin == -kInf && m->softMax == kInf);
  test_assert(m->step == 0.0 && m->precision == 3 && m->unit == UnitFamily::None && m->displayUnit.size() == 0);
  test_assert(fl->subtype() == PropSubtype::None && fl->access() == PropAccess::None);
  test_assert(!fl->ui().iconsOnly && !fl->ui().expand && !fl->ui().multiline &&
              fl->ui().slider == SliderStyle::Default);
  /* A default left out is the format constant's, and one equal to it isn't written. */
  for (const PropertyDef &d : {PropertyDef::quatProp("q"), PropertyDef::mat4Prop("m"),
                               PropertyDef::enumProp("e").item("A", 4)})
  {
    Result<PropValue> v = defToValue(d, rt, nullptr);
    test_assert(v.ok() && !v->field("default"));
  }
  Result<PropertyDef> q = bare("QUAT", "q");
  test_assert(q.ok() && q->defaultValue() == PropValue::ofQuat(0, 0, 0, 1) && !q->hasExplicitDefault());
  Result<PropertyDef> in = bare("INT", "n");
  test_assert(in.ok() && in->numeric()->precision == 0);
  for (const char *k : {"VEC2", "VEC3", "VEC4", "QUAT", "MAT4"}) {
    Result<PropertyDef> d = bare(k, "v");
    test_assert(d.ok() && d->numeric()->precision == 3);
  }
  Result<PropertyDef> s = bare("STRING", "s");
  test_assert(s.ok() && s->stringMeta()->maxLength == 0);
  Result<PropertyDef> b = bare("BYTES", "b");
  test_assert(b.ok() && b->bytesMeta()->maxSize == 67108864 && b->bytesMeta()->format.size() == 0);
  Vector<PropValue::Field> lf;
  lf.append({litestl::util::string("kind"), PropValue::ofString("LIST")});
  lf.append({litestl::util::string("name"), PropValue::ofString("l")});
  lf.append({litestl::util::string("item"), *defToValue(PropertyDef::intProp("item"), rt)});
  Result<PropertyDef> l = defFromValue(PropValue::ofStruct(std::move(lf)), rt);
  test_assert(l.ok() && l->listMeta()->minCount == 0 && l->listMeta()->maxCount == 16777216);

  /* An item's UI name left out is its key; access is read by the format's bits. */
  PropertyDef e = PropertyDef::enumProp("mode").item("SOFT_EDGE", 0).access(PropAccess::Optional);
  Result<PropValue> ev = defToValue(e, rt);
  test_assert(ev.ok() && *ev->field("access") == PropValue::ofInt(8));
  const PropValue items = *ev->field("items");
  test_assert(items.listItem(0).field("uiName") &&
              *items.listItem(0).field("uiName") == PropValue::ofString(e.enumMeta()->items[0].uiName.c_str()));
  Vector<PropValue::Field> ef;
  ef.append({litestl::util::string("kind"), PropValue::ofString("ENUM")});
  ef.append({litestl::util::string("name"), PropValue::ofString("mode")});
  ef.append({litestl::util::string("access"), PropValue::ofInt(8 | 2)});
  Vector<PropValue::Field> item;
  item.append({litestl::util::string("key"), PropValue::ofString("SOFT_EDGE")});
  item.append({litestl::util::string("value"), PropValue::ofInt(0)});
  ef.append({litestl::util::string("items"), PropValue::ofList({PropValue::ofStruct(std::move(item))})});
  Result<PropertyDef> er = defFromValue(PropValue::ofStruct(std::move(ef)), rt);
  test_assert(er.ok() && strcmp(er->enumMeta()->items[0].uiName.c_str(), "SOFT_EDGE") == 0);
  test_assert(er->access() == (PropAccess::Optional | PropAccess::Private));

  /* A writer compares with the format constant, not the builder's default. */
  Result<PropValue> pf = defToValue(PropertyDef::floatProp("p").precision(3), rt);
  Result<PropValue> pi = defToValue(PropertyDef::intProp("p").precision(3), rt);
  test_assert(pf.ok() && !pf->field("precision") && pi.ok() && *pi->field("precision") == PropValue::ofInt(3));
}

void test_enum_and_flags()
{
  Runtime rt;
  test_assert(same(rt, PropertyDef::enumProp("mode")
                           .item("SMOOTH", 0)
                           .item("SHARP", 1, "Sharp Edges", "Keeps edges", "edge")
                           .item("ROOT", -5)));
  test_assert(same(rt, PropertyDef::enumProp("mode").item("A", 0).item("B", 1).defaultValue(PropValue::ofEnum(1))));
  test_assert(same(rt, PropertyDef::flagsProp("bits").item("X", 1).item("Y", 4).defaultValue(PropValue::ofFlags(5))));
  test_assert(same(rt, PropertyDef::enumProp("later").itemsAtRunTime()));
  /* An Enum of 1,000 items. */
  PropertyDef big = PropertyDef::enumProp("many");
  for (int i = 0; i < 1000; i++) {
    const std::string key = "ITEM_" + std::to_string(i);
    big.item(key, i * 3 - 7, i % 2 ? "" : "Item " + std::to_string(i), i % 3 ? "" : "d", "");
  }
  test_assert(same(rt, big));
}

void test_dynamic()
{
  Runtime rt;
  /* The hook is code: the data says there was one, and the def comes back without it, its
   * items marked as coming at run time. */
  PropertyDef d = PropertyDef::enumProp("kind").item("BASE", 0).dynamic(
      [](PropertyDef &def, const void *) { def.item("RUN", 7); });
  Result<PropValue> v = defToValue(d, rt);
  test_assert(v.ok() && v->field("dynamic") && *v->field("dynamic") == PropValue::ofBool(true));
  Result<PropertyDef> back = defFromValue(*v, rt);
  test_assert(back.ok() && !back->isDynamic() && back->hasItemsAtRunTime());
  test_assert(back->enumMeta()->items.size() == 1);
  /* A numeric one keeps its static ranges. */
  PropertyDef f = PropertyDef::floatProp("level").range(0, 1).dynamic([](PropertyDef &, const void *) {});
  Result<PropValue> fv = defToValue(f, rt);
  test_assert(fv.ok());
  Result<PropertyDef> fb = defFromValue(*fv, rt);
  test_assert(fb.ok() && !fb->isDynamic() && fb->numeric()->hardMax == 1);
}

void test_targets()
{
  Runtime rt;
  const StructId mesh = StructId::of("acme.Mesh");
  NameTable names;
  test_assert(names.add(IdDomain::Struct, "acme.Mesh"));
  /* Known through the names: by name. */
  Result<PropValue> v = defToValue(PropertyDef::pointerProp("target", mesh), rt, &names);
  test_assert(v.ok() && v->field("target") && v->field("target")->tryString());
  test_assert(same(rt, PropertyDef::pointerProp("target", mesh).access(PropAccess::Optional)));
  test_assert(same(rt, PropertyDef::collectionProp("all", mesh)));
  test_assert(same(rt, PropertyDef::pointerProp("any", StructId())));
  /* Not known: by its id, which comes back as it was. */
  const StructId raw{0x1234567890abcdefull};
  std::unique_ptr<PropertyDef> back = roundTrip(rt, PropertyDef::pointerProp("raw", raw));
  test_assert(back && back->target()->target == raw);
  /* A name the Runtime doesn't know goes into the names given, so it keeps its name. */
  NameTable fresh;
  std::unique_ptr<PropertyDef> named = roundTrip(rt, PropertyDef::pointerProp("t", mesh), &names);
  Result<PropValue> nv = defToValue(PropertyDef::pointerProp("t", mesh), rt, &names);
  Result<PropertyDef> nb = defFromValue(*nv, rt, &fresh);
  test_assert(nb.ok() && nb->target()->target == mesh);
  test_assert(fresh.nameOf(IdDomain::Struct, mesh.value) != nullptr);
}

PropertyDef nested(int levels)
{
  PropertyDef d = PropertyDef::intProp("leaf");
  for (int i = 0; i < levels; i++) {
    if (i % 2) {
      d = PropertyDef::listProp("l" + std::to_string(i), std::move(d));
    } else {
      Vector<PropertyDef> f;
      f.append(std::move(d));
      f.append(PropertyDef::stringProp("tag"));
      d = PropertyDef::structProp("s" + std::to_string(i), std::move(f));
    }
  }
  return d;
}

void test_lists_and_structs()
{
  Runtime rt;
  test_assert(same(rt, PropertyDef::listProp("ints", PropertyDef::intProp("i").range(0, 9))
                           .countRange(1, 20)
                           .defaultValue(PropValue::ofList({PropValue::ofInt(4)}))));
  test_assert(same(rt, PropertyDef::listProp("links", PropertyDef::pointerProp("l", StructId::of("acme.Mesh")).access(PropAccess::Optional))));
  Vector<PropertyDef> stop;
  stop.append(PropertyDef::floatProp("position").range(0, 1));
  stop.append(PropertyDef::enumProp("mode").item("KEEP", 0).item("NEGATE", 1));
  stop.append(PropertyDef::intProp("opt").access(PropAccess::Optional));
  test_assert(same(rt, PropertyDef::listProp("stops", PropertyDef::structProp("stop", std::move(stop)))));
  Vector<PropertyDef> inner;
  inner.append(PropertyDef::floatProp("x"));
  inner.append(PropertyDef::listProp("tags", PropertyDef::stringProp("t")));
  Vector<PropertyDef> pair;
  pair.append(PropertyDef::intProp("n").description("count"));
  pair.append(PropertyDef::structProp("inner", std::move(inner)));
  test_assert(same(rt, PropertyDef::structProp("pair", std::move(pair))));
  /* Nested lists and struct values, to the limit. */
  test_assert(same(rt, nested(kDefMaxNesting)));
  test_assert(defNesting(nested(kDefMaxNesting)) == kDefMaxNesting);
  Result<PropValue> deep = defToValue(nested(kDefMaxNesting + 1), rt);
  test_assert(!deep.ok() && deep.status().code() == StatusCode::InvalidArgument);
  test_assert(hasMsg(deep.status(), "nests deeper"));
}

/* ---- hostile data ---- */

PropValue field(const char *name, PropValue v)
{
  Vector<PropValue::Field> f;
  f.append({litestl::util::string(name), std::move(v)});
  return PropValue::ofStruct(std::move(f));
}

PropValue with(const PropValue &base, const char *name, PropValue v)
{
  Vector<PropValue::Field> f;
  for (size_t i = 0; i < base.structSize(); i++) {
    if (!(base.structName(i) == litestl::util::string(name))) {
      f.append({base.structName(i), base.structValue(i)});
    }
  }
  f.append({litestl::util::string(name), std::move(v)});
  return PropValue::ofStruct(std::move(f));
}

Status fromValue(const PropValue &v)
{
  Runtime rt;
  NameTable names;
  Result<PropertyDef> d = defFromValue(v, rt, &names);
  return d.status();
}

void test_malformed()
{
  Runtime rt;
  const PropValue base = *defToValue(PropertyDef::intProp("count").range(0, 9), rt);
  test_assert(fromValue(base).ok());
  test_assert(hasMsg(fromValue(PropValue::ofInt(3)), "not a struct"));
  test_assert(hasMsg(fromValue(field("name", PropValue::ofString("x"))), "'kind' and 'name'"));
  test_assert(hasMsg(fromValue(with(base, "kind", PropValue::ofString("Tensor"))), "doesn't know"));
  test_assert(hasMsg(fromValue(with(base, "kind", PropValue::ofInt(1))), "'kind' and 'name'"));
  test_assert(hasMsg(fromValue(with(base, "name", PropValue::ofString("not an id"))), "identifier"));
  test_assert(hasMsg(fromValue(with(base, "hardMin", PropValue::ofString("0"))), "isn't a Float"));
  test_assert(hasMsg(fromValue(with(base, "hardMin", PropValue::ofFloat(50))), "range"));
  test_assert(hasMsg(fromValue(with(base, "precision", PropValue::ofInt(1000))), "precision"));
  test_assert(hasMsg(fromValue(with(base, "items", PropValue::ofList({}))), "only Enum and Flags"));
  test_assert(hasMsg(fromValue(with(base, "maxCount", PropValue::ofInt(3))), "only Lists"));
  test_assert(hasMsg(fromValue(with(base, "default", PropValue::ofString("x"))), "default"));
  test_assert(hasMsg(fromValue(with(base, "access", PropValue::ofBool(true))), "isn't an Int"));
  test_assert(hasMsg(fromValue(with(base, "ui", PropValue::ofInt(1))), "'ui' isn't"));
  /* A List without its item, a StructValue without fields, a target of the wrong type. */
  PropValue list = *defToValue(PropertyDef::listProp("l", PropertyDef::intProp("i")), rt);
  test_assert(hasMsg(fromValue(with(list, "item", PropValue::ofInt(1))), "not a struct"));
  test_assert(hasMsg(fromValue(field("kind", PropValue::ofString("LIST"))), "'kind' and 'name'"));
  PropValue st = *defToValue(PropertyDef::structProp("s", Vector<PropertyDef>()), rt);
  test_assert(hasMsg(fromValue(with(st, "fields", PropValue::ofInt(1))), "List of fields"));
  PropValue ptr = *defToValue(PropertyDef::pointerProp("p", StructId::of("acme.Mesh")), rt);
  test_assert(hasMsg(fromValue(with(ptr, "target", PropValue::ofBool(true))), "neither a name"));
  test_assert(hasMsg(fromValue(with(ptr, "target", PropValue::ofString(""))), "empty target"));
}

void test_enum_items_that_repeat()
{
  Runtime rt;
  PropValue e = *defToValue(PropertyDef::enumProp("mode").item("A", 0).item("B", 1), rt);
  const auto item = [](const char *key, int64_t value) {
    Vector<PropValue::Field> f;
    f.append({litestl::util::string("key"), PropValue::ofString(key)});
    f.append({litestl::util::string("value"), PropValue::ofInt(value)});
    return PropValue::ofStruct(std::move(f));
  };
  test_assert(fromValue(with(e, "items", PropValue::ofList({item("A", 0), item("B", 1)}))).ok());
  test_assert(!fromValue(with(e, "items", PropValue::ofList({item("A", 0), item("A", 1)}))).ok());
  test_assert(!fromValue(with(e, "items", PropValue::ofList({item("A", 0), item("B", 0)}))).ok());
  test_assert(!fromValue(with(e, "items", PropValue::ofList({item("", 0)}))).ok());
  test_assert(hasMsg(fromValue(with(e, "items", PropValue::ofList({field("key", PropValue::ofString("A"))}))),
                     "without a key or a value"));
  test_assert(hasMsg(fromValue(with(e, "items", PropValue::ofList({PropValue::ofInt(1)}))), "isn't a struct"));
  PropValue flags = *defToValue(PropertyDef::flagsProp("bits").item("X", 1), rt);
  test_assert(!fromValue(with(flags, "items", PropValue::ofList({item("X", 3)}))).ok());
}

void test_nested_past_the_limit()
{
  Runtime rt;
  /* Data nested past the limit, made by hand since defToValue refuses it. */
  PropValue v = *defToValue(PropertyDef::intProp("leaf"), rt);
  for (int i = 0; i <= kDefMaxNesting; i++) {
    v = with(with(field("kind", PropValue::ofString("LIST")), "name", PropValue::ofString("l")), "item", v);
  }
  test_assert(hasMsg(fromValue(v), "nests deeper"));
  /* And past the value's own depth: readValue refuses it. */
  Vector<uint8_t> bytes;
  test_assert(defToBytes(nested(kDefMaxNesting), rt, nullptr, bytes).ok());
  test_assert(defValueFromBytes({bytes.data(), size_t(bytes.size())}, rt, nullptr).ok());
}

void test_newer_parts()
{
  Runtime rt;
  PropValue base = *defToValue(PropertyDef::floatProp("size").unit(UnitFamily::Length), rt);
  bool ignored = false;
  Result<PropertyDef> d = defFromValue(with(base, "laterPart", PropValue::ofInt(3)), rt, nullptr, &ignored);
  test_assert(d.ok() && ignored);
  ignored = false;
  /* A family of a newer build; keys are case-sensitive, so "Luminance" is one too. */
  for (const char *key : {"RADIANCE", "Luminance"}) {
    ignored = false;
    d = defFromValue(with(base, "unit", PropValue::ofString(key)), rt, nullptr, &ignored);
    test_assert(d.ok() && ignored && d->numeric()->unit == UnitFamily::None);
  }
  ignored = false;
  d = defFromValue(with(base, "unit", PropValue::ofString("LUMINANCE")), rt, nullptr, &ignored);
  test_assert(d.ok() && !ignored && d->numeric()->unit == UnitFamily::Luminance);
  ignored = false;
  d = defFromValue(with(base, "subtype", PropValue::ofString("Hologram")), rt, nullptr, &ignored);
  test_assert(d.ok() && ignored && d->subtype() == PropSubtype::None);
  ignored = false;
  d = defFromValue(with(base, "access", PropValue::ofInt(1 << 20 | 1)), rt, nullptr, &ignored);
  test_assert(d.ok() && ignored && d->access() == PropAccess::ReadOnly);
  ignored = false;
  d = defFromValue(base, rt, nullptr, &ignored);
  test_assert(d.ok() && !ignored);
}

void test_bytes_truncated_and_flipped()
{
  Runtime rt;
  PropertyDef d = PropertyDef::enumProp("mode").item("A", 0, "Ay", "first").item("B", 1).description("m");
  Vector<uint8_t> bytes;
  test_assert(defToBytes(d, rt, nullptr, bytes).ok());
  for (size_t n = 0; n < size_t(bytes.size()); n++) {
    Result<PropValue> v = defValueFromBytes({bytes.data(), n}, rt, nullptr);
    test_assert(!v.ok() && v.status().code() == StatusCode::InvalidArgument);
  }
  int parsed = 0;
  for (size_t i = 0; i < size_t(bytes.size()); i++) {
    for (int bit = 0; bit < 8; bit++) {
      Vector<uint8_t> flipped = bytes;
      flipped[int(i)] ^= uint8_t(1 << bit);
      NameTable names;
      Result<PropValue> v = defValueFromBytes({flipped.data(), size_t(flipped.size())}, rt, &names, 1 << 20);
      if (v.ok()) {
        parsed++;
        Result<PropertyDef> back = defFromValue(*v, rt, &names);
        (void)back; /* any outcome but a crash */
      }
    }
  }
  test_assert(parsed > 0);
  /* A count that lies: the budget stops it before it allocates. */
  Vector<uint8_t> big;
  {
    Vector<PropValue> items;
    for (int i = 0; i < 2000; i++) {
      items.append(PropValue::ofInt(i));
    }
    BytesWriter w;
    ValueCodec codec(rt, nullptr);
    writeValue(w, with(*defToValue(PropertyDef::intProp("n"), rt), "extra", PropValue::ofList(std::move(items))), codec);
    big = w.take();
  }
  Result<PropValue> small = defValueFromBytes({big.data(), size_t(big.size())}, rt, nullptr, 1024);
  test_assert(!small.ok() && small.status().code() == StatusCode::OutOfRange);
  test_assert(defValueFromBytes({big.data(), size_t(big.size())}, rt, nullptr).ok());
  /* Bytes after the value. */
  big.append(0);
  test_assert(!defValueFromBytes({big.data(), size_t(big.size())}, rt, nullptr).ok());
}


/* ---- stack use ---- */

#ifdef _MSC_VER
#define DEF_DATA_NOINLINE __declspec(noinline)
#else
#define DEF_DATA_NOINLINE __attribute__((noinline))
#endif

constexpr size_t kPainted = size_t(256) << 10;

/* Fills kPainted bytes of the stack below the caller with a pattern; the lowest address. */
DEF_DATA_NOINLINE uintptr_t paintStack()
{
  volatile uint8_t buf[kPainted];
  for (size_t i = 0; i < kPainted; i++) {
    buf[i] = 0xa5;
  }
  volatile uintptr_t at = reinterpret_cast<uintptr_t>(static_cast<volatile uint8_t *>(buf));
  return at;
}

/* The bytes below `top` that something wrote since paintStack: the deepest it went. */
DEF_DATA_NOINLINE size_t stackUsed(uintptr_t bottom, uintptr_t top)
{
  const volatile uint8_t *p = reinterpret_cast<const volatile uint8_t *>(bottom);
  size_t i = 0;
  while (bottom + i < top && p[i] == 0xa5) {
    i++;
  }
  return size_t(top - bottom) - i;
}

DEF_DATA_NOINLINE bool readNested(const Runtime &rt, std::span<const uint8_t> bytes)
{
  NameTable names;
  Result<PropValue> v = defValueFromBytes(bytes, rt, &names);
  return v.ok() && defFromValue(*v, rt, &names, nullptr, DefUse::Any).ok();
}

/* What fieldDefs does per field, from a file's meta to a validated def, at the deepest
 * nesting kept: its stack use, which a script's call adds to its own (docs/debugging.md,
 * "Nested script commands"). Printed, and bounded well under V8's ~984 KB. */
void test_stack_use()
{
  Runtime rt;
  Vector<uint8_t> bytes;
  test_assert(defToBytes(nested(kDefMaxNesting), rt, nullptr, bytes).ok());
  volatile uint8_t mark = 0;
  const uintptr_t top = uintptr_t(&mark);
  const uintptr_t bottom = paintStack();
  test_assert(readNested(rt, {bytes.data(), size_t(bytes.size())}));
  const size_t used = stackUsed(bottom, top);
  printf("stack: %zu bytes to read and validate a def nested %d deep\n", used, kDefMaxNesting);
  test_assert(used < kPainted / 2);
}

} // namespace

int main()
{
  test_scalars();
  test_common_parts();
  test_format_constants();
  test_enum_and_flags();
  test_dynamic();
  test_targets();
  test_lists_and_structs();
  test_malformed();
  test_enum_items_that_repeat();
  test_nested_past_the_limit();
  test_newer_parts();
  test_bytes_truncated_and_flipped();
  test_stack_use();
  return test_end();
}
