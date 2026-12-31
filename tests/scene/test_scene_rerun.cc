/* The RerunSafe decision of every native built-in with a redo slot (ubertopo plan
 * 2026-11-30-datapath-undo §3.2.7), against the contract in RerunSafe's doc comment
 * (command/command.h; retired plan 2026-12-02-rerun-determinism §4.5, stage C3). A
 * command without a redo slot is redone by running its exec again, which runs its
 * sub-commands again; under one, a built-in with a redo slot may run only if it is
 * RerunSafe. Each decision is tested: a RerunSafe built-in, run under such a parent,
 * redoes to the same document; others are refused by runSub.
 *
 * Making blocks or ids rules a command out for good: re-runs don't make ids repeat
 * (re-run plan, option b). */
#include "../graph/graph_text.h"
#include "../tool/points_block.h"
#include "command_doc.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/command/attachment_commands.h"
#include "coredcc/command/block_edits.h"
#include "coredcc/drive/commands.h"
#include "coredcc/drive/drive.h"
#include "coredcc/drive/driver_list.h"
#include "coredcc/graph/commands.h"
#include "coredcc/graph/ops.h"
#include "coredcc/graph/provider.h"
#include "coredcc/graph/set_value.h"
#include "coredcc/scene/builtins.h"
#include "coredcc/scene/render_geometry.h"
#include "coredcc/tool/builtins.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <functional>
#include <map>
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
    {"core.block.unlinkRef", true, ""},
    {"core.block.attach", false, "makes attachment data, which a provider may give ids"},
    {"core.block.detach", true, ""},
    {"core.block.attachData", false, "its data is the caller's, not in its inputs"},
    {"core.block.duplicate", false, "makes blocks"},
    {"core.library.append", false, "makes blocks"},
    {"core.driver.add", false, "makes a driver list when there is none"},
    {"core.driver.remove", true, ""},
    {"core.graph.new", false, "makes a block"},
    {"core.graph.node.add", false, "makes a node id"},
    {"core.graph.node.remove", true, ""},
    {"core.graph.link.add", false, "makes a link id"},
    {"core.graph.link.remove", true, ""},
    {"core.graph.interface.add", false, "makes a socket id"},
    {"core.graph.interface.remove", true, ""},
    {"core.graph.interface.move", true, ""},
    {"core.graph.interface.setType", true, ""},
    {"core.graph.node.setValue", true, ""},
    {"core.graph.edit", false, "its edits are the caller's, and may make ids"},
    {"core.attribute.setActive", true, ""},
    {"core.customProperty.add", true, ""},
    {"core.customProperty.edit", true, ""},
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
    {"core.element.applyDelta", true, ""},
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

/* The root's member `radius`: host state that undo doesn't put back. */
double g_radius = 1.0;

void addRadius(Runtime &, ApiStruct &root)
{
  ValueAccessor a;
  a.get = [](const PointerRef &, Context &) { return PropValue::ofFloat(g_radius); };
  root.add(PropertyDef::floatProp("radius"), std::move(a));
}

/* The graph of the graph cases:
 *   value.float -> [group node of `inner`] -> math.float.a, value.float -> math.float.b,
 * with the inputs p (default 1.5), q, r and t. */
struct GraphParts {
  BlockHandle block;
  NodeId group;
  LinkId plain;
  int64_t p = 0, q = 0, t = 0;
};

/* A CommandDoc with every built-in, and the parent. */
struct AllDoc : CommandDoc {
  const CommandDef *parent = nullptr;
  BlockHandle geo;
  GraphParts graph;
  /* Blocks that only what a case removes refers to: a collect takes them once the
   * history lets go. keepOthers() keeps the rest. */
  std::vector<BlockHandle> unowned;
  std::vector<std::string> warnings;

