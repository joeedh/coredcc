/* List, Struct and Bytes values, and the defs that take them. */

#include "coredcc/base/bytes.h"
#include "coredcc/base/text.h"
#include "coredcc/props/bag.h"
#include "coredcc/props/def.h"
#include "coredcc/props/value.h"
#include "coredcc/props/value_io.h"

#include "litestl/tests/test_util.h"
#include "litestl/util/alloc.h"

#include <cstdio>
#include <cstring>
#include <string>

test_init;

using namespace coredcc;
using litestl::util::Vector;
using Field = PropValue::Field;

static bool hasMsg(const Status &s, const char *needle)
{
  if (strstr(s.message(), needle)) {
    return true;
  }
  fprintf(stderr, "message was: %s\n", s.message());
  return false;
}

static litestl::util::string ls(const char *s)
{
  return litestl::util::string(s);
}

static PropValue list(std::initializer_list<PropValue> items)
{
  Vector<PropValue> v;
  for (const PropValue &p : items) {
    v.append(p);
  }
  return PropValue::ofList(std::move(v));
}

static PropValue stop(double position, double r)
{
  Vector<Field> f;
  f.append({ls("position"), PropValue::ofFloat(position)});
  f.append({ls("color"), PropValue::ofVec4(r, 0, 0, 1)});
  return PropValue::ofStruct(std::move(f));
}

static void test_making()
{
  static_assert(sizeof(PropValue) == 48);
  const PropValue l = list({PropValue::ofInt(3), PropValue::ofString("x")});
  test_assert(l.type() == PropValue::Type::List && l.listSize() == 2);
  test_assert(l.listItem(0) == PropValue::ofInt(3));
  test_assert(l.listItem(1) == PropValue::ofString("x"));
  test_assert(l.depth() == 1 && !l.holdsPointer() && l.componentCount() == 0);
  test_assert(list({}).listSize() == 0 && list({}).depth() == 1);

  const PropValue s = stop(0.5, 1);
  test_assert(s.type() == PropValue::Type::Struct && s.structSize() == 2);
  test_assert(strcmp(s.structName(1).c_str(), "color") == 0);
  test_assert(s.structValue(0) == PropValue::ofFloat(0.5));
  test_assert(s.fieldIndex("color") == 1 && s.fieldIndex("colour") == -1);
  test_assert(*s.field("position") == PropValue::ofFloat(0.5) && !s.field("nope"));

  const uint8_t raw[3] = {0x00, 0xff, 0x10};
  const PropValue b = PropValue::ofBytes(raw);
  test_assert(b.type() == PropValue::Type::Bytes && b.asBytes().size() == 3);
  test_assert(b.asBytes()[1] == 0xff && b.depth() == 0);
  test_assert(b.tryBytes() && !l.tryBytes() && PropValue::ofBytes({}).asBytes().empty());

  /* Numbers in one call, both ways. */
  const double nums[3] = {1.5, 2, -3};
  const PropValue n = PropValue::ofNumbers(nums);
  double back[3] = {};
  test_assert(n.listSize() == 3 && n.listNumbers(back) && back[0] == 1.5 && back[2] == -3);
  const int64_t ints[2] = {INT64_MAX, -7};
  const PropValue i = PropValue::ofInts(ints);
  int64_t iback[2] = {};
  test_assert(i.listInts(iback) && iback[0] == INT64_MAX && iback[1] == -7);
  double asDouble[2] = {};
  test_assert(i.listNumbers(asDouble) && asDouble[1] == -7.0);
  int64_t wrong[3] = {};
  test_assert(!n.listInts(wrong)); /* Floats aren't Ints */
  double two[2] = {};
  test_assert(!l.listNumbers(two)); /* a String item */

  /* A list of lists and a struct in a struct. */
  const PropValue nested = list({l, list({s})});
  test_assert(nested.depth() == 3 && nested.listItem(1).listItem(0) == s);
  StableRef r;
  r.owner = OwnerKey::ofRuntime(0x10);
  r.key.append(KeySegment::member("x"));
  const PropValue withRef = list({list({PropValue::ofPointer(r)})});
  test_assert(withRef.holdsPointer() && PropValue::ofPointer(r).holdsPointer());
  test_assert(!nested.holdsPointer() && !PropValue::ofInt(1).holdsPointer());
}

static void test_sharing()
{
  const size_t before = litestl::alloc::getMemorySize();
  auto held = [before]() { return litestl::alloc::getMemorySize() - before; };
  {
    const double nums[4] = {1, 2, 3, 4};
    PropValue a = PropValue::ofNumbers(nums);
    const size_t one = held();
    PropValue b = a; /* a count, not a copy */
    test_assert(held() == one && a.sharesPayload(b) && a == b);
    PropValue c = std::move(b);
    test_assert(held() == one && b.isUndefined() && c.sharesPayload(a));
    b = c;
    c = PropValue::ofInt(1);
    test_assert(held() == one && b.sharesPayload(a));
    a = PropValue();
    test_assert(held() == one && b.listSize() == 4); /* the last holder keeps it */
    PropValue outer = list({b, b});
    test_assert(outer.listItem(0).sharesPayload(b));
    b = PropValue();
    test_assert(outer.listItem(1).listItem(3) == PropValue::ofFloat(4));
    /* An equal value made apart doesn't share, and is equal all the same. */
    PropValue apart = PropValue::ofNumbers(nums);
    test_assert(!apart.sharesPayload(outer.listItem(0)) && apart == outer.listItem(0));
    test_assert(!PropValue::ofInt(1).sharesPayload(PropValue::ofInt(1)));
  }
  test_assert(held() == 0);
  {
    PropValue s = stop(0.25, 1);
    PropValue t = s;
    const uint8_t raw[2] = {1, 2};
    PropValue y = PropValue::ofBytes(raw);
    PropValue z = y;
    test_assert(s.sharesPayload(t) && y.sharesPayload(z) && !s.sharesPayload(y));
    y = s; /* another compound type takes the place: the old payload is dropped as bytes */
    test_assert(y.sharesPayload(t) && z.asBytes().size() == 2);
  }
  test_assert(held() == 0);
  test_assert(list({}).heapBytes() > 0 && list({}).deepBytes() == list({}).heapBytes());
  const PropValue big = list({PropValue::ofString("abcd"), PropValue::ofInt(1)});
  test_assert(big.deepBytes() >=
              big.heapBytes() + 2 * sizeof(PropValue) + sizeof(litestl::util::string) + 4);
}

