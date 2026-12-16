/* Part B of P5c: evaluateScene evaluates only what was notified, what is below it, and
 * bounds it can't keep. Random edits that notify, on two documents made alike, one of
 * them with SceneSettings::incremental off: the results, the changes and what the BVH
 * finds must be the same, bitwise.
 *
 * The evaluator plan's S2: after a move of the epoch, the lookups of the blocks it names
 * are patched. Each kind of change, on two documents made alike, one of them with
 * SceneSettings::patchLookups off, compared by handle; and what a patch counts. */
#include "command_doc.h"

#include "coredcc/api/change_bus.h"
#include "fuzz.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

test_init;

using namespace scene_test;

namespace {

struct Twin {
  Doc d;
  std::vector<BlockHandle> objects, shapes;

  explicit Twin(bool incremental)
  {
    SceneSettings &settings = d.rt.ext<SceneSettings>();
    settings.incremental = incremental;
    settings.patchLookups = incremental; /* the other looks every object up again */
    settings.auditLookups = incremental;
  }
};

/* No listed place comes before its listed parent. */
bool parentsFirst(const Scene &s, const std::vector<int32_t> &places)
{
  std::vector<int> at(s.results().size(), -1);
  for (int k = 0; k < int(places.size()); k++) {
    at[size_t(places[size_t(k)])] = k;
  }
  for (int k = 0; k < int(places.size()); k++) {
    const int parent = s.results()[size_t(places[size_t(k)])].parent;
    if (parent >= 0 && at[size_t(parent)] > k) {
      return false;
    }
  }
  return true;
}

bool sameResults(Twin &a, Twin &b, int seed, int step)
{
  const Scene &sa = a.d.sc(), &sb = b.d.sc();
  const Vector<BlockHandle> &oa = sa.evaluatedObjects(), &ob = sb.evaluatedObjects();
  if (oa.size() != ob.size()) {
    fprintf(stderr,
            "seed %d step %d: %d objects, not %d\n",
            seed,
            step,
            int(oa.size()),
            int(ob.size()));
    return false;
  }
  for (int i = 0; i < int(oa.size()); i++) {
    ObjectEval x, y;
    test_assert(sa.evaluated(oa[i], x) && sb.evaluated(ob[i], y));
    if (!x.same(y)) {
      fprintf(stderr, "seed %d step %d: place %d differs\n", seed, step, i);
      return false;
    }
  }
  const Scene::Changes &ca = sa.lastChanges(), &cb = sb.lastChanges();
  if (ca.version != cb.version ||
      (!ca.all && !cb.all && ca.places.size() != cb.places.size()))
  {
    fprintf(stderr, "seed %d step %d: changes differ\n", seed, step);
    return false;
  }
  /* The same places; the incremental pass goes by depth, a full one by order_, and each
   * lists parents before their children (Scene::Changes). */
  if (!ca.all && !cb.all) {
    std::vector<int32_t> pa(ca.places.begin(), ca.places.end());
    std::vector<int32_t> pb(cb.places.begin(), cb.places.end());
    test_assert(parentsFirst(sa, pa) && parentsFirst(sb, pb));
    std::sort(pa.begin(), pa.end());
    std::sort(pb.begin(), pb.end());
    test_assert(pa == pb);
  }
  /* The BVH: what is near a few points. Handles differ between the documents, so the
   * places are compared. */
  for (int k = -6; k <= 6; k += 3) {
    Vector<BlockHandle> na, nb;
    must(sa.bvh().objectsNear(double3(k, 0, 0), 2.5, na));
    must(sb.bvh().objectsNear(double3(k, 0, 0), 2.5, nb));
    if (na.size() != nb.size()) {
      fprintf(stderr, "seed %d step %d: the BVH differs\n", seed, step);
      return false;
    }
  }
  return true;
}

void edit(Twin &t, Rand &r, int kind, int pick, double value)
{
  Doc &d = t.d;
  const BlockHandle o = t.objects[size_t(pick) % t.objects.size()];
  const BlockHandle other = t.objects[size_t(pick / 7) % t.objects.size()];
  (void)r;
  switch (kind) {
  case 0: /* a channel */
    d.obj(o).channels.set(trs::kLocation + pick % 3, value);
    break;
  case 1: /* a parent: the epoch moves */
    d.setParent(o, o == other ? BlockHandle() : other);
    break;
  case 2: /* a shape's size, notified */
    d.shape(t.shapes[size_t(pick) % t.shapes.size()]).box.max[0] = 1 + value;
    break;
  case 3: /* data */
    d.setData(o, pick % 3 ? t.shapes[size_t(pick) % t.shapes.size()] : BlockHandle());
    break;
  case 4: /* the time */
    d.sc().frame = double(pick % 5);
    break;
  case 5: /* nothing */
    break;
  case 6: /* a rotation */
    d.obj(o).channels.set(trs::kRotationEuler + pick % 3, value * 0.1);
    break;
  case 7: { /* a run of parents, a chain from o down: long chains, cycles through them */
    const size_t from = size_t(pick) % t.objects.size();
    const size_t to = std::min(t.objects.size(), from + 2 + size_t(pick) % 11);
    for (size_t i = from + 1; i < to; i++) {
      d.setParent(t.objects[i], t.objects[i - 1]);
    }
    break;
  }
  default: /* a scale of 0, then back */
    d.obj(o).channels.set(trs::kScale, pick % 2 ? 0.0 : 1.0);
    break;
  }
}

void testGrowth()
{
  /* Growth: one object moved costs the same in a large scene as in a small one, and
   * evaluates only it and what is below it. */
  Doc d;
  const BlockHandle shape = d.shapeBlock("shape", 0.25);
  std::vector<BlockHandle> all;
  for (int i = 0; i < 3000; i++) {
    all.push_back(d.object("o", i));
    d.setData(all.back(), shape);
    if (i % 3) {
      d.setParent(all.back(), all[size_t(i - 1)]);
    }
  }
  d.evaluate();
  const auto near = [&](const double3 &at) {
    Vector<BlockHandle> found;
    must(d.sc().bvh().objectsNear(at, 0.1, found));
    return found;
  };
  const double3 was = solve::translationOf(d.result(all[31]).state.world);
  test_assert(near(was).size() == 1);
  const uint64_t before = d.sc().lastChanges().version;
  const int builds = d.sc().bvh().counters().builds;
  d.obj(all[30]).channels.set(trs::kLocation + 1, 5.0);
  d.evaluate();
  const Scene::Changes &c = d.sc().lastChanges();
  test_assert(c.version == before + 1 && !c.all && c.places.size() == 3);
  /* The BVH was refitted at those places, box by box. */
  const double3 now = solve::translationOf(d.result(all[31]).state.world);
  test_assert(now[1] == was[1] + 5.0 && near(was).size() == 0);
  const Vector<BlockHandle> found = near(now);
  test_assert(found.size() == 1 && found[0] == all[31]);
  test_assert(d.sc().bvh().counters().builds == builds);
}


/* ---- patched lookups (the evaluator plan's S2) ---- */

/* Two documents made alike, so their handles are the same: `a` patches its lookups after
 * a move of the epoch and audits each patch, `b` looks every object up again. */
struct Pair {
  CommandDoc a, b;

