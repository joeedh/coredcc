/* PluginRegistry with plugins that are linked into the test: what is registered, replaced
 * and removed, and that a plugin with anything wrong changes nothing. Nothing is compiled
 * or loaded here, so it runs in every configuration. The files are tests/plugin/compile.
 */
#include "../command/replace_fixture.h"

#include "coredcc/base/kit.h"
#include "coredcc/plugin/registry.h"

test_init;

static_assert(coredcc::detail::isPluginId("mytools"));
static_assert(coredcc::detail::isPluginId("acme.tools_2"));
static_assert(!coredcc::detail::isPluginId(""));
static_assert(!coredcc::detail::isPluginId("a..b"));
static_assert(!coredcc::detail::isPluginId("a."));
static_assert(!coredcc::detail::isPluginId("2a"));
static_assert(!coredcc::detail::isPluginId("My"));

/* The first version of a plugin: Bump adds its input. */
namespace coredcc_plugin_v1 {
struct Bump : AddCount {
  static lbt::Struct<Bump> *defineBindings()
  {
    auto *st = new lbt::Struct<Bump>("test::plugin1::Bump", sizeof(Bump));
    BIND_COMMAND_CORE(st);
    return st;
  }
};
struct Extra : Body {
  static lbt::Struct<Extra> *defineBindings()
  {
    auto *st = new lbt::Struct<Extra>("test::plugin1::Extra", sizeof(Extra));
    BIND_COMMAND_CORE(st);
    return st;
  }
};
/* No undo slot. */
struct NoUndo : Body {
  static lbt::Struct<NoUndo> *defineBindings()
  {
    auto *st = new lbt::Struct<NoUndo>("test::plugin1::NoUndo", sizeof(NoUndo));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};
} // namespace coredcc_plugin_v1

/* The second: Bump has another layout and other inputs. */
namespace coredcc_plugin_v2 {
struct Bump : AddTen {
  static lbt::Struct<Bump> *defineBindings()
  {
    auto *st = new lbt::Struct<Bump>("test::plugin2::Bump", sizeof(Bump));
    BIND_COMMAND_CORE(st);
    return st;
  }
};
} // namespace coredcc_plugin_v2

static_assert(coredcc::detail::inPluginNamespace<coredcc_plugin_v1::Bump>());
static_assert(!coredcc::detail::inPluginNamespace<AddCount>());
static_assert(
    !coredcc::detail::inPluginNamespace<std::vector<coredcc_plugin_v1::Bump>>());

static CommandDef bumpDef(const char *id = "plug.bump")
{
  return CommandDef(id)
      .input(PropertyDef::intProp("amount").defaultValue(PropValue::ofInt(1)))
      .input(PropertyDef::intProp("mem").defaultValue(PropValue::ofInt(0)))
      .input(PropertyDef::enumProp("mode").item("FAST", 0).defaultValue(
          PropValue::ofEnum(0)))
      .output(PropertyDef::intProp("result"));
}

static Status setup1(PluginSetup &p)
{
  CDCC_TRY(p.command<coredcc_plugin_v1::Bump>(bumpDef()));
  return p.command<coredcc_plugin_v1::Extra>(
      CommandDef("plug.extra").input(PropertyDef::intProp("body")));
}

static Status setup2(PluginSetup &p)
{
  CDCC_TRY(p.command<coredcc_plugin_v2::Bump>(
      CommandDef("plug.bump")
          .input(PropertyDef::intProp("tens").defaultValue(PropValue::ofInt(1)))));
  return p.command<coredcc_plugin_v1::Extra>(
      CommandDef("plug.more").input(PropertyDef::intProp("body")));
}

static PluginEntry entryOf(Status (*setup)(PluginSetup &), const char *id = "mytools")
{
  PluginEntry entry;
  entry.host = pluginHostKey();
  entry.id = id;
  entry.setup = setup;
  return entry;
}

static const PluginEntry g_v1 = entryOf(setup1), g_v2 = entryOf(setup2);

struct Plugged : Replacing {
  PluginRegistry &plugins = w.rt.ext<PluginRegistry>();

