/* What a write that isn't geometry costs the scene evaluator (A7 plan, "What to measure",
 * W0). Not a test: run it on an idle machine, with the tool, which builds it first.
 *
 *   node tools/bench.mjs aspects [-- [--reps N] [--loop N]]
 *
 * A scene of 10,000 objects: 1,000 share one data block, the others have one each. The data
 * type has Invalidation, so the evaluator keeps its box. Its localBounds runs in two
 * variants: cheap (computed once and kept by a stamp that only Topology and Positions move,
 * as a host with a cache) and costly (a loop of `--loop` steps at every call, as a host
 * without one).
 *
 * Each row is a write, then one evaluateScene; both are timed. The floor is an evaluation
 * with nothing written before it. Per row: the best and the median time in microseconds, the
 * localBounds calls of one repetition, and how often each of two graph kernels ran in all
 * repetitions: one follows the shared block with Positions only, one with every aspect. */
#include "coredcc/api/change_bus.h"
#include "coredcc/api/resolve.h"
#include "coredcc/graph/def.h"
#include "coredcc/graph/instance.h"
#include "coredcc/graph/provider.h"
#include "coredcc/lib/provider.h"
#include "coredcc/scene/builtins.h"
#include "coredcc/scene/capabilities.h"
#include "coredcc/scene/custom_properties.h"
#include "coredcc/scene/scene.h"

#include "litestl/util/alloc.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

using namespace coredcc;
namespace lbt = litestl::binding::types;

namespace {

int g_reps = 41;
int g_loop = 10000;
volatile double g_sink = 0;
bool g_costly = false;
uint64_t g_boundsCalls = 0;

/* Bounds of `loop` pseudo-random points in [-size, size]: the costly variant's work. */
Box3d computeBounds(double size, int loop, uint64_t seed)
{
  Box3d b;
  for (int k = 0; k < 3; k++) {
    b.min[k] = size;
    b.max[k] = -size;
  }
  uint64_t x = seed | 1;
  for (int i = 0; i < loop; i++) {
    x = x * 6364136223846793005ull + 1442695040888963407ull;
    const double v = (double(x >> 11) * (1.0 / 9007199254740992.0) * 2.0 - 1.0) * size;
    const int k = i % 3;
    b.min[k] = std::min(b.min[k], v);
    b.max[k] = std::max(b.max[k], v);
  }
  return b;
}

struct Shape {
  double size = 1.0;
  uint64_t seed = 1;
  uint64_t stamp = 1;
  mutable uint64_t keptStamp = 0;
  mutable Box3d kept;

  Box3d localBounds() const
  {
    g_boundsCalls++;
    if (g_costly) {
      return computeBounds(size, g_loop, seed);
    }
    if (keptStamp != stamp) {
      kept = computeBounds(size, g_loop, seed);
      keptStamp = stamp;
    }
    return kept;
  }
  uint32_t domains() const
  {
    return 1;
  }
  void closestElements(const NearQuery &, NearSink &) const
  {
  }
  void invalidate(uint32_t kinds)
  {
    if ((kinds & uint32_t(InvalidateKinds::Topology | InvalidateKinds::Positions)) != 0) {
      stamp++;
    }
  }
  static lbt::Struct<Shape> *defineBindings()
  {
    auto *st = new lbt::Struct<Shape>("bench::AspectShape", sizeof(Shape));
    BIND_STRUCT_METHOD(st, localBounds, MARGS());
    BIND_STRUCT_METHOD(st, domains, MARGS());
    BIND_STRUCT_METHOD(st, closestElements, MARGS("query", "sink"));
    BIND_STRUCT_METHOD(st, invalidate, MARGS("kinds"));
    return st;
  }
};

struct ShapeProvider {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &, RefVisitor &) const
  {
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<Shape *>(b.clientData()));
  }
  static lbt::Struct<ShapeProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<ShapeProvider>("bench::AspectShapeProvider",
                                              sizeof(ShapeProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    return st;
  }
};

void must(const Status &s)
{
  if (!s.ok()) {
    fprintf(stderr, "failed: %s\n", s.message());
    exit(1);
  }
}

/* The kernels: the size of the shared block, which they follow with these aspects. */
BlockId g_shared;
int g_positionRuns = 0;
int g_allRuns = 0;

