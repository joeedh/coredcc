/* Objects and scenes in files: saving and loading, transform types that aren't there or
 * have other channels, duplicating, appending, and payloads that are wrong. */
#include "fuzz.h"
#include "io_doc.h"

#include "coredcc/lib/duplicate.h"
#include "coredcc/lib/type_names.h"
#include "coredcc/scene/channel_io.h"

#include <cmath>
#include <limits>

test_init;

using namespace scene_test;

namespace {

double oddNumber(coredcc_test::SplitMix64 &r)
{
  const double odd[] = {0.0,
                        -0.0,
                        1.0,
                        1e300,
                        5e-324,
                        std::numeric_limits<double>::infinity(),
                        -std::numeric_limits<double>::infinity(),
                        0.1,
                        -1.0 / 3.0};
  return r.below(3) ? double(int64_t(r.next())) * 0x1p-40 : odd[r.below(9)];
}

/* ---- saving and loading ---- */

/* Random documents. What is compared is the data itself, not payloads. */
void testRoundTrip()
{
  coredcc_test::SplitMix64 r(5);
  for (int k = 0; k < 40 * coredcc_test::testScale(); k++) {
    IoDoc d;
    d.addEveryKind();
    const char *const types[] = {
        kTrsTransform, kFbxTransform, kMatrixTransform, "io.type"};
    std::vector<BlockHandle> objects;
    const int n = int(r.below(12));
    for (int i = 0; i < n; i++) {
      const std::string name = "o" + std::to_string(i);
      Result<BlockHandle> h = newObject(*d.lib, name, types[r.below(4)]);
      must(h.status());
      Object &o = d.obj(*h);
      const TransformType &type =
          *d.rt.ext<TransformRegistry>().find(o.transformTypeId());
      if (r.below(4)) {
        int32_t first = 0;
        for (const PropertyDef &def : type.channelDefs()) {
          for (int c = 0; c < detail::channelsOf(def.kind()); c++) {
            const bool integer = def.kind() == PropKind::Int;
            const double v =
                def.kind() == PropKind::Enum
                    ? double(def.enumMeta()
                                 ->items[int(
                                     r.below(uint32_t(def.enumMeta()->items.size())))]
                                 .value)
                : def.kind() == PropKind::Bool ? double(r.below(2))
                : integer ? double(int64_t(r.next() >> 11) - (int64_t(1) << 52))
                          : oddNumber(r);
            o.channels.set(first + c, v);
          }
          first += detail::channelsOf(def.kind());
        }
      }
      o.flags = ObjectFlags(r.below(4));
      if (i > 0 && r.below(2)) {
        d.setParent(*h, objects[r.below(uint32_t(i))]);
      }
      if (i > 0 && r.below(3) == 0) {
        d.setData(*h, objects[r.below(uint32_t(i))]);
      }
      if (r.below(5)) {
        must(d.sc().add(
            *d.lib, d.scene, *h, int(r.below(uint32_t(d.sc().cells().size() + 1)))));
      } else {
        d.lib->setFlag(*h, BlockFlags::FakeUser, true);
      }
      objects.push_back(*h);
    }
    Vector<BlockId> selection;
    for (BlockHandle h : objects) {
      if (r.below(2)) {
        selection.append(d.idOf(h));
      }
    }
    d.sc().setSelection(*d.lib, d.scene, selection);
    if (n && r.below(2)) {
      must(d.lib->writeRef(
          d.scene, d.sc().activeCell(), d.idOf(objects[r.below(uint32_t(n))])));
    }
    d.sc().frame = double(int64_t(r.next())) * 0x1p-50;
    d.sc().units.rate = *FrameRate::of(1 + r.below(100000), 1 + r.below(1001));
    d.sc().units.startFrame = double(int64_t(r.next())) * 0x1p-40;
    for (UnitFamily f : {UnitFamily::Length,
                         UnitFamily::Angle,
                         UnitFamily::Time,
                         UnitFamily::Mass,
                         UnitFamily::Factor,
                         UnitFamily::Illuminance})
    {
      must(d.sc().units.setDisplayIndex(
          f, int(r.below(uint32_t(UnitSettings::unitCount(f))))));
    }

    const Bytes bytes = save(*d.lib);
    test_assert(same(bytes, save(*d.lib)));
    Loaded b(d, bytes);
    test_assert(b.report.missingType == 0 && b.report.missingBlock == 0);
    test_assert(b.report.records == n + 1 && same(bytes, save(b.lib)));
    for (int i = 0; i < n; i++) {
      const Object &x = d.obj(objects[i]), &y = b.obj(("o" + std::to_string(i)).c_str());
      test_assert(x.transformType() == y.transformType() && x.flags == y.flags);
      test_assert(x.parent.target() == y.parent.target() &&
                  x.data.target() == y.data.target());
      test_assert(y.data.cell().kind == RefKind::OptStrong &&
                  y.parent.cell().kind == RefKind::OptStrong);
      test_assert(y.unreadFields().empty());
      test_assert(sameChannels(x.channels, y.channels) && y.unread().empty());
    }
    Scene &x = d.sc(), &y = b.sc();
    test_assert(x.cells().size() == y.cells().size() &&
                x.selection().size() == y.selection().size());
    for (int i = 0; i < int(y.cells().size()); i++) {
      test_assert(x.cells()[i].target == y.cells()[i].target);
      test_assert(y.cells()[i].kind == RefKind::OptStrong);
    }
    for (int i = 0; i < int(y.selection().size()); i++) {
      test_assert(x.selection()[i].target == y.selection()[i].target);
      test_assert(y.selection()[i].kind == RefKind::Weak);
    }
    test_assert(x.activeCell().target == y.activeCell().target);
    test_assert(y.activeCell().kind == RefKind::Weak);
    test_assert(sameBits(x.frame, y.frame) && x.units == y.units);
    test_assert(b.lib.get(b.byName("Scene"))->hasFlag(BlockFlags::Root));
    test_assert(b.lib.validate().ok());
    /* It is a document like any other. */
    d.evaluate();
    must(evaluateScene(b.ctx));
    for (BlockHandle h : d.sc().evaluatedObjects()) {
      ObjectEval f;
      const ObjectEval e = d.result(h);
      test_assert(b.sc().evaluated(b.lib.find(d.idOf(h)), f) && e.status == f.status);
      for (int i = 0; i < 16; i++) {
        const double *m = e.state.world, *w = f.state.world;
        test_assert(sameBits(m[i], w[i]));
      }
    }
    test_assert(b.lib.collect().ok() && b.byName("Scene"));
  }
}

/* What isn't there any more. */
void testGone()
{
  IoDoc d;
  const BlockHandle a = d.object("a"), b = d.object("b", 1.0), c = d.object("c", 2.0);
  d.setParent(a, b);
  d.setParent(c, a);
  d.setData(c, b);
  d.select({a, b, c});
  must(d.lib->writeRef(d.scene, d.sc().activeCell(), d.idOf(b)));
  must(d.lib->markDeleted(b));
  Loaded l(d, save(*d.lib));
  test_assert(!l.byName("b") && l.sc().cells().size() == 2 &&
              l.sc().objects(l.lib).size() == 2);
  /* Weak references keep their ids, others go. */
  test_assert(l.sc().selection().size() == 3 && l.sc().selected(l.lib).size() == 2);
  test_assert(!l.sc().active(l.lib) && !l.lib.resolveRef(l.obj("a").parent.cell()));
  test_assert(l.obj("c").data.target().isNull() && l.obj("a").parent.target().isNull());
  /* Places are found without the one that isn't there. */
  test_assert(l.sc().indexOf(l.lib, l.byName("c")) == 1);
  must(l.sc().add(l.lib, l.byName("Scene"), l.byName("Scene")));
  must(evaluateScene(l.ctx));
  /* Cells that are null. */
  int cell = 0;
  d.sc().forEachCell([&](RefCell &r) {
    r.target = cell++ == 0 || r.kind == RefKind::Weak ? BlockId() : r.target;
  });
  Loaded nulls(d, save(*d.lib));
  test_assert(nulls.sc().cells().size() == 1 &&
              nulls.sc().objects(nulls.lib)[0] == nulls.byName("c"));
  test_assert(nulls.sc().selection().size() == 0);
  /* A host's number that isn't one doesn't make a file that can't be read. */
  d.sc().frame = std::numeric_limits<double>::quiet_NaN();
  d.sc().units.startFrame = std::numeric_limits<double>::infinity();
  Loaded m(d, save(*d.lib));
  test_assert(m.sc().frame == 0.0 && m.sc().units == UnitSettings());
}

/* The data of an unregistered block type, and an object without its data in memory. */
void testNoData()
{
  IoDoc d;
  const BlockId id{ClientId::of(kCoredccClient), d.rt.newLocalId()};
  const BlockId id2{ClientId::of(kCoredccClient), d.rt.newLocalId()};
  d.lib->setAuditRelations(false);
  const BlockHandle o =
      *d.lib->createWithId(TypeId::of(kObjectType), id, "none", nullptr);
  const BlockHandle s =
      *d.lib->createWithId(TypeId::of(kSceneType), id2, "none", nullptr);
  for (BlockHandle h : {o, s}) {
    test_assert(isError(
        writePayload(*d.lib, h).status(), StatusCode::FailedPrecondition, "data"));
    test_assert(!duplicateBlocks(*d.lib, std::span<const BlockHandle>(&h, 1)).ok());
    test_assert(d.rt.ext<BlockTypeRegistry>()
                    .find(d.lib->get(h)->type())
                    ->provider->byteSize(*d.lib->get(h)) == 0);
  }
}

/* ---- transform types ---- */

BlockHandle addOfType(IoDoc &d, const char *name)
{
  const BlockHandle h = d.object(name);
  Object &o = d.obj(h);
  o.setTransformType("io.type");
  o.channels = d.rt.ext<TransformRegistry>().find("io.type")->defaults();
  /* on, size, count, mode, extra, at, four, turn */
  const double v[] = {
      1, 2.5, 7, 3, 8, 9, 10, 11, 12, 13, 14, 15, 16, 0.5, -0.5, 0.5, 2.0};
  for (int i = 0; i < int(std::size(v)); i++) {
    o.channels.set(i, v[i]);
  }
  return h;
}

/* A build without the type keeps its channels, and reads them when it has it. */
void testMissingType()
{
  IoDoc a;
  a.addEveryKind();
  const BlockHandle h = addOfType(a, "odd");
  const Object &from = a.obj(h);
  const BlockHandle child = a.object("child", 3.0);
  a.setParent(child, h);
  const Bytes bytes = save(*a.lib);

  IoDoc b;
  Loaded l(b, bytes);
  Object &o = l.obj("odd");
  test_assert(o.channels.size() == 0 && o.unreadFields().size() == 8 && o.unread().empty());
  test_assert(strcmp(o.transformType().c_str(), "io.type") == 0);
  test_assert(same(save(l.lib), bytes));
  must(evaluateScene(l.ctx));
  ObjectEval e;
  test_assert(l.sc().evaluated(l.byName("odd"), e) &&
              e.status == EvalStatus::MissingModel);
  test_assert(l.sc().evaluated(l.byName("child"), e) && e.status == EvalStatus::Ok);
  /* A copy has them too. */
  const BlockHandle odd = l.byName("odd");
  Result<IdMap> ids = duplicateBlocks(l.lib, std::span<const BlockHandle>(&odd, 1));
  must(ids.status());
  Object &copy =
      *static_cast<Object *>(l.lib.get(l.lib.find(ids->find(a.idOf(h))))->clientData());
  test_assert(copy.unreadFields() == o.unreadFields() && copy.byteSize() > sizeof(Object));
  /* Changing the type, and back as an undo does. The fields stay and are written under
   * the other type too, its channels after them (master hid its channel entries then, and
   * a save in that state lost them). */
  ObjectInfo info;
  ChannelBlock none;
  o.read(info, none);
  test_assert(none.size() == 0);
  must(writeTransformType(l.ctx, odd, TypeId::of(kTrsTransform), b.trs->defaults()));
  test_assert(o.unreadFields().size() == 8 && o.channels.size() == b.trs->channelCount());
  {
    Loaded trs(b, save(l.lib));
    test_assert(sameChannels(trs.obj("odd").channels, b.trs->defaults()));
    test_assert(trs.obj("odd").unreadFields() == o.unreadFields());
  }
  must(writeTransformType(l.ctx, odd, TypeId::of("io.type"), none));
  test_assert(o.unreadFields().size() == 8);
  /* The type comes. */
  b.addEveryKind();
  must(evaluateScene(l.ctx));
  test_assert(l.sc().evaluated(odd, e) && e.status == EvalStatus::Ok);
  test_assert(sameChannels(o.channels, from.channels) && o.unread().empty() &&
              o.unreadFields().empty());
  /* Also by a path, as the first thing that happens. A save has no need of it. */
  test_assert(copy.channels.size() == 0);
  Result<PropValue> v = getValue(l.ctx, "scene.objects[\"odd\"].transform.size");
  test_assert(v.ok() && v->asFloat() == 2.5);
  test_assert(same(save(l.lib), bytes) || l.lib.usersOf(odd).size() > 0);
  IoDoc c;
  Loaded late(c, bytes);
  c.addEveryKind();
  v = getValue(late.ctx, "scene.objects[\"odd\"].transform.count");
  test_assert(v.ok() && v->asInt() == 7);
  IoDoc g;
  Loaded later(g, bytes);
  g.addEveryKind();
  test_assert(same(save(later.lib), bytes));
}

/* Channels that are written while the type isn't there replace the file's; they have no
 * names. */
void testNumbers()
{
  IoDoc a, b;
  a.addEveryKind();
  addOfType(a, "odd");
  const Bytes bytes = save(*a.lib);
  Loaded l(b, bytes);
  ChannelBlock three(3);
  three.set(1, -0.0);
  three.set(2, 5.0);
  must(writeTransform(l.ctx, l.byName("odd"), three));
  test_assert(l.obj("odd").unread().empty());
  Loaded again(b, save(l.lib));
  test_assert(sameChannels(again.obj("odd").channels, three) &&
              again.obj("odd").unread().empty());
  test_assert(same(save(again.lib), save(l.lib)));
  b.addEveryKind();
  ObjectInfo info;
  ChannelBlock read;
  l.obj("odd").read(info, read);
  test_assert(sameChannels(read, three));
  again.obj("odd").read(info, read);
  test_assert(sameChannels(read, three));
  /* Nor do those of another count. */
  a.obj(a.byName("odd")).channels = three;
  Loaded wrong(a, save(*a.lib));
  test_assert(sameChannels(wrong.obj("odd").channels, three));
}

/* A build where the type has other channels. */
void testOtherVersion()
{
  IoDoc a, b;
  a.addEveryKind();
  const BlockHandle h = addOfType(a, "odd");
  const Bytes bytes = save(*a.lib);
  b.addEveryKind(1);
  Loaded l(b, bytes);
  Object &o = l.obj("odd");
  const auto is = [&](const char *channel, double v) {
    const Result<PropValue> r = getValue(
        l.ctx, ("scene.objects[\"odd\"].transform." + std::string(channel)).c_str());
    return r.ok() && (r->type() == PropValue::Type::Int    ? double(r->asInt())
                      : r->type() == PropValue::Type::Enum ? double(r->asEnum())
                                                           : r->asFloat()) == v;
  };
  /* 2.5 isn't an Int, THREE isn't there, nor is `extra`. */
  test_assert(is("size", 0.0) && is("count", 7.0) && is("mode", 22.0) &&
              o.unreadFields().size() == 3 && o.unread().empty());
  test_assert(o.channels.get(4) == 11.0 && o.channels.get(5) == 12.0 &&
              o.channels.get(13) == 2.0);
  test_assert(l.lib.validate().ok());
  /* The old build gets them back, and those that were set here. */
  {
    Loaded back(a, save(l.lib));
    Object &x = back.obj("odd");
    test_assert(x.channels.get(0) == 1.0 && x.channels.get(2) == 7.0);
    test_assert(x.channels.get(4) == 8.0 && x.channels.get(5) == 9.0 &&
                x.channels.get(6) == 10.0);
    test_assert(x.unread().empty() && x.unreadFields().empty());
  }
  must(setValue(
      l.ctx, "scene.objects[\"odd\"].transform.mode", PropValue::ofString("ONE")));
  must(setValue(l.ctx, "scene.objects[\"odd\"].transform.size", PropValue::ofInt(4)));
  must(
      setValue(l.ctx, "scene.objects[\"odd\"].transform.count", PropValue::ofFloat(7.5)));
  Loaded back(a, save(l.lib));
  Object &x = back.obj("odd");
  test_assert(x.channels.get(1) == 4.0 && x.channels.get(3) == 1.0);
  test_assert(x.channels.get(2) == 0.0 &&
              x.unreadFields().size() == 1); /* the count isn't an Int now */
  test_assert(x.channels.get(4) == 8.0);
  /* Whole numbers become Ints. */
  a.obj(h).channels.set(1, -3.0);
  a.obj(h).channels.set(3, 2.0);
  Loaded whole(b, save(*a.lib));
  test_assert(whole.obj("odd").channels.get(1) == -3.0 &&
              whole.obj("odd").channels.get(3) == 22.0);
  a.obj(h).channels.set(1, 1e18);
  Loaded large(b, save(*a.lib));
  test_assert(large.obj("odd").channels.get(1) == 0.0 &&
              large.obj("odd").unreadFields().size() == 2);
  /* Numbers that a channel can't hold, and a zero that isn't one of an Int. The first
   * `size` is another build's, kept before the fields. */
  ObjectFields first(b);
  first.value("size", PropValue::ofFloat(-0.0));
  ObjectFields f(b, typedRecord("io.type"));
  f.keep(first)
      .value("transformType", PropValue::ofString("io.type"))
      .value("count", PropValue::ofInt((int64_t(1) << 53) + 1))
      .value("size", PropValue::ofInt((int64_t(1) << 53) + 2));
  b.lib->setAuditRelations(false);
  BlockHandle read;
  must(readInto(b, kObjectType, f.payload(), &read));
  test_assert(sameBits(b.obj(read).channels.get(1), 0.0) &&
              b.obj(read).channels.get(2) == 0.0);
  /* The first `size` is taken; the count and the second `size` are kept. */
  test_assert(b.obj(read).unreadFields().size() == 2 && b.obj(read).unread().empty());
}

/* Fields this build doesn't know: values (with a def or without) are offered to the
 * channel of their name, and every field nothing takes is kept whole in unreadFields(),
 * references and all, in the file's order. They stay with the object through any change of
 * transform type. */
void testUnread()
{
  IoDoc d;
  d.lib->setAuditRelations(false);
  const BlockHandle target = d.loose("target");
  ObjectFields other(d);
  other.value("location", PropValue::ofVec3(1, 2, 3))
      .pointer("strong", target, kSceneObjectStruct, RefKind::Strong)
      /* A name of a channel, with a reference: not what this build means by it. */
      .pointer("scale", target, kSceneObjectStruct, RefKind::Weak);
  ObjectFields f(d);
  f.keep(other);
  BlockEntry raw = detail::valueField("rotation", PropValue()); /* a later tag */
  raw.unknownTag = 200;
  raw.raw.append(7);
  detail::UnreadAccess::entries(f.kept).append(raw);
  f.plain("new", PropValue::ofString("text"));
  f.value("transformType", PropValue::ofString(kTrsTransform))
      .value("location", PropValue::ofVec3(4, 5, 6))
      .value("scale", PropValue::ofVec2(4, 5));
  BlockHandle h;
  must(readInto(d, kObjectType, f.payload(), &h));
  Object &o = d.obj(h);
  /* Both `location`s taken, the last standing; kept: strong, the pointer scale, rotation,
   * new, scale (4, 5). */
  const char *names[] = {"strong", "scale", "rotation", "new", "scale"};
  test_assert(o.unread().empty() && o.unreadFields().size() == 5);
  for (int i = 0; i < o.unreadFields().size() && i < 5; i++) {
    test_assert(strcmp(o.unreadFields()[i].name.c_str(), names[i]) == 0);
  }
  test_assert(*plainKeptValue(o.unreadFields()[4]) == PropValue::ofVec2(4, 5));
  ChannelBlock want = d.trs->defaults();
  put(want, trs::kLocation, double3(4, 5, 6));
  test_assert(sameChannels(o.channels, want));
  Result<BlockPayload> again = writePayload(*d.lib, h);
  must(again.status());
  must(checkPayloadRefs(*d.lib, h, *again));
  test_assert(again->refs.size() == 2);
  BlockHandle h2;
  must(readInto(d, kObjectType, *again, &h2));
  /* Read the same way again, and written the same; `rotation` is still an entry of its
   * tag, with its byte. */
  test_assert(d.obj(h2).unreadFields() == o.unreadFields() && d.obj(h2).unread().empty());
  test_assert(same(writePayload(*d.lib, h2)->bytes, again->bytes));
  const Result<Vector<FieldDefInfo>> defs = payloadFieldDefs(*d.lib, *again);
  must(defs.status());
  bool entry = false;
  for (const FieldDefInfo &x : defs.ok() ? *defs : Vector<FieldDefInfo>()) {
    entry = entry || (x.isNamedEntry && strcmp(x.name.c_str(), "rotation") == 0);
  }
  test_assert(entry);
  BlockEntry back;
  for (const BlockEntry &e : detail::UnreadAccess::view(o.unreadFields())) {
    back = strcmp(e.name.c_str(), "rotation") == 0 ? e : back;
  }
  test_assert(back.refs.size() == 0 && back.raw.size() > 0 &&
              back.raw[int(back.raw.size()) - 1] == 7);
  /* They keep their targets, also through another transform type (which shows and
   * writes them too) and back, and all five stay (master kept all five too, but stopped
   * reporting the targets while the type was another). */
  const UnreadFields kept = d.obj(h2).unreadFields(); /* the collect frees `h` */
  d.lib->setFlag(h2, BlockFlags::Root, true);
  must(d.lib->collect().status());
  test_assert(d.lib->get(target) && d.lib->usersOf(target).size() == 1);
  must(writeTransformType(*d.ctx, h2, d.matrix->id(), d.matrix->defaults()));
  test_assert(d.lib->usersOf(target).size() == 1 && d.obj(h2).unreadFields() == kept);
  must(checkPayloadRefs(*d.lib, h2, writePayload(*d.lib, h2).value()));
  must(writeTransformType(*d.ctx, h2, d.trs->id(), want));
  test_assert(d.lib->usersOf(target).size() == 1 && d.obj(h2).unreadFields() == kept);
  d.lib->setFlag(h2, BlockFlags::Root, false);
}

/* ---- duplicating and appending ---- */

void testDuplicate()
{
  IoDoc d;
  const BlockHandle a = d.object("a", 1.0), b = d.object("b", 2.0),
                    data = d.shapeBlock("data", 1.0);
  d.setParent(b, a);
  d.setData(b, data);
  d.setData(a, data);
  d.select({b});
  must(d.lib->writeRef(d.scene, d.sc().activeCell(), d.idOf(a)));
  d.sc().frame = 7.0;
  d.sc().units.rate = *FrameRate::of(25);
  must(d.sc().units.setDisplayUnit(UnitFamily::Time, "f"));
  d.evaluate();
  const BlockHandle set[] = {d.scene, b};
  const BlockId sceneId = d.idOf(d.scene);
  Result<IdMap> ids = duplicateBlocks(*d.lib, set);
  must(ids.status());
  Scene &copy = *Scene::of(*d.lib, d.lib->find(ids->find(sceneId)));
  const BlockHandle b2 = d.lib->find(ids->find(d.idOf(b)));
  test_assert(copy.objects(*d.lib).size() == 2 && copy.objects(*d.lib)[0] == a);
  test_assert(copy.objects(*d.lib)[1] == b2 && copy.indexOf(*d.lib, b2) == 1);
  test_assert(copy.indexOf(*d.lib, b) == -1 && copy.selected(*d.lib).size() == 1);
  test_assert(copy.selected(*d.lib)[0] == b2 && copy.active(*d.lib) == a &&
              copy.frame == 7.0);
  test_assert(copy.units == d.sc().units && copy.evaluatedObjects().size() == 0);
  test_assert(d.obj(b2).parent.target() == d.idOf(a) &&
              d.obj(b2).data.target() == d.idOf(data));
  test_assert(sameChannels(d.obj(b2).channels, d.obj(b).channels));
  /* They are each on their own. */
  d.obj(b2).channels.set(0, 50.0);
  test_assert(d.obj(b).channels.get(0) == 2.0);
  must(copy.remove(*d.lib, d.lib->find(ids->find(sceneId)), d.idOf(a)).status());
  test_assert(d.sc().objects(*d.lib).size() == 2 && d.lib->validate().ok());
  must(evaluateScene(*d.ctx, d.lib->find(ids->find(sceneId))));
  test_assert(copy.evaluatedObjects().size() == 2); /* with the parent */
  /* A host-owned data block that isn't saved. */
  SaveReport report;
  test_assert(saveLibrary(*d.lib, &report).ok() && report.transient.size() == 1);
}

void testAppend()
{
  IoDoc a, b;
  const BlockHandle x = a.object("x", 1.0), y = a.object("y", 2.0);
  a.setParent(y, x);
  a.select({y});
  must(a.lib->writeRef(a.scene, a.sc().activeCell(), a.idOf(x)));
  const Bytes bytes = save(*a.lib);
  for (int i = 0; i < 2; i++) {
    Result<AppendResult> r = appendLibrary(*b.ctx, view(bytes));
    must(r.status());
    test_assert(r->report.issues.total == 0 && r->ids.size() == 3);
    const BlockHandle s = b.lib->find(r->ids.find(a.idOf(a.scene)));
    const BlockHandle x2 = b.lib->find(r->ids.find(a.idOf(x)));
    const BlockHandle y2 = b.lib->find(r->ids.find(a.idOf(y)));
    Scene &sc = *Scene::of(*b.lib, s);
    test_assert(sc.objects(*b.lib).size() == 2 && sc.indexOf(*b.lib, y2) == 1);
    test_assert(sc.active(*b.lib) == x2 && sc.selected(*b.lib)[0] == y2);
    test_assert(b.obj(y2).parent.target() == b.idOf(x2));
    test_assert(b.lib->get(s)->hasFlag(BlockFlags::FakeUser));
    must(evaluateScene(*b.ctx, s));
    ObjectEval e;
    test_assert(sc.evaluated(y2, e) && solve::translationOf(e.state.world)[0] == 3.0);
  }
  test_assert(b.sc().objects(*b.lib).size() == 0 && b.lib->validate().ok());
}

/* Two names of a client: one block is in the list once. */
void testAliases()
{
  IoDoc d;
  const char *const aliases[] = {"other.client"};
  must(d.rt.ext<ClientRegistry>().add(kCoredccClient, aliases).status());
  const BlockHandle a = d.object("a", 1.0);
  BlockId alias = d.idOf(a);
  alias.client = ClientId::of("other.client");
  BlockWriter out(*d.lib);
  Vector<RefCell> list;
  for (const BlockId &id : {d.idOf(a), BlockId(), alias, alias}) {
    RefCell cell(RefKind::OptStrong);
    cell.target = id;
    list.append(cell);
  }
  const std::span<const RefCell> cells(list.data(), size_t(list.size()));
  out.entries(std::vector<BlockEntry>{detail::refField("selected", cells),
                                      detail::refField("objects", cells),
                                      detail::refField("objects", cells)});
  BlockHandle h;
  d.lib->setAuditRelations(false);
  must(readInto(d, kSceneType, *PayloadAccess::take(out, 1), &h));
  const Scene &s = *Scene::of(*d.lib, h);
  test_assert(s.cells().size() == 1 && s.selection().size() == 1);
  test_assert(s.cells()[0].kind == RefKind::OptStrong &&
              s.selection()[0].kind == RefKind::Weak);
  test_assert(s.objects(*d.lib).size() == 1 && s.selected(*d.lib).size() == 1);
}

/* ---- payloads that are wrong ---- */

void testHostile()
{
  IoDoc d;
  d.addEveryKind();
  d.lib->setAuditRelations(false);
  const BlockHandle a = addOfType(d, "a"), b = d.object("b", 2.0);
  d.setParent(a, b);
  d.setData(a, b);
  d.select({a, b});
  const BlockPayload payloads[] = {
      *writePayload(*d.lib, a), *writePayload(*d.lib, b), *writePayload(*d.lib, d.scene)};
  coredcc_test::SplitMix64 r(9);
  int refused = 0, read = 0;
  for (int k = 0; k < 3; k++) {
    const char *type = k < 2 ? kObjectType : kSceneType;
    const BlockPayload &p = payloads[k];
    for (int n = 0; n < int(p.bytes.size()); n++) {
      BlockPayload cut = p;
      cut.bytes.resize(size_t(n));
      test_assert(isError(readInto(d, type, cut), StatusCode::InvalidArgument));
    }
    BlockPayload more = p;
    more.bytes.append(0);
    test_assert(!readInto(d, type, more).ok());
    for (int i = 0; i < 3000 * coredcc_test::testScale(); i++) {
      BlockPayload bad = p;
      for (uint32_t c = 1 + r.below(3); c > 0; c--) {
        bad.bytes[int(r.below(uint32_t(bad.bytes.size())))] = uint8_t(r.next());
      }
      BlockHandle h;
      const Status s = readInto(d, type, bad, &h);
      (s.ok() ? read : refused)++;
      if (s.ok()) {
        must(writePayload(*d.lib, h).status());
        if (k == 2) {
          must(d.sc().contains(*d.lib, h) ? Status() : evaluateScene(*d.ctx, h));
        }
      }
      must(d.lib->markDeleted(h));
      must(d.lib->destroyFromHistory(h));
    }
  }
  test_assert(refused > 500 && read > 500);
  /* What isn't read leaves no name behind: an old payload, and fields that disagree
   * with their schema's name. */
  BlockWriter out(*d.lib);
  out.entry(detail::valueField("transformType", PropValue::ofString("io.nothing")));
  test_assert(!readInto(d, kObjectType, *PayloadAccess::take(out, 1)).ok());
  ObjectFields f(d, typedRecord("io.nothing"));
  f.value("transformType", PropValue::ofString("io.other"));
  test_assert(isError(readInto(d, kObjectType, f.payload()), StatusCode::InvalidArgument));
  test_assert(!d.rt.nameOf(TypeId::of("io.nothing")) && !d.rt.nameOf(TypeId::of("io.other")));
  d.lib->setQuarantine(false);
}

void testMemory()
{
  IoDoc d;
  const BlockHandle a = d.object("a");
  const BlockTypeRegistry &types = d.rt.ext<BlockTypeRegistry>();
  const auto size = [&](BlockHandle h) {
    const Datablock &b = *d.lib->get(h);
    return types.find(b.type())->provider->byteSize(b);
  };
  test_assert(size(a) >= sizeof(Object) + 10 * sizeof(double));
  const uint64_t one = size(d.scene);
  d.object("b");
  test_assert(size(d.scene) == one + sizeof(RefCell));
  d.select({a});
  test_assert(size(d.scene) == one + 2 * sizeof(RefCell));
}

/* A renamed transform type: a file with the old name loads as the new one, with its
 * channels, and saves the new name. */
void testTypeAlias()
{
  IoDoc a;
  a.addEveryKind();
  const Object &from = a.obj(addOfType(a, "odd"));
  const Bytes bytes = save(*a.lib);

  IoDoc b;
  b.addEveryKind(0, "io.renamed");
  must(b.rt.ext<TypeAliases>().add(TypeNameKind::Transform, "io.type", "io.renamed"));
  Loaded l(b, bytes);
  const Object &o = l.obj("odd");
  test_assert(strcmp(o.transformType().c_str(), "io.renamed") == 0);
  test_assert(o.unread().size() == 0 && o.channels.size() == from.channels.size());
  for (int32_t i = 0; i < from.channels.size(); i++) {
    test_assert(o.channels.get(i) == from.channels.get(i));
  }

  IoDoc c;
  c.addEveryKind(0, "io.renamed");
  Loaded again(c, save(l.lib));
  const Object &p = again.obj("odd");
  test_assert(strcmp(p.transformType().c_str(), "io.renamed") == 0);
  test_assert(p.unread().size() == 0 && p.channels.size() == from.channels.size());
}

} // namespace

int main()
{
  testRoundTrip();
  testGone();
  testNoData();
  testMissingType();
  testNumbers();
  testOtherVersion();
  testUnread();
  testDuplicate();
  testAppend();
  testAliases();
  testTypeAlias();
  testHostile();
  testMemory();
  return test_end();
}
