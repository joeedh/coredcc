/* Custom properties in files (A5 plan, stage U2, §4.9 and §5): every kind saved and loaded,
 * set and unset; one schema for blocks that share a set; a load into the same Runtime
 * shares the set it had; undo across a save; a snapshot restored under other definitions;
 * duplicates and appends. Fields of a newer build, and what is refused, are in
 * test_scene_custom_newer.cc; damage in test_scene_custom_hostile.cc. */
#include "custom_io_doc.h"

#include "coredcc/command/attachment_commands.h"
#include "coredcc/command/block_snapshot.h"
#include "coredcc/lib/duplicate.h"

#include <cstring>
#include <vector>

test_init;

using namespace scene_test;

namespace {

/* A definition of every kind custom properties take, and what each holds: set or unset
 * (Undefined), optional or not, with a default or without. */
struct KindCase {
  PropertyDef def;
  PropValue value;
};

std::vector<KindCase> everyKind()
{
  double m[16];
  for (int i = 0; i < 16; i++) {
    m[i] = double(i) * 0.5;
  }
  const uint8_t blob[] = {0, 7, 255};
  const double nums[] = {0.5, -2};
  const int64_t ints[] = {3, -4, 5};
  std::vector<KindCase> out;
  out.push_back({PropertyDef::boolProp("b"), PropValue::ofBool(true)});
  out.push_back({PropertyDef::boolProp("bUnset").defaultValue(PropValue::ofBool(true)), PropValue()});
  out.push_back({PropertyDef::intProp("i").range(-10, 100).defaultValue(PropValue::ofInt(5)),
                 PropValue::ofInt(-7)});
  out.push_back({PropertyDef::intProp("iUnset").range(0, 9).defaultValue(PropValue::ofInt(5)), PropValue()});
  out.push_back({PropertyDef::floatProp("f").softRange(0, 1).step(0.1).unit(UnitFamily::Length),
                 PropValue::ofFloat(0.25)});
  out.push_back({PropertyDef::floatProp("fDefault").defaultValue(PropValue::ofFloat(1.5)), PropValue()});
  /* Set to its default: still set after a load. */
  out.push_back({PropertyDef::floatProp("fAtDefault").defaultValue(PropValue::ofFloat(1.5)), PropValue::ofFloat(1.5)});
  out.push_back({PropertyDef::stringProp("s").description("A note").uiName("Note"), text("hello")});
  out.push_back({PropertyDef::vecProp("v2", 2), PropValue::ofVec2(1, 2)});
  out.push_back({PropertyDef::vecProp("v3", 3).subtype(PropSubtype::Color), PropValue::ofVec3(0.1, 0.2, 0.3)});
  out.push_back({PropertyDef::vecProp("v4", 4), PropValue::ofVec4(1, 2, 3, 4)});
  out.push_back({PropertyDef::quatProp("q"), PropValue::ofQuat(0, 1, 0, 0)});
  out.push_back({PropertyDef::mat4Prop("m"), PropValue::ofComponents(PropValue::Type::Mat4, m)});
  out.push_back({PropertyDef::enumProp("e").item("A", 0).item("B", 1).item("C", 2).defaultValue(
                     PropValue::ofEnum(1)),
                 PropValue::ofEnum(2)});
  out.push_back({PropertyDef::enumProp("eUnset").item("A", 0).item("B", 1).defaultValue(PropValue::ofEnum(1)),
                 PropValue()});
  out.push_back({PropertyDef::flagsProp("fl").item("X", 1).item("Y", 2).item("Z", 4), PropValue::ofFlags(5)});
  out.push_back({PropertyDef::bytesProp("by"), PropValue::ofBytes(blob)});
  out.push_back({PropertyDef::listProp("bl", PropertyDef::boolProp("item")),
                 PropValue::ofList({PropValue::ofBool(true), PropValue::ofBool(false)})});
  out.push_back({PropertyDef::listProp("il", PropertyDef::intProp("item")), PropValue::ofInts(ints)});
  out.push_back({PropertyDef::listProp("fll", PropertyDef::floatProp("item")), PropValue::ofNumbers(nums)});
  out.push_back({PropertyDef::listProp("sl", PropertyDef::stringProp("item")),
                 PropValue::ofList({text("a"), text("")})});
  out.push_back({PropertyDef::listProp("v2l", PropertyDef::vecProp("item", 2)),
                 PropValue::ofList({PropValue::ofVec2(1, 2)})});
  out.push_back({PropertyDef::listProp("v3l", PropertyDef::vecProp("item", 3)),
                 PropValue::ofList({PropValue::ofVec3(1, 2, 3), PropValue::ofVec3(4, 5, 6)})});
  out.push_back({PropertyDef::listProp("v4l", PropertyDef::vecProp("item", 4)), PropValue()});
  out.push_back({PropertyDef::floatProp("opt").access(PropAccess::Optional), PropValue::ofFloat(2)});
  out.push_back({PropertyDef::intProp("optUnset").access(PropAccess::Optional), PropValue()});
  return out;
}

/* The block's properties as a text, value by value: what a read of each gives. */
std::string describe(Context &ctx, const Library &lib, BlockHandle h, const char *object)
{
  std::string out;
  for (int i = 0; i < CustomProperties::propertyCount(lib, h); i++) {
    const std::shared_ptr<const PropertyDef> def = CustomProperties::def(lib, h, i);
    const std::string name = def->apiName().c_str();
    Result<PropValue> v = getValue(ctx, customAt(object, name));
    out += name + "=" + (v.ok() ? v->toString() : std::string("!")) + "|" +
           CustomProperties::stored(lib, h, name).toString() + ";";
  }
  return out;
}

} // namespace

