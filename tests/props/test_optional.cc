/* Optional on any kind, and required inputs, in props (plan 13 O2,
 * docs/plans/2026-12-02-optional-props.md §4.2, §4.3, §4.5): what validate refuses,
 * coerce of Undefined, the bag's three states and its record of missing fields, struct
 * values with absent fields, coerce with a Runtime, sameTarget, and readBag. */
#include "coredcc/base/runtime.h"
#include "coredcc/props/bag.h"
#include "coredcc/props/def.h"
#include "coredcc/props/value_io.h"

#include "litestl/tests/test_util.h"

#include <cstring>
#include <string>

test_init;

using namespace coredcc;
using litestl::util::string;
using litestl::util::Vector;

namespace {

bool hasMsg(const Status &s, const char *needle)
{
  const bool found = !s.ok() && strstr(s.message(), needle) != nullptr;
  if (!found) {
    fprintf(stderr, "wanted '%s', got '%s'\n", needle, s.ok() ? "ok" : s.message());
  }
  return found;
}

template <class T> bool hasCode(const Result<T> &r, StatusCode code)
{
  return !r.ok() && r.status().code() == code;
}

PropertyDef optional(PropertyDef d)
{
  return d.access(PropAccess::Optional);
}

/* One def of every kind a value can be, but Pointer and Collection. */
Vector<PropertyDef> valueDefs()
{
  Vector<PropertyDef> fields;
  fields.append(PropertyDef::floatProp("position"));
  Vector<PropertyDef> out;
  out.append(PropertyDef::boolProp("b"));
  out.append(PropertyDef::intProp("i"));
  out.append(PropertyDef::floatProp("f"));
  out.append(PropertyDef::stringProp("s"));
  out.append(PropertyDef::enumProp("e").item("A", 0).item("B", 1));
  out.append(PropertyDef::flagsProp("fl").item("A", 1).item("B", 2));
  out.append(PropertyDef::vecProp("v2", 2));
  out.append(PropertyDef::vecProp("v3", 3));
  out.append(PropertyDef::vecProp("v4", 4));
  out.append(PropertyDef::mat4Prop("m"));
  out.append(PropertyDef::quatProp("q"));
  out.append(PropertyDef::listProp("l", PropertyDef::intProp("n")));
  out.append(PropertyDef::structProp("st", std::move(fields)));
  out.append(PropertyDef::bytesProp("by"));
  return out;
}

/* A value of `d`'s kind other than its default. */
PropValue someValue(const PropertyDef &d)
{
  switch (d.kind()) {
  case PropKind::Bool:
    return PropValue::ofBool(true);
  case PropKind::Int:
    return PropValue::ofInt(7);
  case PropKind::Float:
    return PropValue::ofFloat(0.5);
  case PropKind::String:
    return PropValue::ofString("x");
  case PropKind::Enum:
    return PropValue::ofEnum(1);
  case PropKind::Flags:
    return PropValue::ofFlags(3);
  case PropKind::Vec2:
    return PropValue::ofVec2(1, 2);
  case PropKind::Vec3:
    return PropValue::ofVec3(1, 2, 3);
  case PropKind::Vec4:
    return PropValue::ofVec4(1, 2, 3, 4);
  case PropKind::Mat4: {
    double m[16] = {};
    m[0] = 2;
    return PropValue::ofComponents(PropValue::Type::Mat4, m);
  }
  case PropKind::Quat:
    return PropValue::ofQuat(0, 0, 1, 0);
  case PropKind::List: {
    const int64_t n[2] = {1, 2};
    return PropValue::ofInts(n);
  }
  case PropKind::StructValue: {
    Vector<PropValue::Field> f;
    f.append({string("position"), PropValue::ofFloat(2)});
    return PropValue::ofStruct(std::move(f));
  }
  case PropKind::Bytes: {
    const uint8_t b[2] = {1, 2};
    return PropValue::ofBytes(b);
  }
  case PropKind::Pointer:
  case PropKind::Collection:
    break;
  }
  return PropValue();
}

PropValue structOf(std::initializer_list<std::pair<const char *, PropValue>> fields)
{
  Vector<PropValue::Field> f;
  for (const auto &[name, value] : fields) {
    f.append({string(name), value});
  }
  return PropValue::ofStruct(std::move(f));
}

} // namespace