  Pair()
  {
    a.rt.ext<SceneSettings>().auditLookups = true;
    b.rt.ext<SceneSettings>().patchLookups = false;
    a.fullBuildsAllowed = b.fullBuildsAllowed = true; /* unnamed writes, on purpose */
  }
  /** A block made in both, the same handle in each. */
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

BlockHandle placeHandle(const Scene &s, int32_t place)
{
  return place >= 0 ? s.evaluatedObjects()[place] : BlockHandle();
}

bool sameSet(std::span<const BlockHandle> x, std::span<const BlockHandle> y)
{
  std::vector<uint64_t> a, b;
  for (BlockHandle h : x) {
    a.push_back(uint64_t(h.generation) << 32 | h.index);
  }
  for (BlockHandle h : y) {
    b.push_back(uint64_t(h.generation) << 32 | h.index);
  }
  std::sort(a.begin(), a.end());
  std::sort(b.begin(), b.end());
  return a == b;
}

/* By handle: places may hold other objects (parents that aren't members are found in
 * another order), so parents, children and what the BVH finds are compared as handles. */
bool sameByHandle(Pair &p, const char *what)
{
  const Scene &sa = p.a.sc(), &sb = p.b.sc();
  const Vector<BlockHandle> &oa = sa.evaluatedObjects(), &ob = sb.evaluatedObjects();
  const auto fail = [&](const char *why, BlockHandle h) {
    fprintf(stderr, "%s: %s differs (block %u)\n", what, why, h.index);
    return false;
  };
  /* `a` keeps vacant places, which hold no object; `b` lays its places out each time. */
  const auto objects = [](const Vector<BlockHandle> &v) {
    int n = 0;
    for (BlockHandle h : v) {
      n += h ? 1 : 0;
    }
    return n;
  };
  if (objects(oa) != objects(ob) || objects(ob) != int(ob.size())) {
    return fail("the number of objects", BlockHandle());
  }
  for (BlockHandle h : ob) {
    ObjectEval x, y;
    if (!sa.evaluated(h, x)) {
      return fail("whether it has a place", h);
    }
    test_assert(sb.evaluated(h, y));
    const bool same = memcmp(&x.state, &y.state, sizeof(x.state)) == 0 &&
                      memcmp(&x.localBounds, &y.localBounds, sizeof(Box3d)) == 0 &&
                      memcmp(&x.bounds, &y.bounds, sizeof(Box3d)) == 0 &&
                      x.status == y.status && x.flags == y.flags && x.data == y.data &&
                      x.member == y.member &&
                      placeHandle(sa, x.parent) == placeHandle(sb, y.parent);
    if (!same) {
      return fail("a result", h);
    }
    if (!sameSet(sa.children(h), sb.children(h))) {
      return fail("the children", h);
    }
  }
  if (!sameSet(sa.children(BlockHandle()), sb.children(BlockHandle()))) {
    return fail("the roots", BlockHandle());
  }
  for (int k = -6; k <= 24; k += 3) {
    Vector<BlockHandle> na, nb;
    must(sa.bvh().objectsNear(double3(k, 0, 0), 2.5, na));
    must(sb.bvh().objectsNear(double3(k, 0, 0), 2.5, nb));
    if (!sameSet({na.data(), size_t(na.size())}, {nb.data(), size_t(nb.size())})) {
      return fail("what the BVH finds", BlockHandle());
    }
  }
  return true;
}

enum class Expect { Patch, Full, Either };

/* `fn` on both, both evaluated and compared; `a` must have patched, or looked up. */
void step(Pair &p, const char *what, Expect expect, const std::function<void(CommandDoc &)> &fn)
{
  const Scene::Counters before = p.a.sc().counters();
  p.each(fn);
  const Status s = evaluateScene(*p.a.ctx);
  if (!s.ok()) {
    fprintf(stderr, "%s: %s\n", what, s.message());
  }
  test_assert(s.ok());
  p.b.evaluate();
  const Scene::Counters &after = p.a.sc().counters();
  const bool patched = after.patches > before.patches && after.rebuilds == before.rebuilds;
  const bool full = after.revalidations > before.revalidations && !patched;
  if ((expect == Expect::Patch && !patched) || (expect == Expect::Full && !full)) {
    fprintf(stderr, "%s: %s\n", what, patched ? "patched" : "not patched");
    test_assert(false);
  }
  test_assert(sameByHandle(p, what));
}

const InterfaceId kSpatial = InterfaceId::of(Spatial::ifaceName);
const InterfaceId kTransformable = InterfaceId::of(Transformable::ifaceName);
const TypeId kTag = TypeId::of("test.tag");

void testPatchedChanges()
{
  /* What the documents point at outlives them. */
  Shape tagged[2], bigger[2];
  Host stand[2];
  Pair p;
  std::vector<BlockHandle> o;
  for (int i = 0; i < 24; i++) {
    o.push_back(p.make([&](CommandDoc &d) {
      return d.object(("o" + std::to_string(i)).c_str(), double(i));
    }));
  }
  const BlockHandle A = p.make([](CommandDoc &d) { return d.shapeBlock("A", 1.0); });
  const BlockHandle B = p.make([](CommandDoc &d) { return d.shapeBlock("B", 2.0); });
  const BlockHandle P = p.make([](CommandDoc &d) { return d.loose("P", double3(3, 1, 0)); });
  const BlockHandle Q = p.make([](CommandDoc &d) { return d.loose("Q", double3(5, 2, 0)); });
  const BlockHandle L = p.make([](CommandDoc &d) { return d.loose("L", double3(7, 0, 0)); });
  const BlockHandle H = p.make([](CommandDoc &d) { return d.hostObject("H", 9.0); });
  /* H has a Spatial while it has the tag attachment. */
  for (int k = 0; k < 2; k++) {
    CommandDoc &d = k ? p.b : p.a;
    tagged[k].box = Box3d();
    for (int i = 0; i < 3; i++) {
      tagged[k].box.min[i] = -0.5;
      tagged[k].box.max[i] = 0.5;
    }
    d.query = [&d, H, shape = &tagged[k]](const Datablock &, InterfaceId iface) {
      QueryAnswer q;
      if (iface == kSpatial && d.lib->hasAttachment(H, kTag)) {
        q.implType = TypeId::of("test.Shape");
        q.self = shape;
      }
      return q;
    };
  }
  p.each([&](CommandDoc &d) {
    for (int i = 1; i < 24; i += 2) {
      d.setParent(o[size_t(i)], o[size_t(i) - 1]);
    }
    for (int i = 0; i < 4; i++) {
      d.setData(o[size_t(i)], A);
    }
    d.evaluate();
  });
  test_assert(sameByHandle(p, "the start"));

  step(p, "a click", Expect::Patch, [&](CommandDoc &d) { d.select({o[3]}); });
  step(p, "select all", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kSelectSceneCommand, {{"mode", PropValue::ofEnum(4)}});
  });
  step(p, "active, by its command", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kSetSceneActiveCommand, {{"object", d.ptr(o[5])}});
  });
  /* setValue's safety net is a rescan of the scene's references (OQ14). */
  step(p, "active, by setValue", Expect::Full, [&](CommandDoc &d) {
    must(setValue(*d.ctx, "scene.activeObject", d.ptr(o[6])));
  });

  /* Overrides: of an object's Transformable, and of a shared shape's Spatial. */
  for (int k = 0; k < 2; k++) {
    CommandDoc &d = k ? p.b : p.a;
    stand[k].info.transformType = TypeId::of(kTrsTransform);
    stand[k].channels = d.trs->defaults();
    stand[k].channels.set(trs::kLocation, 50.0);
    bigger[k].box = d.shapeRaw(A).box;
    bigger[k].box.max[0] = 4.0;
  }
  const auto which = [&](CommandDoc &d) { return &d == &p.a ? 0 : 1; };
  step(p, "an override", Expect::Patch, [&](CommandDoc &d) {
    const IfaceTable *t = d.rt.ifaces().find(TypeId::of("test.Host"), kTransformable);
    must(d.lib->setOverride(o[2], kTransformable, IfaceRef(t, &stand[which(d)])));
  });
  step(p, "the override cleared", Expect::Patch, [&](CommandDoc &d) {
    d.lib->clearOverride(o[2], kTransformable);
  });
  step(p, "a shared shape's Spatial overridden", Expect::Patch, [&](CommandDoc &d) {
    const IfaceTable *t = d.rt.ifaces().find(TypeId::of("test.Shape"), kSpatial);
    must(d.lib->setOverride(A, kSpatial, IfaceRef(t, &bigger[which(d)])));
  });
  step(p, "and cleared", Expect::Patch, [&](CommandDoc &d) {
    d.lib->clearOverride(A, kSpatial);
  });

  step(p, "an attachment that gives a Spatial", Expect::Patch, [&](CommandDoc &d) {
    OpaqueAttachment tag;
    tag.typeName = "test.tag";
    must(d.lib->attachOpaque(H, std::move(tag)));
  });
  test_assert(p.a.result(H).localBounds.max[0] == 0.5);
  step(p, "and detached", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->detachOpaque(H, kTag).status());
  });
  test_assert(p.a.result(H).localBounds.empty());
  step(p, "a rename", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->rename(o[7], "renamed"));
  });
  step(p, "the host takes its object away", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->onHostDestroyed(d.idOf(H)));
  });
  step(p, "and brings it back", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->onHostRestored(d.idOf(H)));
  });
  /* The data swapped and notified, and a block made elsewhere in the same step. */
  step(p, "a host's data swap, notified", Expect::Patch, [&](CommandDoc &d) {
    Shape *now = new Shape(d.shapeRaw(B));
    now->box.max[1] = 6.0;
    Shape *was = &d.shapeRaw(B);
    d.slot(B).data = now;
    delete was;
    d.rt.ext<ChangeBus>().notify(OwnerKey::ofBlock(d.idOf(B)));
    d.loose("made");
  });
  /* Not notified, but named: its kept box is forgotten, and asked for again. */
  step(p, "a shape's bounds changed, and the shape named", Expect::Patch, [&](CommandDoc &d) {
    d.shapeRaw(B).box.max[2] = 9.0;
    d.lib->noteRefsChanged(B);
  });

  step(p, "a cycle of three", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[12], o[11]);
    d.setParent(o[10], o[12]);
  });
  test_assert(p.a.statusOf(o[11]) == EvalStatus::Cycle);
  step(p, "the cycle broken", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[10], BlockHandle());
  });

  /* Parents that aren't members. */
  step(p, "parents that aren't members", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[14], P);
    d.setParent(o[16], Q);
  });
  step(p, "swapped", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[14], Q);
    d.setParent(o[16], P);
  });
  step(p, "away from one another keeps", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[18], Q);
  });
  step(p, "and back", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[18], BlockHandle());
  });
  step(p, "away from one that nobody else has", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[16], Q);
  });
  step(p, "a cycle of parents that aren't members", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(P, Q);
    d.setParent(Q, P);
    d.setParent(o[20], P);
  });
  step(p, "left by its member", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[20], BlockHandle());
    d.setParent(o[14], BlockHandle());
    d.setParent(o[16], BlockHandle());
  });

  /* Member cells written past the scene: unnamed. */
  step(p, "a member cell, two-argument writeRef", Expect::Full, [&](CommandDoc &d) {
    must(d.lib->writeRef(const_cast<RefCell &>(d.sc().cells()[1]), d.idOf(L)));
  });
  ObjectEval e;
  test_assert(p.a.result(L).member && !p.a.sc().evaluated(o[1], e));
  step(p, "written directly, noteRefsChanged()", Expect::Full, [&](CommandDoc &d) {
    RefCell &c = const_cast<RefCell &>(d.sc().cells()[1]);
    c.target = d.idOf(o[1]);
    c.cache = o[1];
    d.lib->noteRefsChanged();
  });
  test_assert(p.a.result(o[1]).member);
  test_assert(!p.a.sc().evaluated(L, e));

  /* A scene's own cells that aren't members': its custom pointer, and its slots. */
  step(p, "a custom pointer property on the scene", Expect::Either, [&](CommandDoc &d) {
    d.ok(kAddCustomPropertyCommand, {{"block", d.ptr(d.scene)},
                                     {"name", PropValue::ofString("p")},
                                     {"kind", PropValue::ofString("POINTER")},
                                     {"target", PropValue::ofString("coredcc.Object")}});
  });
  step(p, "set to a loose object", Expect::Full, [&](CommandDoc &d) {
    must(setValue(*d.ctx, "scene.custom[\"p\"].value", d.ptr(L)));
  });
  test_assert(!p.a.sc().evaluated(L, e));
  step(p, "and cleared", Expect::Full, [&](CommandDoc &d) {
    must(setValue(*d.ctx, "scene.custom[\"p\"].value", PropValue()));
  });
  step(p, "a scene's OptStrong slot", Expect::Full, [&](CommandDoc &d) {
    must(d.lib->setSlot(d.scene, kTag, 1, d.idOf(L), RefKind::OptStrong));
  });
  test_assert(!p.a.sc().evaluated(L, e));
  step(p, "a scene's Weak slot", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->setSlot(d.scene, kTag, 2, d.idOf(o[4]), RefKind::Weak));
  });
  step(p, "the slots removed", Expect::Full, [&](CommandDoc &d) {
    must(d.lib->removeSlot(d.scene, kTag, 1));
    must(d.lib->removeSlot(d.scene, kTag, 2));
  });

  /* Twenty linked at once coalesce into a rescan: no targets to patch from. */
  std::vector<BlockHandle> twenty;
  for (int i = 0; i < 20; i++) {
    twenty.push_back(p.make([&](CommandDoc &d) {
      return d.loose(("t" + std::to_string(i)).c_str(), double3(i, 3, 0));
    }));
  }
  step(p, "twenty made, in no scene", Expect::Patch, [](CommandDoc &) {});
  step(p, "linked at once", Expect::Full, [&](CommandDoc &d) {
    must(d.sc().addMany(*d.lib, d.scene, {twenty.data(), twenty.size() - 1}));
  });
  /* The change log's run of member deltas goes on, and becomes a rescan: the scene counts
   * its members again, which names no targets. */
  step(p, "and one more", Expect::Full, [&](CommandDoc &d) {
    must(d.sc().add(*d.lib, d.scene, twenty.back()));
  });

  /* Data. */
  step(p, "data from a shared shape to another", Expect::Patch, [&](CommandDoc &d) {
    d.setData(o[1], B);
  });
  test_assert(p.a.result(o[1]).localBounds.max[1] == 6.0 &&
              p.a.result(o[0]).localBounds.max[1] == 1.0);
  step(p, "a shared shape deleted", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kDeleteBlockCommand, {{"block", d.ptr(A)}});
  });
  test_assert(p.a.result(o[0]).data == BlockHandle() && p.a.result(o[0]).localBounds.empty());
  step(p, "and the delete undone", Expect::Patch, [&](CommandDoc &d) { d.undo(); });
  test_assert(p.a.result(o[0]).data == A && p.a.result(o[0]).localBounds.max[0] == 1.0);
  /* Only the Library's state: the objects still name A, unresolved, and find it again. */
  step(p, "a shared shape deleted alone", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->markDeleted(A));
  });
  test_assert(p.a.result(o[0]).data == BlockHandle());
  /* A full lookup lists the users of A under A's id, which doesn't resolve now. */
  step(p, "a member removed", Expect::Patch, [&](CommandDoc &d) {
    must(d.sc().remove(*d.lib, d.scene, d.idOf(twenty.back())).status());
  });
  step(p, "and restored", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->restoreFromHistory(A));
  });
  test_assert(p.a.result(o[0]).data == A && p.a.result(o[0]).localBounds.max[0] == 1.0);
  step(p, "the time", Expect::Either, [&](CommandDoc &d) { d.sc().frame = 3.0; });
}

