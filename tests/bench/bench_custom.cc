/* Custom properties (A5 plan §8): a ChangeBus flush with 50 watchers of custom properties,
 * against 50 watchers of a fixed member. Not a test: run it on an idle machine, with the
 * tool, which builds it first.
 *
 *   node tools/bench.mjs custom [-- [--reps N] [--objects N] [--edits N] [--only watchers|files|edits|pointers]]
 *
 * Each case writes one watched value outside the history and flushes, N times; it prints the
 * best and the median of one write and flush, in microseconds.
 *
 * Files (stage U2): `--objects` objects (100,000) with the same five definitions, once with
 * one default for all and once with a default of each object's own: the file's bytes and its
 * schemas, the save, the load and the time the load spent finding the sets, and the litestl
 * heap the properties take before the save and after the load. Edits: `--edits` (10,000)
 * definition edits by the three commands on ten objects, the history cleared, then the sets
 * alive and the payload schemas alive.
 *
 * Pointers (stage U3): the litestl heap of an attachment with one pointer set, and with a
 * list of 8 set, over 10,000 objects; a write of a custom pointer against a write of
 * `parent`, a fixed Pointer member; a resolve of `custom["p"].value.transform.location`
 * against `parent.transform.location`. */
#include "coredcc/api/change_bus.h"
#include "coredcc/api/resolve.h"
#include "coredcc/command/executor.h"
#include "coredcc/scene/builtins.h"
#include "coredcc/scene/commands.h"
#include "coredcc/scene/custom/internal.h"
#include "coredcc/scene/custom_properties.h"
#include "coredcc/scene/scene.h"
#include "coredcc/command/history.h"
#include "coredcc/lib/io/format.h"
#include "coredcc/lib/io/library_io.h"
#include "coredcc/lib/io/load.h"
#include "coredcc/lib/io/pack.h"
#include "coredcc/scene/object.h"

#include "litestl/util/alloc.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace coredcc;

namespace {

constexpr int kWatchers = 50;

void must(const Status &s)
{
  if (!s.ok()) {
    fprintf(stderr, "failed: %s\n", s.message());
    exit(1);
  }
}

struct Doc {
  Runtime rt;
  std::unique_ptr<Library> lib;
  std::unique_ptr<Context> ctx;
  std::vector<ScopedConnection> watchers;
  int heard = 0;

  Doc()
  {
    must(registerSceneCommands(rt));
    lib = std::make_unique<Library>(&rt);
    lib->setQuarantine(false);
    Result<BlockHandle> s = newScene(*lib, "Scene");
    must(s.status());
    /* Paths start at the scene. */
    Context bare(&rt, lib.get(), PointerRef());
    ctx = std::make_unique<Context>(&rt, lib.get(), detail::blockRoot(bare, *s));
    ctx->setScene(*s);
    for (int i = 0; i < kWatchers; i++) {
      Result<BlockHandle> h = newObject(*lib, ("o" + std::to_string(i)).c_str(), kTrsTransform);
      must(h.status());
      must(Scene::of(*lib, *s)->add(*lib, *s, *h));
      for (const char *name : {"a", "b", "c", "d", "e"}) {
        must(CustomProperties::add(*lib, *h, PropertyDef::floatProp(name)));
      }
    }
  }
  /* The path of object i's watched value. */
  static std::string pathOf(bool custom, int i)
  {
    const std::string object = "objects[\"o" + std::to_string(i) + "\"].";
    return object + (custom ? "custom[\"c\"].value" : "transform.location");
  }
  void watchAll(bool custom)
  {
    for (int i = 0; i < kWatchers; i++) {
      Result<ScopedConnection> c = rt.ext<ChangeBus>().watch(
          *ctx, pathOf(custom, i), [this](const PropValue &, const Status &) { heard++; });
      must(c.status());
      watchers.push_back(std::move(c).value());
    }
    rt.ext<ChangeBus>().flush();
  }
};

void run(bool custom, int reps)
{
  Doc d;
  d.watchAll(custom);
  ChangeBus &bus = d.rt.ext<ChangeBus>();
  std::vector<double> us;
  for (int r = 0; r < reps; r++) {
    const std::string path = Doc::pathOf(custom, r % kWatchers);
    const double v = double(r + 1);
    const PropValue value = custom ? PropValue::ofFloat(v) : PropValue::ofVec3(v, 0, 0);
    const auto from = std::chrono::steady_clock::now();
    must(setValue(*d.ctx, path, value));
    bus.flush();
    us.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() -
                                                           from)
                     .count());
  }
  if (d.heard != reps) {
    fprintf(stderr, "heard %d of %d writes\n", d.heard, reps);
    exit(1);
  }
  std::sort(us.begin(), us.end());
  printf("  %-52s %8.2f %8.2f\n",
         custom ? "50 watchers of custom properties" : "50 watchers of transform.location",
         us[0],
         us[us.size() / 2]);
  fflush(stdout);
}

