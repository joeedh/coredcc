/* The parts of a plugin (plugin/part.h), with two that only this test has: node types of
 * the compiled kind test.shader, and "marks", which do what the test wants. The plugins
 * are linked into the test, as in test_plugin_registry.cc.
 */
#include "../graph/replace_types_fixture.h"

#include "coredcc/base/kit.h"
#include "coredcc/bind/plugin_facades.h"
#include "coredcc/plugin/registry.h"

#include <algorithm>

test_init;

using namespace fixture;

namespace {

/* How many parts there are, and what was done to marks. */
int g_parts = 0;
std::string g_log;

struct Counted {
  Counted()
  {
    g_parts++;
  }
  Counted(const Counted &) = delete;
  ~Counted()
  {
    g_parts--;
  }
};

bool has(const std::vector<std::string> &list, const std::string &name)
{
  return std::find(list.begin(), list.end(), name) != list.end();
}

/* ---- the library that offers node types ---- */

class NodesPart : public PluginPart {
public:
  static constexpr const char *kPartName = "test.nodes";

  Status add(const std::string &plugin, NodeTypeDef def)
  {
    const std::string name = def.name().c_str();
    if (!name.starts_with(plugin + ".")) {
      return Status::error(
          StatusCode::InvalidArgument,
          ("node '" + name + "': its name has to start with '" + plugin + ".'").c_str());
    }
    names_.push_back(name);
    defs_.push_back(std::move(def));
    return Status();
  }
  std::vector<std::string> items() const override
  {
    return names_;
  }
  Status checkApply(const PluginPartContext &cx, const PluginPart *loaded) override
  {
    const NodeTypeRegistry &types = cx.rt.ext<NodeTypeRegistry>();
    for (size_t i = 0; i < defs_.size(); i++) {
      CDCC_TRY(
          cx.checkNotOthers<NodeTypeRegistry>(names_[i], "node '" + names_[i] + "'"));
      CDCC_TRY(cx.owns<NodeTypeRegistry>(names_[i]) ? types.checkReplaceType(defs_[i])
                                                    : types.checkDef(defs_[i]));
    }
    for (const std::string &name : goneFrom(cx, loaded)) {
      CDCC_TRY(types.checkRemove(name));
    }
    return Status();
  }
  Status apply(const PluginPartContext &cx, const PluginPart *loaded) override
  {
    NodeTypeRegistry &types = cx.rt.ext<NodeTypeRegistry>();
    for (const std::string &name : goneFrom(cx, loaded)) {
      CDCC_TRY(types.remove(name));
    }
    for (size_t i = 0; i < defs_.size(); i++) {
      CDCC_TRY(cx.owns<NodeTypeRegistry>(names_[i])
                   ? types.replace(std::move(defs_[i])).status()
                   : types.add(std::move(defs_[i])).status());
    }
    defs_.clear();
    return Status();
  }
  bool isThere(const PluginPartContext &cx) const override
  {
    return std::all_of(names_.begin(), names_.end(), [&](const std::string &name) {
      return cx.owns<NodeTypeRegistry>(name);
    });
  }
  Status checkRemove(const PluginPartContext &cx) const override
  {
    for (const std::string &name : names_) {
      if (cx.owns<NodeTypeRegistry>(name)) {
        CDCC_TRY(cx.rt.ext<NodeTypeRegistry>().checkRemove(name));
      }
    }
    return Status();
  }
  void remove(const PluginPartContext &cx) override
  {
    for (const std::string &name : names_) {
      if (cx.owns<NodeTypeRegistry>(name)) {
        test_assert(cx.rt.ext<NodeTypeRegistry>().remove(name).ok());
      }
    }
  }

private:
  /* The types of the loaded version that this one lacks. */
  std::vector<std::string> goneFrom(const PluginPartContext &cx,
                                    const PluginPart *loaded) const
  {
    std::vector<std::string> gone;
    if (loaded) {
      for (const std::string &name : static_cast<const NodesPart *>(loaded)->names_) {
        if (!has(names_, name) && cx.owns<NodeTypeRegistry>(name)) {
          gone.push_back(name);
        }
      }
    }
    return gone;
  }

