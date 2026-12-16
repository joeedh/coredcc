/* What another build may have put into the payloads of objects and scenes, and parents
 * that are in no scene. Versions of transform types are in test_scene_object_versions.cc,
 * what a load charges in test_scene_object_load_cost.cc. */
#include "io_doc.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/lib/duplicate.h"


#include <limits>

test_init;

using namespace scene_test;

namespace {

double xOf(Library &lib, BlockHandle h)
{
  Result<TransformState> s = computeState(lib, h, 0.0);
  must(s.status());
  return solve::translationOf(s->world)[0];
}

/* ---- parents that are in no scene ---- */

void testLooseParents()
{
  IoDoc d;
  const BlockHandle p = d.object("p", 10.0), c = d.object("c", 1.0),
                    g = d.loose("g", double3(100, 0, 0));
  d.setParent(c, p);
  d.setParent(p, g);
  d.select({p});
  d.ok(kUnlinkSceneCommand);
  d.evaluate();
  test_assert(d.isAt(c, 111.0));
  {
    Loaded l(d, save(*d.lib));
    test_assert(l.byName("p") && l.byName("g") && xOf(l.lib, l.byName("c")) == 111.0);
    must(evaluateScene(l.ctx));
    test_assert(l.sc().evaluatedObjects().size() == 3 &&
                l.sc().objects(l.lib).size() == 1);
    must(l.lib.collect().status());
    test_assert(xOf(l.lib, l.byName("c")) == 111.0);
    /* An append brings them along. */
    IoDoc other;
    Result<AppendResult> r = appendLibrary(*other.ctx, view(save(l.lib)));
    must(r.status());
    test_assert(xOf(*other.lib, other.byName("c")) == 111.0);
  }
  d.history->clear();
  must(d.lib->collect().status());
  test_assert(d.lib->get(p) && d.lib->get(g) && xOf(*d.lib, c) == 111.0);
  /* A copy of the child keeps its parent too, after the child is gone. */
  Result<IdMap> ids = duplicateBlocks(*d.lib, std::span<const BlockHandle>(&c, 1));
  must(ids.status());
  const BlockHandle copy = d.lib->find(ids->find(d.idOf(c)));
  must(d.sc().add(*d.lib, d.scene, copy));
  d.select({c});
  d.ok(kDeleteObjectCommand);
  d.history->clear();
  must(d.lib->collect().status());
  test_assert(!d.lib->get(c) && d.lib->get(p) && xOf(*d.lib, copy) == 111.0);
  /* Without children they go. */
  d.setParent(copy, BlockHandle());
  must(d.lib->collect().status());
  test_assert(!d.lib->get(p) && !d.lib->get(g) && d.lib->get(copy) &&
              d.lib->validate().ok());
}

/* A parent's deletion isn't its children's. A path may name an object outside the scene.
 */
void testDeletedParent()
{
  IoDoc d;
  const BlockHandle c = d.object("c", 1.0), g = d.loose("g", double3(100, 0, 0));
  must(setValue(*d.ctx, "scene.objects[\"c\"].parent", d.ptr(g)));
  must(d.lib->collect().status());
  test_assert(d.lib->get(g) && xOf(*d.lib, c) == 101.0 && d.lib->usersOf(g).size() == 1);
  test_assert(deletePreview(*d.lib, std::span<const BlockHandle>(&g, 1)).size() == 1);
  for (int i = 0; i < 2; i++) {
    d.ok(kDeleteBlockCommand, {{"block", d.ptr(g)}});
    test_assert(d.lib->get(c)->state() == BlockState::Live && xOf(*d.lib, c) == 1.0);
    test_assert(d.lib->validate().ok());
    d.undo();
    test_assert(xOf(*d.lib, c) == 101.0);
  }
  d.redo();
  d.history->clear();
  must(d.lib->collect().status());
  test_assert(!d.lib->get(g) && xOf(*d.lib, c) == 1.0 && d.lib->validate().ok());
  {
    Loaded l(d, save(*d.lib));
    test_assert(l.obj("c").parent.target().isNull() && xOf(l.lib, l.byName("c")) == 1.0);
  }
  /* A cycle that nothing else keeps. */
  const BlockHandle x = d.loose("x"), y = d.loose("y");
  d.setParent(x, y);
  d.setParent(y, x);
  must(d.lib->collect().status());
  test_assert(!d.lib->get(x) && !d.lib->get(y));
}

/* ---- fields that this build doesn't know ---- */

void addOdd(Fields &f, Vector<BlockEntry> &to, BlockHandle strong, BlockHandle weak)
{
  Vector<RefCell> cells;
  for (BlockHandle h : {strong, weak}) {
    RefCell cell(h == strong ? RefKind::OptStrong : RefKind::Weak);
    cell.target = f.d.idOf(h);
    cells.append(cell);
  }
  to.append(detail::refField("newer", std::span<const RefCell>(cells.data(), 2)));
  to.append(detail::valueField("dataMatrix", PropValue::ofString("later")));
  BlockEntry raw = detail::valueField("flags", PropValue());
  raw.unknownTag = 200;
  raw.raw.append(7);
  to.append(std::move(raw));
}

/* Fields of other builds, kept whole in unreadFields(), each as it came: pointers (one
 * strong, one weak), a value without a def, a name twice, own fields of the wrong kind
 * (`parent` twice, `flags` three times, one of them a pointer), a version past 32 bits, and
 * a pointer in a field of a later type (a named entry of tag 201). Read by name (another
 * build's layout), each own field takes only the last field of its name, the writer's own;
 * every earlier one is kept, one its def would take too (the sixth review: before, the
 * kept `parent` pointer and `flags` 1 were consumed). They are references like others, and
 * are written back as they came. */
void testObjectFields()
{
  IoDoc d;
  d.lib->setAuditRelations(false);
  const BlockHandle kept = d.loose("kept"), gone = d.loose("gone"),
                    p = d.loose("p", double3(5, 0, 0));
  ObjectFields newer(d);
  newer.pointer("newer", kept)
      .pointer("older", gone, kSceneObjectStruct, RefKind::Weak)
      .pointer("parent", kept)
      .value("flags", PropValue::ofInt(1))
      .value("transformVersion", PropValue::ofInt(-1));
  ObjectFields wrong(d);
  wrong.pointer("flags", kept) /* an own field of another kind, with a reference */
      .value("transformVersion", PropValue::ofInt(int64_t(1) << 40))
      .value("data", PropValue::ofInt(3));
  ObjectFields f(d);
  f.keep(newer).keep(wrong).plain("dataMatrix", PropValue::ofString("later"));
  BlockEntry later = detail::valueField("parent", PropValue());
  later.unknownTag = 201;
  later.raw.append(7);
  RefCell cell(RefKind::Strong);
  cell.target = d.idOf(kept);
  later.refs.append(cell);
  detail::UnreadAccess::entries(f.kept).append(later);
  f.value("transformType", PropValue::ofString(kTrsTransform))
      .value("flags", PropValue::ofInt(2))
      .pointer("parent", p, kSceneObjectStruct, RefKind::Strong); /* its kind doesn't matter */
  BlockHandle h;
  must(readInto(d, kObjectType, f.payload(), &h));
  Object &o = d.obj(h);
  const char *names[] = {"newer", "older",            "parent", "flags",      "transformVersion",
                         "flags", "transformVersion", "data",   "dataMatrix", "parent"};
  test_assert(o.unread().empty() && o.unreadFields().size() == int(std::size(names)));
  for (int i = 0; i < o.unreadFields().size() && i < int(std::size(names)); i++) {
    test_assert(strcmp(o.unreadFields()[i].name.c_str(), names[i]) == 0);
  }
  test_assert(o.unreadFields()[2].refs.size() == 1 && o.unreadFields()[5].refs.size() == 1 &&
              o.unreadFields()[9].refs.size() == 1);
  test_assert(o.flags == ObjectFlags::Unselectable && o.parent.target() == d.idOf(p));
  test_assert(o.data.target().isNull() && o.parent.cell().kind == RefKind::OptStrong);
  test_assert(sameChannels(o.channels, d.trs->defaults()));
  /* They are references like others. */
  d.lib->setFlag(h, BlockFlags::Root, true);
  must(d.lib->collect().status());
  test_assert(d.lib->get(kept) && !d.lib->get(gone) && d.lib->get(p));
  d.lib->setFlag(h, BlockFlags::FakeUser, true);
  Result<BlockPayload> again = writePayload(*d.lib, h);
  must(again.status());
  must(checkPayloadRefs(*d.lib, h, *again));
  BlockHandle h2;
  must(readInto(d, kObjectType, *again, &h2));
  test_assert(same(writePayload(*d.lib, h2)->bytes, again->bytes) &&
              d.obj(h2).unreadFields() == o.unreadFields());
  /* The later type's field is still a named entry, of its tag, with its byte. */
  const Result<Vector<FieldDefInfo>> defs = payloadFieldDefs(*d.lib, *again);
  must(defs.status());
  int entries = 0;
  for (const FieldDefInfo &x : defs.ok() ? *defs : Vector<FieldDefInfo>()) {
    entries += x.isNamedEntry && strcmp(x.name.c_str(), "parent") == 0;
  }
  test_assert(entries == 1);
  Result<IdMap> ids = duplicateBlocks(*d.lib, std::span<const BlockHandle>(&h, 1));
  must(ids.status());
  const BlockHandle copy = d.lib->find(ids->find(d.idOf(h)));
  test_assert(d.obj(copy).unreadFields() == o.unreadFields());
  test_assert(d.obj(copy).byteSize() >= sizeof(Object) + std::size(names) * sizeof(BlockEntry));
  d.lib->setFlag(h2, BlockFlags::Root, true);
  Loaded l(d, save(*d.lib)); /* with the copy, whose FakeUser flag is a copy too */
  int found = 0;
  l.lib.forEach([&](BlockHandle x, const Datablock &b) {
    if (b.type() == TypeId::of(kObjectType) && b.state() == BlockState::Live) {
      const Object &y = *static_cast<Object *>(l.lib.get(x)->clientData());
      found += y.unreadFields() == o.unreadFields();
    }
  });
  test_assert(found == 3);
}

/* A `parent` whose pointer names no block is not set, and nothing is kept of it. */
void testNullPointerField()
{
  IoDoc d;
  ObjectFields f(d);
  StableRef none;
  none.type = StructId::of(kSceneObjectStruct);
  f.value("transformType", PropValue::ofString(kTrsTransform))
      .field(PropertyDef::pointerProp("parent", StructId::of(kSceneObjectStruct))
                 .access(PropAccess::Optional),
             PropValue::ofPointer(none));
  BlockHandle h;
  must(readInto(d, kObjectType, f.payload(), &h));
  const Object &o = d.obj(h);
  test_assert(o.parent.target().isNull() && o.unreadFields().empty());
  test_assert(!hasField(*d.lib, h, "parent"));
}

void testSceneFields()
{
  IoDoc d;
  d.lib->setAuditRelations(false);
  const BlockHandle kept = d.object("kept", 1.0), weak = d.object("weak", 2.0);
  Fields f(d);
  Vector<BlockEntry> &e = f.fields;
  addOdd(f, e, kept, weak);
  const auto vec2 = [](double x, double y) {
    const double c[] = {x, y};
    return PropValue::ofComponents(PropValue::Type::Vec2, c);
  };
  const double nan = std::numeric_limits<double>::quiet_NaN();
  e.append(detail::valueField("frame", PropValue::ofFloat(7.0)));
  e.append(detail::valueField("frame", PropValue::ofFloat(nan)));
  e.append(detail::valueField("startFrame", PropValue::ofFloat(3.0)));
  e.append(detail::valueField("startFrame", PropValue::ofString("x"))); /* 1 */
  e.append(detail::valueField("lengthUnit", PropValue::ofString("cm")));
  e.append(detail::valueField("lengthUnit", PropValue::ofString("parsec"))); /* 2 */
  e.append(detail::valueField("angleUnit", PropValue::ofString("turns")));   /* 3 */
  e.append(detail::valueField("massUnit", PropValue::ofInt(1)));             /* 4 */
  e.append(detail::valueField("timeUnit", PropValue::ofString("f")));
  e.append(detail::valueField("illuminanceUnit", PropValue::ofString("phot"))); /* 5 */
  for (const PropValue &v : {vec2(24.5, 1),
                             vec2(0, 1),
                             vec2(1e9, 1),
                             vec2(nan, 1),
                             vec2(50, 2),
                             vec2(2997, 100),
                             vec2(1, 1000000)}) /* 6 to 12 */
  {
    e.append(detail::valueField("frameRate", v));
  }
  e.append(detail::valueField("objects", PropValue::ofInt(1))); /* 13 */
  f.out.entries(std::span<const BlockEntry>(e.data(), size_t(e.size())));
  BlockHandle h;
  must(readInto(d, kSceneType, *PayloadAccess::take(f.out, 1), &h));
  const Scene &s = *Scene::of(*d.lib, h);
  test_assert(s.unreadFields().size() == 16 && s.frame == 7.0 &&
              s.units.startFrame == 3.0);
  test_assert(s.units.rate == FrameRate() && s.cells().size() == 0);
  test_assert(strcmp(s.units.displayUnit(UnitFamily::Length).symbol, "cm") == 0);
  test_assert(strcmp(s.units.displayUnit(UnitFamily::Time).symbol, "f") == 0);
  test_assert(s.units.displayUnit(UnitFamily::Mass).scale == 1.0);

  Result<BlockPayload> again = writePayload(*d.lib, h);
  must(again.status());
  must(checkPayloadRefs(*d.lib, h, *again));
  BlockHandle h2;
  must(readInto(d, kSceneType, *again, &h2));
  Scene &s2 = *Scene::of(*d.lib, h2);
  test_assert(same(writePayload(*d.lib, h2)->bytes, again->bytes) && s2.units == s.units);
  test_assert(s2.unreadFields().size() == 16 && s2.frame == 7.0);
  /* A setting that this build couldn't read is still the last one, so a newer build has
   * it. Until it is set. */
  const auto last = [&](const char *name) {
    BlockPayload p = *writePayload(*d.lib, h2);
    BlockReader in(*d.lib, p);
    Vector<BlockEntry> all;
    in.entries(all);
    PropValue v;
    for (const BlockEntry &x : all) {
      v = strcmp(x.name.c_str(), name) == 0 ? x.value : v;
    }
    return v;
  };
  test_assert(last("angleUnit") == PropValue::ofString("turns"));
  test_assert(last("frameRate") == vec2(1, 1000000) &&
              last("startFrame") == PropValue::ofFloat(3.0));
  test_assert(last("lengthUnit") == PropValue::ofString("cm"));
  must(s2.units.setDisplayUnit(UnitFamily::Angle, "rad"));
  s2.units.rate = *FrameRate::of(2997, 100);
  test_assert(last("angleUnit") == PropValue::ofString("rad") &&
              last("frameRate") == vec2(30000, 1001));
  test_assert(last("massUnit") == PropValue::ofInt(1) && last("factorUnit").tryString());
  /* An illuminance unit this build doesn't know is kept too, until one is set. */
  test_assert(last("illuminanceUnit") == PropValue::ofString("phot"));
  test_assert(s2.units.displayIndex(UnitFamily::Illuminance) == 0);
  must(s2.units.setDisplayUnit(UnitFamily::Illuminance, "fc"));
  test_assert(last("illuminanceUnit") == PropValue::ofString("fc"));
  /* The default again: the kept one is written, as for the other settings. */
  must(s2.units.setDisplayUnit(UnitFamily::Illuminance, "lx"));
  test_assert(last("illuminanceUnit") == PropValue::ofString("phot"));

  Scene *copy = s2.duplicate();
  test_assert(copy->unreadFields().size() == 16 && copy->byteSize() == s2.byteSize());
  test_assert(s2.byteSize() >= sizeof(Scene) + 16 * sizeof(BlockEntry));
  litestl::alloc::Delete(copy);
  d.lib->setFlag(h2, BlockFlags::Root, true);
  d.sc().remove(*d.lib, d.scene, d.idOf(kept)).status().ignore();
  d.sc().remove(*d.lib, d.scene, d.idOf(weak)).status().ignore();
  must(d.lib->collect().status());
  test_assert(d.lib->get(kept) && !d.lib->get(weak));
}

/* A scene writes each unit setting, a default too (unit stage U1 added illuminanceUnit),
 * so a file it saves always holds them. */
void testUnitsWritten()
{
  IoDoc d;
  const Result<BlockPayload> p = writePayload(*d.lib, d.scene);
  must(p.status());
  BlockReader in(*d.lib, *p);
  Vector<BlockEntry> all;
  in.entries(all);
  int found = 0;
  for (const BlockEntry &x : all) {
    if (strcmp(x.name.c_str(), "illuminanceUnit") == 0) {
      found++;
      test_assert(x.value == PropValue::ofString("lx"));
    }
    if (strcmp(x.name.c_str(), "factorUnit") == 0) {
      test_assert(x.value == PropValue::ofString(""));
    }
  }
  test_assert(found == 1);
}

void testEntries()
{
  Vector<BlockEntry> e;
  ChannelEntries c(e);
  e.append(detail::valueField("a", PropValue::ofFloat(1)));
  e.append(detail::valueField("a", PropValue::ofFloat(2)));
  BlockEntry raw = detail::valueField("raw", PropValue::ofFloat(1));
  raw.unknownTag = 200;
  e.append(raw);
  test_assert(c.get("a") == PropValue::ofFloat(2) && c.get("b").isUndefined() &&
              c.get("raw").isUndefined());
  test_assert(!c.rename("b", "a") && !c.remove("b") && e.size() == 3);
  test_assert(c.rename("a", "a") && e.size() == 3);
  test_assert(c.rename("a", "raw") && e.size() == 2 &&
              c.get("raw") == PropValue::ofFloat(2));
  c.set("raw", PropValue::ofFloat(5));
  test_assert(e.size() == 1 && c.get("raw") == PropValue::ofFloat(5));
  test_assert(c.remove("raw") && e.size() == 0);
}

} // namespace

int main()
{
  testLooseParents();
  testDeletedParent();
  testObjectFields();
  testNullPointerField();
  testSceneFields();
  testUnitsWritten();
  testEntries();
  return test_end();
}