/* Each kind, set and unset, optional or not, with and without a default: the same
 * definitions and values after a load, in this Runtime and in another; saved again, the
 * same bytes. */
static void test_every_kind()
{
  CustomIoDoc d;
  for (const KindCase &c : everyKind()) {
    d.add(d.o, c.def);
    if (!c.value.isUndefined()) {
      d.put("O", c.def.apiName().c_str(), c.value);
    }
  }
  const std::string was = describe(*d.ctx, *d.lib, d.o, "O");
  const Bytes bytes = save(*d.lib);
  test_assert(schemaCount(bytes) == kObjectSchemas + 1);

  CustomIoDoc other; /* another Runtime */
  for (IoDoc *in : {static_cast<IoDoc *>(&d), static_cast<IoDoc *>(&other)}) {
    Loaded l(*in, bytes);
    const BlockHandle o = l.byName("O");
    test_assert(l.lib.hasAttachment(o, kCustomType));
    const std::string now = describe(l.ctx, l.lib, o, "O");
    if (now != was) {
      fprintf(stderr, "was %s\nnow %s\n", was.c_str(), now.c_str());
    }
    test_assert(now == was);
    for (int i = 0; i < CustomProperties::propertyCount(*d.lib, d.o); i++) {
      test_assert(CustomProperties::def(l.lib, o, i)->sameAs(*CustomProperties::def(*d.lib, d.o, i)));
    }
    /* Equal libraries, equal bytes. */
    test_assert(same(save(l.lib), bytes));
    /* In the same Runtime, the loaded block holds the very set the first does. */
    test_assert((in == &d) == (custom::setOf(l.lib, o) == custom::setOf(*d.lib, d.o)));
  }
  /* A block without custom properties has no attachment in the file either. */
  Loaded l(d, bytes);
  test_assert(!l.lib.hasAttachment(l.byName("Scene"), kCustomType));
}

/* 1,000 blocks with the same definitions write one schema; two sets that differ only in a
 * UI name write two. A load finds the set once per schema. */
static void test_one_schema()
{
  CustomIoDoc d;
  for (int i = 0; i < 1000; i++) {
    const std::string name = "o" + std::to_string(i);
    const BlockHandle h = d.object(name.c_str());
    d.add(h, PropertyDef::floatProp("size").range(0, 2000));
    d.add(h, PropertyDef::stringProp("label"));
    d.put(name.c_str(), "size", PropValue::ofFloat(double(i)));
  }
  const Bytes bytes = save(*d.lib);
  test_assert(schemaCount(bytes) == kObjectSchemas + 1);
  CustomIoDoc other;
  custom::DefSets::Stats stats;
  other.rt.ext<custom::DefSets>().countInto(&stats);
  Loaded l(other, bytes);
  other.rt.ext<custom::DefSets>().countInto(nullptr);
  test_assert(stats.lookups == 1000 && stats.misses == 1);
  test_assert(CustomProperties::shareDefinitions(l.lib, l.byName("o0"), l.byName("o999")));
  test_assert(CustomProperties::stored(l.lib, l.byName("o999"), "size") == PropValue::ofFloat(999));

  d.add(d.o, PropertyDef::floatProp("size").range(0, 2000).uiName("Size of O"));
  d.add(d.o, PropertyDef::stringProp("label"));
  test_assert(schemaCount(save(*d.lib)) == kObjectSchemas + 2);
}

