/* The evaluator plan's S3: stable places. A block that leaves the scene leaves a vacant
 * place, one that comes back takes its place again, and a new one takes a vacant place or
 * is appended; none of these looks every object up again. Each change runs on two
 * documents made alike, one with SceneSettings::patchLookups off, and is compared by
 * handle; what changed must be listed in Scene::lastChanges, and the BVH must find what a
 * brute force finds. */
#include "pair_doc.h"

#include "coredcc/api/change_bus.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

test_init;

using namespace scene_test;

namespace {

/* An Object made the way newObject makes one, for createWithId. */
Object *objectData(CommandDoc &d, double x)
{
  Object *o = litestl::alloc::New<Object>("coredcc::Object", &d.rt);
  o->setTransformType(kTrsTransform);
  o->channels = d.trs->defaults();
  o->channels.set(trs::kLocation, x);
  return o;
}

BlockId placeholder(CommandDoc &d, const char *type)
{
  PlaceholderInfo info;
  info.reason = PlaceholderReason::MissingBlock;
  info.typeName = type;
  info.name = "missing";
  const BlockId id{ClientId::of(kCoredccClient), d.rt.newLocalId()};
  must(d.lib->addPlaceholder(id, info).status());
  return id;
}

void testDeletes()
{
  Pair p;
  std::vector<BlockHandle> o;
  for (int i = 0; i < 24; i++) {
    o.push_back(p.make([&](CommandDoc &d) {
      return d.object(("o" + std::to_string(i)).c_str(), double(i));
    }));
  }
  const BlockHandle A = p.make([](CommandDoc &d) { return d.shapeBlock("A", 1.0); });
  p.each([&](CommandDoc &d) {
    for (int i = 1; i < 24; i++) {
      if (i % 4) {
        d.setParent(o[size_t(i)], o[size_t(i) - 1]); /* chains of four */
      }
    }
    for (int i = 0; i < 6; i++) {
      d.setData(o[size_t(i)], A);
    }
    d.evaluate();
  });
  test_assert(sameByHandle(p, "the start"));

  const int at2 = placeOf(p.a.sc(), o[2]);
  step(p, "an object deleted", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kDeleteObjectCommand, {{"objects", d.refsTo({o[2]})}});
  });
  test_assert(!p.a.sc().evaluatedObjects()[at2]);
  step(p, "undone", Expect::Patch, [&](CommandDoc &d) { d.undo(); });
  test_assert(placeOf(p.a.sc(), o[2]) == at2); /* the place it left */
  step(p, "redone", Expect::Patch, [&](CommandDoc &d) { d.redo(); });
  step(p, "undone again", Expect::Patch, [&](CommandDoc &d) { d.undo(); });

  step(p, "a parent with children deleted as a block", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kDeleteBlockCommand, {{"blocks", d.refsTo({o[5]})}});
  });
  step(p, "undone", Expect::Patch, [&](CommandDoc &d) { d.undo(); });
  step(p, "a shared mesh deleted", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kDeleteBlockCommand, {{"blocks", d.refsTo({A})}});
  });
  step(p, "undone", Expect::Patch, [&](CommandDoc &d) { d.undo(); });
  step(p, "deleted, the children's world not kept", Expect::Patch, [&](CommandDoc &d) {
    d.ok(
        kDeleteObjectCommand,
        {{"objects", d.refsTo({o[9]})}, {"keepChildrenWorld", PropValue::ofBool(false)}});
  });
  step(p, "undone", Expect::Patch, [&](CommandDoc &d) { d.undo(); });
  step(p, "two deleted at once", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kDeleteObjectCommand, {{"objects", d.refsTo({o[13], o[17]})}});
  });
  step(p, "a time change with vacant places", Expect::Either, [&](CommandDoc &d) {
    d.sc().frame = 2.0;
  });
  step(p, "undone", Expect::Patch, [&](CommandDoc &d) { d.undo(); });

  /* Membership: unlinked, linked again, a new object. */
  step(p, "unlinked", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kUnlinkSceneCommand, {{"objects", d.refsTo({o[20]})}});
  });
  ObjectEval e;
  test_assert(p.a.sc().evaluated(o[20], e) && !e.member); /* a parent of members */
  step(p, "a leaf unlinked", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kUnlinkSceneCommand, {{"objects", d.refsTo({o[23]})}});
  });
  test_assert(!p.a.sc().evaluated(o[23], e));
  step(p, "linked again", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kLinkSceneCommand, {{"objects", d.refsTo({o[20], o[23]})}});
  });
  test_assert(p.a.result(o[20]).member);
  const int vacated = placeOf(p.a.sc(), o[22]);
  step(p, "an object deleted, not by a command", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->markDeleted(o[22]));
  });
  BlockHandle made;
  step(p, "a new object takes its place", Expect::Patch, [&](CommandDoc &d) {
    made = d.blockOut(d.ok(kNewObjectCommand), "object");
  });
  test_assert(placeOf(p.a.sc(), made) == vacated);
  const int size = int(p.a.sc().results().size());
  step(p, "another is appended", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kNewObjectCommand, {{"parent", d.ptr(o[0])}});
  });
  test_assert(int(p.a.sc().results().size()) == size + 1);
  step(p, "a time change after the append", Expect::Either, [&](CommandDoc &d) {
    d.sc().frame = 3.0;
  });
  step(p, "appended and the time changed together", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kNewObjectCommand);
    d.sc().frame = 4.0;
  });
  step(p, "the host destroys an object with children", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->onHostDestroyed(d.idOf(o[4])));
  });
  step(p, "and restores it", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->onHostRestored(d.idOf(o[4])));
  });
}

