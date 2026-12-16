/* The evaluator plan's S5: a patch keeps each place's children, depth and cycle flag
 * without looking at every place, and the incremental pass walks what changed by depth.
 * Long chains, and cycles of length 1, 2 and more, made and broken by reparenting,
 * deleting and undoing; then random edits of the same kinds. Each step runs on two
 * documents, one patching and auditing (which compares depths, child lists and cycle
 * flags with a fresh lookup), one looking every object up again, compared by handle. */
#include "pair_doc.h"

#include "coredcc/api/change_bus.h"
#include "fuzz.h"

#include <string>
#include <vector>

test_init;

using namespace scene_test;

namespace {

std::vector<BlockHandle> objects(Pair &p, int n, const char *name)
{
  std::vector<BlockHandle> o;
  for (int i = 0; i < n; i++) {
    o.push_back(p.make([&](CommandDoc &d) {
      return d.object((name + std::to_string(i)).c_str(), double(i % 13), 0.5 * (i % 3));
    }));
  }
  return o;
}

/* How many objects `a` evaluated in the step just run. */
struct Evaluated {
  Pair &p;
  int64_t before;
  explicit Evaluated(Pair &pair)
      : p(pair), before(pair.a.sc().counters().objectsEvaluated)
  {
  }
  int64_t now() const
  {
    return p.a.sc().counters().objectsEvaluated - before;
  }
};

void testLongChain()
{
  constexpr int n = 400;
  Pair p;
  const std::vector<BlockHandle> o = objects(p, n, "c");
  p.each([&](CommandDoc &d) {
    for (int i = 1; i < n; i++) {
      d.setParent(o[size_t(i)], o[size_t(i) - 1]);
    }
    d.evaluate();
  });
  test_assert(sameByHandle(p, "a chain"));
  {
    Evaluated e(p);
    step(p, "the top moved", Expect::Either, [&](CommandDoc &d) {
      d.obj(o[0]).channels.set(trs::kLocation + 1, 2.0);
    });
    test_assert(e.now() == n); /* in order, each after its parent */
  }
  {
    Evaluated e(p);
    step(p, "the bottom moved", Expect::Either, [&](CommandDoc &d) {
      d.obj(o[n - 1]).channels.set(trs::kLocation + 1, 2.0);
    });
    test_assert(e.now() == 1);
  }
  step(p, "the middle under the top", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[n / 2], o[0]);
  });
  step(p, "then the top moved", Expect::Either, [&](CommandDoc &d) {
    d.obj(o[0]).channels.set(trs::kLocation + 2, 1.0);
  });
  step(p, "the middle under the bottom", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[n / 2], o[n / 2 - 1]); /* back */
    d.setParent(o[n / 4], o[n - 1]);     /* a quarter goes below the end */
  });
  step(p, "one below the middle moved", Expect::Either, [&](CommandDoc &d) {
    d.obj(o[n / 2 + 1]).channels.set(trs::kLocation, 3.0);
  });
  step(p, "one in the middle deleted", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kDeleteObjectCommand, {{"objects", d.refsTo({o[n / 2]})}});
  });
  step(p, "and the top moved", Expect::Either, [&](CommandDoc &d) {
    d.obj(o[0]).channels.set(trs::kLocation, 4.0);
  });
  step(p, "undone", Expect::Patch, [&](CommandDoc &d) { d.undo(); });
  step(p, "its world not kept", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kDeleteObjectCommand,
         {{"objects", d.refsTo({o[10]})},
          {"keepChildrenWorld", PropValue::ofBool(false)}});
  });
  step(p, "undone", Expect::Patch, [&](CommandDoc &d) { d.undo(); });

  /* The top under the bottom closes a cycle of every object. */
  step(p, "a cycle of all", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[n / 4], o[n / 4 - 1]); /* the chain again */
    d.setParent(o[0], o[n - 1]);
  });
  for (int i = 0; i < n; i += 37) {
    test_assert(p.a.statusOf(o[size_t(i)]) == EvalStatus::Cycle);
  }
  {
    Evaluated e(p);
    step(p, "one on it moved", Expect::Either, [&](CommandDoc &d) {
      d.obj(o[7]).channels.set(trs::kLocation, 5.0);
    });
    test_assert(e.now() == 1); /* a place on a cycle has the root as its parent */
  }
  step(p, "broken in the middle", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[n / 2], BlockHandle());
  });
  test_assert(p.a.statusOf(o[0]) == EvalStatus::Ok);
  {
    Evaluated e(p);
    step(p, "the new top moved", Expect::Either, [&](CommandDoc &d) {
      d.obj(o[n / 2]).channels.set(trs::kLocation + 1, 6.0);
    });
    test_assert(e.now() == n);
  }
  step(p, "a cycle of four", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[n / 2], o[n / 2 + 3]); /* o[n/2 + 1..3] and o[n/2] */
  });
  test_assert(p.a.statusOf(o[n / 2]) == EvalStatus::Cycle &&
              p.a.statusOf(o[n / 2 + 4]) == EvalStatus::Ok);
  /* The command gives the children of a deleted object on a cycle no parent. */
  step(p, "one on it deleted", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kDeleteObjectCommand, {{"objects", d.refsTo({o[n / 2 + 1]})}});
  });
  test_assert(p.a.statusOf(o[n / 2]) == EvalStatus::Ok);
  step(p, "undone", Expect::Patch, [&](CommandDoc &d) { d.undo(); });
  test_assert(p.a.statusOf(o[n / 2]) == EvalStatus::Cycle);
  step(p, "the cycle's end deleted", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->markDeleted(o[n / 2 + 3]));
  });
  step(p, "restored", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->restoreFromHistory(o[n / 2 + 3]));
  });
  test_assert(p.a.statusOf(o[n / 2 + 2]) == EvalStatus::Cycle);
  step(p, "a time change", Expect::Either, [&](CommandDoc &d) { d.sc().frame = 2.0; });
}

