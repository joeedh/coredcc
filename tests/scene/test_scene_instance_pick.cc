/* Picking instances: InstanceIndex, PickQuery::placed and PickSink::add against an object
 * of its own at each place, regions against every shape, the keys that pickScene and
 * pickRegion ask for, and the test app's row of boxes. */
#include "town_doc.h"

#include "coredcc/scene/instance_buffers.h"
#include "coredcc/scene/nearest.h"
#include "coredcc/testapp/box_row.h"

test_init;

using namespace scene_test;
using litestl::math::transformPoint;

namespace {

int g_failures = 0;
bool expect(bool ok, const char *what)
{
  if (!ok && g_failures++ < 20) {
    fprintf(stderr, "  %s\n", what);
  }
  return ok;
}

Hash128 keyOf(uint64_t lo)
{
  return Hash128{lo, 0};
}

bool sameBits(const double3 &a, const double3 &b)
{
  return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

std::vector<Prim> randomPrims(Rand &r, int count, double size)
{
  std::vector<Prim> prims;
  for (int k = 0; k < count; k++) {
    Prim p;
    p.kind = Kind(r.below(4));
    const double3 c = r.vec(size);
    for (double3 &q : p.q) {
      q = c + r.vec(0.4 * size);
    }
    if (p.kind == Kind::Capsule) {
      p.radius = r.range(0.0, r.coin() ? 0.15 : 0.02);
      p.q[1] = r.below(3) == 0 ? p.q[0] : p.q[1];
    }
    p.pixels = r.coin() ? 0.0 : r.range(0.0, 6.0);
    prims.push_back(p);
  }
  return prims;
}

Linear scaled(Linear m, double by)
{
  for (double3 &c : m.col) {
    c = c * by;
  }
  return m;
}

/* ---- against an object at each place ---- */

/* One town among other objects, and the same scene without instances: an object at the
 * place of each. The matrices are the same bits, so the hits have to be. */
struct Pair {
  TownDoc a;
  PickDoc b;
  BlockHandle town;
  /* By the scene's order of `b`: the instance, -1 for the town's own shapes, or -2 for
   * another object. */
  std::vector<int> instanceOf;
  std::vector<BlockHandle> objectsA, objectsB;

  void other(const mat4d &world, const std::vector<Prim> &prims)
  {
    objectsA.push_back(a.placed("other", world, a.geoBlock("other", prims)));
    objectsB.push_back(b.placed("other", world, b.geoBlock("other", prims)));
    instanceOf.push_back(-2);
  }
  void addTown(const mat4d &world, const std::function<void(Town &)> &make)
  {
    const BlockHandle data = a.townBlock();
    Town &t = a.town(data);
    make(t);
    t.own.build();
    town = a.placed("town", world, data);
    a.evaluate();
    const mat4d at = a.result(town).dataWorld();
    objectsA.push_back(town);
    objectsB.push_back(b.placed("own", at, b.geoBlock("own", t.own.prims)));
    instanceOf.push_back(-1);
    std::vector<BlockHandle> meshes;
    for (const Geo &g : t.prototypes) {
      meshes.push_back(b.geoBlock("prototype", g.prims));
    }
    for (int i = 0; i < int(t.list.count()); i++) {
      const mat4d m = at * instanceMatrix(t.list, size_t(i));
      objectsB.push_back(b.placed("instance", m, meshes[t.list.prototype[i]]));
      objectsA.push_back(town);
      instanceOf.push_back(i);
    }
  }
  void evaluate()
  {
    a.evaluate();
    b.evaluate();
  }
  Town &data()
  {
    return a.town(a.lib->find(a.obj(town).data.target()));
  }
  void modes(int mode)
  {
    const auto put = [mode](Geo &g) {
      g.useBvh = mode > 0;
      g.useRay = mode == 2;
    };
    for (Geo &g : data().prototypes) {
      put(g);
    }
    put(data().own);
    for (BlockHandle h : objectsB) {
      put(b.geo(b.lib->find(b.obj(h).data.target())));
    }
  }

  /* What the hits of the separate objects are for the town: the first of all of them, or
   * of each domain. */
  std::vector<std::pair<PickHit, int>>
  wanted(const ViewMath &view, double x, double y, const PickOptions &o)
  {
    PickOptions all = o;
    all.maxHits = 0;
    std::vector<std::pair<PickHit, int>> out;
    uint32_t seen = 0;
    for (const PickHit &hit : b.picks(view, x, y, all)) {
      const size_t at = size_t(
          std::find(objectsB.begin(), objectsB.end(), hit.object) - objectsB.begin());
      if (instanceOf[at] != -2) {
        const uint32_t bit = o.everyDomain ? domainBit(hit.domain) : 1u;
        if ((seen & bit) != 0) {
          continue;
        }
        seen |= bit;
      }
      if (o.maxHits > 0 && int(out.size()) == o.maxHits) {
        break;
      }
      out.push_back({hit, instanceOf[at]});
      out.back().first.object = objectsA[at];
    }
    return out;
  }
};

bool same(const PickHit &a, const PickHit &b)
{
  return a.object == b.object && a.domain == b.domain && a.element == b.element &&
         a.distance == b.distance && a.viewDistance == b.viewDistance &&
         sameBits(a.point, b.point) && sameBits(a.normal, b.normal) && a.u == b.u &&
         a.v == b.v && a.backFacing == b.backFacing && a.thin == b.thin;
}

void testAgainstObjects()
{
  Rand r(71);
  int hitsOf[3] = {}, thin = 0, near = 0, later = 0, hidden = 0, stopped = 0;
  for (int round = 0; round < 80 * coredcc_test::testScale(); round++) {
    Pair p;
    const auto others = [&] {
      for (int i = 0; i < 6; i++) {
        p.other(solve::affine(randomLinear(r, int(r.below(3))), r.vec(2.0)),
                randomPrims(r, 5, 0.6));
      }
    };
    others();
    /* Plain, sheared and mirrored objects, and now and then a flat one. */
    const Linear world = randomLinear(r, r.below(8) == 0 ? 3 : int(r.below(3)));
    const bool far = r.below(4) == 0;
    const double3 origin = far ? r.vec(1e5) : r.vec(1.0);
    const double3 back = transformPoint(solve::affine(world, double3()), origin);
    p.addTown(solve::affine(world, far ? r.vec(0.5) - back : r.vec(0.5)), [&](Town &t) {
      t.list.origin = origin;
      /* Every other town is dense, so that its instances hide each other. */
      const bool dense = round % 2 == 0;
      for (int i = 0; i < 3; i++) {
        std::vector<Prim> prims = randomPrims(r, 5, 0.6);
        for (int k = 0; dense && k < 6; k++) {
          prims.push_back(face(r.vec(2.0), r.vec(2.0), r.vec(2.0)));
        }
        t.prototype(prims);
      }
      for (int i = 0; i < (dense ? 80 : 40); i++) {
        t.add(uint32_t(r.below(3)),
              scaled(randomLinear(r, int(r.below(kLinearKinds))), 0.4),
              r.vec(dense ? 2.0 : 1.0));
      }
      if (r.coin()) {
        t.own.prims = randomPrims(r, 4, 1.0);
      }
    });
    others();
    p.evaluate();
    const mat4d at = p.a.result(p.town).dataWorld();
    for (int k = 0; k < 40; k++) {
      ViewCase c;
      c.ortho = r.coin();
      c.eye = r.vec(3.0);
      c.target = r.vec(0.3);
      c.zNear = c.ortho ? r.range(-5.0, 1.0) : 0.1;
      c.zFar = r.coin() ? 1000.0 : c.zNear + r.range(1.0, 8.0);
      c.dpiScale = r.coin() ? 1.0 : 2.0;
      const ViewMath view = viewOf(c);
      const double x = std::round(r.range(600.0, 1400.0)),
                   y = std::round(r.range(300.0, 800.0));
      PickOptions o;
      o.radius = double(r.below(4)) * 10.0;
      o.shapeRadius = 6.0;
      o.domains = r.coin() ? ~0u : uint32_t(r.below(8));
      o.maxHits = int32_t(r.below(4));
      o.everyDomain = r.below(3) == 0;
      o.occlusion = r.below(4) != 0;
      o.thinRadius = r.coin() ? 4.0 : r.range(0.0, 40.0);
      o.slope = r.coin() ? 2.0 : r.range(0.0, 20.0);
      const PickCursor cursor(view, x, y, o);
      const size_t candidates =
          p.data().index().inRegion(RegionQuery(cursor.region(), at)).size();
      for (int mode = 0; mode < 3; mode++) {
        p.modes(mode);
        const std::vector<std::pair<PickHit, int>> want = p.wanted(view, x, y, o);
        p.data().visited.clear();
        const Vector<PickHit> hits = p.a.picks(view, x, y, o);
        test_assert(p.data().visited.size() <= candidates);
        stopped += p.data().visited.size() < candidates;
        if (!expect(hits.size() == want.size(), "the number of hits")) {
          continue;
        }
        bool townSeen = false;
        for (int i = 0; i < int(hits.size()); i++) {
          const auto &[hit, instance] = want[size_t(i)];
          expect(same(hits[i], hit), "the same hit as of an object of its own");
          expect(hits[i].instance == std::max(instance, -1), "the instance");
          expect(hits[i].instanceKey ==
                     (instance >= 0 ? p.data().list.keys[instance] : Hash128()),
                 "the key");
          hitsOf[instance + 2 > 2 ? 2 : instance + 2]++;
          if (instance >= 0) {
            thin += hit.thin;
            near += !hit.thin && !hit.covers();
            later += i > 0;
            hidden += i > 0 && !hit.covers() && !townSeen && hits[0].covers();
          }
          townSeen = townSeen || instance != -2;
        }
      }
    }
  }
  printf("%d hits of others, %d of the town's own, %d of instances: %d thin, %d near, %d "
         "not first, %d behind what covers; %d picks that asked only some\n",
         hitsOf[0],
         hitsOf[1],
         hitsOf[2],
         thin,
         near,
         later,
         hidden,
         stopped);
  test_assert(hitsOf[0] > 500 && hitsOf[1] > 50 && hitsOf[2] > 500);
  test_assert(thin > 100 && near > 50 && later > 100 && hidden > 10);
  test_assert(stopped > 100);
}

/* ---- where to stop ---- */

Prim vertex(const double3 &p)
{
  Prim v;
  v.kind = Kind::Point;
  v.q[0] = p;
  return v;
}
std::vector<Prim> quad(const double3 &center, double half)
{
  const double3 u(half, 0.0, 0.0), v(0.0, half, 0.0);
  return {face(center - u - v, center + u - v, center + u + v),
          face(center - u - v, center + u + v, center - u + v)};
}

/* Seen along -z. A length of `pixel` is one logical pixel. */
struct FrontDoc : TownDoc {
  ViewMath view;
  double pixel;

  FrontDoc()
  {
    ViewCase c;
    c.ortho = true;
    view = viewOf(c);
    pixel = view.pixelSizeAt(double3());
  }
  BlockHandle place(BlockHandle data)
  {
    return placed("object", identity(), data);
  }
  BlockHandle quadAt(double z)
  {
    return place(geoBlock("quad", quad(double3(0, 0, z), 1.0)));
  }
  Vector<PickHit> at(const PickOptions &o, const double3 &p = double3())
  {
    evaluate();
    const ViewPoint v = view.project(p);
    return picks(view, v.x, v.y, o);
  }
};

/* A thin instance in front, and behind it a ball that is only near the cursor. If another
 * object hides the thin one, the ball is the hit. So it must not be left out because of
 * the thin one, though that comes before it in the block alone. */
void testHiddenByOthers()
{
  for (double z : {5.0, -5.0}) {
    for (bool other : {true, false}) {
      FrontDoc d;
      const BlockHandle data = d.townBlock();
      Town &t = d.town(data);
      t.prototype({vertex(double3())});
      t.prototype({ball(double3(), 0.5)});
      t.add(0, double3(2.0 * d.pixel, 0, 0));
      t.add(1, double3(0.5 + d.pixel, 0, -2));
      const BlockHandle town = d.place(data);
      const BlockHandle cover = other ? d.quadAt(z) : BlockHandle();
      const bool behind = other && z > 0.0;
      for (int max : {0, 1, 2}) {
        PickOptions o;
        o.radius = 5.0;
        o.maxHits = max;
        const Vector<PickHit> hits = d.at(o);
        const int all = other ? 2 : 1;
        test_assert(int(hits.size()) == (max == 1 ? 1 : all));
        if (behind) {
          test_assert(hits[0].object == cover);
          if (max != 1) {
            test_assert(hits[1].object == town && hits[1].instance == 1 && !hits[1].thin);
          }
        } else {
          test_assert(hits[0].object == town && hits[0].instance == 0 && hits[0].thin);
        }
      }
    }
  }
}

void testStops()
{
  /* Twenty quads behind each other, in no order. */
  FrontDoc d;
  const BlockHandle data = d.townBlock();
  Town &t = d.town(data);
  t.prototype(quad(double3(), 1.0));
  for (int i = 0; i < 20; i++) {
    t.add(0, double3(0, 0, -0.2 * ((i * 7) % 20)));
  }
  const BlockHandle town = d.place(data);
  const auto asked = [&](const PickOptions &o) {
    t.visited.clear();
    const Vector<PickHit> hits = d.at(o);
    test_assert(hits.size() == 1 && hits[0].object == town);
    return int(t.visited.size());
  };
  for (int max : {0, 1, 5}) {
    PickOptions o;
    o.maxHits = max;
    test_assert(asked(o) == 1 && d.at(o)[0].instance == 0);
    /* Another domain may be farther behind, unless one hit is wanted in all. */
    o.everyDomain = true;
    test_assert(asked(o) == (max == 1 ? 1 : 20));
    /* A thin shape behind all of them would be the hit. */
    o.everyDomain = false;
    o.occlusion = false;
    test_assert(asked(o) == 20);
    /* Nor is anything found that is wanted. */
    o.occlusion = true;
    o.domains = domainBit(ElementDomain::Point);
    t.visited.clear();
    test_assert(d.at(o).size() == 0 && t.visited.size() == 20);
  }
  test_assert(t.builds == 1);

  /* The block's own surface in front. */
  t.own.prims = quad(double3(0, 0, 1), 1.0);
  t.own.build();
  d.changed(data);
  t.visited.clear();
  Vector<PickHit> hits = d.at(PickOptions());
  test_assert(hits.size() == 1 && hits[0].instance == -1 && t.visited.empty());
  test_assert(hits[0].instanceKey == Hash128());
  /* Another object in front: with one hit, the town isn't asked at all. */
  d.quadAt(3.0);
  PickOptions one;
  one.maxHits = 1;
  test_assert(d.at(one)[0].object != town && t.visited.empty());
}

/* ---- the parts ---- */

void testPlaced()
{
  Rand r(72);
  for (int i = 0; i < 300; i++) {
    const ViewMath view = viewOf(randomView(r));
    PickOptions o;
    o.radius = 10.0;
    const PickCursor cursor(view, r.range(500, 1500), r.range(300, 800), o);
    const mat4d world = solve::affine(randomLinear(r, int(r.below(7))), r.vec(2.0));
    const mat4d m = solve::affine(randomLinear(r, int(r.below(7))), r.vec(2.0));
    const double limit = r.range(1.0, 9.0), narrower = r.range(0.5, 12.0);
    const bool near = r.coin();
    const PickQuery q(cursor, world, limit, near);
    const auto same = [&](const PickQuery &a, const PickQuery &b) {
      const auto pa = a.planes(), pb = b.planes();
      bool ok = a.maxViewDistance() == b.maxViewDistance() && a.hasRay() == b.hasRay() &&
                a.radiusDevicePixels() == b.radiusDevicePixels() &&
                a.surfaceRadiusDevicePixels() == b.surfaceRadiusDevicePixels();
      for (size_t k = 0; k < pa.size(); k++) {
        ok = ok && sameBits(pa[k].n, pb[k].n) && pa[k].w == pb[k].w;
      }
      return expect(ok, "a placed query is that of an object");
    };
    /* It keeps to the limits of the one it is from. */
    same(q.placed(m), PickQuery(cursor, world * m, limit, near));
    for (bool wide : {false, true}) {
      same(q.placed(m, narrower, wide),
           PickQuery(cursor, world * m, std::fmin(limit, narrower), near && wide));
    }
    /* Nothing in a box is nearer than leastViewDistance says. */
    Box3d box;
    const double3 a = r.vec(2.0), b = r.vec(2.0);
    box.include(a[0], a[1], a[2]);
    box.include(b[0], b[1], b[2]);
    const double least = q.leastViewDistance(box);
    double nearest = 1e300;
    for (int k = 0; k < 8; k++) {
      const double3 corner(k & 1 ? box.max[0] : box.min[0],
                           k & 2 ? box.max[1] : box.min[1],
                           k & 4 ? box.max[2] : box.min[2]);
      nearest = std::fmin(nearest, view.viewDistance(transformPoint(world, corner)));
    }
    expect(least <= nearest && least > nearest - 1e-9, "the least view distance");
  }
  const PickQuery none;
  test_assert(!none.placed(identity()).hasRay());
}

void testBuild()
{
  Town t;
  t.prototype(quad(double3(), 1.0));
  t.add(0, double3(1, 0, 0));
  t.add(0, double3(5, 0, 0));
  InstanceIndex index;
  must(index.build(t.list));
  test_assert(index.count() == 2 && index.prototype(1) == 0);
  test_assert(difference(index.matrix(1), instanceMatrix(t.list, 1)) == 0.0);
  /* No keys are needed. */
  InstanceList bare = t.list;
  bare.keys = {};
  must(index.build(bare));
  test_assert(index.count() == 2);

  const auto refuses = [&](const std::function<void(InstanceList &)> &spoil,
                           const char *why) {
    must(index.build(t.list));
    InstanceList bad = t.list;
    spoil(bad);
    test_assert(isError(index.build(bad), StatusCode::InvalidArgument, why));
    test_assert(index.count() == 0);
  };
  refuses([](InstanceList &l) { l.transforms.resize(13); }, "different lengths");
  refuses([](InstanceList &l) { l.prototype[1] = 1; },
          "the instance at 1 has the prototype 1, with 1 prototypes");
  refuses([](InstanceList &l) { l.prototype.resize(size_t(kInstancesMax) + 1); },
          "4194305 instances");

  /* Nothing to be found: no instances, an empty box, and a matrix that isn't finite. */
  must(index.build(InstanceList()));
  test_assert(index.count() == 0 && instanceBounds(InstanceList()).empty());
  t.list.prototypes.append(InstancePrototype());
  t.add(1, double3());
  t.add(0, double3(std::numeric_limits<double>::infinity(), 0, 0));
  must(index.build(t.list));
  const Box3d bounds = instanceBounds(t.list);
  test_assert(std::fabs(bounds.min[0]) < 1e-12 && std::fabs(bounds.max[0] - 6.0) < 1e-12);
  const ViewMath view = viewOf(ViewCase());
  const RegionQuery all(view.regionFromRect(-1e5, -1e5, 1e5, 1e5), identity());
  const Vector<int32_t> found = index.inRegion(all);
  test_assert(found.size() == 2 && found[0] == 0 && found[1] == 1);
}

/* ---- regions ---- */

void testRegion()
{
  Rand r(73);
  int found = 0, left = 0, uprightOnly = 0;
  for (int round = 0; round < 40 * coredcc_test::testScale(); round++) {
    TownDoc d;
    const BlockHandle data = d.townBlock();
    Town &t = d.town(data);
    t.list.origin = r.vec(1.0);
    for (int i = 0; i < 3; i++) {
      std::vector<Prim> prims = randomPrims(r, 6, 0.6);
      for (Prim &p : prims) {
        p.kind = Kind::Triangle;
        p.radius = 0.0;
      }
      t.prototype(prims);
    }
    for (int i = 0; i < 60; i++) {
      t.add(uint32_t(r.below(3)),
            scaled(randomLinear(r, int(r.below(kLinearKinds))), 0.5),
            r.vec(2.0));
    }
    const mat4d world = solve::affine(randomLinear(r, int(r.below(3))), r.vec(1.0));
    const BlockHandle town = d.placed("town", world, data);
    d.evaluate();
    const ViewMath view = viewOf(randomView(r));
    for (int k = 0; k < 20; k++) {
      const double x = r.range(300, 1700), y = r.range(100, 1000);
      const ViewRegion region =
          view.regionFromRect(x, y, x + r.range(5, 300), y + r.range(5, 300));
      Vector<RegionHit> hits, objects, faces;
      must(pickRegion(*d.ctx, d.scene, region, ElementDomain::Instance, {}, hits));
      must(pickRegion(*d.ctx, d.scene, region, ElementDomain::None, {}, objects));
      must(pickRegion(*d.ctx, d.scene, region, ElementDomain::Face, {}, faces));
      test_assert(hits.size() == objects.size() && faces.size() == 0);
      std::vector<char> in(t.list.count());
      if (hits.size() > 0) {
        const RegionHit &hit = hits[0];
        test_assert(hit.object == town && hit.elements.size() > 0 &&
                    hit.instanceKeys.size() == hit.elements.size());
        for (int i = 0; i < int(hit.elements.size()); i++) {
          in[size_t(hit.elements[i])] = 1;
          test_assert(hit.instanceKeys[i] == t.list.keys[hit.elements[i]]);
        }
      }
      /* Whether points are all outside one plane, by `margin`. */
      const auto outside = [&](const std::vector<double3> &points, double margin) {
        for (const BvhPlane &p : region.planes) {
          bool out = true;
          for (const double3 &q : points) {
            out = out && p.side(q) < margin * lengthOf(p.n);
          }
          if (out) {
            return true;
          }
        }
        return false;
      };
      for (int i = 0; i < int(t.list.count()); i++) {
        const mat4d m = world * instanceMatrix(t.list, size_t(i));
        const Geo &g = t.prototypes[t.list.prototype[i]];
        bool triangle = false;
        for (const Prim &p : g.prims) {
          triangle = triangle || !outside({transformPoint(m, p.q[0]),
                                           transformPoint(m, p.q[1]),
                                           transformPoint(m, p.q[2])},
                                          -1e-9);
        }
        std::vector<double3> turned, upright;
        const Box3d box = transformBox(g.box, static_cast<const double *>(m));
        for (int c = 0; c < 8; c++) {
          const auto corner = [c](const Box3d &b) {
            return double3(c & 1 ? b.max[0] : b.min[0],
                           c & 2 ? b.max[1] : b.min[1],
                           c & 4 ? b.max[2] : b.min[2]);
          };
          turned.push_back(transformPoint(m, corner(g.box)));
          upright.push_back(corner(box));
        }
        expect(!triangle || in[size_t(i)], "an instance in the region is missing");
        expect(!in[size_t(i)] || !outside(turned, -1e-9), "its turned box is outside");
        found += in[size_t(i)];
        left += !in[size_t(i)];
        uprightOnly += !in[size_t(i)] && !outside(upright, 0.0);
      }
    }
  }
  printf("regions: %d found, %d not, %d of them by the turned box\n",
         found,
         left,
         uprightOnly);
  test_assert(found > 1000 && left > 1000 && uprightOnly > 50);
}

/* ---- the keys ---- */

/* Three quads side by side, 2 apart. */
BlockHandle rowOfQuads(TownDoc &d, const char *type = "test.Town")
{
  const BlockHandle h = d.townBlock(type);
  Town &t = d.town(h);
  t.prototype(quad(double3(), 0.5));
  for (int i = 0; i < 3; i++) {
    t.add(0, double3(2.0 * i, 0, 0));
  }
  return h;
}

ViewRegion everywhere(const ViewMath &view)
{
  return view.regionFromRect(-1e4, -1e4, 1e4, 1e4);
}

void testKeys()
{
  {
    /* The list has changed since the host drew it: an instance came before the others.
     * The key is that of the one that was hit, in both lists. */
    FrontDoc d;
    const BlockHandle data = rowOfQuads(d);
    d.place(data);
    InstanceBuffers drawn;
    must(drawn.update(*d.ctx, data));
    d.evaluate();
    Town &t = d.town(data);
    Town next;
    next.add(0, double3(-2, 0, 0));
    t.list.keys[0] = keyOf(500);
    for (int i = 0; i < 3; i++) {
      next.add(0, double3(2.0 * i, 0, 0));
      next.list.keys[i + 1] = i == 0 ? keyOf(500) : keyOf(uint64_t(100 + i));
    }
    next.list.keys[0] = keyOf(900);
    next.list.prototypes = t.list.prototypes;
    t.list = next.list;
    t.versionValue = 2.0;
    d.changed(data);
    const Vector<PickHit> hits = d.at(PickOptions(), double3(4, 0, 0));
    test_assert(hits.size() == 1 && hits[0].instance == 3);
    test_assert(hits[0].instanceKey == keyOf(102));
    test_assert(drawn.find(hits[0].instanceKey) == 2 && t.builds == 1);
  }
  {
    /* No RenderInstances. */
    FrontDoc d;
    const BlockHandle o = d.place(rowOfQuads(d, "test.Unnamed"));
    const Vector<PickHit> hits = d.at(PickOptions(), double3(2, 0, 0));
    test_assert(hits.size() == 1 && hits[0].instance == 1 &&
                hits[0].instanceKey == Hash128());
    Vector<RegionHit> in;
    must(pickRegion(
        *d.ctx, d.scene, everywhere(d.view), ElementDomain::Instance, {}, in));
    test_assert(in.size() == 1 && in[0].object == o && in[0].elements.size() == 3);
    test_assert(in[0].instanceKeys.size() == 3 && in[0].instanceKeys[2] == Hash128());
  }
  {
    /* An object that has a Spatial and instances itself, while its data block has
     * instances and no Spatial. The object answers the pick, so it gives the key. */
    FrontDoc d;
    const BlockHandle data = rowOfQuads(d, "test.Unseen");
    d.town(data).list.keys[1] = keyOf(777);
    const BlockHandle o = d.place(data);
    Town own;
    own.prototype(quad(double3(), 0.5));
    own.add(0, double3());
    own.add(0, double3(2, 0, 0));
    const InterfaceId ids[] = {InterfaceId::of(Spatial::ifaceName),
                               InterfaceId::of(RenderInstances::ifaceName)};
    for (InterfaceId id : ids) {
      const IfaceTable *table = d.rt.ifaces().find(TypeId::of("test.Town"), id);
      must(d.lib->setOverride(o, id, IfaceRef(table, &own)));
    }
    test_assert(instanceOwner(*d.lib, o).block == data);
    const Vector<PickHit> hits = d.at(PickOptions(), double3(2, 0, 0));
    test_assert(hits.size() == 1 && hits[0].instance == 1 &&
                hits[0].instanceKey == keyOf(101));
    for (InterfaceId id : ids) {
      d.lib->clearOverride(o, id);
    }
  }
}

/* A block that throws when it is asked for a key, or for its instances at all: its object
 * has no hits, hides nothing, and the others keep theirs. */
void testThrowing()
{
  for (bool query : {false, true}) {
    FrontDoc d;
    /* The block is asked by `d.query` only for what its type doesn't have. */
    const BlockHandle data = rowOfQuads(d, query ? "test.Unnamed" : "test.Town");
    d.place(data);
    const BlockHandle behind = d.quadAt(-3.0);
    d.evaluate();
    test_assert(d.at(PickOptions()).size() == 2);
    if (query) {
      d.query = [&d](const Datablock &, InterfaceId iface) {
        if (iface == InterfaceId::of(RenderInstances::ifaceName)) {
          d.rt.setStickyError(boom("key"));
        }
        return QueryAnswer();
      };
    } else {
      d.town(data).raise = &d.rt;
    }
    const ViewPoint p = d.view.project(double3());
    for (int max : {0, 1}) {
      PickOptions o;
      o.maxHits = max;
      Vector<PickHit> hits;
      test_assert(
          isError(d.tryPick(d.view, p.x, p.y, o, hits), StatusCode::Internal, "key"));
      test_assert(hits.size() == 1 && hits[0].object == behind);
      test_assert(!d.rt.hasStickyError());
    }
    Vector<RegionHit> in;
    test_assert(isError(pickRegion(*d.ctx,
                                   d.scene,
                                   everywhere(d.view),
                                   ElementDomain::Instance,
                                   {},
                                   in),
                        StatusCode::Internal,
                        "key"));
    test_assert(in.size() == 0 && !d.rt.hasStickyError());
    /* Nobody asks for keys here. */
    must(pickRegion(*d.ctx, d.scene, everywhere(d.view), ElementDomain::None, {}, in));
    test_assert(in.size() == 2);
    d.query = nullptr;
  }
}

/* ---- the test app's row ---- */

void testBoxRow()
{
  FrontDoc d;
  must(d.rt.ext<ClientRegistry>().add("testapp").status());
  testapp::registerBoxRow(d.rt);
  test_assert(!testapp::createBoxRow(*d.ctx, 0.25, 5).empty());
  BlockHandle data;
  d.lib->forEach([&](BlockHandle h, const Datablock &b) {
    data = !strcmp(b.name().c_str(), "BoxRow") ? h : data;
  });
  const BlockHandle o = d.place(data);
  d.evaluate();
  InstanceBuffers list;
  must(list.update(*d.ctx, data));
  /* From above: each box, by its upper face; and the plank between them. */
  for (int i = 0; i < 5; i++) {
    const double3 at = transformPoint(instanceMatrix(list.list(), size_t(i)), double3());
    Vector<PickHit> hits = d.at(PickOptions(), at);
    test_assert(hits.size() == 1 && hits[0].object == o && hits[0].instance == i);
    test_assert(hits[0].instanceKey == list.list().keys[i]);
    test_assert(hits[0].domain == ElementDomain::Face && hits[0].element == 5);
    test_assert(hits[0].normal[2] == 1.0 && !hits[0].backFacing);
    hits = d.at(PickOptions(), at + double3(0.3, 0, 0));
    test_assert(hits.size() == 1 && hits[0].instance == -1 && hits[0].element == 5);
  }
  /* From anywhere the sides face outward, also those of mirrored boxes. */
  Rand r(74);
  int boxes = 0, mirrored = 0;
  for (int i = 0; i < 300; i++) {
    ViewCase c;
    c.eye = r.vec(1.0);
    c.eye = c.eye * (6.0 / lengthOf(c.eye));
    c.target = r.vec(0.5);
    const Vector<PickHit> hits = d.picks(viewOf(c), 1000.0, 560.0, PickOptions());
    if (hits.size() > 0 && hits[0].covers()) {
      const double3 ray = viewOf(c).rayFromPixel(1000.0, 560.0).dir;
      test_assert(!hits[0].backFacing && hits[0].normal.dot(ray) <= 0.0);
      boxes += hits[0].instance >= 0;
      mirrored += hits[0].instance % 4 >= 2;
    }
  }
  test_assert(boxes > 30 && mirrored > 10);

  /* Around the first two. */
  const ViewPoint a = d.view.project(double3(-2, -1, 0));
  const ViewPoint b = d.view.project(double3(-0.5, 1, 0));
  const ViewRegion region = d.view.regionFromRect(a.x, a.y, b.x, b.y);
  Vector<RegionHit> hits;
  must(pickRegion(*d.ctx, d.scene, region, ElementDomain::Instance, {}, hits));
  test_assert(hits.size() == 1 && hits[0].elements.size() == 2 &&
              hits[0].elements[1] == 1 && hits[0].instanceKeys[1] == keyOf(2));
  must(pickRegion(*d.ctx, d.scene, region, ElementDomain::Face, {}, hits));
  test_assert(hits.size() == 1 && hits[0].elements.size() == 5 &&
              hits[0].instanceKeys.size() == 0);
  Vector<NearHit> near;
  NearestOptions face;
  face.domain = ElementDomain::Face;
  must(nearestInScene(*d.ctx, d.scene, double3(0, 0, -1), 5.0, face, {}, near));
  test_assert(near.size() > 0 && near[0].element == 4);

  /* A change is seen by the next pick. */
  static_cast<testapp::BoxRow *>(d.lib->data(data))->count = 1;
  d.changed(data);
  test_assert(d.at(PickOptions())[0].instance == 0);
}

} // namespace

int main()
{
  testPlaced();
  testBuild();
  testHiddenByOthers();
  testStops();
  testAgainstObjects();
  testRegion();
  testKeys();
  testThrowing();
  testBoxRow();
  if (g_failures > 0) {
    fprintf(stderr, "%d failures\n", g_failures);
  }
  test_assert(g_failures == 0);
  return test_end();
}
