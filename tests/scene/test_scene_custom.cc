/* Custom properties (A5 plan, stage U1, §4.8 and §4.9): the C++ calls, the `custom`
 * collection on the three structs, each kind added, written, undone and redone, the
 * inputs of core.customProperty.add, enums and Optional definitions, duplicates, shared
 * sets, watchers, and what one attachment takes in memory. The history's cases are in
 * test_scene_custom_undo.cc. */
#include "custom_doc.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/lib/duplicate.h"

#include "litestl/util/alloc.h"

#include <cstring>
#include <string>
#include <vector>

test_init;

using namespace scene_test;

namespace {

const TypeId kCustom = TypeId::of(kCustomPropertiesType);

bool has(const char *haystack, const char *needle)
{
  if (!strstr(haystack, needle)) {
    fprintf(stderr, "'%s' doesn't say '%s'\n", haystack, needle);
    return false;
  }
  return true;
}

StatusCode readError(CustomDoc &d, const std::string &path)
{
  Result<PropValue> v = getValue(*d.ctx, path);
  return v.ok() ? StatusCode::Ok : v.status().code();
}

} // namespace

/* CustomProperties::add and the like: the value reads its default until it is set, a
 * rename keeps it, and the attachment goes with the last definition. */
static void test_cpp_calls()
{
  CustomDoc d;
  const std::string item = "scene.objects[\"O\"].custom[\"radius\"].";
  must(CustomProperties::add(*d.lib,
                             d.object_,
                             PropertyDef::floatProp("radius").range(0, 10).defaultValue(
                                 PropValue::ofFloat(1.5))));
  test_assert(d.lib->hasAttachment(d.object_, kCustom));
  test_assert(d.read(d.at("radius")) == PropValue::ofFloat(1.5));
  test_assert(CustomProperties::stored(*d.lib, d.object_, "radius").isUndefined());
  test_assert(d.read(item + "name") == str("radius"));
  test_assert(d.read(item + "kind") == PropValue::ofEnum(2)); /* FLOAT */
  test_assert(d.read(item + "uiName") == str("Radius"));
  test_assert(d.read("scene.objects[\"O\"].custom.length") == PropValue::ofInt(1));
  test_assert(d.read("scene.objects[\"O\"].custom[0].name") == str("radius"));
  /* The definition's range, through the hook. */
  must(setValue(*d.ctx, d.at("radius"), PropValue::ofFloat(20)));
  test_assert(d.read(d.at("radius")) == PropValue::ofFloat(10));
  Result<PropertyDef> meta = getMeta(*d.ctx, d.at("radius"));
  test_assert(meta.ok() && meta->numeric()->hardMax == 10 && !meta->isOptional());
  test_assert(meta.ok() && strcmp(meta->uiName().c_str(), "Radius") == 0);
  /* The struct's members are read-only. */
  test_assert(!setValue(*d.ctx, item + "name", str("x")).ok());

  must(CustomProperties::rename(*d.lib, d.object_, "radius", "size"));
  test_assert(d.read(d.at("size")) == PropValue::ofFloat(10));
  test_assert(d.read("scene.objects[\"O\"].custom[\"size\"].uiName") == str("Size"));
  test_assert(readError(d, d.at("radius")) == StatusCode::NotFound);
  must(CustomProperties::rename(*d.lib, d.object_, "size", "size")); /* nothing */
  must(CustomProperties::add(*d.lib, d.object_, PropertyDef::intProp("count")));
  test_assert(CustomProperties::propertyCount(*d.lib, d.object_) == 2);
  test_assert(CustomProperties::rename(*d.lib, d.object_, "size", "count").code() ==
              StatusCode::AlreadyExists);
  test_assert(CustomProperties::rename(*d.lib, d.object_, "size", "a b").code() ==
              StatusCode::InvalidArgument);
  test_assert(CustomProperties::rename(*d.lib, d.object_, "nope", "x").code() ==
              StatusCode::NotFound);
  test_assert(CustomProperties::remove(*d.lib, d.object_, "nope").code() ==
              StatusCode::NotFound);
  /* A def shares its set: it outlives the edits that make the block another set. */
  const std::shared_ptr<const PropertyDef> held = CustomProperties::find(*d.lib, d.object_, "size");
  test_assert(held && CustomProperties::def(*d.lib, d.object_, 0) == held && !CustomProperties::def(*d.lib, d.object_, 2));
  test_assert(held.use_count() >= 2); /* the attachment's and this one */
  test_assert(CustomProperties::def(*d.lib, d.object_, 0).use_count() >= 2);
  must(CustomProperties::remove(*d.lib, d.object_, "size"));
  test_assert(d.read(d.at("count")) == PropValue::ofInt(0));
  must(CustomProperties::remove(*d.lib, d.object_, "count"));
  test_assert(strcmp(held->apiName().c_str(), "size") == 0 && held->numeric()->hardMax == 10);
  test_assert(!d.lib->hasAttachment(d.object_, kCustom));
  test_assert(d.read("scene.objects[\"O\"].custom.length") == PropValue::ofInt(0));
  test_assert(readError(d, d.at("count")) == StatusCode::NotFound);
}