static void test_equality_hash_text()
{
  const PropValue a = list({PropValue::ofInt(1), PropValue::ofFloat(2)});
  const PropValue b = list({PropValue::ofInt(1), PropValue::ofFloat(2)});
  const PropValue c = list({PropValue::ofInt(1), PropValue::ofInt(2)});
  test_assert(a == b && a.computeHash() == b.computeHash());
  test_assert(a != c && a.computeHash() != c.computeHash());
  test_assert(a != list({PropValue::ofInt(1)}) && list({}) == list({}));
  test_assert(list({}) != PropValue::ofStruct({}) && list({}) != PropValue::ofBytes({}));
  test_assert(list({}).computeHash() != PropValue::ofStruct({}).computeHash());
  /* [[1], 2] and [[1, 2]] */
  test_assert(list({list({PropValue::ofInt(1)}), PropValue::ofInt(2)}) !=
              list({list({PropValue::ofInt(1), PropValue::ofInt(2)})}));

  /* A struct's order and names count. */
  Vector<Field> f1, f2, f3;
  f1.append({ls("a"), PropValue::ofInt(1)});
  f1.append({ls("b"), PropValue::ofInt(2)});
  f2.append({ls("b"), PropValue::ofInt(2)});
  f2.append({ls("a"), PropValue::ofInt(1)});
  f3.append({ls("a"), PropValue::ofInt(1)});
  f3.append({ls("c"), PropValue::ofInt(2)});
  const PropValue s1 = PropValue::ofStruct(std::move(f1));
  const PropValue s2 = PropValue::ofStruct(std::move(f2));
  const PropValue s3 = PropValue::ofStruct(std::move(f3));
  test_assert(s1 == s1 && s1 != s2 && s1 != s3);
  test_assert(s1.computeHash() != s2.computeHash() && s1.computeHash() != s3.computeHash());
  test_assert(stop(0.5, 1) == stop(0.5, 1) && stop(0.5, 1) != stop(0.5, 0));
  test_assert(stop(0.5, 1).approxEqual(stop(0.5, 1), 1e-9));

  const uint8_t x[3] = {1, 2, 3}, y[3] = {1, 2, 4};
  test_assert(PropValue::ofBytes(x) == PropValue::ofBytes(x));
  test_assert(PropValue::ofBytes(x) != PropValue::ofBytes(y));
  test_assert(PropValue::ofBytes(x) != PropValue::ofBytes({x, 2}));
  test_assert(PropValue::ofBytes(x).computeHash() != PropValue::ofBytes(y).computeHash());

  test_assert(a.toString() == "[1, 2]" && list({}).toString() == "[]");
  test_assert(stop(0.5, 1).toString() == "{position=0.5 color=(1, 0, 0, 1)}");
  Vector<Field> odd;
  odd.append({ls("my name"), PropValue::ofBool(true)});
  test_assert(PropValue::ofStruct(std::move(odd)).toString() == "{\"my name\"=true}");
  const uint8_t raw[3] = {0x00, 0xff, 0x10};
  test_assert(PropValue::ofBytes(raw).toString() == "x\"00ff10\"");
  test_assert(PropValue::ofBytes({}).toString() == "x\"\"");
  /* Long ones are cut, with the count. */
  Vector<PropValue> many;
  for (int i = 0; i < 100; i++) {
    many.append(PropValue::ofInt(i));
  }
  const std::string text = PropValue::ofList(std::move(many)).toString();
  test_assert(text.find("63, ... (100 items)]") != std::string::npos);
  test_assert(text.find("64,") == std::string::npos);
  uint8_t lots[40] = {};
  test_assert(PropValue::ofBytes(lots).toString().find("\"... (40 bytes)") !=
              std::string::npos);
  test_assert(strcmp(propValueTypeName(PropValue::Type::Struct), "Struct") == 0);
  test_assert(strcmp(propKindName(PropKind::StructValue), "StructValue") == 0);
  test_assert(valueTypeFor(PropKind::StructValue) == PropValue::Type::Struct);
  test_assert(valueTypeFor(PropKind::List) == PropValue::Type::List);
  test_assert(valueTypeFor(PropKind::Bytes) == PropValue::Type::Bytes);
}