double msSince(std::chrono::steady_clock::time_point from)
{
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from)
      .count();
}

/* A scene of `n` objects, each with five definitions when `custom`; `ownDefault`: the first
 * one's default is the object's own. */
struct FileDoc {
  Runtime rt;
  std::unique_ptr<Library> lib;
  BlockHandle scene;

  FileDoc(int n, bool custom, bool ownDefault, size_t *propsHeap)
  {
    must(registerSceneTypes(rt));
    lib = std::make_unique<Library>(&rt);
    lib->setQuarantine(false);
    Result<BlockHandle> s = newScene(*lib, "Scene");
    must(s.status());
    scene = *s;
    std::vector<BlockHandle> objects;
    for (int i = 0; i < n; i++) {
      Result<BlockHandle> h = newObject(*lib, ("o" + std::to_string(i)).c_str(), kTrsTransform);
      must(h.status());
      must(Scene::of(*lib, scene)->add(*lib, scene, *h));
      objects.push_back(*h);
    }
    const size_t before = litestl::alloc::getMemorySize();
    for (int i = 0; custom && i < n; i++) {
      const BlockHandle h = objects[size_t(i)];
      const double first = ownDefault ? double(i) : 1.0;
      must(CustomProperties::add(
          *lib, h, PropertyDef::floatProp("weight").defaultValue(PropValue::ofFloat(first))));
      must(CustomProperties::add(*lib, h, PropertyDef::intProp("count").range(0, 1000)));
      must(CustomProperties::add(*lib, h, PropertyDef::stringProp("note")));
      must(CustomProperties::add(*lib, h, PropertyDef::vecProp("tint", 3).subtype(PropSubtype::Color)));
      must(CustomProperties::add(*lib, h, PropertyDef::boolProp("flag")));
      custom::Data *d = custom::dataOf(*lib, h);
      d->find("count")->value = PropValue::ofInt(i % 1000);
      d->find("flag")->value = PropValue::ofBool(i % 2 == 0);
    }
    if (propsHeap) {
      *propsHeap = litestl::alloc::getMemorySize() - before;
    }
  }
};

/* SCHM's schema count, from the file's chunk table. */
int schemasIn(const litestl::util::Vector<uint8_t> &file)
{
  BytesReader in(std::span<const uint8_t>(file.data(), size_t(file.size()))
                     .subspan(sizeof(detail::libio::kMagic) + 16));
  const uint32_t n = in.u32();
  for (uint32_t i = 0; i < n && in.ok(); i++) {
    const uint32_t tag = in.u32(), flags = in.u32();
    const uint64_t raw = in.u64(), stored = in.u64();
    const std::span<const uint8_t> b = in.raw(size_t(stored));
    if (tag == detail::libio::kTagSchemas) {
      detail::libio::Budget budget{uint64_t(1) << 32};
      litestl::util::Vector<uint8_t> out;
      must(detail::libio::unpack(b, (flags & detail::libio::kChunkLz4) != 0, raw, budget, out));
      return int(BytesReader(std::span<const uint8_t>(out.data(), size_t(out.size()))).u32());
    }
  }
  return 0;
}