/* What a definition may be. */
static void test_cpp_refusals()
{
  CustomDoc d;
  const auto add = [&](const PropertyDef &def) {
    return CustomProperties::add(*d.lib, d.object_, def).code();
  };
  /* A name that isn't an identifier: the def's own check, and ours first. */
  test_assert(add(PropertyDef::floatProp("a b")) == StatusCode::InvalidArgument);
  test_assert(add(PropertyDef::floatProp("")) == StatusCode::InvalidArgument);
  test_assert(add(PropertyDef::floatProp("1x")) == StatusCode::InvalidArgument);
  /* A pointer that isn't Optional (stage U3 takes pointers); kinds that wait for a later
   * stage, or for none. */
  test_assert(add(PropertyDef::pointerProp("p", StructId::of(kObjectType))) ==
              StatusCode::InvalidArgument);
  test_assert(add(PropertyDef::structProp("s", {PropertyDef::intProp("a")})) ==
              StatusCode::Unsupported);
  test_assert(add(PropertyDef::listProp("l", PropertyDef::enumProp("item").item("A", 0))) ==
              StatusCode::Unsupported);
  test_assert(add(PropertyDef::listProp(
                  "l", PropertyDef::listProp("item", PropertyDef::intProp("item")))) ==
              StatusCode::Unsupported);
  test_assert(add(PropertyDef::listProp("l", PropertyDef::bytesProp("item"))) ==
              StatusCode::Unsupported);
  /* Optional with a default; a hook; read-only; items to come at run time. */
  test_assert(add(PropertyDef::floatProp("f")
                      .access(PropAccess::Optional)
                      .defaultValue(PropValue::ofFloat(1))) == StatusCode::InvalidArgument);
  test_assert(add(PropertyDef::floatProp("f").dynamic([](PropertyDef &, const void *) {})) ==
              StatusCode::InvalidArgument);
  test_assert(add(PropertyDef::floatProp("f").access(PropAccess::ReadOnly)) ==
              StatusCode::InvalidArgument);
  test_assert(add(PropertyDef::enumProp("e").itemsAtRunTime()) == StatusCode::InvalidArgument);
  test_assert(add(PropertyDef::enumProp("e")) == StatusCode::InvalidArgument); /* no items */
  test_assert(!d.lib->hasAttachment(d.object_, kCustom));
  must(CustomProperties::add(*d.lib, d.object_, PropertyDef::floatProp("f")));
  test_assert(add(PropertyDef::intProp("f")) == StatusCode::AlreadyExists);
  /* A block that isn't there, or isn't live. */
  test_assert(CustomProperties::add(*d.lib, BlockHandle(), PropertyDef::intProp("g")).code() ==
              StatusCode::NotFound);
  must(d.lib->markDeleted(d.shape));
  test_assert(CustomProperties::add(*d.lib, d.shape, PropertyDef::intProp("g")).code() ==
              StatusCode::FailedPrecondition);
}