static void test_limits()
{
  /* 32 levels can be made, and 33 are an error from the checked maker. */
  PropValue v = list({});
  for (int i = 1; i < kValueMaxDepth; i++) {
    v = list({v});
  }
  test_assert(v.depth() == kValueMaxDepth);
  Vector<PropValue> one;
  one.append(v);
  Result<PropValue> deeper = PropValue::makeList(std::move(one));
  test_assert(deeper.status().code() == StatusCode::OutOfRange &&
              hasMsg(deeper.status(), "more than 32 levels"));
  Vector<Field> f;
  f.append({ls("inner"), v});
  test_assert(PropValue::makeStruct(std::move(f)).status().code() ==
              StatusCode::OutOfRange);
  /* A struct counts as a level too. */
  PropValue s = PropValue::ofStruct({});
  for (int i = 1; i < kValueMaxDepth; i++) {
    Vector<Field> in;
    in.append({ls("in"), s});
    s = PropValue::ofStruct(std::move(in));
  }
  test_assert(s.depth() == kValueMaxDepth);

  /* Names: unique, not empty, without a NUL. An error, never a failed check. */
  Vector<Field> twice;
  twice.append({ls("a"), PropValue::ofInt(1)});
  twice.append({ls("b"), PropValue::ofInt(2)});
  twice.append({ls("a"), PropValue::ofInt(3)});
  Result<PropValue> dup = PropValue::makeStruct(std::move(twice));
  test_assert(dup.status().code() == StatusCode::InvalidArgument &&
              hasMsg(dup.status(), "two fields called \"a\""));
  Vector<Field> empty;
  empty.append({ls(""), PropValue::ofInt(1)});
  test_assert(PropValue::makeStruct(std::move(empty)).status().code() ==
              StatusCode::InvalidArgument);
  /* A name with a NUL is refused too; lsString() won't make one to test it with. */
  /* A value's parts are counted where they are held, so sharing a payload can't make a
   * value that is small in memory and vast to write: each list here holds the one
   * before 64 times. */
  PropValue shared = list({PropValue::ofInt(1)});
  test_assert(shared.partCount() == 1 && PropValue::ofInt(1).partCount() == 0);
  Result<PropValue> grown = shared;
  int levels = 0;
  while (grown.ok() && levels < 8) {
    Vector<PropValue> same;
    for (int i = 0; i < 64; i++) {
      same.append(*grown);
    }
    grown = PropValue::makeList(std::move(same));
    levels++;
  }
  /* 64^4 is 2^24 parts and fits; 64^5 is past 2^26. */
  test_assert(levels == 5 && grown.status().code() == StatusCode::OutOfRange &&
              hasMsg(grown.status(), "more than 2^26"));
  Vector<Field> sf;
  sf.append({ls("a"), list({PropValue::ofInt(1), PropValue::ofInt(2)})});
  sf.append({ls("b"), PropValue::ofInt(3)});
  test_assert(PropValue::ofStruct(std::move(sf)).partCount() == 4);

  /* Many fields, all different: the check isn't quadratic. */
  Vector<Field> wide;
  for (int i = 0; i < 20000; i++) {
    wide.append({ls(("f" + std::to_string(i)).c_str()), PropValue::ofInt(i)});
  }
  Result<PropValue> w = PropValue::makeStruct(std::move(wide));
  test_assert(w.ok() && w->structSize() == 20000 && w->fieldIndex("f19999") == 19999);
}

static PropertyDef stopDef(const char *name)
{
  Vector<PropertyDef> fields;
  fields.append(PropertyDef::floatProp("position").range(0, 1));
  fields.append(PropertyDef::vecProp("color", 4).defaultValue(PropValue::ofVec4(0, 0, 0, 1)));
  return PropertyDef::structProp(name, std::move(fields));
}