  AllDoc() : CommandDoc(addRadius)
  {
    g_radius = 1.0;
    rt.setWarningHandler(
        [this](std::string_view m) { warnings.push_back(std::string(m)); });
    tool_test::addPointsType(*this);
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

  void keepOthers()
  {
    std::vector<BlockHandle> all;
    lib->forEach([&](BlockHandle h, const Datablock &) { all.push_back(h); });
    for (BlockHandle h : all) {
      const bool owned = std::find(unowned.begin(), unowned.end(), h) == unowned.end();
      lib->setFlag(h, BlockFlags::FakeUser, owned);
    }
  }
  BlockHandle unownedObject(const char *name)
  {
    unowned.push_back(loose(name));
    return unowned.back();
  }
  const GraphParts &graphParts()
  {
    if (graph.block) {
      return graph;
    }
    const auto make = [&](const char *name) {
      Result<BlockHandle> g = newGraph(*lib, name);
      must(g.status());
      return *g;
    };
    const auto node = [](GraphDef &def, const char *type) {
      Result<NodeId> n = def.addNode(type);
      must(n.status());
      return *n;
    };
    const auto socket = [](GraphDef &def, SocketSide side, const char *name) {
      Result<int64_t> id = def.addInterface(side, name, "float");
      must(id.status());
      return *id;
    };
    const BlockHandle inner = make("inner");
    unowned.push_back(inner);
    GraphDef &in = *graphDefOf(*lib, inner);
    const std::string x = interfaceKey(socket(in, SocketSide::Input, "x")).c_str();
    const std::string y = interfaceKey(socket(in, SocketSide::Output, "y")).c_str();

    graph.block = make("g");
    GraphDef &def = *graphDefOf(*lib, graph.block);
    const NodeId a = node(def, "value.float");
    graph.group = node(def, "graph.group");
    const NodeId b = node(def, "value.float"), sum = node(def, "math.float");
    must(def.setGroup(graph.group, idOf(inner)));
    must(def.setLabel(graph.group, "Inner"));
    must(def.setPosition(graph.group, 3, 4));
    must(def.setLiteral(graph.group, x, PropValue::ofFloat(0.1)));
    must(def.setExtra(graph.group, "note", PropValue::ofString("kept")));
    must(def.link({a, "value"}, {graph.group, x}).status());
    must(def.link({graph.group, y}, {sum, "a"}).status());
    const Result<LinkId> plain = def.link({b, "value"}, {sum, "b"});
    must(plain.status());
    graph.plain = *plain;
    graph.p = socket(def, SocketSide::Input, "p");
    graph.q = socket(def, SocketSide::Input, "q");
    socket(def, SocketSide::Input, "r");
    graph.t = socket(def, SocketSide::Input, "t");
    must(def.setInterfaceDefault(graph.p, PropValue::ofFloat(1.5)));
    must(def.setInterfaceDefault(graph.q, PropValue::ofFloat(2.5)));
    return graph;
  }
  tool_test::Points &points(BlockHandle h)
  {
    return *static_cast<tool_test::Points *>(slot(h).data);
  }
  /* An object of three points, two of them selected; the third mirrors the first. */
  BlockHandle pointsObject()
  {
    const BlockHandle data = addSlot<tool_test::Points>("test.Points", "points");
    tool_test::Points &p = points(data);
    p.pos = {double3(0.1, 0.2, 0.3), double3(0, 1, 2), double3(-0.1, 0.2, 0.3)};
    p.build();
    p.selected = {1, 1, 0};
    p.weight = {1.0, 0.3, 1.0};
    p.symAxes = 1;
    const BlockHandle h = object("pointsObject", 4, 5, 6);
    setData(h, data);
    return h;
  }

  /** CommandDoc's, and what the other modules' commands change. */
  std::string describe()
  {
    std::string out = CommandDoc::describe();
    const auto cells = [&](const char *what, const Vector<RefCell> &list) {
      out += std::string(" ") + what;
      for (const RefCell &c : list) {
        out += " " + formatBlockId(rt, c.target) + "/" + std::to_string(int(c.kind));
      }
      out += "\n";
    };
    lib->forEach([&](BlockHandle h, const Datablock &b) {
      out += std::string("+ ") + b.name().c_str() + "\n";
      if (const GraphDef *def = graphDefOf(*lib, h)) {
        out += fixture::describe(*def) + "\n";
      }
      if (DriverList *l = DriverList::of(*lib, h)) {
        cells("drivers", l->cells());
      }
      if (const Vector<RefCell> *rows = lib->refTable(h)) {
        cells("rows", *rows);
      }
      /* By name: the undo of a detach puts the data back last. */
      std::map<std::string, const Vector<RefCell> *> unread;
      lib->forEachOpaqueAttachment(h, [&](const OpaqueAttachment &o) {
        unread[o.typeName.c_str()] = &o.payload.refs;
      });
      for (const auto &[name, refs] : unread) {
        cells(name.c_str(), *refs);
      }
      if (b.type() == TypeId::of("test.Points")) {
        for (const double3 &p : points(h).pos) {
          for (int i = 0; i < 3; i++) {
            out += " " + std::to_string(std::bit_cast<uint64_t>(p[i]));
          }
        }
        out += "\n";
      }
    });
    return out;
  }
  /** A purge must find nothing to take: the history still holds it, or the document. */
  void nothingToCollect(const char *command, const char *when)
  {
    const Result<int> n = lib->collect();
    if (!n.ok() || *n != 0) {
      fprintf(
          stderr, "%s: collect after the %s took %d\n", command, when, n.ok() ? *n : -1);
    }
    test_assert(n.ok() && *n == 0);
  }
  void expect(const char *command, const char *when, const std::string &want)
  {
    const std::string is = describe();
    if (is != want) {
      fprintf(stderr,
              "%s: after the %s\n%s\nnot\n%s\n",
              command,
              when,
              is.c_str(),
              want.c_str());
    }
    test_assert(is == want);
  }
  /** Undoes the last step and redoes it, twice: both ends are as they were, no redo
   * warns, and the parent's exec ran again each time. */
  void
  cycleTwice(const char *command, const std::string &before, const std::string &after)
  {
    const int execs = g_execs;
    nothingToCollect(command, "run");
    for (int i = 0; i < 2; i++) {
      undo();
      nothingToCollect(command, "undo");
      expect(command, "undo", before);
      redo();
      nothingToCollect(command, "redo");
      expect(command, "redo", after);
      test_assert(g_execs == execs + 1 + i);
      for (const std::string &w : warnings) {
        fprintf(stderr, "%s: warned: %s\n", command, w.c_str());
      }
      test_assert(warnings.empty() && history->lastNotice().empty());
    }
    test_assert(history->validate().ok() && !rt.hasStickyError());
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
  /* And every decision is of a registered command. core.property.set and
   * core.graph.node.setValue register themselves at the first write by path;
   * test_command_rerun and test_graph_replace_undo check their flags. */
  int missing = 0;
  for (const Decision &dec : kDecisions) {
    const bool lazy = strcmp(dec.command, kSetPropertyCommand) == 0 ||
                      strcmp(dec.command, kSetGraphNodeValueCommand) == 0;
    const bool found = reg.find(dec.command) != nullptr;
    if (!lazy && !found) {
      fprintf(stderr, "%s isn't registered\n", dec.command);
    }
    test_assert(lazy || found);
    missing += !found;
  }
  test_assert(checked + missing == int(std::size(kDecisions)));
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
  test_assert(refused > 10);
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

/* Objects a, b, c in the scene, b selected; l is loose. `inputs` may add to the document
 * first. */
struct Case {
  const char *command;
  std::function<std::vector<std::pair<const char *, PropValue>>(
      AllDoc &d, BlockHandle a, BlockHandle b, BlockHandle c, BlockHandle l)>
      inputs;
  /* How many blocks only the history holds after the run; -1: not checked. */
  int freed = -1;
};

using In = std::vector<std::pair<const char *, PropValue>>;

std::vector<Case> sceneCases()
{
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
      /* One that clamps the value. */
      {"core.customProperty.edit",
       [](AllDoc &d, BlockHandle a, BlockHandle, BlockHandle, BlockHandle) {
         must(CustomProperties::add(*d.lib, a, PropertyDef::intProp("count")));
         must(setValue(*d.ctx, "scene.objects[\"a\"].custom[\"count\"].value",
                       PropValue::ofInt(3)));
         return In{{"block", d.ptr(a)}, {"name", text("count")}, {"hardMax", PropValue::ofFloat(2)}};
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

/* A row of a ref table that refers to a block. */
Vector<RefCell> rowsTo(const BlockId &id)
{
  Vector<RefCell> rows;
  rows.append(RefCell(RefKind::Weak)); /* a null one first */
  RefCell c(RefKind::Strong);
  c.target = id;
  rows.append(c);
  return rows;
}

/* An attachment this build can't read, on `h`. */
void attachUnread(AllDoc &d, BlockHandle h, const char *type, BlockHandle target)
{
  OpaqueAttachment o;
  o.typeName = type;
  o.payload.refs = rowsTo(d.idOf(target));
  must(d.lib->attachOpaque(h, std::move(o)));
}

/* The commands of blocks, attachments, drivers, graphs and elements. They can all run in
 * one document, in either order (testTogether). */
std::vector<Case> otherCases()
{
  return {
      /* Of a block whose type this build doesn't have. */
      {kUnlinkBlockRefCommand,
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle, BlockHandle) {
         PlaceholderInfo info;
         info.typeName = "gone.Widget";
         info.name = "widget";
         info.payload.refs = rowsTo(d.idOf(d.unownedObject("rowTarget")));
         Result<BlockHandle> ph =
             d.lib->addPlaceholder({ClientId::of("gone"), d.rt.newLocalId()}, info);
         must(ph.status());
         return In{{"block", d.ptr(*ph)}, {"index", PropValue::ofInt(1)}};
       },
       1},
      {kUnlinkBlockRefCommand,
       [](AllDoc &d, BlockHandle a, BlockHandle, BlockHandle, BlockHandle) {
         attachUnread(d, a, "gone.Notes", d.unownedObject("noteTarget"));
         return In{{"block", d.ptr(a)},
                   {"index", PropValue::ofInt(1)},
                   {"attachment", text("gone.Notes")}};
       },
       1},
      /* Data with a reference that only it holds. */
      {kDetachBlockCommand,
       [](AllDoc &d, BlockHandle, BlockHandle b, BlockHandle, BlockHandle) {
         must(CustomProperties::add(*d.lib, b, PropertyDef::intProp("count")));
         must(CustomProperties::add(
             *d.lib,
             b,
             PropertyDef::pointerProp("other", StructId::of(kSceneObjectStruct))
                 .access(PropAccess::Optional)));
         must(setValue(*d.ctx,
                       "scene.objects[\"b\"].custom[\"count\"].value",
                       PropValue::ofInt(3)));
         must(setValue(*d.ctx,
                       "scene.objects[\"b\"].custom[\"other\"].value",
                       d.ptr(d.unownedObject("propTarget"))));
         return In{{"block", d.ptr(b)}, {"type", text(kCustomPropertiesType)}};
       },
       1},
      {kDetachBlockCommand,
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle c, BlockHandle) {
         attachUnread(d, c, "gone.First", d.geo);
         attachUnread(d, c, "gone.Tags", d.unownedObject("tagTarget"));
         attachUnread(d, c, "gone.Last", d.geo);
         return In{{"block", d.ptr(c)}, {"type", text("gone.Tags")}};
       },
       1},
      /* Two cells of a graph that only the list holds, around another's. */
      {drive::kRemoveDriverCommand,
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle, BlockHandle) {
         Result<BlockHandle> list = newDriverList(*d.lib);
         Result<BlockHandle> g = newGraph(*d.lib, "driver"), o = newGraph(*d.lib, "keep");
         must(list.status());
         must(g.status());
         must(o.status());
         d.unowned.push_back(*g);
         DriverList &l = *DriverList::of(*d.lib, *list);
         for (BlockHandle h : {*g, *o, *g}) {
           must(l.insertCell(*d.lib, *list, d.idOf(h), -1));
         }
         return In{{"graph", d.ptr(*g)}};
       },
       1},
      /* A group node in the middle, with links on both sides; only it holds its graph. */
      {kRemoveGraphNodeCommand,
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle, BlockHandle) {
         const GraphParts &g = d.graphParts();
         return In{{"graph", d.ptr(g.block)}, {"node", PropValue::ofInt(g.group.value)}};
       },
       1},
      {kRemoveGraphLinkCommand,
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle, BlockHandle) {
         const GraphParts &g = d.graphParts();
         return In{{"graph", d.ptr(g.block)}, {"link", PropValue::ofInt(g.plain.value)}};
       },
       0},
      {kRemoveGraphInterfaceCommand,
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle, BlockHandle) {
         const GraphParts &g = d.graphParts();
         return In{{"graph", d.ptr(g.block)}, {"socket", PropValue::ofInt(g.q)}};
       },
       0},
      {kMoveGraphInterfaceCommand,
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle, BlockHandle) {
         const GraphParts &g = d.graphParts();
         return In{{"graph", d.ptr(g.block)},
                   {"socket", PropValue::ofInt(g.t)},
                   {"index", PropValue::ofInt(0)}};
       },
       0},
      /* The new type drops the default. */
      {kSetGraphInterfaceTypeCommand,
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle, BlockHandle) {
         const GraphParts &g = d.graphParts();
         return In{{"graph", d.ptr(g.block)},
                   {"socket", PropValue::ofInt(g.p)},
                   {"type", text("string")}};
       },
       0},
      {kApplyElementDeltaCommand,
       [](AllDoc &d, BlockHandle, BlockHandle, BlockHandle, BlockHandle) {
         return In{{"vector", PropValue::ofVec3(0.1, 0.7, 1.3)},
                   {"symmetry", PropValue::ofBool(true)},
                   {"objects", d.refsTo({d.pointsObject()})}};
       },
       0},
  };
}

