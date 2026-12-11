/* Custom properties (A5 plan §8): a ChangeBus flush with 50 watchers of custom properties,
 * against 50 watchers of a fixed member. Not a test: run it on an idle machine, with the
 * tool, which builds it first.
 *
 *   node tools/bench.mjs custom [-- [--reps N]]
 *
 * Each case writes one watched value outside the history and flushes, N times; it prints the
 * best and the median of one write and flush, in microseconds. */
#include "coredcc/api/change_bus.h"
#include "coredcc/api/resolve.h"
#include "coredcc/command/executor.h"
#include "coredcc/scene/builtins.h"
#include "coredcc/scene/commands.h"
#include "coredcc/scene/custom_properties.h"
#include "coredcc/scene/scene.h"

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

} // namespace

int main(int argc, char **argv)
{
  int reps = 2000;
  for (int i = 1; i + 1 < argc; i++) {
    if (strcmp(argv[i], "--reps") == 0) {
      reps = atoi(argv[i + 1]);
    }
  }
  printf("one write and flush, us: best, median of %d\n", reps);
  run(false, reps);
  run(true, reps);
  return 0;
}