/* A block whose struct has no `custom`: refused, by the calls and the commands. */
static void test_struct_without_custom()
{
  CustomDoc d;
  d.addSlotType("test.Plain");
  must(d.rt.ext<ApiRegistry>().add(ApiStruct("test.Plain")).status());
  const BlockHandle plain = d.addSlot<Shape>("test.Plain", "P");
  const Status s = CustomProperties::add(*d.lib, plain, PropertyDef::intProp("x"));
  test_assert(s.code() == StatusCode::FailedPrecondition && has(s.message(), "custom"));
  const Status c = d.fails(kAddCustomPropertyCommand,
                           {{"block", d.ptr(plain)}, {"name", str("x")}, {"kind", str("INT")}});
  test_assert(c.code() == StatusCode::FailedPrecondition && has(c.message(), "`custom`"));
  test_assert(!d.lib->hasAttachment(plain, kCustom));
  test_assert(d.fails(kRemoveCustomPropertyCommand, {{"block", d.ptr(plain)}, {"name", str("x")}})
                  .code() == StatusCode::FailedPrecondition);
}

/* `custom` is on coredcc.SceneObject (so on objects and a host's), coredcc.Scene and
 * coredcc.ObjectData. */
static void test_three_structs()
{
  CustomDoc d;
  const BlockHandle host = d.hostObject("H");
  for (const BlockHandle h : {d.object_, d.shape, d.scene, host}) {
    must(CustomProperties::add(*d.lib, h, PropertyDef::intProp("n")));
  }
  must(setValue(*d.ctx, "scene.custom[\"n\"].value", PropValue::ofInt(1)));
  must(setValue(*d.ctx, d.at("n"), PropValue::ofInt(2)));
  must(setValue(*d.ctx, "scene.objects[\"O\"].data.custom[\"n\"].value", PropValue::ofInt(3)));
  must(setValue(*d.ctx, "scene.objects[\"H\"].custom[\"n\"].value", PropValue::ofInt(4)));
  test_assert(CustomProperties::stored(*d.lib, d.scene, "n") == PropValue::ofInt(1));
  test_assert(CustomProperties::stored(*d.lib, d.object_, "n") == PropValue::ofInt(2));
  test_assert(CustomProperties::stored(*d.lib, d.shape, "n") == PropValue::ofInt(3));
  test_assert(CustomProperties::stored(*d.lib, host, "n") == PropValue::ofInt(4));
  /* All four share one set. */
  test_assert(CustomProperties::shareDefinitions(*d.lib, d.scene, host));
  test_assert(CustomProperties::liveDefinitionSetCount(d.rt) == 1);
}