void files(int n, bool ownDefault)
{
  printf("\n%d objects with 5 definitions, %s\n", n,
         ownDefault ? "a default of each object's own" : "one default for all");
  size_t propsHeap = 0;
  FileDoc with(n, true, ownDefault, &propsHeap);
  FileDoc without(n, false, false, nullptr);
  SaveReport report;
  auto from = std::chrono::steady_clock::now();
  Result<litestl::util::Vector<uint8_t>> file = saveLibrary(*with.lib, &report);
  const double saveMs = msSince(from);
  must(file.status());
  Result<litestl::util::Vector<uint8_t>> plain = saveLibrary(*without.lib);
  must(plain.status());
  printf("  file: %lld bytes, %lld without custom properties (%.1f a object more); %d schemas\n",
         (long long)file->size(), (long long)plain->size(),
         double(file->size() - plain->size()) / n, schemasIn(*file));
  printf("  heap the properties took as made: %.1f bytes a object (the shared sets' std heap "
         "aside)\n", double(propsHeap) / n);
  printf("  save: %.0f ms\n", saveMs);
  LoadOptions options;
  options.limits.maxBytes = std::max<uint64_t>(options.limits.maxBytes, report.loadBytes * 4);
  for (int round = 0; round < 3; round++) {
    FileDoc fresh(0, false, false, nullptr); /* a Runtime that hasn't seen the sets */
    Library loaded(&fresh.rt), bare(&fresh.rt);
    size_t heap = litestl::alloc::getMemorySize();
    from = std::chrono::steady_clock::now();
    must(detail::loadLibrary(loaded, {file->data(), size_t(file->size())}, options).status());
    const double loadMs = msSince(from);
    heap = litestl::alloc::getMemorySize() - heap;
    /* The time to find the sets, timed in another Runtime's load: the plain one pays no
     * clock per payload. */
    custom::DefSets::Stats stats;
    {
      FileDoc counted(0, false, false, nullptr);
      counted.rt.ext<custom::DefSets>().countInto(&stats);
      Library again(&counted.rt);
      must(detail::loadLibrary(again, {file->data(), size_t(file->size())}, options).status());
      counted.rt.ext<custom::DefSets>().countInto(nullptr);
    }
    size_t bareHeap = litestl::alloc::getMemorySize();
    from = std::chrono::steady_clock::now();
    must(detail::loadLibrary(bare, {plain->data(), size_t(plain->size())}, options).status());
    const double bareMs = msSince(from);
    bareHeap = litestl::alloc::getMemorySize() - bareHeap;
    printf("  load %d: %.0f ms (%.0f without custom properties); finding the sets %.1f ms over "
           "%llu lookups, %llu read from a schema; heap %.1f bytes a object more\n",
           round + 1, loadMs, bareMs, double(stats.nanos) / 1e6,
           (unsigned long long)stats.lookups, (unsigned long long)stats.misses,
           (double(heap) - double(bareHeap)) / n);
  }
}

/* `edits` changes of definitions on ten objects, through the commands and the history. */
void edits(int count)
{
  printf("\n%d edits of definitions, then the history cleared\n", count);
  Runtime rt;
  must(registerSceneCommands(rt));
  Library lib(&rt);
  lib.setQuarantine(false);
  Result<BlockHandle> s = newScene(lib, "Scene");
  must(s.status());
  LinearHistory history;
  CommandExecutor ex(&rt, &history);
  Context bare(&rt, &lib, PointerRef());
  Context ctx(&rt, &lib, detail::blockRoot(bare, *s));
  ctx.setScene(*s);
  ctx.setExecutor(&ex);
  std::vector<BlockHandle> objects;
  for (int i = 0; i < 10; i++) {
    Result<BlockHandle> h = newObject(lib, ("o" + std::to_string(i)).c_str(), kTrsTransform);
    must(h.status());
    objects.push_back(*h);
  }
  const auto run = [&](const char *command, const char *block, std::initializer_list<std::pair<const char *, const char *>> more) {
    const CommandDef *def = rt.ext<CommandRegistry>().find(command);
    PropertyBag in = def->newInputs();
    must(in.set("block", detail::pointerTo(lib, objects[size_t(block[0] - '0')])));
    for (const auto &[k, v] : more) {
      must(in.set(k, PropValue::ofString(v)));
    }
    must(ex.run(ctx, *def, std::move(in)).status());
  };
  std::vector<std::weak_ptr<const PayloadSchema>> seen;
  for (int i = 0; i < count; i++) {
    const std::string block = std::to_string(i % 10);
    const std::string name = "p" + std::to_string((i / 10) % 6);
    const BlockHandle h = objects[size_t(i % 10)];
    if (!CustomProperties::find(lib, h, name)) {
      run(kAddCustomPropertyCommand, block.c_str(),
          {{"name", name.c_str()}, {"kind", (i / 60) % 2 ? "FLOAT" : "INT"}});
    } else if ((i / 10) % 4 == 0) {
      run(kRenameCustomPropertyCommand, block.c_str(), {{"name", name.c_str()}, {"to", "q"}});
      run(kRemoveCustomPropertyCommand, block.c_str(), {{"name", "q"}});
    } else {
      run(kRemoveCustomPropertyCommand, block.c_str(), {{"name", name.c_str()}});
    }
    if (lib.hasAttachment(h, custom::attachmentType())) {
      Result<BlockPayload> p = writeAttachmentPayload(lib, h, custom::attachmentType());
      must(p.status());
      seen.push_back(p->schema);
    }
  }
  const int setsBefore = CustomProperties::liveDefinitionSetCount(rt);
  history.clear();
  std::vector<const PayloadSchema *> alive;
  for (const std::weak_ptr<const PayloadSchema> &w : seen) {
    if (const std::shared_ptr<const PayloadSchema> p = w.lock()) {
      if (std::find(alive.begin(), alive.end(), p.get()) == alive.end()) {
        alive.push_back(p.get());
      }
    }
  }
  std::vector<custom::DefSetPtr> inUse;
  for (const BlockHandle h : objects) {
    const custom::DefSetPtr set = custom::setOf(lib, h);
    if (set && std::find(inUse.begin(), inUse.end(), set) == inUse.end()) {
      inUse.push_back(set);
    }
  }
  printf("  sets alive: %d with the history, %d after clearing it; %d in use\n", setsBefore,
         CustomProperties::liveDefinitionSetCount(rt), int(inUse.size()));
  printf("  payload schemas alive after clearing it: %d (of %d payloads written); the pointer-type "
         "schema is one per Runtime\n", int(alive.size()), int(seen.size()));
  ctx.setExecutor(nullptr);
}