/* A provider that drives one object. */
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

/* A patch keeps what is driven, and doesn't make the pass a full one. */
void testDriven()
{
  DrivesOne drivers[2];
  Pair p;
  std::vector<BlockHandle> o;
  for (int i = 0; i < 40; i++) {
    o.push_back(p.make([&](CommandDoc &d) {
      return d.object(("o" + std::to_string(i)).c_str(), double(i));
    }));
  }
  for (int k = 0; k < 2; k++) {
    CommandDoc &d = k ? p.b : p.a;
    drivers[k].target = d.idOf(o[9]);
    must(setOverrideProvider(*d.lib, drivers[k]));
    d.evaluate();
  }
  test_assert(solve::translationOf(p.a.result(o[9]).state.world)[2] == 7.0);
  const int64_t evaluated = p.a.sc().counters().objectsEvaluated;
  step(p, "a driven object reparented", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[9], o[3]);
  });
  test_assert(solve::translationOf(p.a.result(o[9]).state.world)[2] == 7.0);
  test_assert(p.a.sc().counters().objectsEvaluated == evaluated + 1);
}

/* A `read` during the patch deletes and destroys a block named after it: it is looked at
 * again before it is looked up. */
void testForeignDestroy()
{
  CommandDoc d;
  d.rt.ext<SceneSettings>().auditLookups = true;
  const BlockHandle h = d.hostObject("h", 1.0), v = d.object("v", 2.0);
  d.evaluate();
  bool done = false;
  d.host(h).onRead = [&](ObjectInfo &) {
    if (!done && d.rt.evaluating()) {
      done = true;
      must(d.lib->markDeleted(v));
      must(d.lib->destroyFromHistory(v));
    }
  };
  d.lib->noteRefsChanged(h);
  d.lib->noteRefsChanged(v);
  d.evaluate();
  ObjectEval e;
  test_assert(done && !d.lib->get(v) && d.isAt(h, 1));
  d.evaluate();
  test_assert(!d.sc().evaluated(v, e));
}