void testCycles()
{
  Pair p;
  const std::vector<BlockHandle> o = objects(p, 16, "o");
  p.each([](CommandDoc &d) { d.evaluate(); });

  /* Length 1. */
  step(p, "its own parent", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[0], o[0]);
  });
  test_assert(p.a.statusOf(o[0]) == EvalStatus::Cycle);
  step(p, "a child under it", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[1], o[0]);
  });
  test_assert(p.a.statusOf(o[1]) == EvalStatus::Ok);
  step(p, "it moved", Expect::Either, [&](CommandDoc &d) {
    d.obj(o[0]).channels.set(trs::kLocation, 3.0);
  });
  step(p, "no longer", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[0], BlockHandle());
  });
  test_assert(p.a.statusOf(o[0]) == EvalStatus::Ok);

  /* Length 2, broken by a delete: the deleted object's child goes under its parent,
   * which is the child itself. */
  step(p, "two", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[2], o[3]);
    d.setParent(o[3], o[2]);
    d.setParent(o[4], o[3]);
  });
  test_assert(p.a.statusOf(o[2]) == EvalStatus::Cycle &&
              p.a.statusOf(o[3]) == EvalStatus::Cycle);
  step(p, "one of them deleted", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kDeleteObjectCommand, {{"objects", d.refsTo({o[3]})}});
  });
  step(p, "undone", Expect::Patch, [&](CommandDoc &d) { d.undo(); });
  test_assert(p.a.statusOf(o[3]) == EvalStatus::Cycle);
  step(p, "redone", Expect::Patch, [&](CommandDoc &d) { d.redo(); });
  step(p, "undone again", Expect::Patch, [&](CommandDoc &d) { d.undo(); });
  step(p, "deleted, not by a command", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->markDeleted(o[2]));
  });
  test_assert(p.a.statusOf(o[3]) == EvalStatus::Ok);
  step(p, "and back", Expect::Patch, [&](CommandDoc &d) {
    must(d.lib->restoreFromHistory(o[2]));
  });
  test_assert(p.a.statusOf(o[3]) == EvalStatus::Cycle);

  /* Longer: six, with a tail; broken and closed again in one patch. */
  step(p, "six", Expect::Patch, [&](CommandDoc &d) {
    for (int i = 6; i < 11; i++) {
      d.setParent(o[size_t(i)], o[size_t(i) - 1]);
    }
    d.setParent(o[5], o[10]);
    d.setParent(o[11], o[7]);
    d.setParent(o[12], o[11]);
  });
  test_assert(p.a.statusOf(o[8]) == EvalStatus::Cycle &&
              p.a.statusOf(o[12]) == EvalStatus::Ok);
  step(p, "the tail's root moved", Expect::Either, [&](CommandDoc &d) {
    d.obj(o[7]).channels.set(trs::kLocation + 1, 1.5);
  });
  step(p, "broken and closed in one patch", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(
        o[8],
        o[12]); /* o[8] → o[12] → o[11] → o[7] → o[6] → o[5] → o[10] → o[9] → o[8] */
  });
  test_assert(p.a.statusOf(o[11]) == EvalStatus::Cycle);
  step(p, "one on it deleted", Expect::Patch, [&](CommandDoc &d) {
    d.ok(kDeleteObjectCommand, {{"objects", d.refsTo({o[6]})}});
  });
  step(p, "undone", Expect::Patch, [&](CommandDoc &d) { d.undo(); });
  step(p, "joined to the cycle of two", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[5], o[2]);
  });
  test_assert(p.a.statusOf(o[5]) == EvalStatus::Ok &&
              p.a.statusOf(o[2]) == EvalStatus::Cycle);
  step(p, "the cycle of two closed onto itself", Expect::Patch, [&](CommandDoc &d) {
    d.setParent(o[3], o[3]);
  });
  test_assert(p.a.statusOf(o[3]) == EvalStatus::Cycle &&
              p.a.statusOf(o[2]) == EvalStatus::Ok);
  step(p, "a member parent of a cycle unlinked", Expect::Patch, [&](CommandDoc &d) {
    must(d.sc().remove(*d.lib, d.scene, d.idOf(o[3])).status());
  });
  step(p, "all of them roots again", Expect::Patch, [&](CommandDoc &d) {
    for (int i = 0; i < 16; i++) {
      if (i != 3) {
        d.setParent(o[size_t(i)], BlockHandle());
      }
    }
  });
}