static void test_defs()
{
  const PropertyDef faces = PropertyDef::listProp("faces", PropertyDef::intProp("face"));
  test_assert(faces.validate().ok() && faces.kind() == PropKind::List);
  test_assert(strcmp(faces.listMeta()->item->apiName().c_str(), "item") == 0);
  test_assert(faces.defaultValue() == list({}));
  test_assert(!faces.holdsPointer() && !faces.holdsEnum());

  const PropertyDef st = stopDef("stop");
  test_assert(st.validate().ok() && st.structMeta()->count() == 2);
  test_assert(st.structMeta()->find("color") && !st.structMeta()->find("colour"));
  /* The default is the fields' defaults. */
  test_assert(st.defaultValue().structValue(0) == PropValue::ofFloat(0));
  test_assert(st.defaultValue().structValue(1) == PropValue::ofVec4(0, 0, 0, 1));

  const PropertyDef ramp = PropertyDef::listProp("stops", stopDef("stop")).countRange(1, 8);
  /* The empty default is under the count range, and validate says so. */
  test_assert(hasMsg(ramp.validate(), "bad default value"));
  /* Not for a command input or output, which must be given or set: nor for an item or a
   * field without a default of its own (script-inputs O5). An explicit one is checked. */
  test_assert(ramp.validate(DefUse::CommandIo).ok());
  test_assert(hasMsg(PropertyDef(ramp).defaultValue(list({})).validate(DefUse::CommandIo),
                     "bad default value"));
  Vector<PropertyDef> holder;
  holder.append(PropertyDef(ramp));
  const PropertyDef inStruct = PropertyDef::structProp("holder", std::move(holder));
  test_assert(hasMsg(inStruct.validate(), "bad default value"));
  test_assert(inStruct.validate(DefUse::CommandIo).ok());
  const PropertyDef ramp2 = PropertyDef(ramp).defaultValue(list({stop(0, 0)}));
  test_assert(ramp2.validate().ok());

  const PropertyDef key = PropertyDef::bytesProp("key").maxSize(4).format("image/png");
  test_assert(key.validate().ok() && key.bytesMeta()->maxSize == 4);
  test_assert(strcmp(key.bytesMeta()->format.c_str(), "image/png") == 0);

  /* sameAs looks into item and field defs. */
  test_assert(faces.sameAs(PropertyDef::listProp("faces", PropertyDef::intProp("x"))));
  test_assert(!faces.sameAs(PropertyDef::listProp("faces", PropertyDef::floatProp("x"))));
  test_assert(
      !faces.sameAs(PropertyDef::listProp("faces", PropertyDef::intProp("x").range(0, 9))));
  test_assert(!faces.sameAs(PropertyDef(faces).countRange(0, 3)));
  test_assert(st.sameAs(stopDef("stop")));
  Vector<PropertyDef> other;
  other.append(PropertyDef::floatProp("position").range(0, 2));
  other.append(PropertyDef::vecProp("color", 4).defaultValue(PropValue::ofVec4(0, 0, 0, 1)));
  test_assert(!st.sameAs(PropertyDef::structProp("stop", std::move(other))));
  test_assert(!key.sameAs(PropertyDef::bytesProp("key").maxSize(4)));

  /* What validate refuses. */
  test_assert(hasMsg(PropertyDef(PropKind::List, "bare").validate(), "needs an item def"));
  test_assert(hasMsg(
      PropertyDef::listProp("l", PropertyDef::collectionProp("c", StructId{1})).validate(),
      "can't be a Collection"));
  test_assert(hasMsg(PropertyDef::listProp("l",
                                           PropertyDef::intProp("i").dynamic(
                                               [](PropertyDef &, const void *) {}))
                         .validate(),
                     "can't be dynamic"));
  test_assert(hasMsg(
      PropertyDef::listProp("l", PropertyDef::intProp("i").range(5, 1)).validate(),
      "the item def: property 'item': the hard range is empty"));
  test_assert(hasMsg(PropertyDef(faces).countRange(3, 2).validate(), "count range"));
  test_assert(hasMsg(PropertyDef(faces).countRange(-1, 2).validate(), "count range"));
  Vector<PropertyDef> same;
  same.append(PropertyDef::intProp("a"));
  same.append(PropertyDef::floatProp("a"));
  test_assert(hasMsg(PropertyDef::structProp("s", std::move(same)).validate(),
                     "two fields are called 'a'"));
  test_assert(hasMsg(PropertyDef::bytesProp("b").maxSize(-1).validate(), "maxSize"));
  /* A Pointer item must be Optional, at any depth. One that is, is a def like another:
   * what would keep such a value refuses it, not validate. */
  test_assert(
      hasMsg(PropertyDef::listProp("l", PropertyDef::pointerProp("p", StructId{})).validate(),
             "a Pointer item def must be Optional"));
  const PropertyDef optPtr =
      PropertyDef::pointerProp("p", StructId{}).access(PropAccess::Optional);
  test_assert(PropertyDef::listProp("l", optPtr).validate().ok());
  Vector<PropertyDef> withPtr;
  withPtr.append(PropertyDef::listProp("targets", PropertyDef::pointerProp("p", StructId{})));
  const PropertyDef deepPtr = PropertyDef::structProp("s", std::move(withPtr));
  test_assert(deepPtr.holdsPointer() && !deepPtr.validate().ok());
  Vector<PropertyDef> withOpt;
  withOpt.append(PropertyDef::listProp("targets", optPtr));
  const PropertyDef deepOpt = PropertyDef::structProp("s", std::move(withOpt));
  test_assert(deepOpt.holdsPointer() && deepOpt.validate().ok());
  /* Too deep. */
  PropertyDef deep = PropertyDef::intProp("i");
  for (int i = 0; i < kValueMaxDepth + 1; i++) {
    deep = PropertyDef::listProp("l", std::move(deep));
  }
  test_assert(!deep.validate().ok());
  PropertyDef modes = PropertyDef::listProp(
      "modes", PropertyDef::enumProp("mode").item("A", 0).item("B", 1));
  test_assert(modes.holdsEnum() && modes.validate().ok());
}

