/* The RerunSafe decision of every native built-in with a redo slot (ubertopo plan
 * 2026-11-30-datapath-undo §3.2.7), against the contract in RerunSafe's doc comment
 * (command/command.h; docs/plans/2026-12-02-rerun-determinism.md §4.5, stage C3). A
 * command without a redo slot is redone by running its exec again, which runs its
 * sub-commands again; under one, a built-in with a redo slot may run only if it is
 * RerunSafe. Each decision is tested: a RerunSafe built-in, run under such a parent,
 * redoes to the same document; others are refused by runSub.
 *
 * Making blocks or ids rules a command out for good: re-runs don't make ids repeat
 * (re-run plan, option b). "A candidate" means its exec looks like it meets the contract,
 * but no test has run it under a re-run parent yet. */
#include "command_doc.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/drive/drive.h"
#include "coredcc/graph/commands.h"
#include "coredcc/graph/ops.h"
#include "coredcc/scene/builtins.h"
#include "coredcc/scene/render_geometry.h"
#include "coredcc/tool/builtins.h"

#include <cstring>
#include <functional>
#include <string>
#include <vector>

test_init;

using namespace scene_test;

namespace {

namespace lbt = litestl::binding::types;

struct Decision {
  const char *command;
  bool rerunSafe;
  /* Why not, for those that aren't. */
  const char *why;
};

/* Every native built-in with a redo slot. core.block.purge has none (it is NoUndo). */
const Decision kDecisions[] = {
    {"core.property.set", true, ""},
    {"core.block.delete", true, ""},
    {"core.block.rename", true, ""},
    {"core.block.unlinkRef", false, "a candidate, untested"},
    {"core.block.attach", false, "makes attachment data, which a provider may give ids"},
    {"core.block.detach", false, "a candidate, untested"},
    {"core.block.attachData", false, "its data is the caller's, not in its inputs"},
    {"core.block.duplicate", false, "makes blocks"},
    {"core.library.append", false, "makes blocks"},
    {"core.driver.add", false, "makes a driver list when there is none"},
    {"core.driver.remove", false, "a candidate, untested"},
    {"core.graph.new", false, "makes a block"},
    {"core.graph.node.add", false, "makes a node id"},
    {"core.graph.node.remove", false, "a candidate, untested"},
    {"core.graph.link.add", false, "makes a link id"},
    {"core.graph.link.remove", false, "a candidate, untested"},
    {"core.graph.interface.add", false, "makes a socket id"},
    {"core.graph.interface.remove", false, "a candidate, untested"},
    {"core.graph.interface.move", false, "a candidate, untested"},
    {"core.graph.interface.setType", false, "a candidate, untested"},
    {"core.graph.edit", false, "its edits are the caller's, and may make ids"},
    {"core.attribute.setActive", true, ""},
    {"core.customProperty.add", true, ""},
    {"core.customProperty.remove", true, ""},
    {"core.customProperty.rename", true, ""},
    {"core.scene.new", false, "makes a block"},
    {"core.scene.link", true, ""},
    {"core.scene.unlink", true, ""},
    {"core.scene.setActive", true, ""},
    {"core.scene.select", true, ""},
    {"core.scene.duplicate", false, "makes blocks"},
    {"core.object.new", false, "makes a block"},
    {"core.object.duplicate", false, "makes blocks"},
    {"core.object.setParent", true, ""},
    {"core.object.setTransformType", true, ""},
    {"core.object.setRotationMode", true, ""},
    {"core.object.delete", true, ""},
    {"core.object.applyDelta", true, ""},
    {"core.object.dragDelta", false, "interactive"},
    {"core.object.setFlags", true, ""},
    {"core.object.setLocks", true, ""},
    {"core.object.setWorld", true, ""},
    {"core.element.applyDelta", false, "a candidate, untested"},
    {"core.element.dragDelta", false, "interactive"},
    {"core.stroke.apply", false, "interactive"},
};

const Decision *decisionOf(const char *command)
{
  for (const Decision &d : kDecisions) {
    if (strcmp(d.command, command) == 0) {
      return &d;
    }
  }
  return nullptr;
}

/* The parent: no redo slot, and its exec runs g_body. */
std::function<Status(Context &)> g_body;
int g_execs = 0;

struct RerunParent {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    g_execs++;
    return g_body(ctx);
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
  static lbt::Struct<RerunParent> *defineBindings()
  {
    auto *st = new lbt::Struct<RerunParent>("test::RerunParent", sizeof(RerunParent));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};

/* A CommandDoc with every built-in, and the parent. */
/* Data that carries geometry, for core.attribute.setActive: test.Geo. */
struct Geo {
  double version() const
  {
    return 1.0;
  }
  Status fill(GeometrySink &sink) const
  {
    return sink.begin(0, 0);
  }
  static lbt::Struct<Geo> *defineBindings()
  {
    auto *st = new lbt::Struct<Geo>("test::Geo", sizeof(Geo));
    BIND_STRUCT_METHOD(st, version, MARGS());
    BIND_STRUCT_METHOD(st, fill, MARGS("sink"));
    return st;
  }
};

struct AllDoc : CommandDoc {
  const CommandDef *parent = nullptr;
  BlockHandle geo;
  AllDoc()
  {
    addSlotType("test.Geo");
    must(registerImpl<RenderGeometry, Geo>(rt, "test.Geo"));
    geo = addSlot<Geo>("test.Geo", "geo");
    must(registerGraphCommands(rt));
    must(registerDriveTypes(rt));
    must(registerToolBuiltins(rt));
    Result<const CommandDef *> p =
        addNativeCommand<RerunParent>(rt, CommandDef("test.rerunParent"));
    must(p.status());
    parent = p.ok() ? *p : nullptr;
    /* core.graph.edit registers itself at its first edit, before finding the graph. */
    test_assert(
        !runGraphEdit(*ctx, BlockId(), "x", [](GraphEdit &) { return Status(); }).ok());
    test_assert(history->size() == 0);
    g_execs = 0;
  }
  ~AllDoc()
  {
    g_body = nullptr; /* it holds an input bag */
  }
  /* Runs the parent, whose exec runs `command` with `inputs` as its sub-command. */
  Result<PropertyBag> runUnder(const CommandDef &def, PropertyBag inputs)
  {
    g_body = [&def, inputs](Context &c) {
      return c.executor()->runSub(c, def, inputs).status();
    };
    return ex->run(*ctx, *parent, parent->newInputs());
  }
};

bool hasRedoSlot(Runtime &rt, const CommandDef &def)
{
  Result<Owned<Command>> cmd = def.instantiate(rt);
  test_assert(cmd.ok());
  const bool has = cmd.ok() && cmd->get().hasRedo();
  if (cmd.ok()) {
    cmd->get().discard();
  }
  return has;
}

/* The table names every built-in with a redo slot, and each one's flag agrees. */
void testEveryBuiltinDecided()
{
  AllDoc d;
  CommandRegistry &reg = d.rt.ext<CommandRegistry>();
  int checked = 0;
  for (int i = 0; i < reg.size(); i++) {
    const CommandDef &def = reg.at(i);
    const char *name = def.name().c_str();
    if (strncmp(name, "test.", 5) == 0) {
      continue;
    }
    const Decision *dec = decisionOf(name);
    if (!hasRedoSlot(d.rt, def)) {
      test_assert(!dec && !def.has(CommandFlags::RerunSafe));
      continue;
    }
    if (!dec) {
      fprintf(stderr, "no RerunSafe decision for %s\n", name);
    }
    test_assert(dec != nullptr);
    if (dec && def.has(CommandFlags::RerunSafe) != dec->rerunSafe) {
      fprintf(stderr,
              "%s: RerunSafe is %d, the decision %d\n",
              name,
              int(def.has(CommandFlags::RerunSafe)),
              int(dec->rerunSafe));
    }
    test_assert(!dec || def.has(CommandFlags::RerunSafe) == dec->rerunSafe);
    checked++;
  }
  /* And every decision is of a registered command. core.property.set registers itself at
   * the first setValueUndo; test_command_rerun checks its flag. */
  for (const Decision &dec : kDecisions) {
    const bool lazy = strcmp(dec.command, kSetPropertyCommand) == 0;
    if (!lazy && !reg.find(dec.command)) {
      fprintf(stderr, "%s isn't registered\n", dec.command);
    }
    test_assert(lazy || reg.find(dec.command));
  }
  const int lazy = reg.find(kSetPropertyCommand) ? 0 : 1;
  test_assert(checked + lazy == int(std::size(kDecisions)));
}

/* def.newInputs() with each required input given (its implicit value, or a pointer to
 * a block that needn't exist), so that a run gets past the required check to the re-run
 * rule, which refuses before canRun. */
PropertyBag requiredGiven(const CommandDef &def)
{
  PropertyBag in = def.newInputs();
  for (int i = 0; i < in.size(); i++) {
    if (!in.isRequired(i)) {
      continue;
    }
    PropValue v = in.def(i).defaultValue();
    if (in.def(i).kind() == PropKind::Pointer) {
      StableRef r;
      r.owner = OwnerKey::ofBlock(BlockId{ClientId::of("x"), {1, 1}});
      r.type = in.def(i).target()->target;
      v = PropValue::ofPointer(r);
    }
    must(in.setAt(i, v));
  }
  return in;
}

/* Each built-in that isn't RerunSafe is refused under the parent, before it runs. */
void testUnmarkedRefused()
{
  AllDoc d;
  CommandRegistry &reg = d.rt.ext<CommandRegistry>();
  int refused = 0;
  for (const Decision &dec : kDecisions) {
    if (dec.rerunSafe) {
      continue;
    }
    const CommandDef *def = reg.find(dec.command);
    test_assert(def && !def->has(CommandFlags::RerunSafe));
    const std::string before = d.describe();
    Result<PropertyBag> r = d.runUnder(*def, requiredGiven(*def));
    const std::string want =
        std::string("runSub(") + dec.command + "): 'test.rerunParent'";
    if (r.ok() || !strstr(r.status().message(), want.c_str())) {
      fprintf(stderr, "%s: %s\n", dec.command, r.ok() ? "ran" : r.status().message());
    }
    test_assert(r.status().code() == StatusCode::FailedPrecondition &&
                strstr(r.status().message(), want.c_str()));
    test_assert(d.describe() == before && d.history->size() == 0 &&
                !d.rt.hasStickyError());
    refused++;
  }
  test_assert(refused > 20);
}

PropValue text(const std::string &s)
{
  return PropValue::ofString(s.c_str());
}


/* The input `matrices` for one object, at `x`. */
PropValue translation(double x)
{
  double m[16];
  for (int i = 0; i < 16; i++) {
    m[i] = i == 12 ? x : (i % 5 == 0 ? 1.0 : 0.0);
  }
  return PropValue::ofList({PropValue::ofComponents(PropValue::Type::Mat4, m)});
}

/* Objects a, b, c in the scene, b selected; l is loose. */
struct Case {
  const char *command;
  std::function<std::vector<std::pair<const char *, PropValue>>(
      AllDoc &d, BlockHandle a, BlockHandle b, BlockHandle c, BlockHandle l)>
      inputs;
};

std::vector<Case> cases()
{
  using In = std::vector<std::pair<const char *, PropValue>>;
  return {
      {"core.block.delete",
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle, BlockHandle l) {
         return In{{"block", d.ptr(l)}};
       }},
      {"core.block.rename",
       [](AllDoc &d, BlockHandle a, BlockHandle, BlockHandle, BlockHandle) {
         return In{{"block", d.ptr(a)}, {"name", text("renamed")}};
       }},
      {"core.attribute.setActive",
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle, BlockHandle) {
         return In{{"block", d.ptr(d.geo)}, {"set", text("lightmap")}};
       }},
      /* On a block without the attachment: the redo attaches a new one. */
      {"core.customProperty.add",
       [](AllDoc &d, BlockHandle a, BlockHandle, BlockHandle, BlockHandle) {
         return In{{"block", d.ptr(a)},
                   {"name", text("radius")},
                   {"kind", text("FLOAT")},
                   {"default", text("2")}};
       }},
      /* Of the last property: the undo attaches a new one. */
      {"core.customProperty.remove",
       [](AllDoc &d, BlockHandle a, BlockHandle, BlockHandle, BlockHandle) {
         must(CustomProperties::add(*d.lib, a, PropertyDef::intProp("count")));
         must(setValue(*d.ctx, "scene.objects[\"a\"].custom[\"count\"].value",
                       PropValue::ofInt(3)));
         return In{{"block", d.ptr(a)}, {"name", text("count")}};
       }},
      {"core.customProperty.rename",
       [](AllDoc &d, BlockHandle a, BlockHandle, BlockHandle, BlockHandle) {
         must(CustomProperties::add(*d.lib, a, PropertyDef::intProp("count")));
         must(CustomProperties::add(*d.lib, a, PropertyDef::stringProp("label")));
         must(setValue(*d.ctx, "scene.objects[\"a\"].custom[\"count\"].value",
                       PropValue::ofInt(3)));
         return In{{"block", d.ptr(a)}, {"name", text("count")}, {"to", text("total")}};
       }},
      {"core.scene.link",
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle, BlockHandle l) {
         return In{{"object", d.ptr(l)}};
       }},
      {"core.scene.unlink",
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle c, BlockHandle) {
         return In{{"objects", d.refsTo({c})}};
       }},
      {"core.scene.setActive",
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle c, BlockHandle) {
         return In{{"object", d.ptr(c)}};
       }},
      {"core.scene.select",
       [](AllDoc &d, BlockHandle a, BlockHandle, BlockHandle c, BlockHandle) {
         return In{{"mode", PropValue::ofEnum(0)} /* SET */,
                   {"objects", d.refsTo({a, c})}};
       }},
      {"core.object.setParent",
       [](AllDoc &d, BlockHandle a, BlockHandle, BlockHandle c, BlockHandle) {
         return In{{"parent", d.ptr(a)}, {"objects", d.refsTo({c})}};
       }},
      {"core.object.setTransformType",
       [](AllDoc &d, BlockHandle, BlockHandle b, BlockHandle, BlockHandle) {
         return In{{"type", text(kMatrixTransform)}, {"objects", d.refsTo({b})}};
       }},
      {"core.object.setRotationMode",
       [](AllDoc &d, BlockHandle, BlockHandle b, BlockHandle, BlockHandle) {
         return In{{"mode", PropValue::ofEnum(trs::kQuaternionMode)},
                   {"objects", d.refsTo({b})}};
       }},
      {"core.object.delete",
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle c, BlockHandle) {
         return In{{"objects", d.refsTo({c})}};
       }},
      {"core.object.applyDelta",
       [](AllDoc &d, BlockHandle a, BlockHandle b, BlockHandle, BlockHandle) {
         return In{{"vector", PropValue::ofVec3(1, 2, 3)},
                   {"objects", d.refsTo({a, b})}};
       }},
      {"core.object.setFlags",
       [](AllDoc &d, BlockHandle, BlockHandle b, BlockHandle, BlockHandle) {
         return In{{"flags", PropValue::ofFlags(uint64_t(ObjectFlags::Hidden))},
                   {"objects", d.refsTo({b})}};
       }},
      {"core.object.setLocks",
       [](AllDoc &d, BlockHandle, BlockHandle b, BlockHandle, BlockHandle) {
         return In{{"channels", text("location.0")}, {"objects", d.refsTo({b})}};
       }},
      {"core.object.setWorld",
       [](AllDoc &d, BlockHandle, BlockHandle b, BlockHandle, BlockHandle) {
         return In{{"objects", d.refsTo({b})}, {"matrices", translation(7)}};
       }},
  };
}