  Counted counted_;
  std::vector<std::string> names_;
  std::vector<NodeTypeDef> defs_;
};

Status addNode(PluginSetup &p, NodeTypeDef def)
{
  Result<NodesPart *> part = p.part<NodesPart>();
  return part.ok() ? p.keepError((*part)->add(p.id(), std::move(def))) : part.status();
}

/* ---- and the one with marks ---- */

struct Mark {
  std::string name;
  const char *failCheck = nullptr;
  const char *failApply = nullptr;
  /* Read when the loaded part is asked, so that a test can change its mind. */
  const char *const *failRemove = nullptr;
};

Status failing(const char *why)
{
  return why ? Status::error(StatusCode::Busy, why) : Status();
}

class MarksPart : public PluginPart {
public:
  static constexpr const char *kPartName = "test.marks";
  Mark mark;

  std::vector<std::string> items() const override
  {
    return mark.name.empty() ? std::vector<std::string>()
                             : std::vector<std::string>{mark.name};
  }
  Status checkApply(const PluginPartContext &, const PluginPart *) override
  {
    return failing(mark.failCheck);
  }
  Status apply(const PluginPartContext &cx, const PluginPart *loaded) override
  {
    /* The kit's scope is open, and what a part that is gone had is free. */
    test_assert(cx.kit && cx.rt.kits().current() == cx.kit);
    const std::string was =
        loaded ? static_cast<const MarksPart *>(loaded)->mark.name : "nothing";
    g_log += "apply " + mark.name + " over " + was + ";";
    return failing(mark.failApply);
  }
  bool isThere(const PluginPartContext &) const override
  {
    return true;
  }
  Status checkRemove(const PluginPartContext &) const override
  {
    return failing(mark.failRemove ? *mark.failRemove : nullptr);
  }
  void remove(const PluginPartContext &cx) override
  {
    g_log += "remove " + mark.name +
             (cx.rt.ext<NodeTypeRegistry>().find("mat.late") ? " late;" : ";");
  }

private:
  Counted counted_;
};

Status addMark(PluginSetup &p, Mark mark)
{
  Result<MarksPart *> part = p.part<MarksPart>();
  if (!part.ok()) {
    return part.status();
  }
  (*part)->mark = std::move(mark);
  return Status();
}

/* Another library's class with the name of MarksPart. */
class OtherMarks : public MarksPart {};

} // namespace

/* ---- plugins ---- */

namespace coredcc_plugin_parts {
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
    return sizeof(*this);
  }
  void discard()
  {
  }
  static litestl::binding::types::Struct<Nothing> *defineBindings()
  {
    auto *st = new litestl::binding::types::Struct<Nothing>("test::parts::Nothing",
                                                            sizeof(Nothing));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};
} // namespace coredcc_plugin_parts

namespace {

NodeTypeDef shaderNode(const char *name)
{
  NodeTypeDef t(name);
  t.kind(kShaderKind).input(PropertyDef::floatProp("a")).output("value", "float");
  return t;
}

Status addCommand(PluginSetup &p, const char *id)
{
  return p.command<coredcc_plugin_parts::Nothing>(CommandDef(id));
}

/* The plugin is `mat`, since the fixture's node type is mat.brick. */
Status setup1(PluginSetup &p)
{
  test_assert(p.id() == "mat");
  CDCC_TRY(addNode(p, brickV1()));
  CDCC_TRY(addNode(p, shaderNode("mat.early")));
  return addCommand(p, "mat.first");
}
Status setup2(PluginSetup &p)
{
  CDCC_TRY(addCommand(p, "mat.second"));
  CDCC_TRY(addNode(p, brickV2()));
  CDCC_TRY(addMark(p, {.name = "one"}));
  return addNode(p, shaderNode("mat.late"));
}

PluginEntry entryOf(Status (*setup)(PluginSetup &), const char *id = "mat")
{
  PluginEntry entry;
  entry.host = pluginHostKey();
  entry.id = id;
  entry.setup = setup;
  return entry;
}

const PluginEntry g_v1 = entryOf(setup1), g_v2 = entryOf(setup2);

struct PartsDoc : MatDoc {
  PluginRegistry &plugins = rt.ext<PluginRegistry>();
  CommandRegistry &commands = rt.ext<CommandRegistry>();

