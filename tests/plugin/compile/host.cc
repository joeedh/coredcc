/* A host for the plugins that build.test.ts compiles. Its image is the tests' shared
 * library.
 *
 *   test_plugin_host load <dll>...
 *       loads each in turn and prints what came of it
 *   test_plugin_host versions <v1> <v2> <half>
 *       replacing, undo and removing across versions
 */
#include "../../command/command_fixture.h"

#include "coredcc/base/kit.h"
#include "coredcc/bind/plugin_facades.h"
#include "coredcc/plugin/registry.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

test_init;

namespace sc = coredcc::script;

static std::string text(const litestl::util::string &s)
{
  return std::string(s.c_str(), size_t(s.size()));
}

struct Host : Setup {
  CommandRegistry &reg = w.rt.ext<CommandRegistry>();

  std::string load(const char *path)
  {
    const sc::StringResult r = sc::loadPlugin(ctx, path);
    return r.status.ok() ? text(r.value) : r.status.message();
  }
  bool loads(const char *path)
  {
    const sc::StringResult r = sc::loadPlugin(ctx, path);
    if (!r.status.ok()) {
      fprintf(stderr, "refused: %s\n", r.status.message());
    }
    return r.status.ok();
  }
  bool bump(const char *input, int64_t n)
  {
    const CommandDef *def = reg.find("plug.bump");
    PropertyBag in = def->newInputs();
    return in.set(input, PropValue::ofInt(n)).ok() &&
           ex.run(ctx, *def, std::move(in)).status().ok();
  }
};

/* A line for each: the plugin or the error, and whether its file is in the process. */
static void load(const std::vector<std::string> &paths)
{
  Host s;
  for (const std::string &path : paths) {
    const std::string got = s.load(path.c_str());
    const std::string name = path.substr(path.find_last_of("/\\") + 1);
    printf("%s | %s\n", got.c_str(), GetModuleHandleA(name.c_str()) ? "in" : "out");
    fflush(stdout); /* the next one may crash */
  }
}

static void versions(const char *v1, const char *v2, const char *half)
{
  Host s;
  const int64_t start = s.w.tool.count;
  test_assert(!s.loads(half) && !s.reg.find("plug.bump"));
  test_assert(!s.w.rt.kits().find("plugin.counter"));
  test_assert(s.loads(v1) && s.reg.find("plug.extra"));
  test_assert(s.bump("amount", 3) && s.w.tool.count == start + 3);

  test_assert(!s.loads(half) && s.reg.find("plug.extra"));
  test_assert(s.bump("amount", 1) && s.w.tool.count == start + 4);

  test_assert(s.loads(v2) && !s.reg.find("plug.extra"));
  test_assert(s.bump("hundreds", 2) && s.w.tool.count == start + 204);
  for (const int64_t left : {4, 3, 0}) {
    test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == start + left);
  }
  for (const int64_t now : {3, 4, 204}) {
    test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.count == start + now);
  }

  /* Back to the first version, whose image is still there, and no step in the way. */
  test_assert(s.loads(v1) && s.bump("amount", 1) && s.w.tool.count == start + 205);
  const std::string list = text(sc::pluginList(s.ctx).value);
  test_assert(list.find("\"supported\":true") != std::string::npos);
  test_assert(list.find("\"loads\":3") != std::string::npos);
  test_assert(sc::removePlugin(s.ctx, "counter").ok() && !s.reg.find("plug.bump"));
  test_assert(sc::removePlugin(s.ctx, "counter").code() == StatusCode::NotFound);
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.undo(s.ctx).ok());
  test_assert(s.w.tool.count == start + 4);
  test_assert(s.loads(v2) && s.bump("hundreds", 1) && s.w.tool.count == start + 104);
  test_assert(!s.w.rt.hasStickyError() && s.w.rt.validateAll().ok());

  /* A version that is in the process already, as an unchanged plugin is after a restart
   * of the script: the time without reading the file from the disk. */
  LARGE_INTEGER from, to, second;
  QueryPerformanceFrequency(&second);
  QueryPerformanceCounter(&from);
  test_assert(s.loads(v1));
  QueryPerformanceCounter(&to);
  printf("again: %.2f ms\n",
         1000.0 * double(to.QuadPart - from.QuadPart) / double(second.QuadPart));
}

int wmain(int argc, wchar_t **argv)
{
  std::vector<std::string> args;
  for (int i = 1; i < argc; i++) {
    char utf8[2048] = {};
    WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, utf8, sizeof(utf8), nullptr, nullptr);
    args.push_back(utf8);
  }
  if (args.size() > 1 && args[0] == "load") {
    load({args.begin() + 1, args.end()});
  } else if (args.size() == 4 && args[0] == "versions") {
    versions(args[1].c_str(), args[2].c_str(), args[3].c_str());
  } else {
    fprintf(stderr, "test_plugin_host load|versions <dll>...\n");
    return 2;
  }
  return test_end();
}
