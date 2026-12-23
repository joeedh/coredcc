/* Kits against everything coredcc registers: with strict mode on nothing of coredcc's is
 * refused, at start or at first use; all of it is `core`'s; and what coredcc derives from
 * a kit's entry is that kit's. A registration added to coredcc without a kit scope fails
 * here. */
#include "coredcc/api/format.h"
#include "coredcc/api/resolve.h"
#include "coredcc/base/kit.h"
#include "coredcc/bind/catalog.h"
#include "coredcc/bind/document.h"
#include "coredcc/bind/facades.h"
#include "coredcc/bind/kit_facades.h"
#include "coredcc/bind/scene_facades.h"
#include "coredcc/command/block_commands.h"
#include "coredcc/command/command.h"
#include "coredcc/command/record.h"
#include "coredcc/command/set_property.h"
#include "coredcc/drive/drive.h"
#include "coredcc/drive/driver_list.h"
#include "coredcc/drive/node_types.h"
#include "coredcc/graph/commands.h"
#include "coredcc/graph/ops.h"
#include "coredcc/graph/provider.h"
#include "coredcc/lib/library.h"
#include "coredcc/scene/builtins.h"
#include "coredcc/scene/commands.h"
#include "coredcc/scene/object.h"
#include "coredcc/scene/transform_registry.h"
#include "coredcc/tool/builtins.h"
#include "coredcc/tool/elements.h"
#include "coredcc/tool/stroke.h"
#include "coredcc/tool/tool.h"

#include "litestl/tests/test_util.h"

#include <cstring>
#include <string>
#include <vector>

test_init;

using namespace coredcc;
namespace sc = coredcc::script;
namespace lbt = litestl::binding::types;

