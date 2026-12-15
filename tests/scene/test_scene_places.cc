/* The evaluator plan's S3: stable places. A block that leaves the scene leaves a vacant
 * place, one that comes back takes its place again, and a new one takes a vacant place or
 * is appended; none of these looks every object up again. Each change runs on two
 * documents made alike, one with SceneSettings::patchLookups off, and is compared by
 * handle; what changed must be listed in Scene::lastChanges, and the BVH must find what a
 * brute force finds. */
#include "command_doc.h"

#include "coredcc/api/change_bus.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

test_init;

using namespace scene_test;

namespace {

/* Two documents made alike, so their handles are the same: `a` patches its lookups and
 * audits each patch, `b` looks every object up again. */
struct Pair {
  CommandDoc a, b;

  Pair()
  {
    a.rt.ext<SceneSettings>().auditLookups = true;
    b.rt.ext<SceneSettings>().patchLookups = false;
    a.fullBuildsAllowed = b.fullBuildsAllowed = true;
  }
  BlockHandle make(const std::function<BlockHandle(CommandDoc &)> &fn)
  {
    const BlockHandle x = fn(a), y = fn(b);
    test_assert(x == y);
    return x;
  }
  void each(const std::function<void(CommandDoc &)> &fn)
  {
    fn(a);
    fn(b);
  }
};

uint64_t key(BlockHandle h)
{
  return uint64_t(h.generation) << 32 | h.index;
}

bool sameSet(std::span<const BlockHandle> x, std::span<const BlockHandle> y)
{
  std::vector<uint64_t> a, b;
  for (BlockHandle h : x) {
    a.push_back(key(h));
  }
  for (BlockHandle h : y) {
    b.push_back(key(h));
  }
  std::sort(a.begin(), a.end());
  std::sort(b.begin(), b.end());
  return a == b;
}

std::span<const BlockHandle> span(const Vector<BlockHandle> &v)
{
  return {v.data(), size_t(v.size())};
}

BlockHandle placeHandle(const Scene &s, int32_t place)
{
  return place >= 0 ? s.evaluatedObjects()[place] : BlockHandle();
}

int placed(const Scene &s)
{
  int n = 0;
  for (BlockHandle h : s.evaluatedObjects()) {
    n += h ? 1 : 0;
  }
  return n;
}

/* What a brute force finds near a point: members with bounds that aren't Invalid. */
Vector<BlockHandle> nearByHand(const Scene &s, const double3 &p, double radius)
{
  Vector<BlockHandle> out;
  for (int i = 0; i < int(s.results().size()); i++) {
    const ObjectEval &e = s.results()[size_t(i)];
    if (!e.member || e.status == EvalStatus::Invalid || e.bounds.empty()) {
      continue;
    }
    double d2 = 0.0;
    for (int k = 0; k < 3; k++) {
      const double d = std::max({e.bounds.min[k] - p[k], 0.0, p[k] - e.bounds.max[k]});
      d2 += d * d;
    }
    if (d2 <= radius * radius) {
      out.append(s.evaluatedObjects()[i]);
    }
  }
  return out;
}

/* By handle: `a` has vacant places that `b`, which lays them out each time, doesn't. */
bool sameByHandle(Pair &p, const char *what)
{
  const Scene &sa = p.a.sc(), &sb = p.b.sc();
  const auto fail = [&](const char *why, BlockHandle h) {
    fprintf(stderr, "%s: %s (block %u)\n", what, why, h.index);
    return false;
  };
  if (placed(sa) != placed(sb) || placed(sb) != int(sb.evaluatedObjects().size())) {
    return fail("the number of objects differs", BlockHandle());
  }
  for (int i = 0; i < int(sa.results().size()); i++) {
    const ObjectEval &e = sa.results()[size_t(i)];
    if (!sa.evaluatedObjects()[i] && !e.same(ObjectEval::vacant())) {
      return fail("a vacant place's result isn't Vacant", BlockHandle());
    }
    if (sa.evaluatedObjects()[i] && e.status == EvalStatus::Vacant) {
      return fail("an object's status is Vacant", sa.evaluatedObjects()[i]);
    }
  }
  for (BlockHandle h : sb.evaluatedObjects()) {
    ObjectEval x, y;
    if (!sa.evaluated(h, x)) {
      return fail("it has no place", h);
    }
    test_assert(sb.evaluated(h, y));
    const bool same = memcmp(&x.state, &y.state, sizeof(x.state)) == 0 &&
                      memcmp(&x.localBounds, &y.localBounds, sizeof(Box3d)) == 0 &&
                      memcmp(&x.bounds, &y.bounds, sizeof(Box3d)) == 0 &&
                      x.status == y.status && x.flags == y.flags && x.data == y.data &&
                      x.member == y.member &&
                      placeHandle(sa, x.parent) == placeHandle(sb, y.parent);
    if (!same) {
      return fail("a result differs", h);
    }
    if (!sameSet(sa.children(h), sb.children(h))) {
      return fail("the children differ", h);
    }
  }
  const std::span<const BlockHandle> roots = sa.children(BlockHandle());
  if (!sameSet(roots, sb.children(BlockHandle()))) {
    return fail("the roots differ", BlockHandle());
  }
  for (BlockHandle h : roots) {
    test_assert(bool(h)); /* no vacant place */
  }
  /* The tree holds no box for a vacant place (a region without planes is everything). */
  bool vacantBox = false;
  must(sa.bvh().boxes().region({}, [&](int place) {
    vacantBox = vacantBox || !sa.bvh().object(place);
    return true;
  }));
  if (vacantBox) {
    return fail("the BVH has a box at a vacant place", BlockHandle());
  }
  for (int k = -6; k <= 30; k += 3) {
    const double3 at(k, 0, 0);
    Vector<BlockHandle> na, nb;
    must(sa.bvh().objectsNear(at, 2.5, na));
    must(sb.bvh().objectsNear(at, 2.5, nb));
    if (!sameSet(span(na), span(nb)) || !sameSet(span(na), span(nearByHand(sa, at, 2.5))))
    {
      return fail("what the BVH finds differs", BlockHandle());
    }
  }
  return true;
}

enum class Expect { Patch, Full, Either };

/* `fn` on both, both evaluated and compared. `a` must have patched, or looked up; every
 * place of `a` whose handle or result differs must be listed as changed. */
void step(Pair &p,
          const char *what,
          Expect expect,
          const std::function<void(CommandDoc &)> &fn)
{
  const Scene &sa = p.a.sc();
  const Vector<BlockHandle> handles = sa.evaluatedObjects();
  const std::vector<ObjectEval> results(sa.results().begin(), sa.results().end());
  const uint64_t version = sa.lastChanges().version;
  const Scene::Counters before = sa.counters();
  p.each(fn);
  const Status s = evaluateScene(*p.a.ctx);
  if (!s.ok()) {
    fprintf(stderr, "%s: %s\n", what, s.message());
  }
  test_assert(s.ok());
  p.b.evaluate();
  const Scene::Counters &after = sa.counters();
  const bool patched =
      after.patches > before.patches && after.rebuilds == before.rebuilds;
  const bool full = after.revalidations > before.revalidations && !patched;
  if ((expect == Expect::Patch && !patched) || (expect == Expect::Full && !full)) {
    fprintf(stderr, "%s: %s\n", what, patched ? "patched" : "not patched");
    test_assert(false);
  }
  const Scene::Changes &c = sa.lastChanges();
  const int n = int(sa.results().size());
  for (int i = 0; i < n; i++) {
    const bool differs = i >= int(handles.size()) ||
                         handles[i] != sa.evaluatedObjects()[i] ||
                         !results[size_t(i)].same(sa.results()[size_t(i)]);
    if (!differs) {
      continue;
    }
    const bool listed =
        c.version != version &&
        (c.all || std::find(c.places.begin(), c.places.end(), i) != c.places.end());
    if (!listed) {
      fprintf(stderr, "%s: place %d differs and isn't listed\n", what, i);
      test_assert(false);
    }
  }
  test_assert(c.version != version || n == int(handles.size()));
  test_assert(sameByHandle(p, what));
}

int placeOf(const Scene &s, BlockHandle h)
{
  const Vector<BlockHandle> &all = s.evaluatedObjects();
  for (int i = 0; i < int(all.size()); i++) {
    if (all[i] == h) {
      return i;
    }
  }
  return -1;
}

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