/* Random edits of the hierarchy, membership and data, the same on both documents. */
void testFuzz()
{
  const int seeds = 30 * coredcc_test::testScale();
  for (int seed = 0; seed < seeds; seed++) {
    Rand r{uint64_t(seed) * 7907 + 3};
    Pair p;
    const int n = 6 + int(r.below(40));
    const std::vector<BlockHandle> o = objects(p, n, "f");
    std::vector<BlockHandle> shapes;
    for (int i = 0; i < 3; i++) {
      shapes.push_back(p.make([&](CommandDoc &d) { return d.shapeBlock("s", 0.5 + i); }));
    }
    const bool chained = r.coin();
    p.each([&](CommandDoc &d) {
      for (int i = 1; chained && i < n; i++) {
        d.setParent(o[size_t(i)], o[size_t(i) - 1]);
      }
      d.evaluate();
    });
    std::vector<char> deleted(size_t(n), 0), linked(size_t(n), 1);
    for (int s = 0; s < 40; s++) {
      struct Edit {
        int kind, a, b;
        double v;
      };
      std::vector<Edit> edits;
      const int count = 1 + int(r.below(3));
      for (int k = 0; k < count; k++) {
        edits.push_back(Edit{int(r.below(9)),
                             int(r.below(uint32_t(n))),
                             int(r.below(uint32_t(n))),
                             r.range(-5, 5)});
      }
      /* What is deleted and linked before the step: each document starts from it. */
      const std::vector<char> deleted0 = deleted, linked0 = linked;
      const std::string what =
          "seed " + std::to_string(seed) + " step " + std::to_string(s);
      step(p, what.c_str(), Expect::Either, [&](CommandDoc &d) {
        std::vector<char> &del = deleted, &link = linked;
        del = deleted0;
        link = linked0;
        for (const Edit &e : edits) {
          const BlockHandle x = o[size_t(e.a)], y = o[size_t(e.b)];
          switch (e.kind) {
          case 0: /* a channel, notified */
            d.obj(x).channels.set(trs::kLocation + e.b % 3, e.v);
            break;
          case 1: /* a parent: itself, another, or none; cycles come and go */
            d.setParent(x, e.b % 5 == 0 ? BlockHandle() : y);
            break;
          case 2: /* a run of parents: a chain from x down */
            for (int i = e.a + 1; i < std::min(n, e.a + 1 + e.b % 9); i++) {
              d.setParent(o[size_t(i)], o[size_t(i) - 1]);
            }
            break;
          case 3: /* data: a shape or none */
            d.setData(x, e.b % 4 ? shapes[size_t(e.b % 3)] : BlockHandle());
            break;
          case 4: /* deleted, or brought back */
            must(del[size_t(e.a)] ? d.lib->restoreFromHistory(x) : d.lib->markDeleted(x));
            del[size_t(e.a)] = !del[size_t(e.a)];
            break;
          case 5: /* unlinked, or linked again */
            if (del[size_t(e.a)]) {
              break;
            }
            if (link[size_t(e.a)]) {
              must(d.sc().remove(*d.lib, d.scene, d.idOf(x)).status());
            } else {
              must(d.sc().add(*d.lib, d.scene, x));
            }
            link[size_t(e.a)] = !link[size_t(e.a)];
            break;
          case 6: /* a shape's bounds, notified */
            d.shape(shapes[size_t(e.b % 3)]).box.max[e.a % 3] = 1.0 + std::abs(e.v);
            break;
          case 7: /* the time */
            d.sc().frame = double(e.b % 3);
            break;
          default: /* a reparent by command, which keeps the world; it refuses cycles */
            if (!del[size_t(e.a)] && !del[size_t(e.b)]) {
              (void)d.run(kSetObjectParentCommand,
                          {{"objects", d.refsTo({x})},
                           {"parent", d.ptr(e.b % 4 ? y : BlockHandle())}});
            }
            break;
          }
        }
      });
    }
  }
}

/* A notification of everything while a pass runs forgets every kept box. The pass ends as
 * it began, so the next one asks those boxes again: they are listed as invalidated. */
void testForgetDuringPass()
{
  Doc d;
  const BlockHandle h = d.hostObject("h", 1.0);
  const BlockHandle s = d.shapeBlock("s", 1.0);
  const BlockHandle x = d.object("x", 5.0);
  d.setData(x, s);
  d.evaluate();
  test_assert(d.result(x).localBounds.max[0] == 1.0);
  bool done = false;
  d.hostRaw(h).onRead = [&](ObjectInfo &) {
    if (!done && d.rt.evaluating()) {
      done = true;
      d.shapeRaw(s).box.max[0] = 3.0; /* told only by what follows */
      d.rt.ext<ChangeBus>().notifyAll();
    }
  };
  d.host(h).channels.set(trs::kLocation, 2.0);
  d.evaluate();
  test_assert(done);
  d.evaluate();
  test_assert(d.result(x).localBounds.max[0] == 3.0);
}

} // namespace

int main()
{
  testLongChain();
  testCycles();
  testFuzz();
  testForgetDuringPass();
  return test_end();
}
