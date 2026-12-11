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
  /* A UI name that is the derived one isn't written, and comes back derived. */
  Result<PropValue> v = defToValue(PropertyDef::intProp("edgeCount"), rt);
  test_assert(v.ok() && !v->field("uiName"));
  test_assert(v->structSize() == 2); /* kind and name: nothing else differs */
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
  test_assert(hasMsg(fromValue(field("kind", PropValue::ofString("List"))), "'kind' and 'name'"));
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
    v = with(with(field("kind", PropValue::ofString("List")), "name", PropValue::ofString("l")), "item", v);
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
  d = defFromValue(with(base, "unit", PropValue::ofString("Luminance")), rt, nullptr, &ignored);
  test_assert(d.ok() && ignored && d->numeric()->unit == UnitFamily::None);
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