namespace {

struct KindCase {
  const char *kind;
  const char *itemKind;
  PropValue unset; /* what it reads before it is set */
  PropValue value; /* what is written, and then read */
};

std::vector<KindCase> kindCases()
{
  double m[16];
  for (int i = 0; i < 16; i++) {
    m[i] = i == 12 ? 5.0 : (i % 5 == 0 ? 1.0 : 0.0);
  }
  const uint8_t bytes[] = {1, 2, 255};
  const double zero2[2] = {}, zero4[4] = {};
  return {
      {"BOOL", nullptr, PropValue::ofBool(false), PropValue::ofBool(true)},
      {"INT", nullptr, PropValue::ofInt(0), PropValue::ofInt(-7)},
      {"FLOAT", nullptr, PropValue::ofFloat(0), PropValue::ofFloat(0.25)},
      {"STRING", nullptr, str(""), str("hello")},
      {"VEC2", nullptr, PropValue::ofComponents(PropValue::Type::Vec2, zero2), PropValue::ofVec2(1, 2)},
      {"VEC3", nullptr, PropValue::ofVec3(0, 0, 0), PropValue::ofVec3(1, 2, 3)},
      {"VEC4", nullptr, PropValue::ofComponents(PropValue::Type::Vec4, zero4), PropValue::ofVec4(1, 2, 3, 4)},
      {"QUAT", nullptr, PropValue::ofQuat(0, 0, 0, 1), PropValue::ofQuat(1, 0, 0, 0)},
      {"MAT4", nullptr, PropValue::identityMat4(), PropValue::ofComponents(PropValue::Type::Mat4, m)},
      {"ENUM", nullptr, PropValue::ofEnum(0), PropValue::ofEnum(2)},
      {"FLAGS", nullptr, PropValue::ofFlags(0), PropValue::ofFlags(5)},
      {"BYTES", nullptr, PropValue::ofBytes({}), PropValue::ofBytes(bytes)},
      {"LIST", "BOOL", PropValue::ofList({}), PropValue::ofList({PropValue::ofBool(true)})},
      {"LIST", "INT", PropValue::ofList({}), PropValue::ofList({PropValue::ofInt(1), PropValue::ofInt(2)})},
      {"LIST", "FLOAT", PropValue::ofList({}), PropValue::ofList({PropValue::ofFloat(0.5)})},
      {"LIST", "STRING", PropValue::ofList({}), PropValue::ofList({str("a"), str("b")})},
      {"LIST", "VEC2", PropValue::ofList({}), PropValue::ofList({PropValue::ofVec2(1, 2)})},
      {"LIST", "VEC3", PropValue::ofList({}), PropValue::ofList({PropValue::ofVec3(1, 2, 3)})},
      {"LIST", "VEC4", PropValue::ofList({}), PropValue::ofList({PropValue::ofVec4(1, 2, 3, 4)})},
  };
}

} // namespace

/* Each kind: added with its command, written with undo, undone and redone. */
static void test_each_kind()
{
  int index = 0;
  for (const KindCase &k : kindCases()) {
    CustomDoc d;
    const std::string name = "p" + std::to_string(index++);
    std::vector<std::pair<const char *, PropValue>> more;
    if (k.itemKind) {
      more.push_back({"itemKind", str(k.itemKind)});
    }
    if (!strcmp(k.kind, "ENUM") || !strcmp(k.kind, "FLAGS")) {
      more.push_back({"items", PropValue::ofList({str("A"), str("B"), str("C")})});
    }
    const std::string before = d.describe();
    const CommandDef *def = d.rt.ext<CommandRegistry>().find(kAddCustomPropertyCommand);
    PropertyBag in = def->newInputs();
    must(in.set("block", d.ptr(d.object_)));
    must(in.set("name", str(name.c_str())));
    must(in.set("kind", str(k.kind)));
    for (const auto &[input, value] : more) {
      must(in.set(input, value));
    }
    must(d.ex->run(*d.ctx, *def, std::move(in)).status());
    const std::string added = d.describe();
    test_assert(added != before);
    const std::string path = d.at(name);
    if (d.read(path) != k.unset) {
      fprintf(stderr, "%s: reads %s unset\n", k.kind, d.read(path).toString().c_str());
    }
    test_assert(d.read(path) == k.unset);
    d.write(path, k.value);
    test_assert(d.read(path) == k.value);
    const std::string written = d.describe();
    d.undo();
    test_assert(d.read(path) == k.unset && d.describe() == added);
    d.undo();
    test_assert(readError(d, path) == StatusCode::NotFound && d.describe() == before);
    test_assert(!d.lib->hasAttachment(d.object_, kCustom));
    d.redo();
    test_assert(d.read(path) == k.unset && d.describe() == added);
    d.redo();
    test_assert(d.read(path) == k.value && d.describe() == written);
    test_assert(!d.rt.hasStickyError() && d.history->validate().ok());
  }
}

