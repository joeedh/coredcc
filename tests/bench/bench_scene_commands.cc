/* The scene's commands on many native objects. Not a test: run it on an idle machine,
 * with the tool, which builds it first.
 *
 *   node tools/bench.mjs scene_commands [-- [--count N] [--only PART]]
 *
 * One line per case, in ms. Parts: members, history, delete, deleteone, evaluated,
 * transforms, chain, types. deleteone and evaluated ignore --count: they run at 400, 1600
 * and 6400 objects. */
#include "coredcc/api/change_bus.h"
#include "coredcc/api/ref_text.h"
#include "coredcc/command/executor.h"
#include "coredcc/lib/provider.h"
#include "coredcc/scene/builtins.h"
#include "coredcc/scene/capabilities.h"
#include "coredcc/scene/commands.h"
#include "coredcc/scene/scene.h"

#include "litestl/util/alloc.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace coredcc;
using litestl::util::Vector;
namespace lbt = litestl::binding::types;

namespace {

/* localBounds calls of every bench.Shape. */
uint64_t g_boundsCalls = 0;

/* A data block with bounds that the evaluator keeps (Invalidation). */
struct Shape {
  Box3d box;

  Box3d localBounds() const
  {
    g_boundsCalls++;
    return box;
  }
  uint32_t domains() const
  {
    return 1;
  }
  void closestElements(const NearQuery &, NearSink &) const
  {
  }
  void invalidate(uint32_t)
  {
  }
  static lbt::Struct<Shape> *defineBindings()
  {
    auto *st = new lbt::Struct<Shape>("bench::CommandsShape", sizeof(Shape));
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
    auto *st = new lbt::Struct<ShapeProvider>("bench::CommandsShapeProvider",
                                              sizeof(ShapeProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    return st;
  }
};

constexpr const char *kShapeType = "bench.Shape";

void must(const Status &s)
{
  if (!s.ok()) {
    fprintf(stderr, "failed: %s\n", s.message());
    exit(1);
  }
}

void registerShape(Runtime &rt)
{
  must(registerImpl<BlockProvider, ShapeProvider>(rt, "bench.Shape#provider"));
  must(registerImpl<Spatial, Shape>(rt, kShapeType));
  must(registerImpl<Invalidation, Shape>(rt, kShapeType));
  Result<Owned<BlockProvider>> provider = own<BlockProvider>(
      rt, "bench.Shape#provider", litestl::alloc::New<ShapeProvider>("provider"));
  must(provider.status());
  BlockTypeInfo info;
  info.name = kShapeType;
  info.client = ClientId::of(kCoredccClient);
  info.dataStruct = StructId::of(kShapeType);
  info.storage = BlockStorage::Transient;
  must(rt.ext<BlockTypeRegistry>().add(info, std::move(*provider)).status());
  ApiRegistry &api = rt.ext<ApiRegistry>();
  ApiStruct shapeStruct(kShapeType);
  shapeStruct.parent(StructId::of(kObjectDataStruct));
  must(api.add(std::move(shapeStruct)).status());
  must(api.validate());
}

template <class Fn> double timeOf(Fn &&fn)
{
  const auto from = std::chrono::steady_clock::now();
  fn();
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                   from)
      .count();
}

template <class Fn> void timed(const std::string &name, Fn &&fn)
{
  const double ms = timeOf(fn);
  printf("  %-52s %10.2f\n", name.c_str(), ms);
  fflush(stdout);
}

struct Doc {
  Runtime rt;
  std::unique_ptr<Library> lib;
  std::unique_ptr<LinearHistory> history;
  std::unique_ptr<CommandExecutor> ex;
  std::unique_ptr<Context> ctx;
  BlockHandle scene;
  std::vector<BlockHandle> objects;