static void test_validate()
{
  /* Optional on every kind but Collection, and never with an explicit default. */
  for (const PropertyDef &d : valueDefs()) {
    test_assert(optional(d).validate().ok());
    test_assert(hasMsg(optional(d).defaultValue(d.defaultValue()).validate(),
                       "an Optional property has no default value"));
    test_assert(d.isRequired() && !optional(d).isRequired());
    test_assert(!PropertyDef(d).defaultValue(d.defaultValue()).isRequired());
  }
  test_assert(optional(PropertyDef::pointerProp("p", StructId())).validate().ok());
  test_assert(hasMsg(optional(PropertyDef::collectionProp("c", StructId{1})).validate(),
                     "a Collection can't be Optional"));
  /* An explicit Undefined default is an Optional under another name. */
  test_assert(hasMsg(PropertyDef::intProp("i").defaultValue(PropValue()).validate(),
                     "the default value is Undefined"));
  test_assert(hasMsg(
      PropertyDef::pointerProp("p", StructId()).defaultValue(PropValue()).validate(),
      "the default value is Undefined"));
  test_assert(PropertyDef::pointerProp("p", StructId()).validate().ok());

  /* Only a Pointer item def may be Optional, and it must be; a Pointer field must be. */
  test_assert(
      hasMsg(PropertyDef::listProp("l", optional(PropertyDef::intProp("n"))).validate(),
             "only a Pointer item def can be Optional"));
  test_assert(hasMsg(
      PropertyDef::listProp("l", PropertyDef::pointerProp("p", StructId())).validate(),
      "a Pointer item def must be Optional"));
  Vector<PropertyDef> ptrField;
  ptrField.append(PropertyDef::pointerProp("target", StructId()));
  test_assert(hasMsg(PropertyDef::structProp("s", std::move(ptrField)).validate(),
                     "field 'target' is a Pointer, so it must be Optional"));
  /* An Optional one is still refused, until bags keep cells for them (A2's P1). */
  Vector<PropertyDef> optPtrField;
  optPtrField.append(optional(PropertyDef::pointerProp("target", StructId())));
  test_assert(hasMsg(PropertyDef::structProp("s", std::move(optPtrField)).validate(),
                     "a pointer inside"));
  /* A field of any kind may be Optional, but not with a default. */
  Vector<PropertyDef> optFields;
  optFields.append(optional(PropertyDef::floatProp("tint")));
  test_assert(PropertyDef::structProp("s", std::move(optFields)).validate().ok());
  Vector<PropertyDef> badFields;
  badFields.append(
      optional(PropertyDef::floatProp("tint")).defaultValue(PropValue::ofFloat(1)));
  test_assert(hasMsg(PropertyDef::structProp("s", std::move(badFields)).validate(),
                     "field 'tint'"));
}

static void test_coerce()
{
  for (const PropertyDef &d : valueDefs()) {
    /* Undefined is Undefined for an Optional def, and refused for any other. */
    Result<PropValue> opt = coerce(optional(d), PropValue());
    test_assert(opt.ok() && opt->isUndefined());
    Result<PropValue> plain = coerce(d, PropValue());
    test_assert(hasCode(plain, StatusCode::InvalidArgument));
    test_assert(hasMsg(plain.status(), "needs a value (it isn't Optional)"));
    /* And a value is a value, Optional or not. */
    Result<PropValue> v = coerce(optional(d), someValue(d));
    test_assert(v.ok() && !v->isUndefined());
  }
  /* So does a Pointer: only an Optional one may be empty (plan 13 O3). */
  Result<PropValue> p = coerce(PropertyDef::pointerProp("p", StructId()), PropValue());
  test_assert(hasCode(p, StatusCode::InvalidArgument));
  p = coerce(optional(PropertyDef::pointerProp("p", StructId())), PropValue());
  test_assert(p.ok() && p->isUndefined());
  /* Inside a value the place is named. */
  Vector<PropValue> items;
  items.append(PropValue::ofInt(1));
  items.append(PropValue());
  test_assert(hasMsg(coerce(PropertyDef::listProp("faces", PropertyDef::intProp("face")),
                            PropValue::ofList(std::move(items)))
                         .status(),
                     "faces[1]: needs a value"));
}