/* The heap one attachment takes, over `n` objects, with what `fill` adds. */
template <typename Fill> double heapPerObject(int n, Fill fill, double *byteSize)
{
  Runtime rt;
  must(registerSceneTypes(rt));
  Library lib(&rt);
  lib.setQuarantine(false);
  Result<BlockHandle> s = newScene(lib, "Scene");
  must(s.status());
  Context bare(&rt, &lib, PointerRef());
  Context ctx(&rt, &lib, detail::blockRoot(bare, *s));
  std::vector<BlockHandle> objects;
  for (int i = 0; i < n; i++) {
    Result<BlockHandle> h = newObject(lib, ("o" + std::to_string(i)).c_str(), kTrsTransform);
    must(h.status());
    must(Scene::of(lib, *s)->add(lib, *s, *h));
    objects.push_back(*h);
  }
  const size_t before = litestl::alloc::getMemorySize();
  for (int i = 0; i < n; i++) {
    fill(lib, ctx, objects, i);
  }
  const double heap = double(litestl::alloc::getMemorySize() - before) / n;
  *byteSize = double(CustomProperties::byteSize(lib, objects[0]));
  return heap;
}

double medianUs(std::vector<double> &us)
{
  std::sort(us.begin(), us.end());
  return us[us.size() / 2];
}