/* Undo and redo of add, a write, rename and remove, each state saved and loaded. */
static void test_undo_across_save()
{
  CustomIoDoc d;
  const auto run = [&](const char *command, Inputs inputs) { d.ok(command, inputs); };
  const auto loaded = [&]() {
    Loaded l(d, save(*d.lib));
    return describe(l.ctx, l.lib, l.byName("O"), "O");
  };
  run(kAddCustomPropertyCommand,
      {{"block", d.ptr(d.o)}, {"name", text("x")}, {"kind", text("FLOAT")}, {"default", text("0.5")}});
  const std::string added = describe(*d.ctx, *d.lib, d.o, "O");
  d.starting("write");
  must(setValueUndo(*d.ctx, customAt("O", "x"), PropValue::ofFloat(2)));
  run(kRenameCustomPropertyCommand, {{"block", d.ptr(d.o)}, {"name", text("x")}, {"to", text("y")}});
  run(kAddCustomPropertyCommand, {{"block", d.ptr(d.o)}, {"name", text("z")}, {"kind", text("INT")}});
  run(kRemoveCustomPropertyCommand, {{"block", d.ptr(d.o)}, {"name", text("y")}});
  std::vector<std::string> states;
  states.push_back(describe(*d.ctx, *d.lib, d.o, "O"));
  test_assert(loaded() == states.back() && states.back() == "z=0|Undefined;");
  for (int i = 0; i < 5; i++) {
    d.undo();
    states.push_back(describe(*d.ctx, *d.lib, d.o, "O"));
    test_assert(loaded() == states.back());
  }
  test_assert(states[4] == added && states[5].empty());
  test_assert(!d.lib->hasAttachment(d.o, kCustomType));
  for (int i = 4; i >= 0; i--) {
    d.redo();
    test_assert(describe(*d.ctx, *d.lib, d.o, "O") == states[size_t(i)]);
    test_assert(loaded() == states[size_t(i)]);
  }
}

/* U1's undo records of add, remove and rename beside core.block.detach of the attachment
 * and its undo, now that the attachment is saved: each state saved and loaded. */
static void test_detach_across_save()
{
  CustomIoDoc d;
  const auto run = [&](const char *command, Inputs inputs) { d.ok(command, inputs); };
  const auto now = [&]() { return describe(*d.ctx, *d.lib, d.o, "O"); };
  const auto loaded = [&]() {
    Loaded l(d, save(*d.lib));
    test_assert(l.lib.hasAttachment(l.byName("O"), kCustomType) == d.lib->hasAttachment(d.o, kCustomType));
    return describe(l.ctx, l.lib, l.byName("O"), "O");
  };
  const Inputs detach = {{"block", d.ptr(d.o)}, {"type", text(kCustomPropertiesType)}};
  std::vector<std::string> states{now()};
  run(kAddCustomPropertyCommand, {{"block", d.ptr(d.o)}, {"name", text("x")}, {"kind", text("FLOAT")}});
  states.push_back(now());
  d.starting("write");
  must(setValueUndo(*d.ctx, customAt("O", "x"), PropValue::ofFloat(4)));
  states.push_back(now());
  run(kAddCustomPropertyCommand, {{"block", d.ptr(d.o)}, {"name", text("y")}, {"kind", text("INT")}});
  states.push_back(now());
  const custom::DefSetPtr two = custom::setOf(*d.lib, d.o);
  run(kDetachBlockCommand, detach);
  test_assert(!d.lib->hasAttachment(d.o, kCustomType) && loaded().empty());
  d.undo();
  test_assert(now() == states.back() && loaded() == states.back() && custom::setOf(*d.lib, d.o) == two);
  run(kRenameCustomPropertyCommand, {{"block", d.ptr(d.o)}, {"name", text("x")}, {"to", text("z")}});
  states.push_back(now());
  run(kRemoveCustomPropertyCommand, {{"block", d.ptr(d.o)}, {"name", text("y")}});
  states.push_back(now());
  run(kDetachBlockCommand, detach);
  states.push_back(now());
  test_assert(states.back().empty() && loaded().empty());
  test_assert(states[5] == "z=4|4;");
  for (int i = int(states.size()) - 2; i >= 0; i--) {
    d.undo();
    test_assert(now() == states[size_t(i)] && loaded() == states[size_t(i)]);
  }
  for (size_t i = 1; i < states.size(); i++) {
    d.redo();
    test_assert(now() == states[i] && loaded() == states[i]);
  }
}

