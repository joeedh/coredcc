# C++ plugins

A plugin is a few C++ functions, compiled into a DLL of their own and loaded while a host runs. It has commands, and
[parts](#parts): things that a library of the host offers, such as nodes of its graphs. A better version can take its place
without losing the document or its undo history. [The plan](plans/2026-12-26-cpp-plugins.md) describes the
design and explains the reasons for it. For the design of the parts, see forgedcc's
`docs/plans/2026-12-31-plugin-graph-nodes.md`.

- **Where it works:** on Windows, for a host image that was built with clang-cl in RelWithDebInfo, on the machine that
  built it. Every other build says why not: `plugins(ctx).reason`, and `Unsupported` from `loadPlugin`.
- **A plugin can do anything the process can.** There is no sandbox. A mistake in it can end the process.
- **A saved document may need a plugin that has parts** (the owner's decision, 2026-12-31).
  - A document never needs a plugin that has only commands. One with nodes of a plugin's types does.
  - Without the plugin it still opens and saves without losing anything, but its nodes have no type
    ([what they keep](replacing-node-types.md#what-nodes-keep)).
  - The file has neither the plugin nor its source, so keep the source.

## Writing a plugin
One `.cc` file, or a folder of `.cc` and `.cpp` files (those in folders inside it aren't compiled):

```cpp
#include "coredcc/plugin/plugin.h"
#include "litestl/binding/binding.h"

namespace COREDCC_PLUGIN_NAMESPACE {

using namespace coredcc;

struct Raise {
  int64_t before = 0;
  Status canRun(Context &) const { return Status(); }
  Status exec(Context &ctx)
  {
    const Result<PropValue> level = getValue(ctx, "tool.level");
    if (!level.ok()) {
      return level.status();
    }
    before = level->asInt();
    return setValue(ctx, "tool.level", PropValue::ofInt(before + ctx.inputs()->get("by")->asInt()));
  }
  void undo(Context &ctx) { setValue(ctx, "tool.level", PropValue::ofInt(before)).ignore(); }
  uint64_t byteSize() const { return sizeof(*this); }
  void discard() {}
  static litestl::binding::types::Struct<Raise> *defineBindings()
  {
    auto *st = new litestl::binding::types::Struct<Raise>("mytools::Raise", sizeof(Raise));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};

Status setup(PluginSetup &p)
{
  return p.command<Raise>(CommandDef("mytools.raise")
                              .uiName("Raise")
                              .input(PropertyDef::intProp("by").defaultValue(PropValue::ofInt(1))));
}

} // namespace COREDCC_PLUGIN_NAMESPACE

COREDCC_PLUGIN("mytools", setup)
```

- **`COREDCC_PLUGIN("id", setup)`** comes once, outside every namespace. The id is dotted lower case, as a
  [kit's](kits.md) is. It says which plugin a later version replaces.
- **Everything of the plugin's own goes into `COREDCC_PLUGIN_NAMESPACE`,** in each of its files and headers.
  `buildPlugin` gives it another name in each build, because coredcc tells C++ types apart by name. A command class
  outside of it doesn't compile. The name given to `Struct` may stay the same.
- **The setup function** gives the commands to `PluginSetup::command<Class>(def)` and everything else to functions of the
  libraries that offer [parts](#parts). It returns an error to refuse to load. Nothing is registered until it has returned.
- A plugin must register **at least one command or one thing in a part**.
- A command must not have the flag `Interactive`. A command's id must not start with `core.`. A command must not
  use an id that something else has already registered.
- **Plugin code can't use exceptions or RTTI,** because the host is built without them. Warnings are reported
  and don't fail the build.

### Don't
A running command can reach the Runtime through its context. Nothing stops it from doing these, which break later:
- **Register anything there:** block types, interfaces, node types. It would belong to no plugin, so the plugin's next version can't replace it.
  Only what the setup function gives is the plugin's.
- **Make a Runtime extension or an interface of the plugin's own.** They would keep an old version's layout.
- **Keep threads or timers running,** or keep pointers into the document between runs.
- **Keep data in global variables** for the next version: each version has its own.

## Building
`buildPlugin` is an entry point of its own in the TypeScript library, `bind/ts/plugin_build/index.ts`, since it needs Node's modules. It
needs no loaded coredcc, so it may run in another process than the one that loads.

```ts
const description = await readBuildDescription(file) // the host says which file
const build = await buildPlugin(description, {path: 'plugins/mytools.cc', folder: buildsFolder})
if (build.ok) loadPlugin(ctx, build.dll)
else for (const d of build.diagnostics) console.log(d.file, d.line, d.column, d.severity, d.text)
```

- **Options:**
  - `path`: the file or folder;
  - `folder`: where builds are kept;
  - `id`: refuse a plugin with another id;
  - `optimize`: the host's own optimization, for work on large data. Without it the plugin isn't optimized;
  - `kits`: whose build handlers to use (all of them, unless given);
  - `signal`: ends the compiler and everything it started, and rejects the promise.
- **An error in the plugin is in the result.** It throws for wrong options, a missing file and a compiler that can't be started.
- **The first build after each build of the host** also makes a precompiled header (about 35 MB, and another one for `optimize`).
- **Builds are kept** under a hash of the sources, every header they read, the flags and the host's build. An unchanged plugin isn't
  compiled again. coredcc deletes the plugin builds that belong to another build of the host (and the builds
  that nothing has used for 30 days).
- **"This header changed after ... was built":** the plugin includes a header of the host that isn't what the host was compiled
  with. The layouts might differ, which would corrupt memory. Build the host again and start it again.
- **No debug information** is made for a plugin.

### Build handlers
A kit with headers of its own registers what its plugins need, once for the process:

```ts
addPluginBuildHandler('acme.mesh', {
  headers: ['acme/mesh/plugin.h'], // into the precompiled header
  includes: [], definitions: {}, libraries: [],
})
```

- The host's own include folders and flags are there already, and so are the symbols that its image exports.
- It returns a function that takes the handler back.

## Loading
- **`loadPlugin(ctx, dll)`** (C++ `PluginRegistry::load`, `plugin/registry.h`) loads a plugin, or replaces the version that is loaded:
  commands that both have are replaced, new ones added, and those that it lacks removed. Parts go the same way. What this does
  to the history is in [embedding](embedding.md#replacing-and-removing-commands), and for node types in
  [replacing node types](replacing-node-types.md).
- **A load applies the whole plugin or none of it.** coredcc first checks all commands and parts. A plugin that
  is refused changes nothing and can be corrected and loaded again.
- **`Busy`** while a command runs, a group is open or a graph evaluates. A part may have reasons of its own.
- **The build id is compared first,** from the file `<dll>.build`, before any of the plugin's code runs. Keep the two files together.
- **A static initializer that crashes** is an error, since Windows catches it. One that calls `abort` ends the process.
- **`removePlugin(ctx, id)`** removes the commands and parts. The steps of the commands can still be undone.
- **`plugins(ctx)`** lists what is loaded, and whether this host can load any. Each plugin has its `commands` (ids) and its `parts`,
  each with a `name` such as `acme.brushes` and its `items`, the names of what it has.
- **Loading and removing are not undo steps.**
- **Each plugin is the kit `plugin.<id>`,** which owns its commands and what its parts register, and stays when the plugin is removed.
- **coredcc doesn't free replaced or removed definitions right away.** coredcc retires the old commands, node
  types and structs and keeps them until the Runtime ends, because something may still point to them. Code is
  never taken out of the process. So each version costs its memory (a few hundred KB) until the process ends,
  which is fine for corrections by hand but not for thousands of versions.
- **Generated TypeScript types** don't have a plugin's commands. Run them by id, or generate from `apiCatalog` again.

## Parts
A part is one kind of thing that plugins can have besides commands. coredcc offers none itself. A library that the host links offers
one with a class (`PluginPart`, `plugin/part.h`) and functions that a plugin's setup function calls:

```cpp
// acme/plugin_brushes.h, for plugins
coredcc::Status pluginBrush(coredcc::PluginSetup &p, Brush brush);

// acme/plugin_brushes.cc
class BrushPart : public coredcc::PluginPart {
public:
  static constexpr const char *kPartName = "acme.brushes";
  Status add(const std::string &plugin, Brush brush); // keeps it, or says what is wrong with it
  std::vector<std::string> items() const override;
  Status checkApply(const PluginPartContext &cx, const PluginPart *loaded) override;
  Status apply(const PluginPartContext &cx, const PluginPart *loaded) override;
  bool isThere(const PluginPartContext &cx) const override;
  Status checkRemove(const PluginPartContext &cx) const override;
  void remove(const PluginPartContext &cx) override;
};

Status pluginBrush(PluginSetup &p, Brush brush)
{
  Result<BrushPart *> part = p.part<BrushPart>(); // the plugin's one, made at the first call
  return part.ok() ? p.keepError((*part)->add(p.id(), std::move(brush))) : part.status();
}
```

- **Loading a plugin** calls, in this order:
  1. `checkApply` of each part of the new version, and `checkRemove` of each loaded part that the new version lacks. The commands are checked too. Any error refuses the
     plugin, and nothing has changed;
  2. `remove` of the parts that the new version lacks;
  3. adding, replacing and removing commands, and then `apply` of each part, in the order of the setup function.
- **Removing a plugin** calls `checkRemove` of all parts and then `remove`, the last part first.
- **`loaded`** is the part of the version that is loaded, or null. It is of the same class, so a `static_cast` is safe: a part of another class with the same
  name is refused.
- **`checkApply` has to find everything that could go wrong in `apply`.** If `apply` fails even though
  `checkApply` succeeded, coredcc can keep neither the old version nor the new version. coredcc removes both
  versions, and the error says so. For that reason `remove` must skip anything that isn't registered.
- **Add or replace?** Ask `cx.owns<Registry>(name)`, in `checkApply` and in `apply`. For node types:
  ```cpp
  CDCC_TRY(cx.checkNotOthers<NodeTypeRegistry>(name, "node '" + name + "'"));
  CDCC_TRY(cx.owns<NodeTypeRegistry>(name) ? types.checkReplaceType(def) : types.checkDef(def));
  ```
  - `cx.kit` is null in the first check of a plugin, because its kit is made only when nothing is wrong. The registries' checks
    work then too, in strict mode as well.
  - Don't ask whether the entry exists: in that first check `checkReplaceType` would accept a type that no kit owns, and `apply` couldn't replace it.
- **Names:** let each begin with the plugin's id (`p.id()`) and a dot. The plugins `my` and `my.tools` could still both want `my.tools.fin`;
  `checkNotOthers` refuses the second and names the first. Nothing is checked between two parts of one plugin, or between a part and
  the commands, so two parts must not register the same entry.
- **Keep the class in a `.cc` file of the library.** Then its virtual functions are the host's, and not a copy that was compiled into the plugin. A class
  in the plugin's own namespace doesn't compile.
- **A part may keep functions and objects of the plugin.** Their code stays in the process.
- **When it is destroyed:** after the next version's `apply`, or after `remove`. Leave no pointers to it behind. The part of a plugin that is still loaded when the Runtime
  ends is destroyed without `remove`, perhaps after the registries, so its destructor must not use the Runtime.

`tests/plugin/test_plugin_parts.cc` has a whole one, for node types.

## For a host
- **The image has to be a DLL (or a `.node` file) that exports its symbols** and has an import library.
  `WINDOWS_EXPORT_ALL_SYMBOLS` does both for a shared library. A CMake `MODULE` gets neither from it, so make the `.def` file
  with `cmake -E __create_def`, and name the import library yourself.
- **Link `coredcc_plugin`** (`coredcc_bind` does), and call this after the target is made. coredcc's own CMake defines it:
  ```cmake
  coredcc_plugin_host(my_host NAME "My Host" FLAGS_FROM my_host main.cc)
  ```
  The arguments are explained in `cmake/CoredccPluginHost.cmake`.
- **What it does after each link:** it writes `<image>.plugin-host.json`, the build description, and a new build id into both. The description has the
  compiler, the flags of the file named by `FLAGS_FROM`, and the hash of every header that the image was compiled with, from ninja's
  records. It has local paths, so leave it in the build folder.
- **How long it takes:** about 0.5 s for a host of 624 object files and 866 headers. After CMake has changed ninja's manifest it takes about 3 s, once.
  - **Kept between links:** the list of the image's object files and the command that has the flags, in `<description>.manifest`. They depend only on
    the manifest and count only while a hash of its contents is the same. Deleting the file is safe.
  - **coredcc keeps no information about headers between links.** Each link reads every header again, and
    ninja's records of which object read which.
- **No description is written if a header changed while the build ran.** The build passes with a message, and the image refuses plugins until
  it is built again.
- **The build fails above 50,000 exported symbols.** A DLL holds 65,535.
- **Load the image under the name it was linked with.** Otherwise the plugin would get a second copy of it, which `loadPlugin` refuses.
- **Give `buildPlugin` one folder for each image,** used for nothing else.
- **To load plugins again after a restart,** call `buildPlugin` and `loadPlugin` for each. An unchanged one takes a few milliseconds.

## Tests
- `test_plugin_registry`: registering, replacing and refusing, with plugins linked into the test. It runs in every configuration.
- `test_plugin_parts`: the same for parts, with one for node types and undo of a node's values across versions.
- `plugin_build` (`tests/plugin/compile`): compiles and loads real plugins, with the tests' shared library as the host's image. Only in
  RelWithDebInfo with clang-cl. It needs Node, without `npm ci`.
- `plugin_host_step` (`tests/plugin/compile/plugin_host.test.mjs`): the step after a host's link, with the real ninja and a project of two small
  files: what it keeps, and that it finds each changed header. In RelWithDebInfo with clang-cl.
- `tests/wasm/plugin.test.ts`: the answers of a host that can't load plugins.