  const Plugin *add(const PluginEntry &entry, const char *path = "a.dll")
  {
    Result<const Plugin *> r = plugins.add(entry, path);
    if (!r.ok()) {
      fprintf(stderr, "refused: %s\n", r.status().message());
    }
    test_assert(r.ok());
    return r.ok() ? *r : nullptr;
  }
  Status bump(const char *input, int64_t n)
  {
    const CommandDef *def = reg.find("plug.bump");
    PropertyBag in = def->newInputs();
    test_assert(in.set(input, PropValue::ofInt(n)).ok());
    return ex.run(ctx, *def, std::move(in)).status();
  }
};

/* ---- loading, replacing, removing ---- */

static void test_versions()
{
  Plugged s;
  const int64_t start = s.w.tool.count;
  const Plugin *plugin = s.add(g_v1, "one.dll");
  test_assert(plugin && plugin->id == "mytools" && plugin->path == "one.dll");
  test_assert(plugin->loads == 1 && plugin->commands.size() == 2);
  test_assert(s.plugins.size() == 1 && s.plugins.find("mytools") == plugin);
  const Kit *kit = s.rt.kits().find("plugin.mytools");
  test_assert(kit && s.rt.kits().ownerOf<CommandRegistry>("plug.bump") == kit);
  test_assert(s.bump("amount", 3).ok() && s.w.tool.count == start + 3);

  /* The version that is loaded already is left alone. */
  const CommandDef *def = s.reg.find("plug.bump");
  test_assert(s.add(g_v1, "one.dll") == plugin && plugin->loads == 1);
  test_assert(s.reg.find("plug.bump") == def);

  /* The next version: one replaced, one new, one gone. */
  test_assert(s.add(g_v2, "two.dll") == plugin);
  test_assert(plugin->loads == 2 && plugin->path == "two.dll");
  test_assert(plugin->commands == std::vector<std::string>({"plug.bump", "plug.more"}));
  test_assert(def->retired() && !s.reg.find("plug.extra") && s.reg.find("plug.more"));
  test_assert(s.rt.kits().ownerOf<CommandRegistry>("plug.more") == kit);
  test_assert(s.bump("tens", 2).ok() && s.w.tool.count == start + 23);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == start + 3);
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == start);
  test_assert(s.ex.redo(s.ctx).ok() && s.w.tool.count == start + 3);

  /* Back to the first one. */
  test_assert(s.add(g_v1, "one.dll") == plugin && plugin->loads == 3);
  test_assert(s.reg.find("plug.extra") && !s.reg.find("plug.more"));
  test_assert(s.bump("amount", 1).ok() && s.w.tool.count == start + 4);

  test_assert(s.plugins.remove("mytools").ok());
  test_assert(s.plugins.size() == 0 && !s.plugins.find("mytools"));
  test_assert(!s.reg.find("plug.bump") && !s.reg.find("plug.extra"));
  test_assert(s.ex.undo(s.ctx).ok() && s.w.tool.count == start + 3);
  test_assert(s.plugins.remove("mytools").code() == StatusCode::NotFound);
  test_assert(s.plugins.remove("other").code() == StatusCode::NotFound);

  test_assert(s.add(g_v1) && s.plugins.at(0).loads == 4 && s.reg.find("plug.bump"));
  test_assert(s.clean() && s.history.validate().ok());
}

/* A command of the plugin that something else removed comes back with the same version.
 */
static void test_command_gone()
{
  Plugged s;
  s.add(g_v1);
  {
    KitScope scope(s.rt, s.rt.kits().find("plugin.mytools"));
    test_assert(s.reg.remove("plug.bump").ok());
  }
  test_assert(s.add(g_v1)->loads == 2 && s.reg.find("plug.bump"));
  {
    KitScope scope(s.rt, s.rt.kits().find("plugin.mytools"));
    test_assert(s.reg.remove("plug.extra").ok());
  }
  test_assert(s.plugins.remove("mytools").ok() && !s.reg.find("plug.bump"));
  test_assert(s.clean());
}

/* ---- all or nothing ---- */

struct Wrong {
  const char *what; /* in the message */
  StatusCode code;
  Status (*setup)(PluginSetup &);
};

template <class Impl> static Status plus(PluginSetup &p, CommandDef def)
{
  CDCC_TRY(setup1(p));
  return p.command<Impl>(std::move(def));
}

static const Wrong kWrong[] = {
    {"it is broken",
     StatusCode::Internal,
     [](PluginSetup &p) {
       CDCC_TRY(setup1(p));
       return Status::error(StatusCode::Internal, "it is broken");
     }},
    {"the plugin has it twice",
     StatusCode::AlreadyExists,
     [](PluginSetup &p) { return plus<coredcc_plugin_v1::Bump>(p, bumpDef()); }},
    /* An error that the setup function doesn't pass on. */
    {"ids under 'core.' are coredcc's",
     StatusCode::InvalidArgument,
     [](PluginSetup &p) {
       (void)p.command<coredcc_plugin_v1::Bump>(bumpDef("Core.bump"));
       return setup1(p);
     }},
    {"interactive",
     StatusCode::Unsupported,
     [](PluginSetup &p) {
       return plus<coredcc_plugin_v1::Bump>(
           p, std::move(bumpDef("plug.drag").flags(CommandFlags::Interactive)));
     }},
    {"undo",
     StatusCode::TypeMismatch,
     [](PluginSetup &p) {
       return plus<coredcc_plugin_v1::NoUndo>(p, CommandDef("plug.noUndo"));
     }},
    {"not a dotted identifier",
     StatusCode::InvalidArgument,
     [](PluginSetup &p) {
       return plus<coredcc_plugin_v1::Bump>(p, bumpDef("plug.a b"));
     }},
    /* Another kit's, and one that no kit has. */
    {"another.command",
     StatusCode::AlreadyExists,
     [](PluginSetup &p) {
       return plus<coredcc_plugin_v1::Bump>(p, bumpDef("another.command"));
     }},
    {"already registered",
     StatusCode::AlreadyExists,
     [](PluginSetup &p) {
       return plus<coredcc_plugin_v1::Bump>(p, bumpDef("test.add"));
     }},
    {"gave no command",
     StatusCode::InvalidArgument,
     [](PluginSetup &) { return Status(); }},
};