/* The add command's inputs, and the rules between them that canRun checks. */
static void test_add_inputs()
{
  CustomDoc d;
  const auto refused = [&](const char *name, const char *kind, Inputs more, const char *says) {
    const int steps = d.history->size();
    Result<PropertyBag> r = d.tryAdd(d.object_, name, kind, more);
    test_assert(!r.ok() && has(r.status().message(), says));
    test_assert(!d.rt.hasStickyError() && d.history->size() == steps);
  };
  refused("a b", "INT", {}, "identifier");
  refused("s", "STRING", {{"hardMin", PropValue::ofFloat(0)}}, "hardMin: only for a numeric kind");
  refused("s", "STRING", {{"unit", str("LENGTH")}}, "unit: only for a numeric kind");
  refused("f", "FLOAT", {{"optional", PropValue::ofBool(true)}, {"default", str("1")}},
          "default: an Optional property has no default");
  refused("i", "INT", {{"items", PropValue::ofList({str("A")})}}, "only an ENUM or FLAGS");
  refused("e", "ENUM", {}, "an ENUM or FLAGS needs its items");
  refused("e", "ENUM", {{"items", PropValue::ofList({str("A"), str("A")})}}, "used twice");
  refused("l", "LIST", {}, "a LIST needs its item kind");
  refused("i", "INT", {{"itemKind", str("INT")}}, "only a LIST");
  refused("f", "FLOAT", {{"default", str("abc")}}, "default:");
  refused("f", "FLOAT", {{"default", str("1 2")}}, "default:");
  refused("f", "FLOAT", {{"hardMin", PropValue::ofFloat(2)}, {"hardMax", PropValue::ofFloat(1)}},
          "hard range is empty");
  /* A default the hard range would clamp is refused, as CustomProperties::add refuses the
   * same def: of a Float, an Int, a vector's component and a list's item. */
  const char *outside = "default: outside the range";
  refused("f", "FLOAT", {{"hardMax", PropValue::ofFloat(1)}, {"default", str("5")}}, outside);
  refused("i", "INT", {{"hardMin", PropValue::ofFloat(0)}, {"default", str("-3")}}, outside);
  refused("v", "VEC3", {{"hardMax", PropValue::ofFloat(1)}, {"default", str("(0, 2, 0)")}}, outside);
  refused("l",
          "LIST",
          {{"itemKind", str("FLOAT")}, {"hardMax", PropValue::ofFloat(1)}, {"default", str("[0.5, 2]")}},
          outside);
  test_assert(CustomProperties::add(*d.lib,
                                    d.object_,
                                    PropertyDef::floatProp("f").range(0, 1).defaultValue(
                                        PropValue::ofFloat(5)))
                  .code() == StatusCode::InvalidArgument);

  /* A range, a step, a subtype and a unit; the default as a literal, and clamped writes. */
  d.add(d.object_,
        "angle",
        "FLOAT",
        {{"hardMin", PropValue::ofFloat(0)},
         {"hardMax", PropValue::ofFloat(1)},
         {"softMax", PropValue::ofFloat(0.5)},
         {"step", PropValue::ofFloat(0.1)},
         {"subtype", str("ANGLE")},
         {"unit", str("ANGLE")},
         {"default", str("0.25")},
         {"uiName", str("Opening")},
         {"description", str("How far it opens")}});
  test_assert(d.read(d.at("angle")) == PropValue::ofFloat(0.25));
  d.write(d.at("angle"), PropValue::ofFloat(4));
  test_assert(d.read(d.at("angle")) == PropValue::ofFloat(1));
  Result<PropertyDef> meta = getMeta(*d.ctx, d.at("angle"));
  test_assert(meta.ok() && meta->subtype() == PropSubtype::Angle &&
              meta->numeric()->unit == UnitFamily::Angle && meta->numeric()->softMax == 0.5 &&
              meta->numeric()->step == 0.1);
  test_assert(d.read("scene.objects[\"O\"].custom[\"angle\"].uiName") == str("Opening"));
  test_assert(d.read("scene.objects[\"O\"].custom[\"angle\"].description") ==
              str("How far it opens"));
  refused("angle", "INT", {}, "a custom property of that name");
  /* A list's range is its items'. */
  d.add(d.object_,
        "weights",
        "LIST",
        {{"itemKind", str("FLOAT")},
         {"hardMax", PropValue::ofFloat(1)},
         {"default", str("[0.5, 1]")}});
  test_assert(d.read(d.at("weights")) ==
              PropValue::ofList({PropValue::ofFloat(0.5), PropValue::ofFloat(1)}));
  d.write(d.at("weights") + "[0]", PropValue::ofFloat(3));
  test_assert(d.read(d.at("weights")) ==
              PropValue::ofList({PropValue::ofFloat(1), PropValue::ofFloat(1)}));
  d.add(d.object_, "tint", "VEC3", {{"subtype", str("COLOR")}, {"default", str("(1, 0.5, 0)")}});
  test_assert(d.read(d.at("tint")) == PropValue::ofVec3(1, 0.5, 0));
  d.write(d.at("tint") + "[2]", PropValue::ofFloat(1));
  test_assert(d.read(d.at("tint")) == PropValue::ofVec3(1, 0.5, 1));
  /* None of them is remembered: a run without them doesn't get the last ones. */
  const CommandDef *def = d.rt.ext<CommandRegistry>().find(kAddCustomPropertyCommand);
  for (int i = 0; i < def->inputCount(); i++) {
    const PropertyDef &in = def->inputDef(i);
    test_assert(strcmp(in.apiName().c_str(), "block") == 0 ||
                in.hasAccess(PropAccess::NotRemembered));
  }
  d.add(d.object_, "plain", "FLOAT");
  test_assert(d.read(d.at("plain")) == PropValue::ofFloat(0));
  meta = getMeta(*d.ctx, d.at("plain"));
  test_assert(meta.ok() && meta->subtype() == PropSubtype::None &&
              std::isinf(meta->numeric()->hardMax));
}

