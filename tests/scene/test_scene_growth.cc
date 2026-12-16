/* What grows with the size of a scene: sixteen times the size may take no more than 64
 * times as long, where something quadratic takes 256. */
#include "command_doc.h"

#include "coredcc/api/ref_text.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <vector>

test_init;

using namespace scene_test;

namespace {

double secondsOf(const std::function<void()> &fn)
{
  const auto start = std::chrono::steady_clock::now();
  fn();
  const std::chrono::duration<double> t = std::chrono::steady_clock::now() - start;
  return t.count();
}

/* `run(n)` gives the seconds that matter. The best of a few, and a few more if it looks
 * bad: the machine may be busy. */
bool grows(const char *name, int n, const std::function<double(int)> &run)
{
  double small = 1e9, large = 1e9;
  for (int tries = 0; tries < 8; tries++) {
    small = std::min(small, run(n));
    large = std::min(large, run(16 * n));
    if (tries >= 1 && large < 40 * small + 0.002) {
      break;
    }
  }
  const bool ok = large < 64 * small + 0.002;
  if (!ok) {
    printf(
        "%s: %g ms for %d, %g ms for %d\n", name, small * 1000, n, large * 1000, 16 * n);
  }
  return ok;
}

struct Many : CommandDoc {
  std::vector<BlockHandle> all;