/* A snapshot taken under one set of definitions and restored under another: the
 * definitions come back with the values, since the schema is part of the payload. */
static void test_snapshot_other_definitions()
{
  CustomIoDoc d;
  d.add(d.o, PropertyDef::floatProp("a").defaultValue(PropValue::ofFloat(1)));
  d.put("O", "a", PropValue::ofFloat(3));
  const std::string before = describe(*d.ctx, *d.lib, d.o, "O");
  const custom::DefSetPtr setBefore = custom::setOf(*d.lib, d.o);
  Context ctx(&d.rt, d.lib.get(), d.ctx->root()); /* no executor: the Runtime's store */
  ctx.setScene(d.scene);
  BlockSnapshot snap;
  must(snap.willChange(ctx, d.o));
  must(CustomProperties::rename(*d.lib, d.o, "a", "b"));
  d.add(d.o, PropertyDef::enumProp("c").item("P", 0).item("Q", 1));
  d.put("O", "c", text("Q"));
  must(snap.end(ctx));
  test_assert(snap.size() == 1);
  const std::string after = describe(*d.ctx, *d.lib, d.o, "O");
  test_assert(after == "b=3|3;c=#1|#1;");
  void *dataBefore = d.data(d.o);
  custom::DefSets::Stats stats;
  d.rt.ext<custom::DefSets>().countInto(&stats);
  snap.undo(ctx);
  d.rt.ext<custom::DefSets>().countInto(nullptr);
  /* The snapshot's payload is of the set's own schema: found, not read from its meta. */
  test_assert(stats.lookups == 1 && stats.misses == 0);
  test_assert(!d.rt.hasStickyError());
  test_assert(describe(*d.ctx, *d.lib, d.o, "O") == before);
  test_assert(custom::setOf(*d.lib, d.o) == setBefore); /* the same set, found again */
  test_assert(d.data(d.o) == dataBefore); /* in place */
  must(snap.redo(ctx));
  test_assert(describe(*d.ctx, *d.lib, d.o, "O") == after);
  /* Only a name changed: the bytes would be alike but for the schema, which differs. */
  BlockSnapshot renamed;
  must(renamed.willChange(ctx, d.o));
  must(CustomProperties::rename(*d.lib, d.o, "b", "bb"));
  must(renamed.end(ctx));
  test_assert(renamed.size() == 1);
  renamed.undo(ctx);
  test_assert(describe(*d.ctx, *d.lib, d.o, "O") == after);
  renamed.discard();
  snap.discard();
}

/* A duplicate keeps the properties and shares the set; an append from a library of
 * another Runtime whose definitions collide by name keeps each block's own. */
