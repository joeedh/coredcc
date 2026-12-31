# C++ plugins

A plugin is a few C++ functions, compiled into a DLL of their own and loaded as commands while a host runs. A better
version can take its place without losing the document or its undo history. The design, and why it is so, is in
[the plan](plans/2026-12-26-cpp-plugins.md).

- **Where it works:** on Windows, for a host image that was built with clang-cl in RelWithDebInfo, on the machine that
  built it. Every other build says why not: `plugins(ctx).reason`, and `Unsupported` from `loadPlugin`.
- **A plugin can do anything the process can.** There is no sandbox. A mistake in it can end the process.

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
- **The setup function** gives the commands to `PluginSetup::command<Class>(def)`, and returns an error to refuse to load.
  Nothing is registered until it has returned.
- **Not allowed for a command:** the flag `Interactive`, an id under `core.`, and an id that something else registered.
- **No exceptions and no RTTI,** as in the host. Warnings are reported and don't fail the build.

### Don't
A running command can reach the Runtime through its context. Nothing stops it from doing these, which break later:
- **Register anything there:** block types, interfaces, node types. It would belong to no plugin, so the plugin's next version can't replace it.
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
  compiled again. Builds for another build of the host, and those not used for 30 days, are deleted.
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
  commands that both have are replaced, new ones added, and those that it lacks removed. What this does to the history is in
  [embedding](embedding.md#replacing-and-removing-commands).
- **All or nothing.** Everything is checked first. A plugin that is refused changes nothing and can be corrected and loaded again.
- **`Busy`** while a command runs, a group is open or a graph evaluates.
- **The build id is compared first,** from the file `<dll>.build`, before any of the plugin's code runs. Keep the two files together.
- **A static initializer that crashes** is an error, since Windows catches it. One that calls `abort` ends the process.
- **`removePlugin(ctx, id)`** removes the commands. Their steps can still be undone.
- **`plugins(ctx)`** lists what is loaded, and whether this host can load any.
- **Each plugin is the kit `plugin.<id>`,** which owns its commands, and stays when the plugin is removed.
- **Code is never taken out of the process.** Each version costs its memory (a few hundred KB) until the process ends.
- **Generated TypeScript types** don't have a plugin's commands. Run them by id, or generate from `apiCatalog` again.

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
  - **Never kept:** anything about a header. Each link reads every header again, and ninja's records of which object read which.
- **No description is written if a header changed while the build ran.** The build passes with a message, and the image refuses plugins until
  it is built again.
- **The build fails above 50,000 exported symbols.** A DLL holds 65,535.
- **Load the image under the name it was linked with.** Otherwise the plugin would get a second copy of it, which `loadPlugin` refuses.
- **Give `buildPlugin` one folder for each image,** used for nothing else.
- **To load plugins again after a restart,** call `buildPlugin` and `loadPlugin` for each. An unchanged one takes a few milliseconds.

## Tests
- `test_plugin_registry`: registering, replacing and refusing, with plugins linked into the test. It runs in every configuration.
- `plugin_build` (`tests/plugin/compile`): compiles and loads real plugins, with the tests' shared library as the host's image. Only in
  RelWithDebInfo with clang-cl. It needs Node, without `npm ci`.
- `plugin_host_step` (`tests/plugin/compile/plugin_host.test.mjs`): the step after a host's link, with the real ninja and a project of two small
  files: what it keeps, and that it finds each changed header. In RelWithDebInfo with clang-cl.
- `tests/wasm/plugin.test.ts`: the answers of a host that can't load plugins.