/* A click in a scene whose objects share kept bounds: no bounds asked, nothing evaluated. */
void testClickKeepsBoxes()
{
  CommandDoc d;
  d.rt.ext<SceneSettings>().auditLookups = true;
  const BlockHandle s = d.shapeBlock("s", 1.0);
  std::vector<BlockHandle> o;
  for (int i = 0; i < 40; i++) {
    o.push_back(d.object("o", double(i)));
    d.setData(o.back(), s);
  }
  int asked = 0;
  d.shapeRaw(s).onBounds = [&]() { asked++; };
  d.evaluate();
  test_assert(asked == 1);
  const Scene::Counters before = d.sc().counters();
  d.ok(kSelectSceneCommand, {{"objects", d.refsTo({o[7]})}});
  d.evaluate();
  const Scene::Counters &after = d.sc().counters();
  test_assert(asked == 1 && after.patches == before.patches + 1);
  test_assert(after.rebuilds == before.rebuilds &&
              after.objectsEvaluated == before.objectsEvaluated &&
              after.memberForCalls == before.memberForCalls);
}

/* What the narrowed rule doesn't cover: an answer that changes with another block, and an
 * epoch move that doesn't name it. The audit finds it. */
void testAuditFindsUnnamed()
{
  Doc d;
  d.rt.ext<SceneSettings>().auditLookups = true;
  const BlockHandle h = d.hostObject("h", 1.0), a = d.object("a", 10.0);
  bool under = false;
  d.host(h).onRead = [&](ObjectInfo &info) { info.parent = under ? d.idOf(a) : BlockId(); };
  d.evaluate();
  under = true;
  d.loose("elsewhere"); /* names the new block only */
  test_assert(isError(evaluateScene(*d.ctx), StatusCode::Internal, "auditLookups"));
  /* Without the audit the result stays old until h is named or notified. */
  d.rt.ext<SceneSettings>().auditLookups = false;
  d.loose("again");
  d.evaluate();
  test_assert(d.isAt(h, 1));
  d.lib->noteRefsChanged(h);
  d.evaluate();
  test_assert(d.isAt(h, 11));
}
} // namespace