  /** `shapes`: bench.Shape is there, for data blocks. */
  explicit Doc(int count, const char *type = kTrsTransform, bool shapes = false)
  {
    must(registerSceneCommands(rt));
    if (shapes) {
      registerShape(rt);
    }
    lib = std::make_unique<Library>(&rt);
    lib->setQuarantine(false);
    lib->setAuditRelations(false);
    history = std::make_unique<LinearHistory>();
    ex = std::make_unique<CommandExecutor>(&rt, history.get());
    ctx = std::make_unique<Context>(&rt, lib.get(), PointerRef());
    ctx->setExecutor(ex.get());
    Result<BlockHandle> s = newScene(*lib, "Scene");
    must(s.status());
    scene = *s;
    ctx->setScene(scene);
    for (int i = 0; i < count; i++) {
      Result<BlockHandle> h = newObject(*lib, "o", type);
      must(h.status());
      must(sc().add(*lib, scene, *h));
      objects.push_back(*h);
    }
  }
  Scene &sc()
  {
    return *Scene::of(*lib, scene);
  }
  Object &obj(int i)
  {
    return *static_cast<Object *>(lib->data(objects[size_t(i)]));
  }
  void parent(int i, int above)
  {
    /* With the owner: the two-argument form would make the next reader rebuild the
     * relations index whole, inside whatever is timed first. */
    must(lib->writeRef(objects[size_t(i)],
                       obj(i).parent.cell(),
                       lib->get(objects[size_t(above)])->id()));
  }
  PropValue ids(int n, int step = 1, int from = 0)
  {
    Vector<BlockId> out;
    for (int i = 0; i < n; i++) {
      out.append(lib->get(objects[size_t(from + i * step)])->id());
    }
    return blockList({out.data(), size_t(out.size())});
  }
  using In = std::vector<std::pair<const char *, PropValue>>;
  void run(const char *command, const In &in = {})
  {
    const CommandDef *def = rt.ext<CommandRegistry>().find(command);
    PropertyBag bag = def->newInputs();
    for (const auto &[name, value] : in) {
      must(bag.set(name, value));
    }
    must(ex->run(*ctx, *def, std::move(bag)).status());
  }
  void undo()
  {
    must(ex->undo(*ctx));
  }
  void redo()
  {
    must(ex->redo(*ctx));
  }
  void evaluate()
  {
    must(evaluateScene(*ctx));
  }
  /** Objects in chains of four: each but every fourth the child of the one before. */
  void chainsOfFour()
  {
    for (int i = 0; i < int(objects.size()); i++) {
      if (i % 4) {
        parent(i, i - 1);
      }
    }
  }
  BlockHandle shape()
  {
    Shape *s = litestl::alloc::New<Shape>("Shape");
    for (int i = 0; i < 3; i++) {
      s->box.min[i] = -1.0;
      s->box.max[i] = 1.0;
    }
    Result<BlockHandle> h = lib->create(TypeId::of(kShapeType), "Shape", s);
    must(h.status());
    return *h;
  }
  void setData(int i, BlockHandle data)
  {
    must(lib->writeRef(objects[size_t(i)], obj(i).data.cell(), lib->get(data)->id()));
  }
  /** As a host does when it changes an object: the evaluator hears of it. */
  void notify(int i)
  {
    rt.ext<ChangeBus>().notify(OwnerKey::ofBlock(lib->get(objects[size_t(i)])->id()));
  }
};

const PropValue kStep = PropValue::ofVec3(1, 0, 0);
constexpr int64_t kAll = 4; /* modes of core.scene.select */
constexpr int64_t kNone = 5;

void cycle(Doc &d, const std::string &name, const char *command, const Doc::In &in)
{
  timed(name, [&] { d.run(command, in); });
  timed("  undo", [&] { d.undo(); });
  timed("  redo", [&] { d.redo(); });
  d.undo();
}

void members(int count)
{
  Doc d(count);
  for (int n : {100, 1000, count / 10}) {
    cycle(d, "unlink " + std::to_string(n), kUnlinkSceneCommand, {{"objects", d.ids(n)}});
  }
  cycle(d,
        "unlink " + std::to_string(count / 10) + ", every 10th",
        kUnlinkSceneCommand,
        {{"objects", d.ids(count / 10, 10)}});
  const int adds = 200;
  timed("core.object.new, " + std::to_string(adds) + " times", [&] {
    for (int i = 0; i < adds; i++) {
      d.run(kNewObjectCommand);
    }
  });
  timed("  undo of all", [&] {
    for (int i = 0; i < adds; i++) {
      d.undo();
    }
  });
  timed("  redo of all", [&] {
    for (int i = 0; i < adds; i++) {
      d.redo();
    }
  });
  timed("select all",
        [&] { d.run(kSelectSceneCommand, {{"mode", PropValue::ofEnum(kAll)}}); });
}

void history(int count)
{
  for (int n : {100, 200}) {
    Doc d(count);
    for (int i = 0; i < n; i++) {
      d.run(kNewObjectCommand);
    }
    for (int i = 0; i < n; i++) {
      d.undo();
    }
    timed("a command after undoing " + std::to_string(n) + " adds",
          [&] { d.run(kSelectSceneCommand, {{"mode", PropValue::ofEnum(kNone)}}); });
  }
}

void deleting(int count)
{
  Doc d(count);
  for (int i = 0; i < count; i++) {
    if (i % 4) {
      d.parent(i, i - 1);
    }
  }
  for (int n : {count / 100, count / 10}) {
    const std::string name = "delete " + std::to_string(n);
    cycle(d, name, kDeleteObjectCommand, {{"objects", d.ids(n)}});
    cycle(d, name + " roots of 4", kDeleteObjectCommand, {{"objects", d.ids(n, 4)}});
  }
}

/* One object deleted at a time, at several sizes: what one delete costs as the library
 * grows (the relations-index plan's S0). Each line is the mean of `kDeletes` deletes. */
void deletingOne(int)
{
  constexpr int kDeletes = 50;
  for (int n : {400, 1600, 6400}) {
    for (const bool evaluating : {false, true}) {
      Doc d(n);
      for (int i = 0; i < n; i++) {
        if (i % 4) {
          d.parent(i, i - 1);
        }
      }
      if (evaluating) {
        d.evaluate();
        d.history->setMemoryBudget(1); /* each delete then evicts the one before */
      }
      /* Every new block waits to be enumerated once, at the relations index's next
       * settle: here, not in the first delete. */
      must(d.lib->auditRelations());
      double ms = 0;
      for (int k = 0; k < kDeletes; k++) {
        const int i = n - 3 - k * (n / kDeletes); /* i % 4 == 1: it has a child */
        ms += timeOf([&] {
          d.run(kDeleteObjectCommand, {{"objects", d.ids(1, 0, i)}});
          if (evaluating) {
            d.evaluate();
          }
        });
      }
      printf("  %-52s %10.4f\n",
             (std::to_string(n) + " objects, one delete" +
              (evaluating ? ", evaluated, budget of one" : ""))
                 .c_str(),
             ms / kDeletes);
      fflush(stdout);
    }
  }
}

/* ---- evaluated: one step at a time, each followed by evaluateScene (the evaluator
 * plan's S0) ---- */

constexpr int kCounts = 11;
using Counts = std::array<double, kCounts>;
const char *const kCountNames[kCounts] = {"lookups",
                                          "memberFor",
                                          "evaluated",
                                          "visited",
                                          "boxes scanned",
                                          "objects()",
                                          "copied",
                                          "BVH builds",
                                          "partial refits",
                                          "full refits",
                                          "bounds"};

Counts countsOf(Doc &d)
{
  const Scene::Counters &s = d.sc().counters();
  const SceneBvh::Counters &b = d.sc().bvh().counters();
  return {double(s.rebuilds),
          double(s.memberForCalls),
          double(s.objectsEvaluated),
          double(s.placesVisited),
          double(s.boxesScanned),
          double(s.objectsRebuilds),
          double(s.placesCopied),
          double(b.builds),
          double(b.partialRefits),
          double(b.fullRefits),
          double(g_boundsCalls)};
}

constexpr int kSteps = 50;

/* The k-th of kSteps objects that have a parent and a child, from the end. */
int withChild(const Doc &d, int k)
{
  const int n = int(d.objects.size());
  return n - 3 - k * (n / kSteps);
}

/* kSteps steps: `before(k)` untimed, then `step(k)` and an evaluation timed. Prints the
 * mean ms, and what the counters counted per timed step. `evaluateMs`: also the
 * evaluations alone, summed. */
template <class Before, class Step>
void evaluatedSteps(Doc &d,
                    const std::string &name,
                    Before &&before,
                    Step &&step,
                    double *evaluateMs = nullptr)
{
  d.evaluate();
  must(d.lib->auditRelations()); /* settles the setup, as deletingOne */
  /* The first incremental pass after a full lookup copies every place into the back
   * store (syncBack), once: not a cost of the steps. */
  d.evaluate();
  double ms = 0;
  Counts sum = {};
  for (int k = 0; k < kSteps; k++) {
    before(k);
    const Counts from = countsOf(d);
    ms += timeOf([&] {
      step(k);
      if (evaluateMs) {
        *evaluateMs += timeOf([&] { d.evaluate(); });
      } else {
        d.evaluate();
      }
    });
    const Counts to = countsOf(d);
    for (int c = 0; c < kCounts; c++) {
      sum[size_t(c)] += to[size_t(c)] - from[size_t(c)];
    }
  }
  printf("  %-52s %10.4f\n", name.c_str(), ms / kSteps);
  std::string counts = "     ";
  for (int c = 0; c < kCounts; c++) {
    char text[64];
    snprintf(text, sizeof(text), " %s %g", kCountNames[c], sum[size_t(c)] / kSteps);
    counts += text;
  }
  printf("%s\n", counts.c_str());
  fflush(stdout);
}

void evaluated(int)
{
  const auto nothing = [](int) {};
  for (int n : {400, 1600, 6400}) {
    const std::string at = std::to_string(n) + " objects, ";
    {
      Doc d(n);
      d.chainsOfFour();
      d.history->setMemoryBudget(1); /* each delete evicts the one before */
      double runMs = 0, evaluateMs = 0;
      evaluatedSteps(
          d,
          at + "delete, budget of one",
          nothing,
          [&](int k) {
            runMs += timeOf([&] {
              d.run(kDeleteObjectCommand, {{"objects", d.ids(1, 0, withChild(d, k))}});
            });
          },
          &evaluateMs);
      printf("  %-52s %10.4f\n", "  of which the command", runMs / kSteps);
      printf("  %-52s %10.4f\n", "  of which evaluateScene", evaluateMs / kSteps);
    }
    {
      Doc d(n);
      d.chainsOfFour();
      evaluatedSteps(
          d,
          at + "undo of a delete",
          [&](int k) {
            d.run(kDeleteObjectCommand, {{"objects", d.ids(1, 0, withChild(d, k))}});
            d.evaluate();
          },
          [&](int) { d.undo(); });
    }
    {
      Doc d(n);
      d.chainsOfFour();
      const PropValue first = detail::pointerTo(*d.lib, d.objects[0]);
      evaluatedSteps(d, at + "reparent one", nothing, [&](int k) {
        d.run(kSetObjectParentCommand,
              {{"objects", d.ids(1, 0, withChild(d, k))}, {"parent", first}});
      });
    }
    {
      Doc d(n, kTrsTransform, true);
      d.chainsOfFour();
      const BlockHandle data = d.shape();
      evaluatedSteps(d, at + "set one object's data", nothing, [&](int k) {
        d.setData(withChild(d, k), data);
      });
    }
    {
      Doc d(n);
      d.chainsOfFour();
      evaluatedSteps(d, at + "selection click", nothing, [&](int k) {
        d.run(kSelectSceneCommand, {{"objects", d.ids(1, 0, withChild(d, k))}});
      });
    }
    {
      Doc d(n);
      d.chainsOfFour();
      evaluatedSteps(d, at + "add one", nothing, [&](int) { d.run(kNewObjectCommand); });
    }
    {
      Doc d(n);
      d.chainsOfFour();
      evaluatedSteps(
          d,
          at + "one object notified (incremental)",
          [&](int k) {
            d.obj(withChild(d, k)).channels.set(trs::kLocation, 1.0 + k);
            d.notify(withChild(d, k));
          },
          nothing);
    }
    /* Each chain of four shares a data block whose box is kept: n / 4 boxes. */
    for (const bool deleting : {false, true}) {
      Doc d(n, kTrsTransform, true);
      d.chainsOfFour();
      BlockHandle data;
      for (int i = 0; i < n; i++) {
        data = i % 4 ? data : d.shape();
        d.setData(i, data);
      }
      if (!deleting) {
        evaluatedSteps(
            d,
            at + "one notified, shared data",
            [&](int k) {
              d.obj(withChild(d, k)).channels.set(trs::kLocation, 1.0 + k);
              d.notify(withChild(d, k));
            },
            nothing);
        continue;
      }
      d.history->setMemoryBudget(1);
      evaluatedSteps(d, at + "delete, shared data, budget of one", nothing, [&](int k) {
        d.run(kDeleteObjectCommand, {{"objects", d.ids(1, 0, withChild(d, k))}});
      });
    }
  }
}

void transforms(int count)
{
  Doc d(count);
  d.run(kSelectSceneCommand, {{"mode", PropValue::ofEnum(kAll)}});
  d.evaluate();
  cycle(d, "applyDelta, all", kApplyObjectDeltaCommand, {{"vector", kStep}});
  const CommandDef *def = d.rt.ext<CommandRegistry>().find(kDragObjectDeltaCommand);
  timed("drag of all: begin",
        [&] { must(d.ex->beginInteractive(*d.ctx, *def, def->newInputs())); });
  TransformDelta t;
  for (int i = 1; i <= 2; i++) {
    t.vector = double3(i, 2, 3);
    timed("  update", [&] {
      must(d.ex->updateInteractive(*d.ctx, [&](Context &c, Command &cmd) {
        return cmd.as<ApplyDelta>()->update(c, t);
      }));
    });
  }
  timed("  evaluate", [&] { d.evaluate(); });
  timed("  cancel", [&] { must(d.ex->cancel(*d.ctx)); });
  StableRef ref;
  ref.owner = OwnerKey::ofBlock(d.lib->get(d.objects.back())->id());
  ref.type = StructId::of(kObjectType);
  cycle(d,
        "setParent, a tenth to one",
        kSetObjectParentCommand,
        {{"parent", PropValue::ofPointer(ref)}, {"objects", d.ids(count / 10)}});
  cycle(d,
        "setTransformType, all",
        kSetObjectTransformTypeCommand,
        {{"type", PropValue::ofString(kMatrixTransform)}});
  cycle(d,
        "setRotationMode, all",
        kSetObjectRotationModeCommand,
        {{"mode", PropValue::ofEnum(2)}});
}

void chains(int longest)
{
  for (int n = longest / 4; n <= longest; n *= 2) {
    Doc d(n);
    for (int i = 1; i < n; i++) {
      d.parent(i, i - 1);
      d.obj(i).channels.set(trs::kLocation, 1.0);
    }
    printf(" %d\n", n);
    timed("evaluate", [&] { d.evaluate(); });
    d.run(kSelectSceneCommand, {{"mode", PropValue::ofEnum(kAll)}});
    cycle(d, "applyDelta, all", kApplyObjectDeltaCommand, {{"vector", kStep}});
    cycle(d, "setParent to none, all", kSetObjectParentCommand, {});
    cycle(d,
          "setTransformType, all",
          kSetObjectTransformTypeCommand,
          {{"type", PropValue::ofString(kMatrixTransform)}});
    cycle(d, "delete every 2nd", kDeleteObjectCommand, {{"objects", d.ids(n / 2, 2)}});
    timed("computeState of each", [&] {
      for (BlockHandle h : d.objects) {
        must(computeState(*d.lib, h, 0.0).status());
      }
    });
  }
}

void types(int count)
{
  for (const char *type : {kTrsTransform, kFbxTransform, kMatrixTransform}) {
    Doc d(count, type);
    d.evaluate();
    std::vector<double> ms;
    for (int i = 0; i < 21; i++) {
      ms.push_back(timeOf([&] { d.evaluate(); }));
    }
    std::sort(ms.begin(), ms.end());
    printf(
        "  evaluate, unchanged, %-20s best %7.2f  median %7.2f\n", type, ms[0], ms[10]);
  }
}

} // namespace

int main(int argc, char **argv)
{
  int count = 100000;
  const char *only = "";
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!strcmp(argv[i], "--count")) {
      count = std::max(atoi(argv[i + 1]), 400);
    } else if (!strcmp(argv[i], "--only")) {
      only = argv[i + 1];
    }
  }
  const auto part = [&](const char *name, void (*fn)(int), int n) {
    if (!*only || !strcmp(only, name)) {
      printf("%s, %d objects\n", name, n);
      fn(n);
    }
  };
  part("members", members, count);
  part("history", history, count);
  part("delete", deleting, count);
  part("deleteone", deletingOne, 6400);
  part("evaluated", evaluated, 6400);
  part("transforms", transforms, count);
  part("chain", chains, std::min(4000, count));
  part("types", types, count);
  return 0;
}