void testParents()
{
  Pair p;
  std::vector<BlockHandle> o;
  for (int i = 0; i < 12; i++) {
    o.push_back(p.make([&](CommandDoc &d) {
      return d.object(("o" + std::to_string(i)).c_str(), double(2 * i));
    }));
  }
  const BlockHandle P =
      p.make([](CommandDoc &d) { return d.loose("P", double3(1, 1, 0)); });
  const BlockHandle Q =
      p.make([](CommandDoc &d) { return d.loose("Q", double3(2, 2, 0)); });
  const BlockHandle R =
      p.make([](CommandDoc &d) { return d.loose("R", double3(3, 0, 0)); });
  p.each([](CommandDoc &d) { d.evaluate(); });

  ObjectEval e;
  step(p, "reparented onto a loose object", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[1], P);
  });
  test_assert(p.a.sc().evaluated(P, e) && !e.member);
  step(p, "whose own parent is loose too", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(P, Q);
  });
  test_assert(p.a.sc().evaluated(Q, e) && !e.member);
  step(p, "a second child", Expect::Patch, [&](CommandDoc &d) { d.setParent(o[2], P); });
  step(p, "one child away", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[1], BlockHandle());
  });
  test_assert(p.a.sc().evaluated(P, e));
  step(p, "the other away: the chain goes", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[2], o[3]);
  });
  test_assert(!p.a.sc().evaluated(P, e) && !p.a.sc().evaluated(Q, e));
  step(p, "back onto the chain", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[4], P);
  });
  step(p, "a loose parent deleted", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kDeleteBlockCommand, {{"blocks", d.refsTo({P})}});
  });
  test_assert(!p.a.sc().evaluated(P, e) && !p.a.sc().evaluated(Q, e));
  step(p, "undone", Expect::Patch, [&](CommandDoc &d) { d.undo(); });
  test_assert(p.a.sc().evaluated(Q, e));

  step(p, "a cycle of loose objects", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(Q, R);
    d.setParent(R, Q);
  });
  test_assert(p.a.statusOf(Q) == EvalStatus::Cycle);
  step(p, "left by its member", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[4], BlockHandle());
  });
  test_assert(!p.a.sc().evaluated(P, e) && !p.a.sc().evaluated(Q, e) &&
              !p.a.sc().evaluated(R, e));
  step(p, "a member onto the cycle", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[5], R);
  });
  step(p, "the cycle's block made a member", Expect::Patch, [&](CommandDoc &d) {
    must(d.sc().add(*d.lib, d.scene, Q));
  });
  test_assert(p.a.result(Q).member);
  step(p, "and unlinked", Expect::Patch, [&](CommandDoc &d) {
    must(d.sc().remove(*d.lib, d.scene, d.idOf(Q)).status());
  });
  test_assert(!p.a.result(Q).member);
  step(p, "the member away", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[5], BlockHandle());
  });
  test_assert(!p.a.sc().evaluated(R, e));
  step(p, "a member parent unlinked keeps its place", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[7], o[6]);
    must(d.sc().remove(*d.lib, d.scene, d.idOf(o[6])).status());
  });
  test_assert(!p.a.result(o[6]).member);
  step(p, "until its child goes", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->markDeleted(o[7]));
  });
  test_assert(!p.a.sc().evaluated(o[6], e));
}