static void test_coerce_list()
{
  const PropertyDef faces =
      PropertyDef::listProp("faces", PropertyDef::intProp("face").range(0, 100));
  /* One that conforms comes back as it is, payload and all. */
  const PropValue ok = list({PropValue::ofInt(3), PropValue::ofInt(7)});
  Result<PropValue> r = coerce(faces, ok);
  test_assert(r.ok() && r->sharesPayload(ok));
  /* Floats that hold integers become Ints; out of range is clamped. */
  r = coerce(faces, list({PropValue::ofFloat(3), PropValue::ofInt(500)}));
  test_assert(r.ok() && *r == list({PropValue::ofInt(3), PropValue::ofInt(100)}));
  /* A change in the middle keeps the items before it. */
  r = coerce(faces, list({PropValue::ofInt(1), PropValue::ofInt(2), PropValue::ofFloat(9)}));
  test_assert(r.ok() &&
              *r == list({PropValue::ofInt(1), PropValue::ofInt(2), PropValue::ofInt(9)}));
  /* An error names the index. */
  r = coerce(faces, list({PropValue::ofInt(1), PropValue::ofString("x")}));
  test_assert(r.status().code() == StatusCode::TypeMismatch &&
              hasMsg(r.status(), "faces[1]: expected Int, got String"));
  test_assert(coerce(faces, PropValue::ofInt(1)).status().code() ==
              StatusCode::TypeMismatch);
  test_assert(hasMsg(coerce(faces, PropValue::ofString("1")).status(),
                     "faces: expected List, got String"));
  /* A script's short array of numbers arrives as a vector. */
  r = coerce(faces, PropValue::ofVec3(1, 2, 3));
  test_assert(r.ok() &&
              *r == list({PropValue::ofInt(1), PropValue::ofInt(2), PropValue::ofInt(3)}));
  test_assert(hasMsg(coerce(faces, PropValue::ofVec2(1, 2.5)).status(), "faces[1]:"));
  test_assert(!coerce(faces, PropValue::ofQuat(0, 0, 0, 1)).ok());
  const PropertyDef weights = PropertyDef::listProp("w", PropertyDef::floatProp("x"));
  double m[16] = {};
  m[15] = 4;
  r = coerce(weights, PropValue::ofComponents(PropValue::Type::Mat4, m));
  test_assert(r.ok() && r->listSize() == 16 && r->listItem(15) == PropValue::ofFloat(4));
  /* Not into a list of vectors: that would be three vectors by broadcast. */
  const PropertyDef points = PropertyDef::listProp("points", PropertyDef::vecProp("p", 3));
  test_assert(coerce(points, PropValue::ofVec3(1, 2, 3)).status().code() ==
              StatusCode::TypeMismatch);
  r = coerce(points, list({PropValue::ofVec3(1, 2, 3), PropValue::ofFloat(5)}));
  test_assert(r.ok() && r->listItem(1) == PropValue::ofVec3(5, 5, 5));
  /* Into a list of enums and of bools, which a script reads as numbers. */
  const PropertyDef modes = PropertyDef::listProp(
      "modes", PropertyDef::enumProp("mode").item("A", 0).item("B", 1).item("C", 2));
  r = coerce(modes, PropValue::ofVec3(2, 0, 1));
  test_assert(r.ok() && r->listItem(0) == PropValue::ofEnum(2));
  test_assert(hasMsg(coerce(modes, PropValue::ofVec2(0, 9)).status(), "modes[1]:"));
  r = coerce(modes, list({PropValue::ofString("C"), PropValue::ofEnum(1)}));
  test_assert(r.ok() && *r == list({PropValue::ofEnum(2), PropValue::ofEnum(1)}));
  Status miss = coerce(modes, list({PropValue::ofString("D")})).status();
  test_assert(miss.code() == StatusCode::NotFound && hasMsg(miss, "modes[0]: no item 'D'"));
  const PropertyDef bits = PropertyDef::listProp("bits", PropertyDef::boolProp("b"));
  r = coerce(bits, PropValue::ofVec2(1, 0));
  test_assert(r.ok() && *r == list({PropValue::ofBool(true), PropValue::ofBool(false)}));

  /* The count range. */
  const PropertyDef some = PropertyDef(faces).countRange(1, 2);
  test_assert(coerce(some, list({})).status().code() == StatusCode::OutOfRange);
  test_assert(hasMsg(coerce(some, PropValue::ofVec3(1, 2, 3)).status(),
                     "3 items, and it takes 1 to 2"));
  test_assert(coerce(some, list({PropValue::ofInt(1)})).ok());

  /* Lists of lists. */
  const PropertyDef grid = PropertyDef::listProp("grid", PropertyDef(faces));
  const PropValue rows = list({ok, list({})});
  r = coerce(grid, rows);
  test_assert(r.ok() && r->sharesPayload(rows));
  test_assert(hasMsg(coerce(grid, list({ok, list({PropValue::ofBool(true)})})).status(),
                     "grid[1][0]: expected Int, got Bool"));
}

static void test_coerce_struct()
{
  const PropertyDef st = stopDef("stop");
  const PropValue ok = stop(0.5, 1);
  Result<PropValue> r = coerce(st, ok);
  test_assert(r.ok() && r->sharesPayload(ok));
  /* A missing field gets its default; the def's order wins. */
  Vector<Field> part;
  part.append({ls("color"), PropValue::ofVec4(1, 1, 1, 1)});
  r = coerce(st, PropValue::ofStruct(std::move(part)));
  test_assert(r.ok() && r->structSize() == 2 && strcmp(r->structName(0).c_str(), "position") == 0);
  test_assert(r->structValue(0) == PropValue::ofFloat(0));
  Vector<Field> swapped;
  swapped.append({ls("color"), PropValue::ofVec4(1, 0, 0, 1)});
  swapped.append({ls("position"), PropValue::ofFloat(0.5)});
  r = coerce(st, PropValue::ofStruct(std::move(swapped)));
  test_assert(r.ok() && *r == ok);
  test_assert(coerce(st, PropValue::ofStruct({})).ok());
  /* A field is coerced by its def. */
  r = coerce(st, stop(7, 1));
  test_assert(r.ok() && r->structValue(0) == PropValue::ofFloat(1));
  /* A field the def lacks is an error that names it. */
  Vector<Field> extra;
  extra.append({ls("positon"), PropValue::ofFloat(0.5)});
  Status e = coerce(st, PropValue::ofStruct(std::move(extra))).status();
  test_assert(e.code() == StatusCode::InvalidArgument && hasMsg(e, "stop: no field \"positon\""));
  test_assert(e.suggestions().size() > 0);
  /* An error inside names the place. */
  Vector<Field> bad;
  bad.append({ls("position"), PropValue::ofString("x")});
  test_assert(hasMsg(coerce(st, PropValue::ofStruct(std::move(bad))).status(),
                     "stop.position: expected Float, got String"));
  test_assert(coerce(st, list({})).status().code() == StatusCode::TypeMismatch);

  const PropertyDef ramp = PropertyDef::listProp("stops", stopDef("stop"));
  const PropValue stops = list({stop(0, 0), stop(1, 1)});
  r = coerce(ramp, stops);
  test_assert(r.ok() && r->sharesPayload(stops));
  Vector<Field> nan;
  nan.append({ls("position"), PropValue::ofFloat(NAN)});
  Status inner = coerce(ramp, list({stop(0, 0), PropValue::ofStruct(std::move(nan))})).status();
  test_assert(inner.code() == StatusCode::OutOfRange &&
              hasMsg(inner, "stops[1].position: NaN is not a value"));
  /* One stop out of range rebuilds the list, and the others are the same values. */
  r = coerce(ramp, list({stop(0, 0), stop(3, 1)}));
  test_assert(r.ok() && r->listItem(1).structValue(0) == PropValue::ofFloat(1));
  test_assert(r->listItem(0) == stop(0, 0));
}