static void test_duplicate_and_append()
{
  CustomIoDoc a;
  a.add(a.o, PropertyDef::floatProp("x").range(0, 10));
  a.put("O", "x", PropValue::ofFloat(1.5));
  const BlockId id = a.idOf(a.o);
  Result<IdMap> ids = duplicateBlocks(*a.lib, std::span<const BlockHandle>(&a.o, 1));
  must(ids.status());
  const BlockHandle copy = a.lib->find(ids->find(id));
  test_assert(copy && copy != a.o && CustomProperties::shareDefinitions(*a.lib, a.o, copy));
  test_assert(CustomProperties::stored(*a.lib, copy, "x") == PropValue::ofFloat(1.5));
  a.data(copy)->find("x")->value = PropValue::ofFloat(2);
  test_assert(CustomProperties::stored(*a.lib, a.o, "x") == PropValue::ofFloat(1.5));

  CustomIoDoc b;
  b.add(b.o, PropertyDef::intProp("x").uiName("Count"));
  b.put("O", "x", PropValue::ofInt(3));
  Result<AppendResult> r = appendLibrary(*b.ctx, view(save(*a.lib)));
  must(r.status());
  const BlockHandle in = b.lib->find(r->ids.find(id));
  test_assert(in && in != b.o);
  test_assert(CustomProperties::find(*b.lib, in, "x")->kind() == PropKind::Float);
  test_assert(CustomProperties::stored(*b.lib, in, "x") == PropValue::ofFloat(1.5));
  test_assert(CustomProperties::find(*b.lib, b.o, "x")->kind() == PropKind::Int);
  test_assert(CustomProperties::stored(*b.lib, b.o, "x") == PropValue::ofInt(3));
  /* Appended twice into the same library: both share one set. */
  Result<AppendResult> again = appendLibrary(*b.ctx, view(save(*a.lib)));
  must(again.status());
  test_assert(CustomProperties::shareDefinitions(*b.lib, in, b.lib->find(again->ids.find(id))));
}

/* §8's count: after many edits of definitions, with the history cleared, the sets alive are
 * those in use, and so are the schemas payloads of them had. */
static void test_live_sets_after_edits()
{
  CustomIoDoc d;
  const BlockHandle p = d.object("P");
  std::vector<std::weak_ptr<const PayloadSchema>> seen;
  const auto note = [&](BlockHandle h) {
    if (!d.lib->hasAttachment(h, kCustomType)) {
      return;
    }
    Result<BlockPayload> pl = writeAttachmentPayload(*d.lib, h, kCustomType);
    must(pl.status());
    seen.push_back(pl->schema);
  };
  for (int i = 0; i < 300; i++) {
    const BlockHandle h = i % 2 ? d.o : p;
    const std::string name = "p" + std::to_string(i % 7);
    Inputs in = {{"block", d.ptr(h)}, {"name", text(name.c_str())}};
    if (!CustomProperties::find(*d.lib, h, name)) {
      d.ok(kAddCustomPropertyCommand,
           {{"block", d.ptr(h)}, {"name", text(name.c_str())}, {"kind", text(i % 3 ? "FLOAT" : "INT")}});
    } else if (i % 5 == 0) {
      d.ok(kRenameCustomPropertyCommand, {{"block", d.ptr(h)}, {"name", text(name.c_str())}, {"to", text("r")}});
      d.ok(kRemoveCustomPropertyCommand, {{"block", d.ptr(h)}, {"name", text("r")}});
    } else {
      d.ok(kRemoveCustomPropertyCommand, in);
    }
    note(h);
  }
  d.history->clear();
  const int inUse = (d.lib->hasAttachment(d.o, kCustomType) ? 1 : 0) +
                    (d.lib->hasAttachment(p, kCustomType) ? 1 : 0) -
                    (CustomProperties::shareDefinitions(*d.lib, d.o, p) ? 1 : 0);
  test_assert(CustomProperties::liveDefinitionSetCount(d.rt) == inUse);
  int live = 0;
  for (const std::weak_ptr<const PayloadSchema> &s : seen) {
    live += s.expired() ? 0 : 1;
  }
  std::vector<const PayloadSchema *> distinct;
  for (const std::weak_ptr<const PayloadSchema> &s : seen) {
    if (const SchemaPtr held = s.lock()) {
      if (std::find(distinct.begin(), distinct.end(), held.get()) == distinct.end()) {
        distinct.push_back(held.get());
      }
    }
  }
  fprintf(stderr, "%d payload schemas seen, %d alive, %d distinct; %d sets in use\n",
          int(seen.size()), live, int(distinct.size()), inUse);
  test_assert(int(distinct.size()) == inUse);
}

int main()
{
  test_every_kind();
  test_one_schema();
  test_undo_across_save();
  test_snapshot_other_definitions();
  test_duplicate_and_append();
  test_live_sets_after_edits();
  test_detach_across_save();
  return test_end();
}