/* Missing blocks, named by an object as its parent and its data, filled later. */
void testPlaceholders()
{
  Pair p;
  std::vector<BlockHandle> o;
  for (int i = 0; i < 6; i++) {
    o.push_back(p.make([&](CommandDoc &d) {
      return d.object(("o" + std::to_string(i)).c_str(), double(3 * i));
    }));
  }
  BlockId parent[2], data[2];
  for (int k = 0; k < 2; k++) {
    CommandDoc &d = k ? p.b : p.a;
    parent[k] = placeholder(d, kObjectType);
    data[k] = placeholder(d, "test.Shape");
    must(d.lib->writeRef(o[1], d.obj(o[1]).parent.cell(), parent[k]));
    must(d.lib->writeRef(o[2], d.obj(o[2]).data.cell(), data[k]));
    d.evaluate();
  }
  const auto which = [&](CommandDoc &d) { return &d == &p.a ? 0 : 1; };
  step(p, "the parent filled", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib
             ->createWithId(
                 TypeId::of(kObjectType), parent[which(d)], "P", objectData(d, 7))
             .status());
  });
  ObjectEval e;
  test_assert(p.a.sc().evaluated(p.a.lib->find(parent[0]), e) && !e.member);
  step(p, "the data filled", Expect::Patch, [&](CommandDoc &d) {
    Slot *s = litestl::alloc::New<Slot>("Slot");
    Shape *shape = new Shape();
    shape->box.max[0] = shape->box.max[1] = shape->box.max[2] = 1.0;
    s->data = shape;
    s->free = [](void *x) { delete static_cast<Shape *>(x); };
    must(d.lib->createWithId(TypeId::of("test.Shape"), data[which(d)], "S", s).status());
  });
  test_assert(p.a.result(o[2]).localBounds.max[0] == 1.0);
  /* Undo of the fill, and its redo. */
  std::vector<BlockHandle> kept(2);
  step(p, "the parent missing again", Expect::Patch, [&](CommandDoc &d) {
    Result<BlockHandle> k = d.lib->unadopt(d.lib->find(parent[which(d)]));
    must(k.status());
    kept[size_t(which(d))] = *k;
  });
  test_assert(!p.a.sc().evaluated(p.a.lib->find(parent[0]), e));
  step(p, "and filled again", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->readopt(d.lib->find(parent[which(d)]), kept[size_t(which(d))]));
  });
  test_assert(p.a.sc().evaluated(p.a.lib->find(parent[0]), e));
}

/* A block destroyed and another made with its handle's index, in one patch, with the
 * same result: the place is listed, and the index finds the new one. */
void testHandleReuse()
{
  Pair p;
  p.each([](CommandDoc &d) { d.lib->setQuarantine(false); }); /* handles are reused */
  std::vector<BlockHandle> o;
  for (int i = 0; i < 6; i++) {
    o.push_back(p.make([&](CommandDoc &d) {
      return d.object(("o" + std::to_string(i)).c_str(), double(i));
    }));
  }
  p.each([](CommandDoc &d) { d.evaluate(); });
  const int at = placeOf(p.a.sc(), o[3]);
  const ObjectEval was = p.a.result(o[3]);
  BlockHandle B;
  step(p, "evicted, and another made in its handle", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->markDeleted(o[3]));
    must(d.lib->destroyFromHistory(o[3]));
    B = d.object("B", 3.0);
  });
  test_assert(B.index == o[3].index && B != o[3]);
  test_assert(placeOf(p.a.sc(), B) == at && p.a.result(B).same(was));
  ObjectEval e;
  test_assert(!p.a.sc().evaluated(o[3], e));
}

/* A host's `read` that looks at the last results while the next ones are made: it sees
 * the last ones, whole, until the evaluation ends. */
void testForeignRead()
{
  CommandDoc d;
  d.rt.ext<SceneSettings>().auditLookups = true;
  const BlockHandle h = d.hostObject("h", 1.0);
  const BlockHandle x = d.object("x", 2.0);
  d.evaluate();
  const ObjectEval wasX = d.result(x);
  BlockHandle y, z;
  int reads = 0;
  bool sawX = false, sawY = true, sawZ = true;
  d.hostRaw(h).onRead = [&](ObjectInfo &) {
    if (d.rt.evaluating() && y && reads++ == 0) { /* the audit reads again, later */
      ObjectEval e;
      sawX = d.sc().evaluated(x, e) && e.same(wasX);
      sawY = d.sc().evaluated(y, e);
      sawZ = d.sc().evaluated(z, e);
    }
  };
  must(d.lib->markDeleted(x));
  y = d.object("y", 3.0); /* takes x's place */
  z = d.object("z", 4.0); /* appended */
  d.host(h).channels.set(trs::kLocation, 5.0);
  d.evaluate();
  test_assert(reads > 0 && sawX && !sawY && !sawZ);
  ObjectEval e;
  test_assert(!d.sc().evaluated(x, e) && d.isAt(y, 3) && d.isAt(z, 4) && d.isAt(h, 5));
}