static void test_coerce_bytes_and_keys()
{
  const PropertyDef key = PropertyDef::bytesProp("key").maxSize(2);
  const uint8_t raw[3] = {1, 2, 3};
  const PropValue two = PropValue::ofBytes({raw, 2});
  Result<PropValue> r = coerce(key, two);
  test_assert(r.ok() && r->sharesPayload(two));
  test_assert(hasMsg(coerce(key, PropValue::ofBytes(raw)).status(), "3 bytes, and it takes 2"));
  test_assert(coerce(key, PropValue::ofString("ab")).status().code() ==
              StatusCode::TypeMismatch);

  /* Flags take a list of their keys, as a script's array of strings arrives. */
  const PropertyDef flags = PropertyDef::flagsProp("flags").item("A", 1).item("B", 2).item("C", 4);
  r = coerce(flags, list({PropValue::ofString("A"), PropValue::ofString("C")}));
  test_assert(r.ok() && *r == PropValue::ofFlags(5));
  r = coerce(flags, list({}));
  test_assert(r.ok() && *r == PropValue::ofFlags(0));
  test_assert(coerce(flags, list({PropValue::ofString("D")})).status().code() ==
              StatusCode::NotFound);
  test_assert(coerce(flags, list({PropValue::ofString("")})).status().code() ==
              StatusCode::NotFound);
  test_assert(coerce(flags, list({PropValue::ofString("A|B")})).status().code() ==
              StatusCode::NotFound);
  test_assert(coerce(flags, list({PropValue::ofInt(1)})).status().code() ==
              StatusCode::TypeMismatch);
  r = coerce(flags, PropValue::ofString("A|B")); /* the joined string stays */
  test_assert(r.ok() && *r == PropValue::ofFlags(3));

  /* An Enum takes a list of one key, and no other list. */
  const PropertyDef mode = PropertyDef::enumProp("mode").item("A", 0).item("B", 1);
  r = coerce(mode, list({PropValue::ofString("B")}));
  test_assert(r.ok() && *r == PropValue::ofEnum(1));
  test_assert(!coerce(mode, list({})).ok());
  test_assert(!coerce(mode, list({PropValue::ofString("A"), PropValue::ofString("B")})).ok());
  test_assert(!coerce(mode, list({PropValue::ofInt(1)})).ok());

  /* The other kinds take none of the three. */
  test_assert(!coerce(PropertyDef::vecProp("v", 3), PropValue::ofNumbers({})).ok());
  const double three[3] = {1, 2, 3};
  test_assert(!coerce(PropertyDef::vecProp("v", 3), PropValue::ofNumbers(three)).ok());
  test_assert(!coerce(PropertyDef::stringProp("s"), list({PropValue::ofString("a")})).ok());
  test_assert(!coerce(PropertyDef::intProp("i"), PropValue::ofBytes({})).ok());
}

static void test_bag_and_files()
{
  PropertyBag bag;
  test_assert(bag.add(PropertyDef::listProp("faces", PropertyDef::intProp("f"))).ok());
  test_assert(bag.add(stopDef("stop")).ok());
  test_assert(bag.add(PropertyDef::bytesProp("key")).ok());
  test_assert(
      !bag.add(PropertyDef::listProp("refs", PropertyDef::pointerProp("p", StructId{}))).ok());
  const int64_t ids[3] = {3, 7, 12};
  test_assert(bag.set("faces", PropValue::ofInts(ids)).ok());
  test_assert(bag.set("stop", stop(0.5, 1)).ok());
  const uint8_t raw[2] = {9, 8};
  test_assert(bag.set("key", PropValue::ofBytes(raw)).ok());
  test_assert(bag.value(0).listSize() == 3 && bag.value(1) == stop(0.5, 1));
  test_assert(bag.value(2).asBytes()[0] == 9);
  test_assert(hasMsg(bag.set("faces", list({PropValue::ofBool(true)})), "faces[0]"));
  test_assert(bag.value(0).listSize() == 3); /* a refused set leaves the value */
  /* A copy of the bag shares the payloads. */
  PropertyBag copy = bag;
  test_assert(copy.value(0).sharesPayload(bag.value(0)));

  /* In a file, and back. */
  Runtime rt;
  NameTable names;
  ValueCodec codec(rt, &names);
  BytesWriter out;
  writeBag(out, bag, codec);
  test_assert(out.status().ok());
  const litestl::util::Vector<uint8_t> bytes = out.take();
  PropertyBag back;
  test_assert(back.add(PropertyDef::listProp("faces", PropertyDef::intProp("f"))).ok());
  test_assert(back.add(stopDef("stop")).ok());
  test_assert(back.add(PropertyDef::bytesProp("key")).ok());
  BytesReader in({bytes.data(), size_t(bytes.size())});
  litestl::util::Vector<BagIssue> issues;
  readBag(in, back, codec, issues);
  test_assert(in.ok() && issues.size() == 0);
  for (int i = 0; i < 3; i++) {
    test_assert(back.wasSet(i) && back.value(i) == bag.value(i));
  }
}