void pointers(int reps)
{
  const StructId object = StructId::of("coredcc.Object");
  const auto at = [](int i) { return "objects[\"o" + std::to_string(i) + "\"]"; };
  printf("\npointers: the litestl heap of an attachment, over 10,000 objects, and its byteSize\n");
  double sizes[4] = {};
  const double one = heapPerObject(10000, [&](Library &lib, Context &ctx, auto &objects, int i) {
    const BlockHandle h = objects[size_t(i)];
    must(CustomProperties::add(lib, h, PropertyDef::pointerProp("p", object).access(PropAccess::Optional)));
    must(setValue(ctx, at(i) + ".custom[\"p\"].value", detail::pointerTo(lib, objects[size_t((i + 1) % 10000)])));
  }, &sizes[0]);
  const double eight = heapPerObject(10000, [&](Library &lib, Context &ctx, auto &objects, int i) {
    const BlockHandle h = objects[size_t(i)];
    must(CustomProperties::add(lib, h, PropertyDef::listProp("ps", PropertyDef::pointerProp("item", object)
                                                                     .access(PropAccess::Optional))));
    litestl::util::Vector<PropValue> items;
    for (int k = 0; k < 8; k++) {
      items.append(detail::pointerTo(lib, objects[size_t((i + k + 1) % 10000)]));
    }
    must(setValue(ctx, at(i) + ".custom[\"ps\"].value", PropValue::ofList(std::move(items))));
  }, &sizes[1]);
  const double scalar = heapPerObject(10000, [&](Library &lib, Context &ctx, auto &objects, int i) {
    must(CustomProperties::add(lib, objects[size_t(i)], PropertyDef::floatProp("f")));
    must(setValue(ctx, at(i) + ".custom[\"f\"].value", PropValue::ofFloat(1)));
  }, &sizes[2]);
  const double floats = heapPerObject(10000, [&](Library &lib, Context &ctx, auto &objects, int i) {
    must(CustomProperties::add(lib, objects[size_t(i)], PropertyDef::listProp("fs", PropertyDef::floatProp("item"))));
    litestl::util::Vector<PropValue> items;
    for (int k = 0; k < 8; k++) {
      items.append(PropValue::ofFloat(k));
    }
    must(setValue(ctx, at(i) + ".custom[\"fs\"].value", PropValue::ofList(std::move(items))));
  }, &sizes[3]);
  printf("  one pointer: %.1f bytes a object (byteSize %.0f); a list of 8: %.1f (%.0f); for scale, "
         "one Float %.1f (%.0f) and a list of 8 Floats %.1f (%.0f)\n",
         one, sizes[0], eight, sizes[1], scalar, sizes[2], floats, sizes[3]);

  /* Writes and resolves on the 50 objects of Doc, which aren't watched. */
  Doc d;
  const auto handle = [&](int i) {
    Result<PropValue> v = getValue(*d.ctx, at(i));
    must(v.status());
    return d.lib->find(v->tryPointer()->owner.block);
  };
  const BlockHandle o0 = handle(0);
  must(CustomProperties::add(*d.lib, o0, PropertyDef::pointerProp("p", object).access(PropAccess::Optional)));
  const PropValue targets[] = {detail::pointerTo(*d.lib, handle(1)), detail::pointerTo(*d.lib, handle(2))};
  const std::string custom = at(0) + ".custom[\"p\"].value", fixed = at(0) + ".parent";
  std::vector<double> c, f;
  for (int r = 0; r < reps; r++) {
    for (int k = 0; k < 2; k++) {
      const auto from = std::chrono::steady_clock::now();
      must(setValue(*d.ctx, k ? fixed : custom, targets[r % 2]));
      (k ? f : c).push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - from).count());
    }
  }
  printf("\none write, us, median of %d: custom pointer %.2f, `parent` %.2f\n", reps, medianUs(c), medianUs(f));
  c.clear();
  f.clear();
  const std::string customPath = custom + ".transform.location", fixedPath = fixed + ".transform.location";
  for (int r = 0; r < reps; r++) {
    for (int k = 0; k < 2; k++) {
      const auto from = std::chrono::steady_clock::now();
      must(resolve(*d.ctx, k ? fixedPath : customPath).status());
      (k ? f : c).push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - from).count());
    }
  }
  printf("one resolve, us, median of %d: %s %.2f, %s %.2f\n", reps, "custom[\"p\"].value.transform.location",
         medianUs(c), "parent.transform.location", medianUs(f));
  /* One item and the length of a list of 100,000 pointers. */
  must(CustomProperties::add(*d.lib, o0, PropertyDef::listProp("xs", PropertyDef::pointerProp("item", object)
                                                                  .access(PropAccess::Optional))));
  litestl::util::Vector<PropValue> items;
  for (int i = 0; i < 100000; i++) {
    items.append(targets[i % 2]);
  }
  must(setValue(*d.ctx, at(0) + ".custom[\"xs\"].value", PropValue::ofList(std::move(items))));
  c.clear();
  f.clear();
  const std::string item = at(0) + ".custom[\"xs\"].value[0]", length = at(0) + ".custom[\"xs\"].value.length";
  for (int r = 0; r < std::min(reps, 200); r++) {
    for (int k = 0; k < 2; k++) {
      const auto from = std::chrono::steady_clock::now();
      must(getValue(*d.ctx, k ? length : item).status());
      (k ? f : c).push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - from).count());
    }
  }
  printf("a list of 100,000 pointers, us, median of %d: xs[0] %.2f, xs.length %.2f\n",
         std::min(reps, 200), medianUs(c), medianUs(f));
}

} // namespace

int main(int argc, char **argv)
{
  int reps = 2000, objects = 100000, editCount = 10000;
  const char *only = "";
  for (int i = 1; i + 1 < argc; i++) {
    if (strcmp(argv[i], "--reps") == 0) {
      reps = atoi(argv[i + 1]);
    } else if (strcmp(argv[i], "--objects") == 0) {
      objects = atoi(argv[i + 1]);
    } else if (strcmp(argv[i], "--edits") == 0) {
      editCount = atoi(argv[i + 1]);
    } else if (strcmp(argv[i], "--only") == 0) {
      only = argv[i + 1];
    }
  }
  if (!*only || strcmp(only, "watchers") == 0) {
    printf("one write and flush, us: best, median of %d\n", reps);
    run(false, reps);
    run(true, reps);
  }
  if (!*only || strcmp(only, "files") == 0) {
    files(objects, false);
    files(objects, true);
  }
  if (!*only || strcmp(only, "edits") == 0) {
    edits(editCount);
  }
  if (!*only || strcmp(only, "pointers") == 0) {
    pointers(reps);
  }
  return 0;
}