static void test_bag_states()
{
  for (const PropertyDef &d : valueDefs()) {
    PropertyBag bag;
    test_assert(bag.add(optional(d)).ok());
    PropertyBag plain;
    test_assert(plain.add(PropertyDef(d)).ok());
    /* Not given: Undefined. */
    test_assert(bag.value(0).isUndefined() && !bag.wasSet(0) && !bag.givenUnset(0));
    test_assert(!bag.isRequired(0) && bag.missingRequired().empty());
    /* Given. */
    test_assert(bag.setAt(0, someValue(d)).ok() && bag.wasSet(0) && !bag.givenUnset(0));
    test_assert(bag.value(0).type() == valueTypeFor(d.kind()));
    /* Given as unset. */
    test_assert(bag.setAt(0, PropValue()).ok() && bag.value(0).isUndefined());
    test_assert(!bag.wasSet(0) && bag.givenUnset(0));
    /* A set and a reset clear it. */
    test_assert(bag.setAt(0, someValue(d)).ok() && !bag.givenUnset(0));
    test_assert(bag.setAt(0, PropValue()).ok() && bag.givenUnset(0));
    test_assert(bag.reset(d.apiName().c_str()).ok() && !bag.givenUnset(0) &&
                bag.value(0).isUndefined());
    test_assert(bag.setAt(0, PropValue()).ok());
    bag.resetAll();
    test_assert(!bag.givenUnset(0));

    /* A def that isn't Optional holds its implicit default while not given, refuses
     * Undefined, and is missing until given. */
    test_assert(plain.value(0) == d.defaultValue() && plain.isRequired(0));
    test_assert(plain.missingRequired() == d.apiName().c_str());
    test_assert(plain.setAt(0, PropValue()).code() == StatusCode::InvalidArgument);
    test_assert(!plain.wasSet(0) && !plain.givenUnset(0));
    test_assert(plain.setAt(0, someValue(d)).ok() && plain.missingRequired().empty());
  }
  /* An explicit default makes an entry not required. */
  PropertyBag bag;
  test_assert(bag.add(PropertyDef::intProp("a").defaultValue(PropValue::ofInt(1))).ok());
  test_assert(bag.add(PropertyDef::intProp("b")).ok());
  test_assert(!bag.isRequired(0) && bag.isRequired(1) && bag.missingRequired() == "b");
}

/* A ramp: a list of stops, each with a required position, an Optional tint and a weight
 * with a default. */
static PropertyDef rampDef()
{
  Vector<PropertyDef> stop;
  stop.append(PropertyDef::floatProp("position"));
  stop.append(optional(PropertyDef::vecProp("tint", 3)));
  stop.append(PropertyDef::intProp("weight").defaultValue(PropValue::ofInt(2)));
  Vector<PropertyDef> ramp;
  ramp.append(
      PropertyDef::listProp("stops", PropertyDef::structProp("stop", std::move(stop))));
  ramp.append(PropertyDef::stringProp("name").defaultValue(PropValue::ofString("r")));
  return PropertyDef::structProp("ramp", std::move(ramp));
}

static void test_absent_fields()
{
  const PropertyDef ramp = rampDef();
  test_assert(ramp.validate().ok());
  const PropertyDef &stop = *ramp.structMeta()->at(0).listMeta()->item;
  /* A struct def's default leaves its Optional fields out. */
  test_assert(stop.defaultValue().structSize() == 2 &&
              stop.defaultValue().fieldIndex("tint") < 0);
  /* makeStruct leaves out a field given as Undefined: one form of "no tint". */
  const PropValue a = structOf({{"position", PropValue::ofFloat(1)},
                                {"tint", PropValue()},
                                {"weight", PropValue::ofInt(2)}});
  const PropValue b =
      structOf({{"position", PropValue::ofFloat(1)}, {"weight", PropValue::ofInt(2)}});
  test_assert(a.structSize() == 2 && a == b && a.computeHash() == b.computeHash());
  /* coerce keeps it absent, and a value that conforms keeps its payload. */
  Result<PropValue> c = coerce(stop, b);
  test_assert(c.ok() && c->sharesPayload(b) && c->fieldIndex("tint") < 0);
  /* A missing field that isn't Optional gets its default; then the order is the def's. */
  Result<PropValue> d = coerce(stop,
                               structOf({{"tint", PropValue::ofVec3(1, 0, 0)},
                                         {"position", PropValue::ofFloat(3)}}));
  test_assert(d.ok() && d->structSize() == 3);
  test_assert(strcmp(d->structName(0).c_str(), "position") == 0 &&
              strcmp(d->structName(1).c_str(), "tint") == 0 &&
              *d->field("weight") == PropValue::ofInt(2));
}

