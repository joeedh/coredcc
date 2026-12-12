/* coredcc.Object between builds, by master's rule carried into fields of a schema (the
 * object schema plan's "Third review"). Master wrote the entries it didn't take first and
 * its own channels after them, and a reader took, for each channel, the last entry of its
 * name the channel accepted; everything else stayed, and nothing was ever dropped. Each
 * expectation here is master's result for the same sequence, derived from master's
 * object_io.cc and channel_io.cc (readFrom, takeChannel, write). */
#include "io_doc.h"

#include "coredcc/scene/commands.h"

#include "relations_watch.h"

test_init;

using namespace scene_test;
using coredcc_test::RelationsWatch;

namespace {

size_t countNamed(const UnreadFields &u, const char *name)
{
  size_t n = 0;
  for (int i = 0; i < u.size(); i++) {
    n += strcmp(u[i].name.c_str(), name) == 0;
  }
  return n;
}

/* io.type of version 1 but with `size` a Vec2, which A's Float `size` refuses. */
void addSizeAsVec2(IoDoc &d)
{
  must(registerImpl<TransformModel, FnModel>(d.rt, "io.type#vec2"));
  FnModel *m = litestl::alloc::New<FnModel>("FnModel");
  m->fn = [](const EvalContext &, const TransformState &p) { return p; };
  Result<Owned<TransformModel>> owned = own<TransformModel>(d.rt, "io.type#vec2", m);
  must(owned.status());
  TransformTypeInfo info = everyKind(1);
  info.channels[1] = PropertyDef::vecProp("size", 2);
  must(d.rt.ext<TransformRegistry>().add(std::move(info), std::move(owned).value()).status());
}

/* An object `odd` of io.type with `size` (channel 1) set, saved. */
Bytes fileWithSize(IoDoc &a, double size)
{
  const BlockHandle h = a.object("odd");
  Object &o = a.obj(h);
  o.setTransformType("io.type");
  o.channels = a.rt.ext<TransformRegistry>().find("io.type")->defaults();
  o.channels.set(1, size);
  return save(*a.lib);
}

size_t payloadSize(const Loaded &l)
{
  const Result<BlockPayload> p = writePayload(const_cast<Library &>(l.lib), l.byName("odd"));
  must(p.status());
  return p.ok() ? size_t(p->bytes.size()) : 0;
}

/* A writes `size` 2.5; B's Int `size` refuses it. Master: B keeps 2.5 and writes its own
 * `size` (0) after it; A accepts an Int, so A reads B's 0, the last it accepts. Nothing
 * grows, and B's save of its own load is the same bytes. */
void testRefusedTakenBack()
{
  IoDoc a, b;
  a.addEveryKind(0);
  b.addEveryKind(1);
  Bytes bytes = fileWithSize(a, 2.5);
  size_t sizeA = 0, sizeB = 0;
  for (int round = 0; round < 10; round++) {
    Loaded inB(b, bytes);
    test_assert(countNamed(inB.obj("odd").unreadFields(), "size") == (round == 0 ? 1u : 0u));
    test_assert(inB.obj("odd").channels.get(1) == 0.0);
    const Bytes fromB = save(inB.lib);
    {
      Loaded again(b, fromB);
      test_assert(same(save(again.lib), fromB));
    }
    Loaded inA(a, fromB);
    test_assert(inA.obj("odd").channels.get(1) == 0.0);
    test_assert(countNamed(inA.obj("odd").unreadFields(), "size") == 0);
    if (round == 1) {
      sizeA = payloadSize(inA);
      sizeB = payloadSize(inB);
    }
    test_assert(round < 1 || (payloadSize(inA) == sizeA && payloadSize(inB) == sizeB));
    bytes = save(inA.lib);
  }
}

/* As above, but B's `size` is a Vec2, which A refuses: each keeps the other's field whole,
 * A reads its 2.5 every round, and the payloads stay the same size (master: the same). */
void testRefusedBothWays()
{
  IoDoc a, c;
  a.addEveryKind(0);
  addSizeAsVec2(c);
  Bytes bytes = fileWithSize(a, 2.5);
  size_t sizeA = 0, sizeC = 0;
  for (int round = 0; round < 10; round++) {
    Loaded inC(c, bytes);
    test_assert(countNamed(inC.obj("odd").unreadFields(), "size") == 1);
    const Bytes fromC = save(inC.lib);
    Loaded inA(a, fromC);
    test_assert(inA.obj("odd").channels.get(1) == 2.5);
    test_assert(countNamed(inA.obj("odd").unreadFields(), "size") == 1);
    if (round == 1) {
      sizeA = payloadSize(inA);
      sizeC = payloadSize(inC);
    }
    test_assert(round < 1 || (payloadSize(inA) == sizeA && payloadSize(inC) == sizeC));
    bytes = save(inA.lib);
  }
}

/* A channel B hasn't (`extra`): B keeps the field whole and writes it back, and A takes it
 * again, ten rounds, the payloads the same size each round (master: the same). */
void testChannelOneBuildHasnt()
{
  IoDoc a, b;
  a.addEveryKind(0);
  b.addEveryKind(1);
  const BlockHandle h = a.object("odd");
  Object &o = a.obj(h);
  o.setTransformType("io.type");
  o.channels = a.rt.ext<TransformRegistry>().find("io.type")->defaults();
  o.channels.set(4, 8.0);
  o.channels.set(5, 9.0);
  o.channels.set(6, 10.0);
  Bytes bytes = save(*a.lib);
  size_t sizeA = 0, sizeB = 0;
  for (int round = 0; round < 10; round++) {
    Loaded inB(b, bytes);
    test_assert(countNamed(inB.obj("odd").unreadFields(), "extra") == 1);
    Loaded inA(a, save(inB.lib));
    const Object &x = inA.obj("odd");
    test_assert(x.channels.get(4) == 8.0 && x.channels.get(5) == 9.0 && x.channels.get(6) == 10.0);
    test_assert(x.unreadFields().empty() && x.unread().empty());
    if (round == 0) {
      sizeA = payloadSize(inA);
      sizeB = payloadSize(inB);
    }
    test_assert(payloadSize(inA) == sizeA && payloadSize(inB) == sizeB);
    bytes = save(inA.lib);
  }
}

/* Kept fields named like channels but of another kind: a pointer `scale`, a list
 * `location`. Editing every channel changes neither, the relations stay right, and the
 * pointer keeps its target (master kept both entries the same way). */
void testKeptPointerAndList()
{
  IoDoc d;
  const BlockHandle target = d.loose("target");
  ObjectFields other(d);
  other.pointer("scale", target, kSceneObjectStruct, RefKind::Strong);
  ObjectFields f(d);
  f.keep(other);
  Vector<PropValue> items;
  items.append(PropValue::ofFloat(1));
  f.plain("location", PropValue::ofList(std::move(items)));
  f.value("transformType", PropValue::ofString(kTrsTransform));
  BlockHandle h;
  must(readInto(d, kObjectType, f.payload(), &h));
  d.lib->setFlag(h, BlockFlags::Root, true);
  const UnreadFields before = d.obj(h).unreadFields();
  test_assert(before.size() == 2 && d.lib->usersOf(target).size() == 1);
  RelationsWatch watch(*d.lib);
  ChannelBlock c = d.obj(h).channels;
  c.set(0, 1.0);
  must(writeTransform(*d.ctx, h, c));
  for (int i = 0; i < c.size(); i++) {
    c.set(i, c.get(i) + 0.5);
  }
  must(writeTransform(*d.ctx, h, c));
  test_assert(d.obj(h).unreadFields() == before);
  watch.audit("after the edits");
  must(d.lib->collect().status());
  test_assert(d.lib->get(target) && d.lib->usersOf(target).size() == 1);
}

/* A command that changes a channel, undone: the save is the bytes it was before the
 * command, also for an object holding another build's refused value. */
void testUndoBytes()
{
  IoDoc a, b;
  a.addEveryKind(0);
  b.addEveryKind(1);
  Loaded inB(b, fileWithSize(a, 2.5));
  const BlockHandle h = inB.byName("odd");
  const Bytes before = save(inB.lib);
  ChannelBlock seven = inB.obj("odd").channels;
  seven.set(1, 7.0);
  ObjectChanges ch;
  ObjectChanges::Values v;
  v.channels = &seven;
  must(ch.write(inB.ctx, h, v));
  ch.undo(inB.ctx);
  test_assert(same(save(inB.lib), before));
  /* A drag through 7 that ends where it began. */
  ChannelBlock start = inB.obj("odd").channels;
  ObjectChanges drag;
  must(drag.write(inB.ctx, h, v));
  must(drag.rewrite(inB.ctx, 0, start));
  test_assert(same(save(inB.lib), before));
}

} // namespace

int main()
{
  testRefusedTakenBack();
  testRefusedBothWays();
  testChannelOneBuildHasnt();
  testKeptPointerAndList();
  testUndoBytes();
  return test_end();
}