int main()
{
  const int seeds = 30 * coredcc_test::testScale();
  for (int seed = 0; seed < seeds; seed++) {
    Twin a(true), b(false);
    for (Twin *t : {&a, &b}) {
      Rand r{uint64_t(seed)};
      const int n = 5 + int(r.below(30));
      for (int i = 0; i < 4; i++) {
        t->shapes.push_back(t->d.shapeBlock(("s" + std::to_string(i)).c_str(), 1 + i));
      }
      for (int i = 0; i < n; i++) {
        t->objects.push_back(
            t->d.object(("o" + std::to_string(i)).c_str(), r.range(-5, 5)));
        if (i > 0 && r.coin()) {
          t->d.setParent(t->objects.back(), t->objects[r.below(uint32_t(i))]);
        }
        if (r.coin()) {
          t->d.setData(t->objects.back(), t->shapes[r.below(4)]);
        }
      }
      t->d.evaluate();
    }
    test_assert(sameResults(a, b, seed, -1));
    Rand edits{uint64_t(seed) * 7919 + 1};
    for (int step = 0; step < 40; step++) {
      const int count = 1 + int(edits.below(3));
      std::vector<int> kinds, picks;
      std::vector<double> values;
      for (int k = 0; k < count; k++) {
        kinds.push_back(int(edits.below(9)));
        picks.push_back(int(edits.below(1000)));
        values.push_back(edits.range(-10, 10));
      }
      for (Twin *t : {&a, &b}) {
        for (int k = 0; k < count; k++) {
          edit(*t, edits, kinds[size_t(k)], picks[size_t(k)], values[size_t(k)]);
        }
        (void)evaluateScene(*t->d.ctx);
      }
      if (!sameResults(a, b, seed, step)) {
        test_assert(false);
        break;
      }
    }
  }

  testGrowth();
  testPatchedChanges();
  testDriven();
  testForeignDestroy();
  testClickKeepsBoxes();
  testAuditFindsUnnamed();
  return test_end();
}