static void test_missing_fields()
{
  PropertyBag bag;
  test_assert(bag.add(rampDef()).ok());
  const auto stopOf = [](bool position) {
    return position ? structOf({{"position", PropValue::ofFloat(0.5)}})
                    : structOf({{"tint", PropValue::ofVec3(1, 1, 1)}});
  };
  const auto rampOf = [&](bool second) {
    Vector<PropValue> stops;
    stops.append(stopOf(true));
    stops.append(stopOf(second));
    return structOf({{"stops", PropValue::ofList(std::move(stops))}});
  };
  /* At depth, through a list: the first required field the given value lacked. */
  test_assert(bag.setAt(0, rampOf(false)).ok() && bag.wasSet(0));
  test_assert(strcmp(bag.missingField(0).c_str(), "ramp.stops[1].position") == 0);
  test_assert(bag.missingRequired() == "ramp.stops[1].position");
  /* coerce filled it in, so the value can't show it. */
  test_assert(bag.value(0).field("stops")->listItem(1).field("position").has_value());
  /* A field given as Undefined is absent too. */
  test_assert(
      bag.setAt(0, structOf({{"stops", PropValue::ofList({})}, {"name", PropValue()}}))
          .ok());
  test_assert(bag.missingRequired().empty()); /* `name` has a default */
  /* The next set and a reset clear it. */
  test_assert(bag.setAt(0, rampOf(false)).ok() && !bag.missingRequired().empty());
  test_assert(bag.setAt(0, rampOf(true)).ok() && bag.missingField(0).size() == 0);
  test_assert(bag.setAt(0, rampOf(false)).ok() && bag.reset("ramp").ok() &&
              bag.missingField(0).size() == 0);
  /* A list field without an explicit default is required too, its empty list
   * notwithstanding. */
  test_assert(bag.setAt(0, structOf({})).ok() && bag.missingRequired() == "ramp.stops");
}

namespace {
const StructId kBase = StructId::of("test.Base");
const StructId kChild = StructId::of("test.Child");

StableRef refTo(StructId type)
{
  StableRef r;
  r.owner = OwnerKey::ofRuntime(42);
  r.key.append(KeySegment::member("thing"));
  r.type = type;
  return r;
}
} // namespace

static void test_coerce_with_runtime()
{
  Runtime rt;
  const PropertyDef p = PropertyDef::pointerProp("p", kBase);
  const PropValue child = PropValue::ofPointer(refTo(kChild));
  /* Without a hierarchy, a subtype's ref is another type's. */
  test_assert(hasCode(coerce(rt, p, child), StatusCode::TypeMismatch));
  rt.ext<StructHierarchy>().isA = [](StructId type, StructId base) {
    return type == base || (type == kChild && base == kBase);
  };
  Result<PropValue> v = coerce(rt, p, child);
  test_assert(v.ok() && v->asPointer().type == kBase);
  /* Narrowed, it isn't == the one given, though it names the same place. */
  test_assert(*v != child && sameTarget(v->asPointer(), child.asPointer()));
  test_assert(!sameTarget(refTo(kBase), StableRef()) &&
              sameTarget(StableRef(), StableRef()));
  test_assert(hasCode(coerce(rt,
                             PropertyDef::pointerProp("p", kChild),
                             PropValue::ofPointer(refTo(kBase))),
                      StatusCode::TypeMismatch));
  /* At every depth: a list of them, which only coerce sees before A2's P1 (validate
   * refuses such a def). */
  const PropertyDef list =
      PropertyDef::listProp("l", optional(PropertyDef::pointerProp("p", kBase)));
  Vector<PropValue> items;
  items.append(child);
  items.append(PropValue());
  Result<PropValue> l = coerce(rt, list, PropValue::ofList(std::move(items)));
  test_assert(l.ok() && l->listSize() == 2 && l->listItem(0).asPointer().type == kBase &&
              l->listItem(1).isUndefined());
  /* The bag takes it with the Runtime. */
  PropertyBag bag;
  test_assert(bag.add(p).ok());
  test_assert(bag.setAt(0, child).code() == StatusCode::TypeMismatch);
  test_assert(bag.setAt(rt, 0, child).ok() && bag.value(0).asPointer().type == kBase);
  test_assert(bag.set(rt, "p", child).ok() &&
              bag.set(rt, "q", child).code() == StatusCode::NotFound);
}