/* An enum's and flags' items come from the definition. */
static void test_enum_items()
{
  CustomDoc d;
  d.add(d.object_,
        "level",
        "ENUM",
        {{"items", PropValue::ofList({str("LOW"), str("MID"), str("HIGH")})},
         {"default", str("MID")}});
  test_assert(d.read(d.at("level")) == PropValue::ofEnum(1));
  d.write(d.at("level"), str("HIGH"));
  test_assert(d.read(d.at("level")) == PropValue::ofEnum(2));
  test_assert(!setValueUndo(*d.ctx, d.at("level"), str("NOPE")).ok());
  test_assert(d.read(d.at("level")) == PropValue::ofEnum(2));
  Result<PropertyDef> meta = getMeta(*d.ctx, d.at("level"));
  test_assert(meta.ok() && meta->enumMeta()->items.size() == 3 &&
              strcmp(meta->enumMeta()->items[2].key.c_str(), "HIGH") == 0);
  /* The static def has none, and passes validate with its mark. */
  const ApiMember *m =
      d.rt.ext<ApiRegistry>().findMember(StructId::of("coredcc.CustomEnum"), "value");
  test_assert(m && m->def().enumMeta()->items.size() == 0 && m->def().hasItemsAtRunTime() &&
              m->def().validate().ok() && m->isDynamic());
  d.add(d.object_,
        "mask",
        "FLAGS",
        {{"items", PropValue::ofList({str("A"), str("B"), str("C")})},
         {"default", str("\"A|C\"")}});
  test_assert(d.read(d.at("mask")) == PropValue::ofFlags(5));
  d.write(d.at("mask"), str("A|B|C"));
  test_assert(d.read(d.at("mask")) == PropValue::ofFlags(7));
}

/* An Optional definition reads Undefined until set; one that isn't refuses Undefined. */
static void test_optional()
{
  CustomDoc d;
  d.add(d.object_, "maybe", "FLOAT", {{"optional", PropValue::ofBool(true)}});
  d.add(d.object_, "sure", "FLOAT");
  test_assert(d.read(d.at("maybe")).isUndefined());
  d.write(d.at("maybe"), PropValue::ofFloat(2));
  test_assert(d.read(d.at("maybe")) == PropValue::ofFloat(2));
  d.write(d.at("maybe"), PropValue());
  test_assert(d.read(d.at("maybe")).isUndefined());
  d.undo();
  test_assert(d.read(d.at("maybe")) == PropValue::ofFloat(2));
  Result<PropertyDef> meta = getMeta(*d.ctx, d.at("maybe"));
  test_assert(meta.ok() && meta->isOptional());
  meta = getMeta(*d.ctx, d.at("sure"));
  test_assert(meta.ok() && !meta->isOptional());
  const int steps = d.history->size();
  const Status s = setValueUndo(*d.ctx, d.at("sure"), PropValue());
  test_assert(s.code() == StatusCode::InvalidArgument && has(s.message(), "needs a value"));
  test_assert(d.history->size() == steps && d.read(d.at("sure")) == PropValue::ofFloat(0));
  /* A write of the default sets it; its undo puts back "unset", not the default. */
  d.write(d.at("sure"), PropValue::ofFloat(0));
  test_assert(CustomProperties::stored(*d.lib, d.object_, "sure") == PropValue::ofFloat(0));
  d.undo();
  test_assert(CustomProperties::stored(*d.lib, d.object_, "sure").isUndefined());
}

