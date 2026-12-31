/* The plugin of build.test.ts, which writes other values over the two lines below:
 * 1: the first version of plug.bump, and plug.extra.
 * 2: plug.bump with other inputs, whose class has the same name and another layout; and
 * no plug.extra. 3: a setup function that fails after its first command. 4: a compile
 * error. 5: a static initializer that crashes. 6: a command class outside the plugin's
 * namespace, and a part's class inside it. 7: a static initializer that ends the process. */
#define VERSION 1
#define STEP 1

#include "coredcc/plugin/plugin.h"

#include "litestl/binding/binding.h"

#include <cstdlib>

#if __has_include("step.h")
#include "step.h"
#endif

namespace COREDCC_PLUGIN_NAMESPACE {

namespace types = litestl::binding::types;
using namespace coredcc;

struct Bump {
#if VERSION == 2
  double before[40] = {};
#else
  int64_t before = 0;
#endif

  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    const int64_t now = getValue(ctx, "tool.count")->asInt();
#if VERSION == 2
    before[39] = double(now);
    const int64_t more = 100 * ctx.inputs()->get("hundreds")->asInt();
#elif VERSION == 4
    before = nothing;
    const int64_t more = 0;
#else
    before = now;
    const int64_t more = STEP * ctx.inputs()->get("amount")->asInt();
#endif
    return setValue(ctx, "tool.count", PropValue::ofInt(now + more));
  }
  void undo(Context &ctx)
  {
#if VERSION == 2
    const int64_t was = int64_t(before[39]);
#else
    const int64_t was = before;
#endif
    if (Status s = setValue(ctx, "tool.count", PropValue::ofInt(was)); !s.ok()) {
      ctx.runtime().setStickyError(s);
    }
  }
  uint64_t byteSize() const
  {
    return sizeof(*this);
  }
  void discard()
  {
  }
  /* The same name in every version. */
  static types::Struct<Bump> *defineBindings()
  {
    auto *st = new types::Struct<Bump>("counter::Bump", sizeof(Bump));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};

#if VERSION == 5 || VERSION == 7
struct Crash {
  Crash()
  {
#if VERSION == 7
    abort();
#endif
    int *volatile nowhere = nullptr;
    *nowhere = 1;
  }
} g_crash;
#endif

Status setup(PluginSetup &p)
{
  const PropertyDef input = PropertyDef::intProp(VERSION == 2 ? "hundreds" : "amount")
                                .defaultValue(PropValue::ofInt(1));
  CDCC_TRY(p.command<Bump>(CommandDef("plug.bump").uiName("Bump").input(input)));
#if VERSION == 3
  return Status::error(StatusCode::Internal, "it stopped halfway");
#elif VERSION == 2
  return Status();
#else
  return p.command<Bump>(CommandDef("plug.extra").input(input));
#endif
}

} // namespace COREDCC_PLUGIN_NAMESPACE

#if VERSION == 6
struct Outside : COREDCC_PLUGIN_NAMESPACE::Bump {};
namespace COREDCC_PLUGIN_NAMESPACE {
struct OwnPart : PluginPart {
  static constexpr const char *kPartName = "counter.own";
};
} // namespace COREDCC_PLUGIN_NAMESPACE
coredcc::Status outside(coredcc::PluginSetup &p)
{
  p.part<COREDCC_PLUGIN_NAMESPACE::OwnPart>().status().ignore();
  return p.command<Outside>(coredcc::CommandDef("plug.outside"));
}
#endif

COREDCC_PLUGIN("counter", setup)