/* With two places vacant, a block restored takes back its own. */
void testOwnPlace()
{
  CommandDoc d;
  std::vector<BlockHandle> o;
  for (int i = 0; i < 8; i++) {
    o.push_back(d.object("o", double(i)));
  }
  d.evaluate();
  const int at2 = placeOf(d.sc(), o[2]), at5 = placeOf(d.sc(), o[5]);
  must(d.lib->markDeleted(o[2]));
  d.evaluate();
  must(d.lib->markDeleted(o[5]));
  d.evaluate();
  must(d.lib->restoreFromHistory(o[2]));
  d.evaluate();
  test_assert(placeOf(d.sc(), o[2]) == at2);
  must(d.lib->restoreFromHistory(o[5]));
  d.evaluate();
  test_assert(placeOf(d.sc(), o[5]) == at5);
  test_assert(d.sc().counters().patches == 4 && d.sc().counters().rebuilds == 1);
}

/* A provider that drives one object: the object deleted and restored is driven again. */
struct DrivesOne : OverrideProvider {
  BlockId target;

  Status prepare(const Library &, double, Driven &driven) override
  {
    driven.all = false;
    driven.version = 1;
    driven.ids.clear();
    driven.ids.append(target);
    return Status();
  }
  Status overridesOf(const Library &lib,
                     BlockHandle object,
                     const TransformType &,
                     double,
                     ChannelOverrides &out) override
  {
    if (lib.get(object)->id() == target) {
      out.set(trs::kLocation + 2, 7.0);
    }
    return Status();
  }
};

void testDrivenComesBack()
{
  DrivesOne drivers[2];
  Pair p;
  std::vector<BlockHandle> o;
  for (int i = 0; i < 8; i++) {
    o.push_back(p.make([&](CommandDoc &d) { return d.object("o", double(i)); }));
  }
  for (int k = 0; k < 2; k++) {
    CommandDoc &d = k ? p.b : p.a;
    drivers[k].target = d.idOf(o[4]);
    must(setOverrideProvider(*d.lib, drivers[k]));
    d.evaluate();
  }
  step(p, "a driven object deleted", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->markDeleted(o[4]));
  });
  step(p, "another takes its place", Expect::Patch, [&](CommandDoc &d) {
    d.object("new", 20.0);
  });
  step(p, "and it comes back elsewhere", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->restoreFromHistory(o[4]));
  });
  test_assert(solve::translationOf(p.a.result(o[4]).state.world)[2] == 7.0);
}

/* Above max(64, places / 4) vacant places, a revalidation lays them out again. */
void testCompaction()
{
  Pair p;
  std::vector<BlockHandle> o;
  for (int i = 0; i < 80; i++) {
    o.push_back(p.make([&](CommandDoc &d) { return d.object("o", double(i % 9)); }));
  }
  p.each([](CommandDoc &d) { d.evaluate(); });
  for (int i = 0; i < 65; i++) {
    step(p, "deleted", Expect::Patch, [&](CommandDoc &d) {
      must(d.lib->markDeleted(o[size_t(i)]));
    });
  }
  test_assert(int(p.a.sc().results().size()) == 80 && !p.a.sc().lastChanges().all);
  step(p, "one more: compaction", Expect::Full, [&](CommandDoc &d) {
    must(d.lib->markDeleted(o[65]));
  });
  test_assert(p.a.sc().lastChanges().all && int(p.a.sc().results().size()) == 14);
  step(p, "after it, patched again", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->markDeleted(o[66]));
  });
}

/* A scene large enough that one delete refits its box alone (a partial refit): the tree
 * then has no box at the vacant place. */
void testPartialRefit()
{
  CommandDoc d;
  d.rt.ext<SceneSettings>().auditLookups = true;
  const BlockHandle shape = d.shapeBlock("s", 0.25);
  std::vector<BlockHandle> o;
  for (int i = 0; i < 300; i++) {
    o.push_back(d.object("o", double(i)));
    d.setData(o.back(), shape);
  }
  d.evaluate();
  const SceneBvh::Counters before = d.sc().bvh().counters();
  must(d.lib->markDeleted(o[10]));
  d.evaluate();
  const SceneBvh &bvh = d.sc().bvh();
  test_assert(bvh.counters().partialRefits == before.partialRefits + 1 &&
              bvh.counters().builds == before.builds);
  bool vacantBox = false;
  must(bvh.boxes().region({}, [&](int place) {
    vacantBox = vacantBox || !bvh.object(place);
    return true;
  }));
  Vector<BlockHandle> near;
  must(bvh.objectsNear(double3(10, 0, 0), 0.5, near));
  test_assert(!vacantBox && near.size() == 0);
}

} // namespace

int main()
{
  testDeletes();
  testParents();
  testPlaceholders();
  testHandleReuse();
  testForeignRead();
  testOwnPlace();
  testDrivenComesBack();
  testCompaction();
  testPartialRefit();
  return test_end();
}