static void test_all_or_nothing()
{
  for (const bool loaded : {false, true}) {
    for (const Wrong &wrong : kWrong) {
      Plugged s;
      KitDef other("other");
      other.registerFn([](Runtime &rt) {
        return addNativeCommand<AddTen>(rt, CommandDef("another.command")).status();
      });
      test_assert(s.rt.kits().add(std::move(other)).ok());
      if (loaded) {
        s.add(g_v2, "two.dll");
      }
      const int kits = s.rt.kits().size(), commands = int(s.reg.size());
      const CommandDef *before = s.reg.find("plug.bump");

      const PluginEntry entry = entryOf(wrong.setup);
      const Status refused = s.plugins.add(entry, "wrong.dll").status();
      if (refused.code() != wrong.code || !hasMsg(refused, wrong.what)) {
        fprintf(stderr, "'%s': %s\n", wrong.what, refused.message());
        test_assert(false);
      }
      test_assert(hasMsg(refused, "plugin 'mytools'"));
      test_assert(s.rt.kits().size() == kits && int(s.reg.size()) == commands);
      test_assert(s.reg.find("plug.bump") == before && s.plugins.size() == int(loaded));
      if (loaded) {
        test_assert(s.plugins.at(0).path == "two.dll" && s.plugins.at(0).loads == 1);
        test_assert(!before->retired() && s.bump("tens", 1).ok());
      }
      /* Corrected, it loads. */
      test_assert(s.add(g_v1)->loads == int(loaded) + 1 && s.bump("amount", 1).ok());
      test_assert(s.clean());
    }
  }
  Plugged s;
  for (const char *id : {"", "My", "a.", "a b"}) {
    test_assert(s.plugins.add(entryOf(setup1, id), "a.dll").status().code() ==
                StatusCode::InvalidArgument);
  }
  /* Two plugins can't have one command. */
  s.add(g_v1);
  const PluginEntry second = entryOf(setup1, "second");
  const Status refused = s.plugins.add(second, "b.dll").status();
  test_assert(refused.code() == StatusCode::AlreadyExists);
  test_assert(hasMsg(refused, "belongs to the kit 'plugin.mytools'"));
  test_assert(!s.rt.kits().find("plugin.second") && s.clean());
}

/* ---- when it can't be done now, and strict mode ---- */

static void test_busy()
{
  Plugged s;
  s.add(g_v1);
  g_bodies[0] = [](Context &c) {
    PluginRegistry &plugins = c.runtime().ext<PluginRegistry>();
    test_assert(plugins.add(g_v2, "b.dll").status().code() == StatusCode::Busy);
    test_assert(plugins.add(g_v1, "a.dll").status().code() == StatusCode::Busy);
    test_assert(plugins.remove("mytools").code() == StatusCode::Busy);
    if (PluginRegistry::supported().ok()) {
      test_assert(plugins.load("none.dll").status().code() == StatusCode::Busy);
    }
    return Status();
  };
  test_assert(s.run(s.plain, 0).ok());
  test_assert(s.plugins.at(0).loads == 1 && s.add(g_v2)->loads == 2 && s.clean());
}

static void test_strict()
{
  Plugged s;
  s.rt.kits().setStrict();
  s.add(g_v1);
  s.add(g_v2);
  test_assert(s.plugins.remove("mytools").ok());
  s.add(g_v1);
  test_assert(s.bump("amount", 1).ok() && s.clean());
}

/* Whether this test's image has a build id depends on how it was built. */
static void test_supported()
{
  Plugged s;
  const Status supported = PluginRegistry::supported();
  test_assert(supported.ok() == !pluginHostBuildId().empty());
  const Status refused = s.plugins.load("no such file.dll").status();
  if (supported.ok()) {
    test_assert(refused.code() == StatusCode::NotFound);
    test_assert(hasMsg(refused, "no such file.dll.build"));
  } else {
    test_assert(refused.code() == StatusCode::Unsupported);
    test_assert(hasMsg(refused, "C++ plugins"));
  }
  test_assert(s.plugins.size() == 0 && s.clean());
}

int main()
{
  test_versions();
  test_command_gone();
  test_all_or_nothing();
  test_busy();
  test_strict();
  test_supported();
  return test_end();
}