PropertyBag inputsOf(
    AllDoc &d, const Case &k, BlockHandle a, BlockHandle b, BlockHandle c, BlockHandle l)
{
  const CommandDef *def = d.rt.ext<CommandRegistry>().find(k.command);
  test_assert(def && def->has(CommandFlags::RerunSafe));
  PropertyBag in = def->newInputs();
  for (const auto &[name, value] : k.inputs(d, a, b, c, l)) {
    must(in.set(name, value));
  }
  return in;
}

/* Each RerunSafe built-in, under the parent: undo and redo (which runs the parent's exec
 * again) give the same document each time. core.property.set is tested so in
 * tests/command/test_command_rerun.cc, through setValueUndo, which is how it is made, and
 * core.graph.node.setValue in tests/graph/test_graph_replace_undo.cc. */
void testMarkedRedoSame()
{
  std::vector<std::string> covered = {kSetPropertyCommand, kSetGraphNodeValueCommand};
  std::vector<Case> all = sceneCases();
  for (Case &k : otherCases()) {
    all.push_back(std::move(k));
  }
  for (const Case &k : all) {
    AllDoc d;
    const BlockHandle a = d.object("a", 1), b = d.object("b", 2), c = d.object("c", 3);
    const BlockHandle l = d.loose("l", double3(4, 0, 0));
    d.select({b});
    PropertyBag in = inputsOf(d, k, a, b, c, l);
    d.keepOthers();
    const std::string before = d.describe();
    Result<PropertyBag> r =
        d.runUnder(*d.rt.ext<CommandRegistry>().find(k.command), std::move(in));
    if (!r.ok()) {
      fprintf(stderr, "%s: %s\n", k.command, r.status().message());
    }
    test_assert(r.ok() && g_execs == 1);
    const std::string after = d.describe();
    if (after == before) {
      fprintf(stderr, "%s changed nothing\n", k.command);
    }
    test_assert(after != before);
    d.cycleTwice(k.command, before, after);
    g_body = nullptr;
    d.history->clear();
    d.lib->forEach([&](BlockHandle, const Datablock &block) {
      test_assert(block.pins(PinKind::History) == 0);
    });
    if (k.freed >= 0) {
      test_assert(d.describe() == after);
      test_assert(*d.lib->collect() == k.freed);
    }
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

/* All of otherCases() in one exec, in both orders: each sees what the ones before left,
 * and on a redo what their undo left. */
void testTogether()
{
  for (const bool reversed : {false, true}) {
    AllDoc d;
    const BlockHandle a = d.object("a", 1), b = d.object("b", 2), c = d.object("c", 3);
    const BlockHandle l = d.loose("l");
    d.select({b});
    std::vector<std::pair<const CommandDef *, PropertyBag>> runs;
    for (const Case &k : otherCases()) {
      const CommandDef *def = d.rt.ext<CommandRegistry>().find(k.command);
      runs.emplace_back(def, inputsOf(d, k, a, b, c, l));
    }
    if (reversed) {
      std::reverse(runs.begin(), runs.end());
    }
    d.keepOthers();
    const std::string before = d.describe();
    g_body = [runs](Context &ctx) {
      for (const auto &[def, in] : runs) {
        CDCC_TRY(ctx.executor()->runSub(ctx, *def, in).status());
      }
      return Status();
    };
    Result<PropertyBag> r = d.ex->run(*d.ctx, *d.parent, d.parent->newInputs());
    if (!r.ok()) {
      fprintf(stderr, "together: %s\n", r.status().message());
    }
    test_assert(r.ok() && d.history->size() == 1);
    const std::string after = d.describe();
    test_assert(after != before);
    d.cycleTwice("together", before, after);
  }
}

/* A redo that fails in the host's write leaves the points where the undo put them, so the
 * next one moves them once, not twice. */
void testFailedRedo()
{
  AllDoc d;
  const BlockHandle h = d.pointsObject();
  const BlockHandle data = d.lib->find(d.obj(h).data.target());
  const CommandDef *def = d.rt.ext<CommandRegistry>().find(kApplyElementDeltaCommand);
  PropertyBag in = def->newInputs();
  must(in.set("vector", PropValue::ofVec3(0, 0, 8)));
  must(in.set("objects", d.refsTo({h})));
  const std::string before = d.describe();
  must(d.runUnder(*def, std::move(in)).status());
  const std::string after = d.describe();
  d.undo();
  int fails = 1;
  d.points(data).onWrite = [&fails]() {
    return fails-- > 0 ? Status::error(StatusCode::Internal, "locked") : Status();
  };
  test_assert(!d.ex->redo(*d.ctx).ok() && d.history->canRedo());
  d.expect(def->name().c_str(), "failed redo", before);
  d.redo();
  d.expect(def->name().c_str(), "redo after it", after);
  d.undo();
  d.expect(def->name().c_str(), "undo", before);
}

/* A host's gather that reads a falloff radius through a datapath: a redo after the radius
 * changed moves the points by the new weights, and says so. */
void testGatherReadsContext()
{
  AllDoc d;
  const BlockHandle h = d.pointsObject();
  const BlockHandle data = d.lib->find(d.obj(h).data.target());
  d.points(data).onGather = [&d, data]() {
    Result<PropValue> radius = getValue(*d.ctx, "radius");
    test_assert(radius.ok());
    d.points(data).weight[1] = radius->asFloat();
  };
  const CommandDef *def = d.rt.ext<CommandRegistry>().find(kApplyElementDeltaCommand);
  PropertyBag in = def->newInputs();
  must(in.set("vector", PropValue::ofVec3(0, 0, 8)));
  must(in.set("objects", d.refsTo({h})));
  const std::string before = d.describe();
  must(d.runUnder(*def, std::move(in)).status());
  const std::string after = d.describe();
  test_assert(d.points(data).pos[1] == double3(0, 1, 10));
  d.undo();
  d.redo();
  test_assert(d.describe() == after && d.warnings.empty());

  d.undo();
  g_radius = 0.5;
  d.redo();
  test_assert(d.points(data).pos[1] == double3(0, 1, 6));
  test_assert(d.warnings.size() == 1 &&
              d.history->lastNotice().find("changed context") != std::string_view::npos);
  d.undo();
  test_assert(d.describe() == before);
}

} // namespace

int main()
{
  testEveryBuiltinDecided();
  testUnmarkedRefused();
  testMarkedRedoSame();
  testTogether();
  testFailedRedo();
  testGatherReadsContext();
  return test_end();
}