Status positionsKernel(NodeExecContext &ctx)
{
  g_positionRuns++;
  const Spatial s = ctx.queryBlock<Spatial>(
      ctx.useBlock(g_shared, ChangeAspects(InvalidateKinds::Positions)).handle);
  return ctx.setOutput(0, GraphValue::ofFloat(s ? s.localBounds().max[0] : -1.0));
}

Status allKernel(NodeExecContext &ctx)
{
  g_allRuns++;
  const Spatial s = ctx.queryBlock<Spatial>(ctx.useBlock(g_shared).handle);
  return ctx.setOutput(0, GraphValue::ofFloat(s ? s.localBounds().max[0] : -1.0));
}

template <Status (*Fn)(NodeExecContext &)> void addKernelType(Runtime &rt, const char *name)
{
  NodeTypeDef t(name);
  t.output("value", "float");
  Result<Owned<GraphKernel>> k = makeKernel<FnKernel<Fn>>(rt, std::string(name) + "#kernel");
  must(k.status());
  t.kernel(std::move(k).value());
  must(rt.ext<NodeTypeRegistry>().add(std::move(t)).status());
}

double usSince(std::chrono::steady_clock::time_point from)
{
  return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - from)
      .count();
}

} // namespace

int main(int argc, char **argv)
{
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!strcmp(argv[i], "--reps")) {
      g_reps = std::max(atoi(argv[i + 1]), 1);
    } else if (!strcmp(argv[i], "--loop")) {
      g_loop = std::max(atoi(argv[i + 1]), 1);
    }
  }
  constexpr int kObjects = 10000, kSharing = 1000;

  Runtime rt;
  must(registerSceneTypes(rt));
  must(registerGraphBlocks(rt));
  must(registerImpl<BlockProvider, ShapeProvider>(rt, "bench.AspectShape#provider"));
  must(registerImpl<Spatial, Shape>(rt, "bench.AspectShape"));
  must(registerImpl<Invalidation, Shape>(rt, "bench.AspectShape"));
  Result<Owned<BlockProvider>> provider = own<BlockProvider>(
      rt, "bench.AspectShape#provider", litestl::alloc::New<ShapeProvider>("provider"));
  must(provider.status());
  BlockTypeInfo info;
  info.name = "bench.AspectShape";
  info.client = ClientId::of(kCoredccClient);
  info.dataStruct = StructId::of("bench.AspectShape");
  info.storage = BlockStorage::Transient;
  must(rt.ext<BlockTypeRegistry>().add(info, std::move(*provider)).status());
  ApiRegistry &api = rt.ext<ApiRegistry>();
  ApiStruct shapeStruct("bench.AspectShape");
  shapeStruct.parent(StructId::of(kObjectDataStruct));
  must(api.add(std::move(shapeStruct)).status());
  must(api.validate());
  addKernelType<positionsKernel>(rt, "bench.positions");
  addKernelType<allKernel>(rt, "bench.all");

  Library lib(&rt);
  Context ctx(&rt, &lib, PointerRef());
  Result<BlockHandle> sceneBlock = newScene(lib, "Scene");
  must(sceneBlock.status());
  Scene &scene = *Scene::of(lib, *sceneBlock);
  ctx.setScene(*sceneBlock);

  const auto newShape = [&](int i) {
    Shape *s = litestl::alloc::New<Shape>("Shape");
    s->size = 1.0 + (i % 7) * 0.25;
    s->seed = uint64_t(i) * 2654435761u + 1;
    Result<BlockHandle> h = lib.create(TypeId::of("bench.AspectShape"), "Shape", s);
    must(h.status());
    return *h;
  };
  const BlockHandle shared = newShape(-1);
  g_shared = lib.get(shared)->id();
  std::vector<BlockHandle> objects;
  for (int i = 0; i < kObjects; i++) {
    Result<BlockHandle> h = newObject(lib, ("Object" + std::to_string(i)).c_str(), kTrsTransform);
    must(h.status());
    Object *o = static_cast<Object *>(lib.data(*h));
    o->channels.set(trs::kLocation, (i % 100) * 3.0);
    o->channels.set(trs::kLocation + 1, (i / 100) * 3.0);
    const BlockHandle data = i < kObjects - kSharing ? newShape(i) : shared;
    must(lib.writeRef(o->data.cell(), lib.get(data)->id()));
    must(scene.add(lib, *sceneBlock, *h));
    objects.push_back(*h);
  }
  /* Writes go to object 0 (with a block of its own, not followed by the kernels) and to the
   * shared block. The custom properties are there before the first evaluation: the first
   * one moves the epoch. */
  const BlockHandle object = objects[0];
  must(CustomProperties::add(lib, object, PropertyDef::floatProp("c")));
  must(CustomProperties::add(lib, shared, PropertyDef::floatProp("c")));
  Context objectCtx(&rt, &lib, detail::blockRoot(ctx, object));
  Context sharedCtx(&rt, &lib, detail::blockRoot(ctx, shared));

  GraphDef def(&rt, &lib);
  GraphInstance inst(&rt, &lib, &def);
  Result<NodeId> positionsNode = def.addNode("bench.positions");
  Result<NodeId> allNode = def.addNode("bench.all");
  must(positionsNode.status());
  must(allNode.status());
  const SocketPath sockets[] = {SocketPath::of(*positionsNode, "value"),
                                SocketPath::of(*allNode, "value")};

  ChangeBus &bus = rt.ext<ChangeBus>();
  const auto evaluate = [&] { must(evaluateScene(ctx)); };
  const auto kernels = [&] {
    for (const SocketPath &socket : sockets) {
      must(inst.evaluate(socket));
    }
  };
  const auto settle = [&] {
    evaluate();
    kernels();
    bus.flush();
  };

  /* One call of the costly variant, alone. */
  {
    const int n = 2000;
    const auto from = std::chrono::steady_clock::now();
    for (int i = 0; i < n; i++) {
      g_sink = g_sink + computeBounds(1.0, g_loop, uint64_t(i) + 1).max[0];
    }
    printf("%d objects, %d sharing one data block, %d repetitions; costly localBounds: a "
           "loop of %d, %.2f us a call\n",
           kObjects,
           kSharing,
           g_reps,
           g_loop,
           usSince(from) / n);
  }

  struct Row {
    const char *name;
    std::function<void(int)> write;
  };
  const Row rows[] = {
      {"floor (no write)", nullptr},
      {"lock on an object",
       [&](int i) {
         must(setValue(objectCtx, "locks", PropValue::ofString(i % 2 ? "" : "location.0")));
       }},
      {"custom on an object",
       [&](int i) {
         must(setValue(objectCtx, "custom[\"c\"].value", PropValue::ofFloat(double(i))));
       }},
      {"custom on the shared block",
       [&](int i) {
         must(setValue(sharedCtx, "custom[\"c\"].value", PropValue::ofFloat(double(i))));
       }},
      /* Of the shared block, so that the kernels see it: what core.block.rename's apply
       * does, without the history. */
      {"rename of the shared block",
       [&](int i) {
         must(lib.rename(shared, i % 2 ? "Shape" : "Renamed"));
         bus.notify(OwnerKey::ofBlock(g_shared), "name");
       }},
      {"invalidateData(Selection) shared",
       [&](int) { must(invalidateData(ctx, shared, InvalidateKinds::Selection)); }},
  };

  for (bool costly : {false, true}) {
    g_costly = costly;
    printf("\n%s localBounds\n", costly ? "costly" : "cheap");
    printf("  %-34s %10s %10s %8s %10s %10s\n",
           "row",
           "best us",
           "median us",
           "bounds",
           "pos runs",
           "all runs");
    settle();
    for (const Row &row : rows) {
      settle();
      std::vector<double> times;
      uint64_t bounds = 0;
      const int positionRuns = g_positionRuns, allRuns = g_allRuns;
      for (int i = 0; i < g_reps; i++) {
        const uint64_t before = g_boundsCalls;
        const auto from = std::chrono::steady_clock::now();
        if (row.write) {
          row.write(i);
        }
        evaluate();
        times.push_back(usSince(from));
        bounds += g_boundsCalls - before;
        /* Not timed: the kernels, and the watchers' queue. */
        kernels();
        bus.flush();
      }
      std::sort(times.begin(), times.end());
      printf("  %-34s %10.1f %10.1f %8.1f %10d %10d\n",
             row.name,
             times.front(),
             times[times.size() / 2],
             double(bounds) / g_reps,
             g_positionRuns - positionRuns,
             g_allRuns - allRuns);
      fflush(stdout);
    }
  }
  return 0;
}
