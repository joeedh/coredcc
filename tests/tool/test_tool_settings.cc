/* ToolSettingsStore by path: toolSettings["<tool>"].<setting>, coercion, NoUndo, and the
 * layout check against a tool's settings. */
#include "../command/command_fixture.h"

#include "coredcc/tool/settings.h"
#include "coredcc/tool/tool.h"

#include <cstring>
#include <string>

test_init;

namespace {

struct NopTool {
  Status activate(Context &, ToolManager &)
  {
    return Status();
  }
  EventResult onEvent(Context &, ToolManager &, const ViewMath &, const InputEvent &)
  {
    return EventResult::Unhandled;
  }
  static lbt::Struct<NopTool> *defineBindings()
  {
    auto *st = new lbt::Struct<NopTool>("test::NopTool", sizeof(NopTool));
    BIND_STRUCT_METHOD(st, activate, MARGS("ctx", "tm"));
    BIND_STRUCT_METHOD(st, onEvent, MARGS("ctx", "tm", "view", "e"));
    return st;
  }
};

} // namespace

static void test_paths()
{
  Setup s;
  Runtime &rt = s.w.rt;
  Result<const ToolDef *> tool = addNativeTool<NopTool>(
      rt,
      ToolDef("test.tool.nop")
          .setting(PropertyDef::floatProp("radius")
                       .defaultValue(PropValue::ofFloat(1))
                       .range(0.0, 10.0))
          .setting(PropertyDef::enumProp("mode").item("MOVE", 0).item("TURN", 1))
          .layout("<layout><prop path='radius'/><prop path='mode'/></layout>"));
  test_assert(tool.ok());
  struct Prefs {
    int unused = 0;
  } prefs;
  ApiStruct root("Prefs");
  rt.ext<ToolSettingsStore>().addCollectionTo(root);
  test_assert(rt.ext<ApiRegistry>().add(std::move(root)).ok());
  test_assert(rt.ext<ApiRegistry>()
                  .addRuntimeOwner("prefs",
                                   StructId::of("Prefs"),
                                   [&prefs]() { return (void *)&prefs; })
                  .ok());
  Context pc(&rt, &s.w.lib, rt.ext<ApiRegistry>().runtimeOwner("prefs"));
  pc.setExecutor(&s.ex);

  const char *radius = "toolSettings[\"test.tool.nop\"].radius";
  test_assert(*getValue(pc, radius) == PropValue::ofFloat(1));
  test_assert(setValue(pc, radius, PropValue::ofFloat(4)).ok());
  test_assert(rt.ext<ToolSettingsStore>().get(**tool, "radius")->asFloat() == 4.0);
  /* Coerced: clamped to the range. */
  test_assert(setValue(pc, radius, PropValue::ofFloat(50)).ok());
  test_assert(getValue(pc, radius)->asFloat() == 10.0);
  test_assert(
      setValue(pc, "toolSettings[\"test.tool.nop\"].mode", PropValue::ofEnum(1)).ok());
  /* NoUndo: an undoable write writes directly. */
  test_assert(setValueUndo(pc, radius, PropValue::ofFloat(2)).ok() &&
              s.history.size() == 0);
  test_assert(getValue(pc, radius)->asFloat() == 2.0);
  /* Unknown tools and settings. */
  test_assert(!getValue(pc, "toolSettings[\"test.tool.nope\"].radius").ok());
  test_assert(!getValue(pc, "toolSettings[\"test.tool.nop\"].nope").ok());
  test_assert(*getValue(pc, "toolSettings.length") == PropValue::ofInt(1));
}

static void test_layouts()
{
  Setup s;
  Runtime &rt = s.w.rt;
  auto add = [&](const char *id, const char *layout) {
    return addNativeTool<NopTool>(
               rt, ToolDef(id).setting(PropertyDef::intProp("count")).layout(layout))
        .status();
  };
  test_assert(add("test.tool.a", "<layout><prop path='count'/></layout>").ok());
  Status missing = add("test.tool.b", "<layout><prop path='cuont'/></layout>");
  test_assert(missing.code() == StatusCode::InvalidArgument);
  test_assert(std::string(missing.message()).find("cuont") != std::string::npos);
  test_assert(add("test.tool.c", "<layout><prop").code() == StatusCode::InvalidArgument);
  test_assert(!rt.ext<ToolRegistry>().find("test.tool.b"));
  /* Pointer settings are refused: they aren't kept. */
  test_assert(addNativeTool<NopTool>(
                  rt,
                  ToolDef("test.tool.d")
                      .setting(PropertyDef::pointerProp("obj", StructId::of("Object"))))
                  .status()
                  .code() == StatusCode::InvalidArgument);
  /* So is a fromContext setting: only a command input takes one (script-inputs §4.2). */
  Status context =
      addNativeTool<NopTool>(
          rt,
          ToolDef("test.tool.f")
              .setting(PropertyDef::floatProp("r").fromContext("scene.frame")))
          .status();
  test_assert(context.code() == StatusCode::InvalidArgument &&
              strstr(context.message(), "only a command input takes fromContext"));
  /* So are list, struct and bytes settings, by name. */
  const PropertyDef kinds[3] = {
      PropertyDef::listProp("faces", PropertyDef::intProp("f")),
      PropertyDef::structProp("stop", {}),
      PropertyDef::bytesProp("key"),
  };
  for (const PropertyDef &kind : kinds) {
    Status refused =
        addNativeTool<NopTool>(rt, ToolDef("test.tool.e").setting(kind)).status();
    test_assert(refused.code() == StatusCode::InvalidArgument);
    test_assert(std::string(refused.message()).find(propKindName(kind.kind())) !=
                std::string::npos);
  }
}

/* An old tool id is taken for the current one by find, and so by the settings' lines and
 * paths; what is saved again has the current id. */
static void test_aliases()
{
  Setup s;
  Runtime &rt = s.w.rt;
  ToolRegistry &tools = rt.ext<ToolRegistry>();
  Result<const ToolDef *> tool = addNativeTool<NopTool>(
      rt, ToolDef("test.tool.nop").setting(PropertyDef::floatProp("radius")));
  test_assert(tool.ok() && tools.addAlias("test.tool.old", "test.tool.nop").ok());
  test_assert(tools.find("test.tool.old") == *tool);
  ToolSettingsStore &st = rt.ext<ToolSettingsStore>();
  test_assert(st.load("test.tool.old(radius=3)\n").ok());
  test_assert(st.get(**tool, "radius")->asFloat() == 3.0);
  test_assert(st.serialize() == "test.tool.nop(radius=3)\n");
  test_assert(tools.addAlias("test.tool.nop", "test.tool.x").code() ==
              StatusCode::AlreadyExists);
  test_assert(tools.addAlias("test.tool.older", "test.tool.old").code() ==
              StatusCode::AlreadyExists);
  test_assert(tools.checkDef(ToolDef("test.tool.old")).code() ==
              StatusCode::AlreadyExists);
}

int main()
{
  test_paths();
  test_aliases();
  test_layouts();
  return test_end();
}