namespace {

void must(const Status &s)
{
  if (!s.ok()) {
    fprintf(stderr, "failed: %s\n", s.message());
  }
  test_assert(s.ok());
}

struct Nothing {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &)
  {
    return Status();
  }
  void undo(Context &)
  {
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  static lbt::Struct<Nothing> *defineBindings()
  {
    auto *st = new lbt::Struct<Nothing>("test::Nothing", sizeof(Nothing));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};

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

/* A transform model that leaves its parent's state alone. */
struct SameModel {
  TransformState evaluate(const EvalContext &, const TransformState &p) const
  {
    return p;
  }
  Status setWorld(const EvalContext &,
                  const mat4d &,
                  const TransformState &,
                  SetWorldMode,
                  ChannelBlock &) const
  {
    return Status::error(StatusCode::Unsupported, "SameModel");
  }
  static lbt::Struct<SameModel> *defineBindings()
  {
    auto *st = new lbt::Struct<SameModel>("test::SameModel", sizeof(SameModel));
    BIND_STRUCT_METHOD(st, evaluate, MARGS("ctx", "parent"));
    BIND_STRUCT_METHOD(st, setWorld, MARGS("current", "target", "parent", "mode", "out"));
    return st;
  }
};

Status addCommand(Runtime &rt, const char *id)
{
  CommandDef def(id);
  def.input(PropertyDef::intProp("amount"));
  return addNativeCommand<Nothing>(rt, std::move(def)).status();
}

Status addTool(Runtime &rt, const char *id)
{
  ToolDef def(id);
  def.setting(PropertyDef::floatProp("radius").defaultValue(PropValue::ofFloat(1)));
  return addNativeTool<NopTool>(rt, std::move(def)).status();
}

Status addTransformType(Runtime &rt, const char *name)
{
  const std::string impl = std::string(name) + "#impl";
  CDCC_TRY((registerImpl<TransformModel, SameModel>(rt, impl)));
  Result<Owned<TransformModel>> model =
      own<TransformModel>(rt, impl, litestl::alloc::New<SameModel>("SameModel"));
  CDCC_TRY(model.status());
  TransformTypeInfo info;
  info.name = name;
  info.channels.append(PropertyDef::floatProp("amount"));
  return rt.ext<TransformRegistry>()
      .add(std::move(info), std::move(model).value())
      .status();
}

std::string ownedBy(const KitRegistry &kits, const Kit *kit)
{
  std::string all;
  kits.forEachOwned(*kit, [&all](std::string_view registry, std::string_view name) {
    all += std::string(registry) + "/" + std::string(name) + "\n";
  });
  return all;
}

void printUnowned(const KitRegistry &kits)
{
  kits.forEachUnowned([](std::string_view registry, std::string_view name) {
    fprintf(stderr,
            "unowned: %.*s / %.*s\n",
            int(registry.size()),
            registry.data(),
            int(name.size()),
            name.data());
  });
}

/* Everything coredcc registers at start, in a strict Runtime. */
void test_strict_start()
{
  Runtime rt;
  KitRegistry &kits = rt.kits();
  kits.setStrict();
  using Fn = Status (*)(Runtime &);
  const Fn all[] = {
      registerUnitSettings,
      registerBlockCommands,
      registerSceneTypes,
      registerTransformTypes,
      registerSceneCommands,
      registerGraphBlocks,
      registerGraphCommands,
      registerDriveTypes,
      registerElementCommands,
      registerStrokeCommand,
      registerStrokeBuiltins,
      registerToolBuiltins,
  };
  for (const Fn fn : all) {
    must(fn(rt));
  }
  /* Twice is fine, as it was. */
  for (const Fn fn : all) {
    must(fn(rt));
  }
  printUnowned(kits);
  test_assert(kits.unownedCount() == 0 && kits.core()->ownedCount() > 100);
  must(rt.validateAll());

  /* And what isn't coredcc's is refused, at the registration. */
  Status refused = addCommand(rt, "free.command");
  test_assert(refused.code() == StatusCode::FailedPrecondition);
  test_assert(strstr(refused.message(), "coredcc.CommandRegistry: 'free.command'"));
  test_assert(rt.ext<CommandRegistry>().find("free.command") == nullptr);
  test_assert(addTool(rt, "free.tool").code() == StatusCode::FailedPrecondition);
  test_assert(addTransformType(rt, "free.xf").code() == StatusCode::FailedPrecondition);
  test_assert(rt.ext<ApiRegistry>().add(ApiStruct("Free")).status().code() ==
              StatusCode::FailedPrecondition);
  test_assert(kits.unownedCount() == 0);
}

/* The registrations coredcc makes at first use, and the derived ones. */
void test_late()
{
  sc::ScriptDocument doc;
  Context &ctx = doc.context();
  Runtime &rt = ctx.runtime();
  Library &lib = *ctx.library();
  KitRegistry &kits = rt.kits();
  const Kit *core = kits.core();

  /* A script host's document is all core's. */
  printUnowned(kits);
  test_assert(kits.unownedCount() == 0 && kits.size() == 1);
  test_assert(kits.ownerOf<ApiRegistry>("coredcc.Document") == core);
  test_assert(kits.ownerOf<ApiRegistry>("coredcc.CommandDefaults") == core);
  test_assert(kits.ownerOf<ApiRegistry>("coredcc.ToolSettings") == core);
  kits.setStrict();

  KitDef def("guard");
  def.registerFn([](Runtime &r) {
    CDCC_TRY(addCommand(r, "guard.command"));
    CDCC_TRY(addTool(r, "guard.tool"));
    return addTransformType(r, "guard.xf");
  });
  Result<const Kit *> added = kits.add(std::move(def));
  must(added.status());
  const Kit *guard = *added;
  test_assert(kits.ownerOf<CommandRegistry>("guard.command") == guard);
  test_assert(kits.ownerOf<ToolRegistry>("guard.tool") == guard);
  test_assert(kits.ownerOf<TransformRegistry>("guard.xf") == guard);
  /* The struct a transform type makes for its channels comes with it. */
  test_assert(ownedBy(kits, guard).find("coredcc.ApiRegistry/") != std::string::npos);
  test_assert(ownedBy(kits, guard).find(":guard.xf\n") != std::string::npos);

  /* The first property edit and the first graph edit register a command each. The kit
   * scope around them is what a script's kit body would have open. */
  const sc::ValueResult scene = sc::newScene(ctx, "S");
  must(scene.status);
  const CommandRegistry &commands = rt.ext<CommandRegistry>();
  test_assert(commands.find(kSetPropertyCommand) == nullptr);
  {
    KitScope inGuard(rt, guard);
    ctx.setScene(lib.find(scene.value.tryPointer()->owner.block));
    must(setValueUndo(ctx, "scene.frame", PropValue::ofFloat(2)));
    Result<BlockHandle> graph = newGraph(lib, "g");
    must(graph.status());
    must(runGraphEdit(
        ctx, lib.get(*graph)->id(), "nothing", [](GraphEdit &) { return Status(); }));
  }
  test_assert(commands.find(kSetPropertyCommand) != nullptr);
  test_assert(kits.ownerOf<CommandRegistry>(kSetPropertyCommand) == core);
  test_assert(kits.ownerOf<CommandRegistry>("core.graph.edit") == core);
  /* The first undo group registers core.group, here outside every kit. */
  test_assert(commands.find(kGroupCommand) == nullptr);
  must(sc::beginGroup(ctx, "group"));
  must(sc::endGroup(ctx));
  test_assert(kits.ownerOf<CommandRegistry>(kGroupCommand) == core);

  /* Last-used values and tool settings: a struct per command and per tool, made when a
   * path first asks. */
  {
    KitScope inGuard(rt, guard);
    must(getValue(ctx, "commandDefaults[\"guard.command\"].amount").status());
    must(getValue(ctx, "commandDefaults[\"core.object.new\"]").status());
    must(getValue(ctx, "toolSettings[\"guard.tool\"].radius").status());
    must(getValue(ctx, (std::string("toolSettings[\"") + kStrokeTool + "\"]").c_str())
             .status());
  }
  const std::string strokeSettings = std::string("coredcc.ToolSettings:") + kStrokeTool;
  test_assert(kits.ownerOf<ApiRegistry>("coredcc.CommandDefaults:guard.command") ==
              guard);
  test_assert(kits.ownerOf<ApiRegistry>("coredcc.CommandDefaults:core.object.new") ==
              core);
  test_assert(kits.ownerOf<ApiRegistry>("coredcc.ToolSettings:guard.tool") == guard);
  test_assert(kits.ownerOf<ApiRegistry>(strokeSettings) == core);

  /* The node type a scene evaluation makes for a transform type. */
  const TransformRegistry &transforms = rt.ext<TransformRegistry>();
  {
    KitScope inGuard(rt, guard);
    must(drive::transformNodeType(rt, transforms.find(kTrsTransform)).status());
    must(drive::transformNodeType(rt, nullptr).status());
  }
  must(drive::transformNodeType(rt, transforms.find(TypeId::of("guard.xf"))).status());
  const std::string trsNode = std::string("scene.transform.") + kTrsTransform;
  test_assert(kits.ownerOf<NodeTypeRegistry>(trsNode) == core);
  test_assert(kits.ownerOf<NodeTypeRegistry>("scene.transform.guard.xf") == guard);

  /* The catalog asks for every command's and every tool's struct. */
  const std::string catalog = apiCatalog(ctx);
  test_assert(!catalog.empty());

  printUnowned(kits);
  test_assert(kits.unownedCount() == 0);
  const std::string mine = ownedBy(kits, guard), coredccs = ownedBy(kits, core);
  if (mine.find("/core.") != std::string::npos ||
      mine.find("/coredcc.CommandDefaults:core.") != std::string::npos ||
      coredccs.find("guard") != std::string::npos)
  {
    fprintf(stderr, "guard owns:\n%s", mine.c_str());
    test_assert(false);
  }
  /* The node type's own structs are the kit's too. */
  test_assert(mine.find("coredcc.NodeTypeRegistry/scene.transform.guard.xf\n") !=
              std::string::npos);
  must(rt.validateAll());
}

/* What follows an unowned entry is unowned, whatever scope asks first, and strict mode
 * turned on later doesn't refuse it. */
void test_unowned_parent()
{
  sc::ScriptDocument doc;
  Context &ctx = doc.context();
  Runtime &rt = ctx.runtime();
  KitRegistry &kits = rt.kits();
  must(addCommand(rt, "free.command"));
  must(addTool(rt, "free.tool"));
  test_assert(kits.unownedCount() == 2);
  KitDef def("guard");
  def.registerFn([](Runtime &) { return Status(); });
  Result<const Kit *> guard = kits.add(std::move(def));
  must(guard.status());
  kits.setStrict();
  {
    KitScope inGuard(rt, *guard);
    must(getValue(ctx, "commandDefaults[\"free.command\"].amount").status());
    must(getValue(ctx, "toolSettings[\"free.tool\"].radius").status());
  }
  test_assert(kits.ownerOf<CommandRegistry>("free.command") == nullptr);
  test_assert(kits.ownerOf<ApiRegistry>("coredcc.CommandDefaults:free.command") ==
              nullptr);
  test_assert(kits.ownerOf<ApiRegistry>("coredcc.ToolSettings:free.tool") == nullptr);
  test_assert(kits.unownedCount() == 4 && (*guard)->ownedCount() == 0);
  must(rt.validateAll());
}

bool shows(const std::string &json, const std::string &want)
{
  const bool found = json.find(want) != std::string::npos;
  if (!found) {
    fprintf(stderr, "no %s\nin %s\n", want.c_str(), json.c_str());
  }
  return found;
}

bool isError(const Status &s, StatusCode code, const char *text)
{
  const bool same = s.code() == code && strstr(s.message(), text) != nullptr;
  if (!same) {
    fprintf(stderr, "got %s\n", s.toString().c_str());
  }
  return same;
}

sc::string str(const char *s)
{
  return sc::string(s);
}

/* The facades a script's defineKit and withKit are made of, and the catalog. */
void test_facades()
{
  sc::ScriptDocument doc;
  Context &ctx = doc.context();
  Runtime &rt = ctx.runtime();
  KitRegistry &kits = rt.kits();

  must(sc::addHostFeature(ctx, str("host.gpu")));
  test_assert(
      isError(sc::addHostFeature(ctx, str("Host")), StatusCode::InvalidArgument, ""));

  KitDef *def = sc::newKitDef(str("script.kit"));
  must(sc::kitDefVersion(*def, 3));
  must(sc::kitDefUiName(*def, str("Script Kit")));
  must(sc::kitDefDescription(*def, str("A kit.")));
  must(sc::kitDefNeeds(*def, str("host.gpu")));
  must(sc::beginKit(ctx, *def));
  /* The def was copied, and a second begin is refused while the first is open. */
  test_assert(isError(sc::beginKit(ctx, *def), StatusCode::AlreadyExists, "script.kit"));
  litestl::alloc::Delete(def);
  const Kit *kit = kits.find("script.kit");
  test_assert(kit && kit->state() == KitState::Loading && kits.current() == kit);
  must(addCommand(rt, "script.command"));
  /* Not while it loads, and not a kit that isn't there. */
  test_assert(isError(
      sc::enterKit(ctx, str("script.kit")), StatusCode::FailedPrecondition, "loading"));
  test_assert(isError(sc::enterKit(ctx, str("nobody")), StatusCode::NotFound, "nobody"));
  test_assert(isError(sc::endKit(ctx, str("nobody"), str("")), StatusCode::NotFound, ""));
  test_assert(isError(
      sc::leaveKit(ctx, str("core")), StatusCode::FailedPrecondition, "innermost"));
  must(sc::endKit(ctx, str("script.kit"), str("")));
  test_assert(kit->state() == KitState::Loaded && kits.scopeDepth() == 0);
  test_assert(kits.ownerOf<CommandRegistry>("script.command") == kit);
  /* Ending twice can't. */
  test_assert(isError(
      sc::endKit(ctx, str("script.kit"), str("")), StatusCode::FailedPrecondition, ""));

  /* Later definitions, in the kit's scope again. */
  must(sc::enterKit(ctx, str("script.kit")));
  test_assert(kits.current() == kit);
  must(addCommand(rt, "script.later"));
  test_assert(isError(
      sc::leaveKit(ctx, str("other")), StatusCode::FailedPrecondition, "innermost"));
  must(sc::leaveKit(ctx, str("script.kit")));
  test_assert(kits.scopeDepth() == 0);
  test_assert(kits.ownerOf<CommandRegistry>("script.later") == kit);
  test_assert(
      isError(sc::leaveKit(ctx, str("script.kit")), StatusCode::FailedPrecondition, ""));

  /* A body that threw: the kit failed, and endKit itself did what it was asked. */
  KitDef *bad = sc::newKitDef(str("script.bad"));
  must(sc::kitDefDependency(*bad, str("script.kit"), 2));
  must(sc::beginKit(ctx, *bad));
  litestl::alloc::Delete(bad);
  must(sc::endKit(ctx, str("script.bad"), str("the body threw")));
  test_assert(kits.find("script.bad")->state() == KitState::Failed);
  test_assert(isError(
      sc::enterKit(ctx, str("script.bad")), StatusCode::FailedPrecondition, "failed"));

  /* One that can't load here. */
  KitDef *needy = sc::newKitDef(str("script.needy"));
  must(sc::kitDefNeeds(*needy, str("host.vr")));
  must(sc::kitDefVersion(*needy, 0)); /* refused by begin, not here */
  test_assert(isError(sc::beginKit(ctx, *needy), StatusCode::InvalidArgument, "version"));
  must(sc::kitDefVersion(*needy, 2));
  test_assert(isError(sc::beginKit(ctx, *needy), StatusCode::Unsupported, "host.vr"));
  litestl::alloc::Delete(needy);
  test_assert(kits.find("script.needy") == nullptr && kits.scopeDepth() == 0);

  const sc::StringResult list = sc::kitList(ctx);
  must(list.status);
  const std::string json = list.value.c_str();
  test_assert(shows(json, "{\"kits\":[{\"id\":\"core\",\"version\":1,"));
  test_assert(shows(json,
                    "{\"id\":\"script.kit\",\"version\":3,\"uiName\":\"Script Kit\","
                    "\"description\":\"A kit.\",\"dependencies\":[],\"needs\":"
                    "[\"host.gpu\"],\"state\":\"Loaded\"}"));
  test_assert(
      shows(json,
            "{\"id\":\"script.bad\",\"version\":1,\"uiName\":\"\",\"dependencies\":"
            "[{\"id\":\"script.kit\",\"minVersion\":2}],\"needs\":[],\"state\":"
            "\"Failed\",\"error\":\"the body threw\"}"));
  test_assert(
      shows(json, "\"refused\":[{\"id\":\"script.needy\",\"version\":2,\"reason\":"));
  test_assert(shows(json, "\"hostFeatures\":[\"host.gpu\"],\"strict\":false}"));

  /* The catalog has the kits, and the kit of each struct and command. */
  const std::string catalog = apiCatalog(ctx);
  test_assert(
      shows(catalog, "{\"root\":\"coredcc.Document\",\"kits\":[{\"id\":\"core\","));
  test_assert(shows(catalog, "{\"id\":\"script.kit\",\"version\":3,"));
  test_assert(shows(catalog, "{\"name\":\"coredcc.Document\",\"kit\":\"core\","));
  test_assert(shows(catalog, "{\"id\":\"script.command\",\"kit\":\"script.kit\","));
  test_assert(shows(catalog,
                    "{\"name\":\"coredcc.CommandDefaults:script.command\",\"kit\":"
                    "\"script.kit\","));

  must(sc::setStrictKits(ctx));
  test_assert(kits.strict());
  test_assert(shows(sc::kitList(ctx).value.c_str(), "\"strict\":true}"));
  test_assert(addCommand(rt, "script.outside").code() == StatusCode::FailedPrecondition);
  /* A failed kit fails validation, as a host should hear. */
  test_assert(isError(rt.validateAll(), StatusCode::FailedPrecondition, "script.bad"));
}

} // namespace

int main()
{
  test_strict_start();
  test_late();
  test_unowned_parent();
  test_facades();
  return test_end();
}