/* Each RerunSafe built-in, under the parent: undo and redo (which runs the parent's exec
 * again) give the same document each time. core.property.set is tested so in
 * tests/command/test_command_rerun.cc, through setValueUndo, which is how it is made. */
void testMarkedRedoSame()
{
  std::vector<std::string> covered = {kSetPropertyCommand};
  for (const Case &k : cases()) {
    AllDoc d;
    const BlockHandle a = d.object("a", 1), b = d.object("b", 2), c = d.object("c", 3);
    const BlockHandle l = d.loose("l", double3(4, 0, 0));
    d.lib->setFlag(l, BlockFlags::FakeUser, true);
    d.select({b});
    const CommandDef *def = d.rt.ext<CommandRegistry>().find(k.command);
    test_assert(def && def->has(CommandFlags::RerunSafe));
    PropertyBag in = def->newInputs();
    for (const auto &[name, value] : k.inputs(d, a, b, c, l)) {
      must(in.set(name, value));
    }
    const std::string before = d.describe();
    Result<PropertyBag> r = d.runUnder(*def, std::move(in));
    if (!r.ok()) {
      fprintf(stderr, "%s: %s\n", k.command, r.status().message());
    }
    test_assert(r.ok() && g_execs == 1);
    const std::string after = d.describe();
    if (after == before) {
      fprintf(stderr, "%s changed nothing\n", k.command);
    }
    test_assert(after != before);
    for (int i = 0; i < 2; i++) {
      d.undo();
      test_assert(d.describe() == before);
      d.redo();
      if (d.describe() != after) {
        fprintf(stderr,
                "%s: after redo\n%s\nnot\n%s\n",
                k.command,
                d.describe().c_str(),
                after.c_str());
      }
      test_assert(d.describe() == after && g_execs == 2 + i);
    }
    test_assert(d.history->validate().ok() && !d.rt.hasStickyError());
    covered.push_back(k.command);
  }
  /* Every RerunSafe decision has its case. */
  for (const Decision &dec : kDecisions) {
    bool found = false;
    for (const std::string &c : covered) {
      found |= c == dec.command;
    }
    test_assert(found == dec.rerunSafe);
  }
}

} // namespace

int main()
{
  testEveryBuiltinDecided();
  testUnmarkedRefused();
  testMarkedRedoSame();
  return test_end();
}