/* A duplicate keeps the properties and their values, and shares the set. */
static void test_duplicate()
{
  CustomDoc d;
  d.add(d.object_, "x", "INT");
  d.add(d.object_, "y", "STRING");
  d.write(d.at("y"), str("kept"));
  const BlockHandle hs[] = {d.object_};
  Result<IdMap> map = duplicateBlocks(*d.lib, hs);
  must(map.status());
  const BlockHandle copy = d.lib->find(map->find(d.idOf(d.object_)));
  test_assert(copy && d.lib->hasAttachment(copy, kCustom));
  test_assert(CustomProperties::stored(*d.lib, copy, "y") == str("kept"));
  test_assert(CustomProperties::stored(*d.lib, copy, "x").isUndefined());
  test_assert(CustomProperties::shareDefinitions(*d.lib, d.object_, copy));
  /* Their values are their own. */
  must(CustomProperties::remove(*d.lib, copy, "y"));
  test_assert(CustomProperties::stored(*d.lib, d.object_, "y") == str("kept"));
}

/* Blocks with equal definitions share one set; it goes when neither holds it. */
static void test_shared_sets()
{
  CustomDoc d;
  const BlockHandle other = d.object("P");
  test_assert(CustomProperties::liveDefinitionSetCount(d.rt) == 0);
  for (const BlockHandle h : {d.object_, other}) {
    must(CustomProperties::add(*d.lib, h, PropertyDef::floatProp("a")));
    must(CustomProperties::add(*d.lib, h, PropertyDef::intProp("b")));
  }
  test_assert(CustomProperties::shareDefinitions(*d.lib, d.object_, other));
  test_assert(CustomProperties::liveDefinitionSetCount(d.rt) == 1);
  /* A default that differs: another set. */
  must(CustomProperties::remove(*d.lib, other, "b"));
  must(CustomProperties::add(*d.lib, other, PropertyDef::intProp("b").defaultValue(PropValue::ofInt(1))));
  test_assert(!CustomProperties::shareDefinitions(*d.lib, d.object_, other));
  test_assert(CustomProperties::liveDefinitionSetCount(d.rt) == 2);
  must(CustomProperties::remove(*d.lib, other, "b"));
  must(CustomProperties::add(*d.lib, other, PropertyDef::intProp("b")));
  test_assert(CustomProperties::shareDefinitions(*d.lib, d.object_, other));
  test_assert(CustomProperties::liveDefinitionSetCount(d.rt) == 1);
  for (const BlockHandle h : {d.object_, other}) {
    must(CustomProperties::remove(*d.lib, h, "a"));
    must(CustomProperties::remove(*d.lib, h, "b"));
  }
  test_assert(CustomProperties::liveDefinitionSetCount(d.rt) == 0);
  /* Many edits leave as many sets as are in use. */
  for (int i = 0; i < 300; i++) {
    const std::string n = "p" + std::to_string(i);
    must(CustomProperties::add(*d.lib, d.object_, PropertyDef::intProp(n)));
    if (i >= 3) {
      must(CustomProperties::remove(*d.lib, d.object_, "p" + std::to_string(i - 3)));
    }
  }
  test_assert(CustomProperties::liveDefinitionSetCount(d.rt) == 1);
}