static void test_copy_entry()
{
  Runtime rt;
  PropertyBag from, to;
  for (PropertyBag *b : {&from, &to}) {
    test_assert(b->add(rampDef()).ok());
    test_assert(b->add(optional(PropertyDef::intProp("pivot"))).ok());
    test_assert(b->add(PropertyDef::intProp("n")).ok());
  }
  Vector<PropValue> oneStop;
  oneStop.append(structOf({}));
  test_assert(
      from.setAt(0, structOf({{"stops", PropValue::ofList(std::move(oneStop))}})).ok());
  test_assert(from.setAt(1, PropValue()).ok());
  for (int i = 0; i < 3; i++) {
    test_assert(to.copyEntry(rt, i, from, i).ok());
  }
  test_assert(to.wasSet(0) && to.value(0) == from.value(0) &&
              strcmp(to.missingField(0).c_str(), "ramp.stops[0].position") == 0);
  test_assert(to.givenUnset(1) && !to.wasSet(1) && !to.wasSet(2));
  test_assert(to.missingRequired() == "ramp.stops[0].position");
  /* Copying an entry that wasn't given resets it. */
  test_assert(to.setAt(2, PropValue::ofInt(1)).ok() &&
              to.copyEntry(rt, 2, from, 2).ok() && !to.wasSet(2));
}

static void test_read_bag()
{
  /* An Undefined in a file (tag 0, which is also how an old file's null pointer reads),
   * for an entry that isn't Optional, is an issue: the entry stays unset. A Pointer entry
   * is no exception. writeBag never writes one now, so the bytes are made here. */
  BytesWriter out;
  const char *const names4[] = {"n", "m", "p", "q"};
  out.u32(4);
  for (const char *name : names4) {
    out.str(name);
    out.u8(uint8_t(ValueTag::Undefined));
    out.endSection(out.beginSection());
  }
  test_assert(out.status().ok());
  Runtime rt;
  NameTable names;
  ValueCodec codec(rt, &names);
  const Vector<uint8_t> bytes = out.take();
  PropertyBag bag;
  test_assert(bag.add(PropertyDef::intProp("n")).ok());
  test_assert(bag.add(optional(PropertyDef::intProp("m"))).ok());
  test_assert(bag.add(PropertyDef::pointerProp("p", StructId())).ok());
  test_assert(bag.add(optional(PropertyDef::pointerProp("q", StructId()))).ok());
  BytesReader in({bytes.data(), size_t(bytes.size())});
  Vector<BagIssue> issues;
  readBag(in, bag, codec, issues);
  test_assert(in.ok() && issues.size() == 2 && strcmp(issues[0].name.c_str(), "n") == 0 &&
              strcmp(issues[1].name.c_str(), "p") == 0);
  test_assert(issues[0].why.code() == StatusCode::InvalidArgument &&
              issues[1].why.code() == StatusCode::InvalidArgument);
  test_assert(!bag.wasSet(0) && bag.value(0) == PropValue::ofInt(0));
  test_assert(!bag.wasSet(2) && bag.value(2).isUndefined() && bag.isRequired(2));
  /* An Optional entry takes it. */
  test_assert(!bag.wasSet(1) && bag.value(1).isUndefined());
  test_assert(!bag.wasSet(3) && bag.givenUnset(3));
}

int main()
{
  test_validate();
  test_coerce();
  test_bag_states();
  test_absent_fields();
  test_missing_fields();
  test_coerce_with_runtime();
  test_copy_entry();
  test_read_bag();
  return test_end();
}