  explicit Many(int n, bool chain = false)
  {
    lib->setQuarantine(false);
    lib->setAuditRelations(false);
    for (int i = 0; i < n; i++) {
      all.push_back(object("o", 1.0));
      if (chain && i) {
        setParent(all[size_t(i)], all[size_t(i) - 1]);
      }
    }
  }
  PropValue list(int step = 1)
  {
    Vector<BlockId> ids;
    for (size_t i = 0; i < all.size(); i += size_t(step)) {
      ids.append(idOf(all[i]));
    }
    return blockList({ids.data(), size_t(ids.size())});
  }
  /** Each object but every fourth the child of the one before it. */
  void chainsOfFour()
  {
    for (size_t i = 0; i < all.size(); i++) {
      if (i % 4) {
        setParent(all[i], all[i - 1]);
      }
    }
  }
  /** One delete command per object, in order. */
  void deleteEach()
  {
    for (BlockHandle h : all) {
      select({h});
      ok(kDeleteObjectCommand);
    }
  }
};

using Make = std::function<double(Many &)>;

bool many(const char *name, int n, const Make &fn, bool chain = false)
{
  return grows(name, n, [&](int size) {
    Many d(size, chain);
    return fn(d);
  });
}

void testMembers()
{
  test_assert(many("unlink, undo, redo of half", 250, [](Many &d) {
    const PropValue half = d.list(2);
    return secondsOf([&]() {
      d.ok(kUnlinkSceneCommand, {{"objects", half}});
      d.undo();
      d.redo();
    });
  }));
  test_assert(many("addMany, removeMany, putBack", 250, [](Many &d) {
    Vector<BlockHandle> handles;
    std::vector<BlockId> ids;
    for (int i = 0; i < int(d.all.size()); i++) {
      handles.append(d.loose("l"));
      ids.push_back(d.idOf(handles[i]));
    }
    return secondsOf([&]() {
      must(d.sc().addMany(*d.lib, d.scene, {handles.data(), size_t(handles.size())}));
      Result<Vector<Scene::Place>> places = d.sc().removeMany(*d.lib, d.scene, ids);
      must(places.status());
      must(d.sc().putBack(*d.lib, d.scene, {places->data(), size_t(places->size())}));
    });
  }));
  /* Each of them used to look at all members. */
  test_assert(many("as many objects added as there are", 100, [](Many &d) {
    return secondsOf([&]() {
      for (int i = int(d.all.size()); i > 0; i--) {
        d.ok(kNewObjectCommand);
      }
    });
  }));
  /* As many as there are objects: one look at the Library for all that leave the history.
   */
  test_assert(many("a command after as many undone adds", 100, [](Many &d) {
    const int n = int(d.all.size());
    for (int i = 0; i < n; i++) {
      d.ok(kNewObjectCommand);
    }
    for (int i = 0; i < n; i++) {
      d.undo();
    }
    const int blocks = d.lib->size();
    const double t =
        secondsOf([&]() { d.ok(kSelectSceneCommand, {{"mode", PropValue::ofEnum(4)}}); });
    test_assert(d.lib->size() == blocks - n);
    return t;
  }));
  /* Each delete used to walk the library three times (the relations plan's S0). */
  test_assert(many("delete every object, one at a time", 400, [](Many &d) {
    d.chainsOfFour();
    return secondsOf([&]() { d.deleteEach(); });
  }));
  /* A history dropped just after it was built is still in the cache, and drops about
   * twice as fast per record as a cold one, at every size from 200 to 3200. That put the
   * ratio at 20 to 46 here and past 64 on CI. So each run builds 16n objects in histories
   * of its size and drops them all: the small histories are as cold as the large one. */
#ifdef NDEBUG
  /* At 400, a quadratic of one pointer read per pair stayed under the limit. */
  constexpr int kDropped = 800;
#else
  constexpr int kDropped = 400;
#endif
  test_assert(grows("a budget that drops as many deletions", kDropped, [](int size) {
    std::vector<std::unique_ptr<Many>> docs;
    for (int i = 0; i < 16 * kDropped / size; i++) {
      Many &d = *docs.emplace_back(std::make_unique<Many>(size));
      d.chainsOfFour();
      d.deleteEach();
    }
    double t = 0;
    for (const std::unique_ptr<Many> &d : docs) {
      const int blocks = d->lib->size();
      t += secondsOf([&]() { d->history->setMemoryBudget(1); });
      test_assert(d->lib->size() == blocks - size + 1 && d->history->size() == 1);
    }
    return t / double(docs.size());
  }));
}

void testChains()
{
  test_assert(many(
      "applyDelta, a chain",
      60,
      [](Many &d) {
        const PropValue all = d.list();
        return secondsOf([&]() {
          d.ok(kApplyObjectDeltaCommand,
               {{"objects", all}, {"vector", PropValue::ofVec3(1, 0, 0)}});
        });
      },
      true));
  test_assert(many(
      "setParent, a chain",
      60,
      [](Many &d) {
        const PropValue all = d.list();
        return secondsOf([&]() { d.ok(kSetObjectParentCommand, {{"objects", all}}); });
      },
      true));
  test_assert(many(
      "setTransformType, a chain",
      60,
      [](Many &d) {
        const PropValue all = d.list();
        return secondsOf([&]() {
          d.ok(kSetObjectTransformTypeCommand,
               {{"objects", all}, {"type", PropValue::ofString(kMatrixTransform)}});
        });
      },
      true));
  test_assert(many(
      "delete, every second of a chain",
      60,
      [](Many &d) {
        const PropValue half = d.list(2);
        return secondsOf([&]() { d.ok(kDeleteObjectCommand, {{"objects", half}}); });
      },
      true));
  test_assert(many("delete, half of them", 250, [](Many &d) {
    const PropValue half = d.list(2);
    return secondsOf([&]() {
      d.ok(kDeleteObjectCommand, {{"objects", half}});
      d.undo();
      d.redo();
    });
  }));
}

void testEvaluate()
{
  test_assert(many("evaluate, and what changed", 250, [](Many &d) {
    d.evaluate();
    size_t found = 0;
    const double t = secondsOf([&]() {
      for (int i = 0; i < 10; i++) {
        d.obj(d.all[size_t(i)]).channels.set(trs::kLocation, 5.0 + i);
        d.evaluate();
        found += size_t(d.sc().lastChanges().places.size());
      }
    });
    test_assert(found == 10);
    return t;
  }));
}

/* An evaluation after each of size / `per` steps: the seconds of the evaluations alone,
 * so that the commands' share doesn't hide them. One that looks at every place makes the
 * sum quadratic. Each run steps through 16n objects in documents of its size, in turns,
 * so the small ones are as cold in the cache as the large one (as "a budget that drops").
 */
bool evaluationsGrow(const char *name,
                     int per,
                     const std::function<void(Many &, int)> &step)
{
#ifdef NDEBUG
  constexpr int n = 400;
#else
  constexpr int n = 100; /* for time, as kDropped */
#endif
  return grows(name, n, [&](int size) {
    std::vector<std::unique_ptr<Many>> docs;
    for (int i = 0; i < 16 * n / size; i++) {
      Many &d = *docs.emplace_back(std::make_unique<Many>(size));
      d.rt.ext<SceneSettings>().auditLookups = false; /* it looks at every place */
      d.chainsOfFour();
      d.history->setMemoryBudget(1); /* as the bench: each command evicts the last */
      d.evaluate();
      must(d.lib->auditRelations()); /* settles what the setup reported */
      d.evaluate(); /* the first pass after a full lookup copies every place, once */
    }
    const int lookups = docs[0]->sc().counters().rebuilds;
    double t = 0;
    for (int k = 0; k < size / per; k++) {
      for (const std::unique_ptr<Many> &d : docs) {
        step(*d, k);
        t += secondsOf([&]() { d->evaluate(); });
      }
    }
    /* Compactions, each after a quarter of the places went (64 at the least). */
    test_assert(docs[0]->sc().counters().rebuilds - lookups <= 16);
    return t / double(docs.size());
  });
}

void testEvaluatedOneAtATime()
{
  test_assert(evaluationsGrow(
      "evaluate after each delete of every object", 1, [](Many &d, int k) {
        d.select({d.all[size_t(k)]});
        d.ok(kDeleteObjectCommand);
      }));
  /* The second of each chain of four goes under the first of the next chain. */
  test_assert(evaluationsGrow(
      "evaluate after each reparent, one per chain", 4, [](Many &d, int k) {
        const size_t root = 4 * size_t(k);
        d.ok(kSetObjectParentCommand,
             {{"objects", d.refsTo({d.all[root + 1]})},
              {"parent", d.ptr(d.all[(root + 4) % d.all.size()])}});
      }));
}

/* What one delete costs the relations index, counted rather than timed: an object with a
 * parent and a child, among `n` in chains of four. */
RelationsStats oneDelete(int n)
{
  Many d(n);
  d.lib->setAuditRelations(true); /* ok() then also fails on a full build */
  d.chainsOfFour();
  const BlockHandle h = d.all[size_t(n - 3)];
  const BlockHandle child = d.all[size_t(n - 2)];
  test_assert(!d.obj(h).parent.target().isNull() &&
              d.obj(child).parent.target() == d.idOf(h));
  d.select({h});
  must(d.lib->auditRelations()); /* settles what the setup reported */
  const RelationsStats before = d.lib->relationsStats();
  d.ok(kDeleteObjectCommand);
  RelationsStats out = d.lib->relationsStats();
  out.fullBuilds -= before.fullBuilds;
  out.rescans -= before.rescans;
  out.cells -= before.cells;
  out.deltas -= before.deltas;
  test_assert(d.obj(child).parent.target() == d.obj(h).parent.target());
  return out;
}

void testOneDelete()
{
  const RelationsStats small = oneDelete(400), large = oneDelete(6400);
  printf("one delete at 400 and 6400: cells %d and %d, rescans %d and %d, deltas %d and "
         "%d\n",
         int(small.cells),
         int(large.cells),
         int(small.rescans),
         int(large.rescans),
         int(small.deltas),
         int(large.deltas));
  test_assert(small.fullBuilds == 0 && large.fullBuilds == 0);
  test_assert(small.cells == large.cells && small.rescans == large.rescans);
  test_assert(small.deltas == large.deltas);
}

/* What one evaluated step costs the evaluator, counted: Scene's counters and its BVH's,
 * after less before. */
struct Counted {
  Scene::Counters scene;
  SceneBvh::Counters bvh;
};

Counted countersOf(Many &d)
{
  return {d.sc().counters(), d.sc().bvh().counters()};
}

Counted since(const Counted &before, const Counted &after)
{
  Counted c = after;
  Scene::Counters &s = c.scene;
  const Scene::Counters &b = before.scene;
  s.evaluations -= b.evaluations;
  s.revalidations -= b.revalidations;
  s.rebuilds -= b.rebuilds;
  s.patches -= b.patches;
  s.memberForCalls -= b.memberForCalls;
  s.objectsEvaluated -= b.objectsEvaluated;
  s.placesVisited -= b.placesVisited;
  s.boxesScanned -= b.boxesScanned;
  s.objectsRebuilds -= b.objectsRebuilds;
  s.placesCopied -= b.placesCopied;
  c.bvh.builds -= before.bvh.builds;
  c.bvh.refits -= before.bvh.refits;
  c.bvh.partialRefits -= before.bvh.partialRefits;
  c.bvh.fullRefits -= before.bvh.fullRefits;
  return c;
}

void print(const char *what, int n, const Counted &c)
{
  const Scene::Counters &s = c.scene;
  printf(
      "%s at %d: lookups %d, patches %d, memberFor %lld, evaluated %lld, visited %lld, "
      "boxes %lld, objects() %lld, copied %lld; BVH builds %d, partial refits %d, full "
      "refits %d\n",
      what,
      n,
      s.rebuilds,
      s.patches,
      (long long)s.memberForCalls,
      (long long)s.objectsEvaluated,
      (long long)s.placesVisited,
      (long long)s.boxesScanned,
      (long long)s.objectsRebuilds,
      (long long)s.placesCopied,
      c.bvh.builds,
      c.bvh.partialRefits,
      c.bvh.fullRefits);
}

/* `n` objects in chains of four, evaluated, under a history budget of one byte, as the
 * bench's evaluated delete. `step(d, 0)` runs once to settle, then `step(d, 1)` is
 * counted, each followed by an evaluation. `shared`: each chain shares a shape, whose
 * bounds are kept. */
Counted oneEvaluated(int n,
                     const std::function<void(Many &, int)> &step,
                     Counted *notified = nullptr,
                     int64_t budget = 1,
                     bool shared = false);

/* An object with a parent and a child, as the bench deletes: the k-th from the end. */
BlockHandle withChild(Many &d, int k);

/* With `notified`, the step is followed by a notified one, which is counted there. */
Counted oneEvaluated(int n,
                     const std::function<void(Many &, int)> &step,
                     Counted *notified,
                     int64_t budget,
                     bool shared)
{
  Many d(n);
  d.chainsOfFour();
  BlockHandle shape;
  for (int i = 0; shared && i < n; i++) {
    shape = i % 4 ? shape : d.shapeBlock("s", 0.5);
    d.setData(d.all[size_t(i)], shape);
  }
  d.evaluate();
  d.history->setMemoryBudget(budget);
  must(d.lib->auditRelations()); /* settles what the setup reported */
  step(d, 0);
  d.evaluate();
  const Counted before = countersOf(d);
  step(d, 1);
  d.evaluate();
  const Counted after = countersOf(d);
  if (notified) {
    d.obj(withChild(d, 2)).channels.set(trs::kLocation, 9.0); /* each is at 1 */
    d.evaluate();
    *notified = since(after, countersOf(d));
  }
  return since(before, after);
}

BlockHandle withChild(Many &d, int k)
{
  return d.all[d.all.size() - 3 - 4 * size_t(k)];
}

Counted oneEvaluatedDelete(int n, Counted &notified, bool shared = false)
{
  return oneEvaluated(
      n,
      [](Many &d, int k) {
        d.select({withChild(d, k)});
        d.ok(kDeleteObjectCommand);
      },
      &notified,
      1,
      shared);
}

/* A delete undone, with the history kept: the object takes its place again. Step 0
 * deletes and undoes one object, step 1 undoes the delete of another. */
Counted oneEvaluatedUndo(int n)
{
  return oneEvaluated(
      n,
      [](Many &d, int k) {
        if (k == 1) {
          d.undo();
          return;
        }
        d.select({withChild(d, 0)});
        d.ok(kDeleteObjectCommand);
        d.evaluate();
        d.undo();
        d.evaluate();
        d.select({withChild(d, 1)});
        d.ok(kDeleteObjectCommand);
      },
      nullptr,
      int64_t(1) << 40);
}

Counted oneEvaluatedAdd(int n)
{
  return oneEvaluated(n, [](Many &d, int) { d.ok(kNewObjectCommand); });
}

/* The second of a chain of four goes under the first object of the scene. */
Counted oneEvaluatedReparent(int n)
{
  return oneEvaluated(n, [](Many &d, int k) {
    d.ok(kSetObjectParentCommand,
         {{"objects", d.refsTo({withChild(d, k)})}, {"parent", d.ptr(d.all[0])}});
  });
}

Counted oneSelectionClick(int n)
{
  return oneEvaluated(n, [](Many &d, int k) {
    d.ok(kSelectSceneCommand, {{"objects", d.refsTo({withChild(d, k)})}});
  });
}

/* A shape that a chain of four shares changes its bounds, and says so: its box is the one
 * invalidated, and its four users are visited. */
Counted oneSharedShapeNotified(int n)
{
  return oneEvaluated(
      n,
      [](Many &d, int k) {
        const BlockHandle shape = d.lib->find(d.objRaw(withChild(d, k)).data.target());
        d.shape(shape).box.max[0] = 1.0 + k;
      },
      nullptr,
      1,
      true);
}

/* A host changes an object and says so: the incremental pass. */
Counted oneNotified(int n)
{
  return oneEvaluated(n, [](Many &d, int k) {
    d.obj(withChild(d, k)).channels.set(trs::kLocation, 2.0 + k); /* each is at 1 */
  });
}

/* The counts. A delete leaves its place vacant, an undo takes it again and an add takes a
 * vacant place or appends one (the evaluator plan's S3): none looks every object up, and
 * what they look up and evaluate is the same at both sizes. A reparent and a click are
 * patched (S2) too. The incremental pass visits what changed and what is below it, not
 * every place (S5). The audit is on in debug builds (scene_doc.h), and its calls aren't
 * counted. */
void testEvaluatedSteps()
{
  Counted dels[2], afterDels[2], sharedDels[2], afterShared[2], undos[2], adds[2],
      reparents[2], clicks[2], notifieds[2], shapes[2];
  int at = 0;
  for (const int n : {400, 6400}) {
    /* The child is looked up again, under the deleted object's parent; the command keeps
     * its world transform. The places stay, so the BVH is refitted, not built. The pass
     * visits the vacated place and the child (S5), not every place. */
    const Counted del = dels[at] = oneEvaluatedDelete(n, afterDels[at]);
    print("one evaluated delete", n, del);
    const Scene::Counters &s = del.scene;
    test_assert(s.evaluations == 1 && s.rebuilds == 0 && s.patches == 1);
    test_assert(s.memberForCalls <= 2 && s.objectsEvaluated <= 2);
    test_assert(s.placesVisited <= 3 && s.boxesScanned == 0 && s.objectsRebuilds == 0);
    test_assert(del.bvh.builds == 0 && del.bvh.fullRefits == 0);
    /* The next pass copies back the places the delete changed, not the scene. */
    print("then one notified", n, afterDels[at]);
    test_assert(afterDels[at].scene.revalidations == 0 &&
                afterDels[at].scene.placesCopied <= 4);
    test_assert(afterDels[at].scene.placesVisited == 3);

    /* Chains that share a shape: the deleted object's chain uses one box, and the boxes
     * of the others aren't looked at. */
    const Counted shared = sharedDels[at] = oneEvaluatedDelete(n, afterShared[at], true);
    print("one evaluated delete, shared data", n, shared);
    test_assert(shared.scene.rebuilds == 0 && shared.scene.patches == 1);
    test_assert(shared.scene.placesVisited <= 8 && shared.scene.boxesScanned <= 2);
    test_assert(shared.bvh.builds == 0 && shared.bvh.fullRefits == 0);
    print("then one notified", n, afterShared[at]);
    const Counted shape = shapes[at] = oneSharedShapeNotified(n);
    print("one shared shape notified", n, shape);
    test_assert(shape.scene.revalidations == 0 && shape.scene.boxesScanned == 1);
    test_assert(shape.scene.placesVisited == 4 && shape.scene.objectsEvaluated == 0);

    const Counted undo = undos[at] = oneEvaluatedUndo(n);
    print("one evaluated undo of a delete", n, undo);
    test_assert(undo.scene.rebuilds == 0 && undo.scene.patches == 1);
    test_assert(undo.bvh.builds == 0 && undo.bvh.fullRefits == 0);

    /* An add appends a place: the BVH is built (OQ6), the lookups are patched. */
    const Counted add = adds[at] = oneEvaluatedAdd(n);
    print("one evaluated add", n, add);
    test_assert(add.scene.rebuilds == 0 && add.scene.patches == 1);
    test_assert(add.scene.memberForCalls == 1 && add.scene.objectsEvaluated == 1);
    test_assert(add.bvh.builds == 1);

    /* The object is looked up again and evaluated. The command keeps its world transform,
     * so nothing below it moves; the places stay, so the BVH is refitted at the one. */
    const Counted parent = reparents[at] = oneEvaluatedReparent(n);
    print("one evaluated reparent", n, parent);
    test_assert(parent.scene.rebuilds == 0 && parent.scene.patches == 1);
    test_assert(parent.scene.memberForCalls == 1 && parent.scene.objectsEvaluated == 1);
    test_assert(parent.scene.placesVisited <= 2 && parent.scene.objectsRebuilds == 0);
    test_assert(parent.bvh.builds == 0 && parent.bvh.partialRefits == 1 &&
                parent.bvh.fullRefits == 0);

    /* The selection names only the scene, which has no place: nothing is evaluated. */
    const Counted click = clicks[at] = oneSelectionClick(n);
    print("one selection click", n, click);
    test_assert(click.scene.rebuilds == 0 && click.scene.patches == 1);
    test_assert(click.scene.memberForCalls == 0 && click.scene.objectsEvaluated == 0);
    test_assert(click.scene.placesVisited == 0 && click.scene.boxesScanned == 0);
    test_assert(click.bvh.builds == 0 && click.bvh.refits == 0);

    /* The object and the two below it. The step before was incremental too, so only the
     * places it changed are copied back. */
    const Counted notified = notifieds[at] = oneNotified(n);
    print("one object notified", n, notified);
    test_assert(notified.scene.revalidations == 0 && notified.scene.memberForCalls == 0);
    test_assert(notified.scene.objectsEvaluated == 3 &&
                notified.scene.placesVisited == 3);
    test_assert(notified.scene.placesCopied == 3 && notified.scene.objectsRebuilds == 0);
    test_assert(notified.bvh.partialRefits == 1 && notified.bvh.fullRefits == 0 &&
                notified.bvh.builds == 0);
    at++;
  }
  /* What doesn't grow with the scene (S5: neither do the places a pass visits, nor the
   * boxes it looks at). */
  const auto same = [](const Counted *c) {
    return c[0].scene.memberForCalls == c[1].scene.memberForCalls &&
           c[0].scene.objectsEvaluated == c[1].scene.objectsEvaluated &&
           c[0].scene.placesCopied == c[1].scene.placesCopied &&
           c[0].scene.placesVisited == c[1].scene.placesVisited &&
           c[0].scene.boxesScanned == c[1].scene.boxesScanned;
  };
  test_assert(same(dels) && same(afterDels) && same(undos) && same(adds));
  test_assert(same(sharedDels) && same(afterShared) && same(shapes));
  test_assert(same(reparents) && same(clicks) && same(notifieds));
}

} // namespace

int main()
{
  testEvaluatedSteps();
  testOneDelete();
  testMembers();
  testChains();
  testEvaluate();
  testEvaluatedOneAtATime();
  return test_end();
}