  PartsDoc() : MatDoc(false)
  {
    g_log.clear();
  }
  const Plugin *load(const PluginEntry &entry)
  {
    const Result<const Plugin *> r = plugins.add(entry, "a.dll");
    if (!r.ok()) {
      printf("refused: %s\n", r.status().toString().c_str());
    }
    test_assert(r.ok());
    return r.ok() ? *r : nullptr;
  }
  void refuses(const PluginEntry &entry, StatusCode code, const char *text)
  {
    const Status s = plugins.add(entry, "wrong.dll").status();
    const bool right = s.code() == code && strstr(s.message(), text) &&
                       strstr(s.message(), "plugin 'mat");
    if (!right) {
      printf("'%s': %s\n", text, s.toString().c_str());
    }
    test_assert(right);
  }
  void unload(const char *id = "mat")
  {
    const Status s = plugins.remove(id);
    if (!s.ok()) {
      printf("remove: %s\n", s.toString().c_str());
    }
    test_assert(s.ok());
  }
  bool owns(const char *type)
  {
    const Kit *kit = rt.kits().find("plugin.mat");
    return kit && types().find(type) && rt.kits().ownerOf<NodeTypeRegistry>(type) == kit;
  }
  /* Everything that a refused plugin mustn't change. */
  std::string state()
  {
    std::string s = g_log + "|" + std::to_string(types().stamp()) + "|" +
                    std::to_string(rt.kits().size()) + "|";
    for (int i = 0; i < types().size(); i++) {
      s += std::string(types().at(i).name.c_str()) + ",";
    }
    for (int i = 0; i < plugins.size(); i++) {
      const Plugin &p = plugins.at(i);
      s += "|" + p.path + std::to_string(p.loads);
      for (const std::string &id : p.commands) {
        s += "," + id + (commands.find(id) ? "" : " gone");
      }
      for (const PluginPartInfo &part : p.parts) {
        s += ";" + part.name;
        for (const std::string &item : part.items) {
          s += "," + item;
        }
      }
    }
    return s + "|" + std::to_string(commands.size()) + "|" + std::to_string(g_parts);
  }
};

/* ---- loading, replacing, removing ---- */

void testVersions(bool strict)
{
  PartsDoc d;
  if (strict) {
    d.rt.kits().setStrict();
  }
  const Plugin *plugin = d.load(g_v1);
  test_assert(plugin && plugin->commands == std::vector<std::string>({"mat.first"}));
  test_assert(plugin->parts.size() == 1 && plugin->parts[0].name == "test.nodes");
  test_assert(plugin->parts[0].items ==
              std::vector<std::string>({"mat.brick", "mat.early"}));
  test_assert(d.owns("mat.brick") && d.owns("mat.early") && !d.owns("mat.sum"));

  /* The version that is loaded already is left alone. */
  const std::string loaded = d.state();
  test_assert(d.load(g_v1) == plugin && d.state() == loaded);

  d.makeNodes();
  const std::string empty = d.text();
  d.write("params.count", PropValue::ofInt(5));
  d.write("params.mode", str("CROSS"));
  d.write("inputs.a", num(4));
  d.write("inputs.old", num(6));
  const std::string full = d.text();
  const NodeType *old = d.node().type();

  /* Other sockets and params; one type more and one less; and a second part. */
  test_assert(d.load(g_v2) == plugin && plugin->loads == 2);
  test_assert(plugin->parts.size() == 2 && plugin->parts[1].name == "test.marks");
  test_assert(d.owns("mat.brick") && d.owns("mat.late") && !d.types().find("mat.early"));
  test_assert(d.node().type() == d.types().find(kMat) && d.node().type() != old);
  test_assert(d.text() == full && g_log == "apply one over nothing;");
  test_assert(d.is(d.path("params.mode"), PropValue::ofEnum(1))); /* CROSS there */
  test_assert(d.is(d.path("inputs.a"), num(4)) && d.is(d.path("inputs.b"), num(5)));
  test_assert(!d.commands.find("mat.first") && d.commands.find("mat.second"));

  /* Undo and redo of what the first version's node got: with the second version, */
  for (int i = 0; i < 4; i++) {
    test_assert(d.undo().ok());
  }
  test_assert(d.text() == empty);
  for (int i = 0; i < 4; i++) {
    test_assert(d.redo().ok());
  }
  test_assert(d.text() == full);

  /* without the plugin, */
  g_log.clear();
  d.unload();
  test_assert(g_log == "remove one late;"); /* the last part first */
  test_assert(d.plugins.size() == 0 && !d.types().find("mat.late"));
  test_assert(!d.node().type() && d.text() == full);
  test_assert(d.undo().ok() && d.undo().ok() && d.redo().ok());
  test_assert(d.plugins.remove("mat").code() == StatusCode::NotFound);

  /* and with the first one again. */
  test_assert(d.load(g_v1) == plugin && plugin->loads == 3 && plugin->parts.size() == 1);
  test_assert(d.redo().ok() && d.text() == full);
  test_assert(d.node().type() == d.types().find(kMat));
  test_assert(d.is(d.path("params.count"), PropValue::ofInt(5)));
  test_assert(d.is(d.path("params.mode"), PropValue::ofEnum(2)));
}

/* A part goes away with the new version, and one takes its place. */
void testPartGoes()
{
  PartsDoc d;
  d.load(g_v2);
  d.makeNodes();
  g_log.clear();
  const PluginEntry onlyMarks =
      entryOf([](PluginSetup &p) { return addMark(p, {.name = "two"}); });
  const Plugin *plugin = d.load(onlyMarks); /* no command either */
  test_assert(plugin->commands.empty() && !d.commands.find("mat.second"));
  test_assert(plugin->parts.size() == 1 && plugin->parts[0].items[0] == "two");
  test_assert(!d.types().find("mat.late") && !d.node().type());
  test_assert(g_log == "apply two over one;" && g_parts == 1);

  g_log.clear();
  d.load(g_v1);
  test_assert(g_log == "remove two;" && d.node().type() && g_parts == 1);

  /* With commands only, nothing is left of them. */
  d.load(entryOf([](PluginSetup &p) { return addCommand(p, "mat.first"); }));
  test_assert(d.plugins.at(0).parts.empty() && !d.types().find(kMat) && g_parts == 0);
}

/* A part without commands is enough, and a part with nothing in it isn't. */
void testNoCommand()
{
  PartsDoc d;
  const PluginEntry nodes = entryOf([](PluginSetup &p) { return addNode(p, brickV1()); });
  const Plugin *plugin = d.load(nodes);
  test_assert(plugin->commands.empty() && d.owns("mat.brick"));
  d.unload();
  d.refuses(entryOf([](PluginSetup &p) { return addMark(p, {}); }),
            StatusCode::InvalidArgument,
            "gave no command, and nothing that a library of the host offers");
  test_assert(g_parts == 0);
}

/* Something else took a node type away: the same version brings it back. */
void testTypeGone()
{
  PartsDoc d;
  d.load(g_v1);
  {
    KitScope scope(d.rt, d.rt.kits().find("plugin.mat"));
    test_assert(d.types().remove("mat.early").ok());
  }
  test_assert(d.load(g_v1)->loads == 2 && d.owns("mat.early"));
  /* Now it is another kit's, which the plugin leaves alone when it goes. */
  {
    KitScope scope(d.rt, d.rt.kits().find("plugin.mat"));
    test_assert(d.types().remove("mat.early").ok());
  }
  test_assert(d.types().add(shaderNode("mat.early")).ok());
  d.refuses(g_v1, StatusCode::AlreadyExists, "mat.early");
  d.unload();
  test_assert(d.types().find("mat.early") && !d.types().find("mat.brick"));
}

/* ---- all or nothing ---- */

struct Wrong {
  StatusCode code;
  const char *text; /* in the message */
  Status (*setup)(PluginSetup &);
};

const Wrong kWrong[] = {
    /* The parts are fine, and a command isn't. */
    {StatusCode::AlreadyExists,
     "'other.command': it belongs to the kit 'other'",
     [](PluginSetup &p) {
       CDCC_TRY(setup2(p));
       return addCommand(p, "other.command");
     }},
    /* The commands and the first part are fine, and the second isn't. */
    {StatusCode::Busy,
     "not now",
     [](PluginSetup &p) {
       CDCC_TRY(setup2(p));
       return addMark(p, {.name = "one", .failCheck = "not now"});
     }},
    {StatusCode::NotFound,
     "no.such",
     [](PluginSetup &p) {
       CDCC_TRY(setup2(p));
       return addNode(p, std::move(shaderNode("mat.odd").output("b", "no.such")));
     }},
    /* A type that is there, and that no kit has. */
    {StatusCode::AlreadyExists,
     "mat.sum",
     [](PluginSetup &p) {
       CDCC_TRY(setup2(p));
       return addNode(p, shaderNode("mat.sum"));
     }},
    /* An error that the setup function ignores. */
    {StatusCode::InvalidArgument,
     "node 'other.node': its name has to start with 'mat.'",
     [](PluginSetup &p) {
       addNode(p, shaderNode("other.node")).ignore();
       return setup2(p);
     }},
    {StatusCode::InvalidArgument,
     "two libraries offer a part named 'test.marks'",
     [](PluginSetup &p) {
       CDCC_TRY(setup2(p));
       p.part<OtherMarks>().status().ignore();
       return Status();
     }},
};

void testAllOrNothing()
{
  for (const bool loaded : {false, true}) {
    for (const Wrong &wrong : kWrong) {
      PartsDoc d;
      KitDef other("other");
      other.registerFn([](Runtime &rt) {
        return addNativeCommand<coredcc_plugin_parts::Nothing>(
                   rt, CommandDef("other.command"))
            .status();
      });
      test_assert(d.rt.kits().add(std::move(other)).ok());
      if (loaded) {
        d.load(g_v1);
      }
      const std::string before = d.state();
      d.refuses(entryOf(wrong.setup), wrong.code, wrong.text);
      test_assert(d.state() == before);
      test_assert(d.load(g_v2)->loads == int(loaded) + 1 && d.owns("mat.late"));
    }
  }
}

/* Two plugins whose ids both fit a name. */
void testTwoPlugins()
{
  PartsDoc d;
  const auto setup = [](PluginSetup &p) {
    return addNode(p, shaderNode("mat.more.fin"));
  };
  d.load(entryOf(setup));
  d.refuses(entryOf(setup, "mat.more"),
            StatusCode::AlreadyExists,
            "node 'mat.more.fin': it belongs to the kit 'plugin.mat'");
  test_assert(!d.rt.kits().find("plugin.mat.more"));
}

/* A part that can't go now: neither for a new version without it nor by remove. */
void testRemoveRefused()
{
  static const char *why = nullptr;
  const PluginEntry entry = entryOf([](PluginSetup &p) {
    CDCC_TRY(addMark(p, {.name = "kept", .failRemove = &why}));
    return setup1(p);
  });
  PartsDoc d;
  d.load(entry);
  why = "it is in use";
  const std::string before = d.state();
  d.refuses(g_v1, StatusCode::Busy, "it is in use");
  const Status s = d.plugins.remove("mat");
  test_assert(s.code() == StatusCode::Busy && strstr(s.message(), "it is in use"));
  test_assert(d.state() == before);
  why = nullptr;
  d.unload();
}

/* The loaded version's part of that name is of another class. */
void testOtherClass()
{
  PartsDoc d;
  d.load(entryOf([](PluginSetup &p) {
    const Result<OtherMarks *> part = p.part<OtherMarks>();
    test_assert(part.ok() && p.part<OtherMarks>().ok());
    (*part)->mark.name = "other";
    return part.status();
  }));
  const std::string before = d.state();
  d.refuses(g_v2, StatusCode::FailedPrecondition, "'test.marks' is another library's");
  test_assert(d.state() == before);
  d.unload();
  d.load(g_v2);
}

/* A part that fails after its check: neither version stays, and it can be loaded again.
 */
void testApplyFails()
{
  const PluginEntry entry = entryOf([](PluginSetup &p) {
    CDCC_TRY(addNode(p, brickV2()));
    CDCC_TRY(addCommand(p, "mat.second"));
    return addMark(p, {.name = "bad", .failApply = "a mistake"});
  });
  for (const bool loaded : {false, true}) {
    PartsDoc d;
    const int types = d.types().size(), commands = int(d.commands.size());
    if (loaded) {
      d.load(g_v1);
      d.makeNodes();
    }
    g_log.clear();
    d.refuses(entry, StatusCode::Busy, "a mistake. The checks before didn't find this");
    test_assert(g_log == "apply bad over nothing;remove bad;");
    test_assert(d.types().size() == types && int(d.commands.size()) == commands);
    test_assert(d.plugins.size() == 0 && g_parts == 0);
    test_assert(d.load(g_v1)->loads == int(loaded) + 1 && d.owns("mat.early"));
    test_assert(!loaded || d.node().type());
  }
}

/* What scripts see. */
void testList()
{
  PartsDoc d;
  d.load(g_v2);
  const script::StringResult list = script::pluginList(d.ctx);
  test_assert(list.status.ok());
  const char *expected =
      "\"commands\":[\"mat.second\"],\"parts\":[{\"name\":\"test.nodes\",\"items\":"
      "[\"mat.brick\",\"mat.late\"]},{\"name\":\"test.marks\",\"items\":[\"one\"]}],"
      "\"loads\":1";
  if (!strstr(list.value.c_str(), expected)) {
    printf("%s\n", list.value.c_str());
    test_assert(false);
  }
}

} // namespace

int main()
{
  testVersions(false);
  testVersions(true);
  testPartGoes();
  testNoCommand();
  testTypeGone();
  testAllOrNothing();
  testTwoPlugins();
  testRemoveRefused();
  testOtherClass();
  testApplyFails();
  testList();
  /* The parts of a plugin that is still loaded go with the Runtime. */
  test_assert(g_parts == 0);
  return test_end();
}