/* A codec that counts what readers say they will allocate, and refuses past a limit. */
struct CountingCodec : ValueCodec {
  using ValueCodec::ValueCodec;
  uint64_t charged = 0;
  uint64_t limit = UINT64_MAX;
  void charge(BytesReader &in, uint64_t bytes) override
  {
    charged += bytes;
    if (charged > limit) {
      in.fail(StatusCode::OutOfRange, "over the limit");
    }
  }
};

static void test_value_bytes()
{
  Runtime rt;
  NameTable names;
  CountingCodec codec(rt, &names);
  const auto bytesOf = [&](const PropValue &v) {
    BytesWriter w;
    writeValue(w, v, codec);
    test_assert(w.status().ok());
    return w.take();
  };
  const auto golden = [&](const PropValue &v, std::initializer_list<int> want) {
    const litestl::util::Vector<uint8_t> got = bytesOf(v);
    bool same = size_t(got.size()) == want.size();
    int i = 0;
    for (const int b : want) {
      same = same && got[i++] == uint8_t(b);
    }
    if (!same) {
      fprintf(stderr, "bytes were:");
      for (const uint8_t b : got) {
        fprintf(stderr, " %d", int(b));
      }
      fprintf(stderr, "\n");
    }
    BytesReader in({got.data(), size_t(got.size())});
    const PropValue back = readValue(in, codec);
    return same && in.ok() && in.atEnd() && back == v;
  };
  /* A list: 13, a count, then each item as its tag and body. */
  test_assert(golden(list({PropValue::ofInt(5), PropValue::ofBool(true)}),
                     {13, 2, 0, 0, 0, 2, 5, 0, 0, 0, 0, 0, 0, 0, 1, 1}));
  test_assert(golden(list({}), {13, 0, 0, 0, 0}));
  /* A struct: 14, a count, then each field as a name, a tag and a body. */
  Vector<Field> f;
  f.append({ls("on"), PropValue::ofBool(true)});
  f.append({ls("l"), list({PropValue()})});
  test_assert(golden(PropValue::ofStruct(std::move(f)),
                     {14, 2, 0, 0, 0, 2, 0, 0, 0, 'o', 'n', 1, 1,
                      1,  0, 0, 0, 'l', 13, 1, 0, 0, 0, 0}));
  /* Bytes: 15, a length, the bytes. */
  const uint8_t raw[3] = {0x00, 0xff, 0x10};
  test_assert(golden(PropValue::ofBytes(raw), {15, 3, 0, 0, 0, 0, 255, 16}));
  test_assert(golden(PropValue::ofBytes({}), {15, 0, 0, 0, 0}));
  test_assert(isKnownValueTag(15) && !isKnownValueTag(16));

  /* Every shape, there and back. */
  double m[16] = {};
  m[3] = 7;
  const PropValue all = list({
      PropValue(),
      PropValue::ofFloat(0.5),
      PropValue::ofString("text"),
      PropValue::ofVec3(1, 2, 3),
      PropValue::ofComponents(PropValue::Type::Mat4, m),
      PropValue::ofQuat(0, 0, 0, 1),
      PropValue::ofEnum(3),
      PropValue::ofFlags(5),
      stop(0.5, 1),
      list({list({}), PropValue::ofBytes(raw)}),
  });
  const litestl::util::Vector<uint8_t> packed = bytesOf(all);
  BytesReader in({packed.data(), size_t(packed.size())});
  codec.charged = 0;
  test_assert(readValue(in, codec) == all && in.ok() && in.atEnd());
  /* What it said it would allocate covers the values it made. */
  test_assert(codec.charged >= 13 * sizeof(PropValue));

  /* A big list is charged before it is made, and refused past the limit. */
  litestl::util::Vector<PropValue> many;
  for (int i = 0; i < 1000; i++) {
    many.append(PropValue::ofInt(i));
  }
  const litestl::util::Vector<uint8_t> big = bytesOf(PropValue::ofList(std::move(many)));
  BytesReader bigIn({big.data(), size_t(big.size())});
  codec.charged = 0;
  codec.limit = 1000 * sizeof(PropValue) - 1;
  test_assert(readValue(bigIn, codec).isUndefined() &&
              bigIn.status().code() == StatusCode::OutOfRange);
  codec.limit = UINT64_MAX;
  /* Bytes are charged too. */
  litestl::util::Vector<uint8_t> thousand;
  thousand.resize(1000);
  const litestl::util::Vector<uint8_t> blob =
      bytesOf(PropValue::ofBytes({thousand.data(), size_t(1000)}));
  BytesReader blobIn({blob.data(), size_t(blob.size())});
  codec.charged = 0;
  codec.limit = 999;
  test_assert(readValue(blobIn, codec).isUndefined() &&
              blobIn.status().code() == StatusCode::OutOfRange);
  codec.limit = UINT64_MAX;
  /* A field's name with a NUL in it is an error, not a failed check. */
  const uint8_t nul[] = {14, 1, 0, 0, 0, 2, 0, 0, 0, 'a', 0, 0};
  BytesReader nulIn(nul);
  test_assert(readValue(nulIn, codec).isUndefined() &&
              nulIn.status().code() == StatusCode::InvalidArgument);
  /* A count the bytes can't hold is refused by the reader, whatever the budget. */
  const uint8_t lie[] = {13, 255, 255, 255, 127, 2};
  BytesReader lieIn(lie);
  test_assert(readValue(lieIn, codec).isUndefined() && !lieIn.ok());

  /* An item of an unknown tag, the top-level Pointer's among them, is Unsupported. */
  for (const uint8_t tag : {uint8_t(17), uint8_t(12), uint8_t(200)}) {
    const uint8_t unknown[] = {13, 1, 0, 0, 0, tag, 0, 0, 0, 0};
    BytesReader u(unknown);
    test_assert(readValue(u, codec).isUndefined() &&
                u.status().code() == StatusCode::Unsupported);
  }
  /* A pointer inside is written under tag 16, with a Pointer's body, and an absent item
   * beside it under tag 0 as ever. */
  StableRef r;
  r.owner = OwnerKey::ofRuntime(0x10);
  r.key.append(KeySegment::member("x"));
  Vector<Field> pf;
  pf.append({ls("p"), PropValue::ofPointer(r)});
  const PropValue held =
      list({PropValue(), PropValue::ofPointer(r), PropValue::ofStruct(std::move(pf))});
  const litestl::util::Vector<uint8_t> heldBytes = bytesOf(held);
  test_assert(heldBytes.size() > 7 && heldBytes[5] == 0 && heldBytes[6] == 16);
  BytesReader heldIn({heldBytes.data(), size_t(heldBytes.size())});
  test_assert(readValue(heldIn, codec) == held && heldIn.ok() && heldIn.atEnd());

  /* Enums and flags inside are stored as keys, where they have them. */
  Vector<PropertyDef> fields;
  fields.append(PropertyDef::enumProp("mode").item("A", 0).item("B", 1));
  fields.append(PropertyDef::listProp("flags",
                                      PropertyDef::flagsProp("f").item("X", 1).item("Y", 2)));
  fields.append(PropertyDef::intProp("n"));
  const PropertyDef def =
      PropertyDef::listProp("items", PropertyDef::structProp("s", std::move(fields)));
  Vector<Field> v;
  v.append({ls("mode"), PropValue::ofEnum(1)});
  v.append({ls("flags"), list({PropValue::ofFlags(3), PropValue::ofFlags(0)})});
  v.append({ls("n"), PropValue::ofInt(4)});
  const PropValue value = list({PropValue::ofStruct(std::move(v))});
  const PropValue stored = storedValue(def, value);
  const PropValue item = stored.listItem(0);
  test_assert(*item.field("mode") == PropValue::ofString("B"));
  test_assert(*item.field("flags") ==
              list({PropValue::ofString("X|Y"), PropValue::ofString("")}));
  test_assert(*item.field("n") == PropValue::ofInt(4));
  /* And coerce turns them back. */
  Result<PropValue> again = coerce(def, stored);
  test_assert(again.ok() && *again == value);
  /* A def without one is stored as it is, without a copy. */
  const PropertyDef plain = PropertyDef::listProp("faces", PropertyDef::intProp("f"));
  const PropValue ints = list({PropValue::ofInt(1)});
  test_assert(storedValue(plain, ints).sharesPayload(ints));
}