/* A watcher of one property isn't told of a write to another; a listener of `custom` is
 * told of both. */
static void test_watchers()
{
  CustomDoc d;
  d.add(d.object_, "x", "FLOAT");
  d.add(d.object_, "y", "FLOAT");
  ChangeBus &bus = d.rt.ext<ChangeBus>();
  bus.flush();
  int xs = 0, ys = 0, customs = 0;
  Result<ScopedConnection> wx =
      bus.watch(*d.ctx, d.at("x"), [&](const PropValue &, const Status &) { xs++; });
  Result<ScopedConnection> wy =
      bus.watch(*d.ctx, d.at("y"), [&](const PropValue &, const Status &) { ys++; });
  must(wx.status());
  must(wy.status());
  const OwnerKey owner = OwnerKey::ofBlock(d.idOf(d.object_));
  ScopedConnection listener = bus.addChangeListener([&](const BusChange &c) {
    customs += c.owner && *c.owner == owner && c.member == kCustomMember;
  });
  d.write(d.at("x"), PropValue::ofFloat(1));
  bus.flush();
  test_assert(xs == 1 && ys == 0 && customs == 1);
  d.write(d.at("y"), PropValue::ofFloat(2));
  bus.flush();
  test_assert(xs == 1 && ys == 1 && customs == 2);
  /* An undo too; and a rename, which the watcher of the old name sees as a failure. */
  d.undo();
  bus.flush();
  test_assert(xs == 1 && ys == 2 && customs == 3);
  must(CustomProperties::rename(*d.lib, d.object_, "x", "z"));
  bus.flush();
  test_assert(xs == 2 && customs == 4);
}

/* One attachment with 5 scalar properties takes under 512 bytes (plan §8), its shared set
 * aside: as byteSize counts it, and as the allocator sees it per block over 100 blocks (with
 * each block's list of attachments, and the history-free writes' bus entries flushed). */
static void test_memory()
{
  CustomDoc d;
  constexpr int kBlocks = 100;
  std::vector<BlockHandle> blocks;
  for (int i = 0; i < kBlocks; i++) {
    blocks.push_back(d.object(("M" + std::to_string(i)).c_str()));
  }
  const auto five = [&](BlockHandle h) {
    must(CustomProperties::add(*d.lib, h, PropertyDef::floatProp("a")));
    must(CustomProperties::add(*d.lib, h, PropertyDef::intProp("b")));
    must(CustomProperties::add(*d.lib, h, PropertyDef::boolProp("c")));
    must(CustomProperties::add(*d.lib, h, PropertyDef::floatProp("d")));
    must(CustomProperties::add(*d.lib, h, PropertyDef::intProp("e")));
  };
  five(d.object_); /* makes the shared sets */
  ChangeBus &bus = d.rt.ext<ChangeBus>();
  bus.flush();
  const size_t before = litestl::alloc::getMemorySize();
  for (const BlockHandle h : blocks) {
    five(h);
  }
  bus.flush();
  const size_t after = litestl::alloc::getMemorySize();
  for (const BlockHandle h : blocks) {
    test_assert(CustomProperties::shareDefinitions(*d.lib, d.object_, h));
  }
  must(setValue(*d.ctx, "scene.objects[\"M0\"].custom[\"a\"].value", PropValue::ofFloat(1.5)));
  const uint64_t counted = CustomProperties::byteSize(*d.lib, blocks[0]);
  const int perBlock = int((after - before) / kBlocks);
  fprintf(stderr,
          "one attachment with 5 scalar properties: byteSize %d bytes; the allocator saw "
          "%d bytes a block, with the block's attachment list\n",
          int(counted),
          perBlock);
  test_assert(counted < 512);
  test_assert(after < before || perBlock < 512); /* release builds may not count */
}

int main()
{
  test_cpp_calls();
  test_cpp_refusals();
  test_struct_without_custom();
  test_three_structs();
  test_each_kind();
  test_add_inputs();
  test_enum_items();
  test_optional();
  test_duplicate();
  test_shared_sets();
  test_watchers();
  test_memory();
  return test_end();
}