/* A bag outside a block: an entry with a newer build's item inside is an issue, and the
 * entries after it still load. */
static void test_bag_newer_item()
{
  Runtime rt;
  NameTable names;
  ValueCodec codec(rt, &names);
  BytesWriter out;
  out.u32(2);
  out.str("faces");
  out.u8(13);
  size_t body = out.beginSection();
  out.u32(1);
  out.u8(17);
  out.u32(0);
  out.endSection(body);
  out.str("n");
  out.u8(2);
  body = out.beginSection();
  out.i64(9);
  out.endSection(body);
  const litestl::util::Vector<uint8_t> bytes = out.take();
  PropertyBag bag;
  test_assert(bag.add(PropertyDef::listProp("faces", PropertyDef::intProp("f"))).ok());
  test_assert(bag.add(PropertyDef::intProp("n")).ok());
  BytesReader in({bytes.data(), size_t(bytes.size())});
  litestl::util::Vector<BagIssue> issues;
  readBag(in, bag, codec, issues);
  test_assert(in.ok() && issues.size() == 1);
  test_assert(strcmp(issues[0].name.c_str(), "faces") == 0 &&
              issues[0].why.code() == StatusCode::Unsupported);
  test_assert(!bag.wasSet(0) && bag.value(1) == PropValue::ofInt(9));
}

int main()
{
  test_making();
  test_sharing();
  test_equality_hash_text();
  test_limits();
  test_defs();
  test_coerce_list();
  test_coerce_struct();
  test_coerce_bytes_and_keys();
  test_bag_and_files();
  test_value_bytes();
  test_bag_newer_item();
  return test_end();
}
