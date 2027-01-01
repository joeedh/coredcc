# C++ plugins

- **Status:** draft 2, 2026-12-26, after one pressure test (section 12). Approved by the owner on 2026-12-26, with all four
  recommendations of section 11. All five stages are built (sections 13 to 17), and the trial with a model worked (section 18).
- Plugins let an agent write a few C++ functions, which the running forgedcc compiles and loads. The agent then uses the functions as commands.
  The agent can later replace the functions with a better version, without losing the document or its undo history.
- **Written by** `forge-planner`, from the owner's outline of 2026-12-22 (strategy, [§10](strategy/10-agents.md)) and an experiment in forgedcc
  (pull request 105, `docs/research/2026-12-25-cpp-plugin-experiment.md`, "the experiment" below).
- Code was read at coredcc `45e2556` and forgedcc `15cebe6`.

## 1. Why
- **Scripts can't edit topology finely.** No command adds a vertex, and the owner decided that scripts won't do it. Plugins are where that work goes.
- **Missing functions can be tried at once.** What proves useful moves into UberTopo, where an operator has the same shape: a C++ function with a thin command.

**Decided by the owner**
- coredcc gets an API that takes a path to a plugin's sources and compiles them, with the compiler that built the host (2026-12-22).
- A plugin uses the host's C++ API directly. There is no C API in between (2026-12-22).
- Kits register build handlers with that API (2026-12-22).
- A plugin can be unloaded or replaced (2026-12-22).
- Models don't ask for permission to use plugins (2026-12-25).

**The experiment showed**
- An UberTopo operator was compiled against a running `forgedcc.node`, loaded in 2 to 5 ms and replaced. The steps of both versions were undone and redone.
- Undoing a step crashes when the image that made it was taken out of the process. Keeping an image costs about 220 KB.
- Compiling one plugin takes 11.6 s with optimization and 6.5 s without, on an idle machine. Linking takes under a second.
  - The pressure test got it down to 3.3 s, without optimization and with a precompiled header (section 4).

## 2. What a user gets
In the headless mode, and as tools of the MCP server:

| Method | What it does |
|---|---|
| `plugin.load` (`path` or `code`, `id?`, `optimize?`) | Compiles the plugin if its sources changed, loads it, or puts it in place of the version that is loaded. Gives its commands with their inputs, or the compiler's errors with file and line |
| `plugin.list` | The loaded plugins: id, path, commands, number of loads |
| `plugin.remove` (`id`) | Its commands are gone. Undoing what they did still works |
| `plugin.info` | Whether plugins work here and if not why, the folders with the headers, and an example's source |

- **A plugin's commands are ordinary commands:** `catalog` lists them, and `command.run`, scripts and undo use them as any other.
- **A mistake in a plugin can end forgedcc's worker process.** The session survives, as it does after any crash: the document comes back as it was after the last
  successful request, without its undo history. The plugins are loaded again first. If a plugin crashes while forgedcc is loading the plugin, forgedcc does not load that plugin, and a notice tells the client.
- **A saved document never needs a plugin,** because a plugin of this version has only commands.
  (Replaced 2026-12-31 by forgedcc's `docs/plans/2026-12-31-plugin-graph-nodes.md`: a document may have nodes of a
  plugin's types, and keeps them without the plugin; [replacing node types](../replacing-node-types.md).)

A plugin is either one `.cc` file or a folder of `.cc` files:
```cpp
#include "coredcc/plugin/plugin.h"
#include "ubertopo/dcc/complex_ops.h"

namespace COREDCC_PLUGIN_NAMESPACE {

struct Poke : ubertopo::dcc::EditCommand<double, Poke> { /* as in UberTopo */ };

coredcc::Status setup(coredcc::PluginSetup &p)
{
  coredcc::CommandDef def("mytools.poke");
  def.uiName("Poke").input(/* ... */);
  return p.command<Poke>(std::move(def));
}

} // namespace COREDCC_PLUGIN_NAMESPACE
COREDCC_PLUGIN("mytools", setup)
```
- **The namespace is another one for each build.** coredcc knows a C++ type by its name. Without this, a new version's type is taken for the old one's, and
  code reads an object of another layout. `command<Impl>` doesn't compile for a type outside it.

**Not in this plan**
- Block, attachment, node, tool, struct and column types from a plugin. Documents hold their data, so replacing and removing them is a much harder problem.
- Interactive commands from a plugin.
- Plugins on a machine that didn't build forgedcc, and other compilers than clang (section 8).
- Loading plugins by themselves when a session starts.
- Replacing commands that are written in a script. Section 3 makes it possible, and it can follow as a small step.

## 3. coredcc: replacing and removing commands
Today a registry can only add, and a record in the history keeps a pointer to its `CommandDef`.

- **`CommandRegistry::replace(def)`** makes the checks of `add`, and puts the new def at the old one's place. **`remove(id)`** takes it out of the lists.
  - The registry **retires** the old def: the registry keeps the old def until the Runtime ends and marks the old def as retired. So the pointers in history records stay valid, and an old undo step still shows the name
    of its command and the inputs that the command ran with.
  - Each def has a **generation,** counted for each id and also across removals.
  - Both are refused as `Busy` while a command or a graph evaluation runs, while a group is open, and during an interactive command.
  - Only the kit that owns a command may replace or remove the command, and that kit's registration scope has to be open. A removal gives up the ownership, so that a plugin with another id can take the command over.
  - Aliases go on pointing to the id.
- **Implementations:** `addNativeCommand` registers `<id>#impl`, and a name can't be registered twice. From generation 2 on it is `<id>#impl@<generation>`. Old tables stay.
- **What an old step can still do:**

  | | After its command was replaced or removed |
  |---|---|
  | Undo, and redo through a `redo` slot | Works, with the old code. This is why images stay (section 4) |
  | Redo by running `exec` again | Works, unless a sub-command that it would run again has been replaced or removed since, also one that failed in the first run. Then it is refused before anything changes: the new code would give another result |
  | `rerunHead` | Refused, with a message that the command was replaced. Also refused if the old run couldn't be put back after a failure, because a sub-command of it was replaced |
  | Folding a new step into it | Never: `tryFold` refuses two defs of which one is retired. Without that, new code reads an old object |
  | Running the old def | Refused: look the command up again |

- **Last-used values** (`LastUsedStore`) have a bag in the old def's shape, and reading or writing it through another def stops the process.
  - On a replacement, values are carried over by name into a bag of the new def. A value that the new input can't take is dropped.
  - On a removal, the values become a kept line of text, as for any command that isn't registered. The store has this today, and gives the line back when the command returns.
  - A retired def is ignored everywhere in the store.
- **The struct `coredcc.CommandDefaults:<id>`,** made for the first path to last-used values, can't change. From generation 2 on it has its own name, `…:<id>@<generation>`.
  Accessors of an older one give an error instead of using the retired def.
- **Scripts** see the change through `apiCatalog`. The generated typed commands aren't made again.

## 4. coredcc: building and loading
**Building is a part of the TypeScript library, and loading a part of the C++ library.** Node can already start a compiler, read its output, limit its time and end it. In C++ all of that would be
new code. A host without Node can load plugins but not build them. Windows is the only system that is built and tested now.

### The host's build description
- **A JSON file beside the host's image,** written after the image is linked. It has what a compile needs, so nothing is searched for at run time:
  - the paths of the compiler and the linker, and the environment they had;
  - the flags of one of the host's own files, without its inputs, its outputs and `/WX` (an unused parameter shouldn't stop a plugin), and the include folders;
  - the image's import library, and the **build id**, a random number for each link, which the image has too;
  - **the hash of every header of the source folders that the image was compiled with,** from ninja's list of dependencies.
- **A struct that changed would load without an error and corrupt memory.** So a build is refused, with "build forgedcc again first", if a header that the plugin includes has another hash than
  in the description.
  - Time stamps don't do: they miss an edit during the build, and call a restored file changed.
  - The description isn't written if a header is newer than an object that read it.
  - A header that the image doesn't include is allowed. Its hash counts for the kept build only.
- **The host exports its symbols** with `cmake -E __create_def`, as coredcc's tests do for `coredcc_shared`. A DLL holds 65,535, and the build fails above 50,000.

### Building
- **`buildPlugin(description, {path, id, optimize, signal})`** is a promise. It starts the compiler directly, without CMake, up to 4 files at once. `signal` ends the compiler and what it started.
- **What it gives:** the DLL's path, or the diagnostics as a list (file, line, column, severity, text), and the compiler's text.
- **A precompiled header** has coredcc's plugin header and those of the build handlers. It is made once for each build of the host, at the first plugin, which takes 8 to 30 s and 52 MB.
- **Not optimized by default:** with the precompiled header, a plugin of one file compiles in about 3 s. `optimize: true` takes about twice the processor time, for work on large meshes. Both have the
  same layouts.
- **A build is kept** under a hash of the sources, all headers it read, the flags and the build id. Loading an unchanged plugin again compiles nothing.
  - It is written under a temporary name and then renamed. If another session was first, its file is used.
  - The hash is in the file's name, so a new version never has to overwrite a DLL that is loaded.
  - The host names the folder. forgedcc deletes a build if the build has another build id (or has not been used for 30 days).
- **Build handlers:** a kit registers one with `addPluginBuildHandler(kit, handler)`. It gives include folders, definitions, libraries, and headers for the precompiled header.
  A build uses the handlers of the kits that the plugin names (all by default).

### Loading
- **The build id is compared before the DLL is loaded,** from a small file beside it. Loading already runs a DLL's static initializers.
- **The entry point** is one exported C function, which gives the plugin's id and its setup function. `COREDCC_PLUGIN` writes it.
- **`PluginSetup` collects what the plugin wants to register,** and offers only `command<Impl>(def)`. It doesn't give the Runtime.
- **All or nothing:** the loader checks every def before it touches the kit or a registry: valid, no other kit's id, not Interactive. Then it adds the new ones, replaces those that are there,
  and removes those that the new version no longer has. After a failed first load the plugin can be corrected and loaded again.
- **Each plugin is a kit,** `plugin.<id>`, loaded once. Later versions open its scope again.
- **An image is never taken out of the process.** Removing a plugin removes its commands. Loading the same build again finds the image that is there.
- **`PluginRegistry`** has the plugins, each with its path, build, commands and number of loads. In TypeScript: `loadPlugin`, `removePlugin` and `plugins`.
- **What isn't prevented:** a running command can reach the Runtime through its context and register other things there, which strict mode doesn't catch in every case. The guide forbids it, and
  also Runtime extensions and interfaces of a plugin's own, which would keep an old version's layout.
- The comment in `base/iface/iface.h` that allows implementations only in the image that links coredcc is corrected: an image that links to the host's and is never unloaded may have them.

## 5. For the UberTopo session
- A build handler for the kit `ubertopo`, in its TypeScript library: the include folders and the header to begin with (`ubertopo/dcc/complex_ops.h`).
- The plan asks for no further change to reduce compile time. Reading headers takes half of the compile time, and the precompiled header saves that half. `Editor` already has `extern template`, and more of it could save little.
- **Validation:** `EditSession` validates the complex when it commits. A plugin that writes to a complex in another way isn't checked. The guide tells authors to use `EditCommand`, and to call
  `ubertopo.complex.validate` otherwise.

## 6. forgedcc
- **`forgedcc.node` exports its symbols** and gets its build description. The experiment measured 25,308 symbols, and 27.4 MB instead of 21.2 MB.
- **The methods of section 2.** The front process compiles, and only then sends the worker the finished DLL to load.
  - The worker's time limit doesn't count the compiler, so a slow compile never costs the undo history. A build has its own limit, 5 minutes.
  - A request can be cancelled while it compiles. The worker can't be interrupted, as today.
  - Requests still run one at a time, so others wait for the compiler.
- **After a crash** the supervisor starts a worker, loads the plugins one by one from their kept builds, and then opens the document.
  - If the worker dies while it loads one, the supervisor starts another without that plugin, and a notice names it.
  - Both front ends keep the list of plugins, also when the MCP server starts a new supervisor.
- When coredcc logs only a warning about a plugin, forgedcc includes the warning in its answer to the client's request.
- **The MCP server** has `plugin_load`, `plugin_list` and `plugin_remove`, and its `guide` tool has the new guide.
- We will write a guide, `docs/plugins.md`, that covers a whole example, what an operator must do about ids and undo, how to read the compiler's errors, what is not allowed.
- **A trial with a model at the end:** it writes a plugin for a task that scripts can't do, such as a bevel of one corner, and the guide is corrected by what went wrong.

## 7. Stages
Each is a pull request by a fresh builder agent, and the owner merges it.

| | Repository | What | Needs |
|---|---|---|---|
| 1 | coredcc | Replacing and removing commands (section 3) | — |
| 2 | coredcc | Building and loading (section 4), tested with `coredcc_shared` as the host's image | 1 |
| 3 | UberTopo | The build handler (section 5), a small change | 2 |
| 4 | forgedcc | Exports, the build description, the host loads plugins; the experiment's cases as tests | 2, 3 |
| 5 | forgedcc | Methods, restart, MCP tools, guide, trial | 4 |

## 8. Limits
- **Only where forgedcc was built,** with the clang preset in RelWithDebInfo. Elsewhere `plugin.info` says why not. MSVC can follow later, since the flags come from the
  host's build. Debug builds have other layouts and need their own test. A machine without the compiler needs a package of headers, which is its own plan.
- **A plugin can do anything the process can.** There is no sandbox. A worker that crashes loses the undo history.
- **Memory:** about 220 KB for each version that was loaded, until the worker ends.
- **Speed, on an idle machine.** A stage that misses one stops and reports:
  - loading an unchanged plugin: 50 ms;
  - a changed plugin of one file, not optimized, with the precompiled header made: 6 s;
  - starting forgedcc with the exports: at most 50 ms slower.

## 9. Tests
- **Stage 1:** replace with other inputs, another object size and fewer inputs; undo and redo across it, in groups and as a sub-command; folding, `rerunHead` and a redo with a replaced sub-command; a
  replacement during a command, a group, an interactive command and an evaluation; last-used values by name, text, path and after removal; another kit's command; taking over a removed one;
  `validateAll`; strict mode.
- **Stage 2:** the experiment's cases; a type with the same name and another layout in two versions; a compile error with its line; another build id; a header changed after the build, restored, and not
  used by the image; cancel; a setup that fails halfway changes nothing and can be tried again; the kept builds; two processes that build the same plugin at once; paths with spaces and other
  alphabets; a static initializer that crashes.
- **Stage 4:** the time to start, a render, and the delay-loaded DLLs with the exports.
- **Stage 5:** through the pipes: load, run, replace, undo, remove; a compile longer than the worker's time limit; cancel; a plugin that crashes in a command, and one that crashes while loading, also at a
  restart; a save and an open without the plugin.

## 10. What the plan depends on
1. Stored pointers to a `CommandDef` are in the records, in `LastUsedStore` and in its structs' accessors, and nowhere else.
   (Stage 1 found a fourth, in `SnapshotCommand`, which only compares it.)
2. An old record can be undone, redone and discarded without the registry.
3. A record knows its sub-commands and their defs, so a redo that runs `exec` again can be refused before it begins.
   (Not those that failed: stage 1 added them.)
4. A type in a namespace of its own for each build is never taken for another build's.
5. litestl's bindings of a plugin's type (`defineBindings`) can be made a second time under the same name.
6. The host's flags compile a plugin outside the build tree.
7. A build id that is new for each link, with the headers' hashes, finds every changed layout.
8. Exporting all symbols changes nothing else: no slower start, and the delay-loaded DLLs still work.
9. The front ends can load plugins before the document is opened, with a new message in the protocol between front and worker.

## 11. For the owner (all four answered yes, 2026-12-26)
1. **Is a first version with only commands enough?** I recommend it. Commands cover new operators, and a document never depends on a plugin.
2. **Is it enough that plugins work only on a machine that built forgedcc?** I recommend it for now, since that is how forgedcc is used today.
3. **Must a client load its plugins again in each new session?** I recommend it. After a crash within a session it happens by itself.
4. **May the compiling be done in coredcc's TypeScript library?** The outline says "coredcc gets an API". I recommend TypeScript: Node already has what it takes, and every host that will use it
   now runs in Node. A host in C++ alone, such as Unreal, could load plugins but not compile them until someone adds that.

## 12. The pressure test (2026-12-26)
A fresh agent tried to prove draft 1 wrong. It built two versions of a plugin directly against `coredcc_shared`, with a simple `replace`, and read the rest.

**Held**
- Old defs that are kept, images that are never unloaded, and linking to the host's import library.
- Undo and redo across two versions ran the right code. Bindings under the same name can be made twice. A plugin compiles outside the build tree, also without the VS environment.

**Broke**

| Draft 1 said | What happened | Draft 2 |
|---|---|---|
| Retired defs make everything safe | A new step was folded into an old one and read garbage. `rerunHead` stopped the process | Folding compares defs; `rerunHead` is refused; the last-used store ignores retired defs |
| A new implementation name is enough for a type with the same name | A Runtime extension of the new version got the old object | A namespace for each build |
| A redo that runs a replaced sub-command only warns | The result was another one (104 instead of 5), and the headless mode doesn't show the warning | Refused |
| The worker waits for the compiler, and cancelling works | The time limit ends the worker and with it the undo history, and the worker never hears of a cancellation | The front process compiles |
| Time stamps find changed headers | They miss some, and block others for good | Hashes from the build's own list |
| The build id is checked after loading | Static initializers run before that, and `abort` in one ends the process | Checked before loading |
| Plugins are loaded again after a crash | One that crashes while loading would end the session, and the MCP server forgets the list | One by one, without the guilty one |
| `extern template` in UberTopo would save most of the time | Headers take 5.2 of 10.4 s. A precompiled header without optimization takes 2.2 s of processor time | The precompiled header, not optimized by default |

**Also changed:** a removal gives up ownership; everything is checked before the kit is loaded; `/WX` is left out; compiling is in TypeScript.

**Not checked:** forgedcc with exports (start, render, delay-loaded DLLs), removal, groups, the retired structs' accessors, Debug and MSVC builds, paths with spaces, and two sessions that build at once.
Stages 1, 2 and 4 test them. Draft 2's changes weren't tested again, except the comparison in folding, which worked.

## 13. Stage 1 as built (2026-12-26)
**In coredcc**
- `CommandRegistry::replace`, `remove`, `checkReplace` and `nextImplName` (`command/replace.cc`), `replaceNativeCommand` beside
  `addNativeCommand`, `CommandDef::generation` and `retired`, and `KitRegistry::releaseOwner`.
- The guide is [embedding](../embedding.md#replacing-and-removing-commands). Tests: `test_command_replace`, `test_command_replace_registry`,
  `test_command_replace_values`, `test_bind_replace` and a case in `test_bind_catalog`.
- Each guard was taken out once, to see that a test fails without it.

**What was wrong in the plan**
- **Claim 1:** `SnapshotCommand` (script commands with `snapshotUndo`) also keeps a def's pointer. It only compares it, and retired defs are never freed, so that is safe.
- **Claim 3:** a sub-command that failed, or that `canRun` refused, isn't in the record. An `exec` that went on without it would take another way with a new version that works.
  A record now also notes the defs of those, and of what they had run.

**What the plan didn't say**
- **Two commands that are both registered may still fold,** as before. The plan's "compares the defs" would have ended that for commands that share a fold key on purpose, so the check is that the
  defs differ and one is retired. A history that folds by itself must check it too (`CommandRecord::retiredFold`); the Unreal spike's does now, and wasn't compiled.
- **A retired def can't be run.** C++ code that kept the pointer gets an error.
- When the new run in `rerunHead` fails, `rerunHead` puts the old run back with a redo. If that redo would run a replaced sub-command, coredcc refuses the `rerunHead` call immediately.
- When an undo fails halfway, coredcc redoes the parts that the undo had already undone. If that would run a replaced sub-command, it stops there: the error says so, and the step is dropped, as every step that can't be put back.
- **`Busy` looks at all executors of the Runtime.** They enter themselves in a list when they are made, so running a command costs nothing more.
- **A refused `replaceNativeCommand` doesn't use up the implementation's name,** because the def is checked first. Stage 2's loader can check all defs with `checkReplace` before it changes anything.
- **An alias isn't accepted** by `replace` and `remove`; the error names the current id.

**Left as it is**
- **coredcc's own commands** can't usefully be replaced: some run each other under fixed implementation names (`core.property.set#impl`). Only the kit `core` could try.
- **A sub-command that wasn't registered at the first run** and is by the time of the redo runs then. This was so before.
- **An `exec` that only asks `canRun` about another command** isn't covered: the record notes sub-commands that were run.

## 14. Stage 2 as built (2026-12-26)
The guide is [plugins](../plugins.md), for plugin authors and for hosts.

**In coredcc**
- **The build description:** `cmake/plugin_host.mjs`, run after each link by `coredcc_plugin_host` (`cmake/CoredccPluginHost.cmake`), which another host can call for its image.
- **The builder:** `source/coredcc/bind/ts/plugin_build/`, an entry point of its own. Plain Node runs it without a bundler.
- **The loader:** `source/coredcc/plugin/` (`plugin.h`, `registry.h`), and `loadPlugin`, `removePlugin` and `plugins` for scripts.
- **Tests:** `test_plugin_registry` (plugins linked into the test, in every configuration), `plugin_build` (`tests/plugin/compile`, compiles and loads), and
  `tests/wasm/plugin.test.ts` (a host that can't load any). `tools/gate.mjs` requires `plugin_build` in `native-clang-release`.

**Differences between the built code and the plan**
- **`buildPlugin` has two more options:** `folder`, where builds are kept, and `kits`, whose handlers are used. `id` only checks: the id is in the source, in `COREDCC_PLUGIN`.
- **The build id is written into the image after the link,** over a marker. An image without one can't load plugins, and that is how every other build (MSVC, Debug, wasm, static
  addons) says so.
- **"A header is newer than an object that read it"** compares with the time when that object's compile started, from ninja's log. The object's own time is seconds later, and an edit in
  between would be missed. The build then passes with a message, and the image refuses plugins.
- **A static initializer that crashes doesn't end the process:** Windows catches it, and `loadPlugin` returns an error. One that calls `abort` does end it.
- **The precompiled header's text has a path that doesn't change,** beside the kept folders, since the compiler looks for the file again at each use. It is made without time stamps.
- **The namespace is checked at compile time** by its name's beginning, `coredcc_plugin_`. The precompiled header can't have the name itself, which is another one in each build.
- **Handlers' libraries** count for the kept build by their hash.
- **An implementation is checked before anything changes** (`detail::checkImplements`), and `CommandRegistry::checkIdle` gives `Busy` before the setup function runs.
- **No debug information** is made. It can be an option when somebody needs it.

**Measured**
On an Intel Core Ultra 9 386H, with `tests/plugin/compile/counter.cc` (two commands). The machine was about 20 % busy, with another build of two compilers.

| | Limit | Measured |
|---|---|---|
| An unchanged plugin | 50 ms | about 12 ms: `buildPlugin` 7 to 11 ms, `loadPlugin` about 2 ms |
| A changed plugin of one file, not optimized, precompiled header made | 6 s | 1.2 to 1.4 s |
| The first plugin after a build of the host, with the precompiled header | — | 6.2 s |
| Optimized, precompiled header made | — | 4.1 s (8.5 s with it) |

- A precompiled header is 35 MB, one each for optimized and not. The DLL is 390 KB when it isn't optimized.
- `coredcc_shared` exports 12,390 symbols (the limit is 50,000), and its description has the hashes of 441 headers.
- The test `plugin_build` takes 15 to 30 s.
- These are coredcc's headers alone. UberTopo's will make the precompiled header and each compile slower (section 5).

**For stage 3 (UberTopo)**
- Call `addPluginBuildHandler('ubertopo', {headers: [...]})` from a module that doesn't need the bindings, since the builder may run in a process that never loads coredcc. The host's flags
  have the include folders already, if `FLAGS_FROM` names a file that is compiled with UberTopo's.
- Every header that the handler adds to the precompiled header makes the first build slower. A header that the host's image wasn't compiled with isn't checked against it.

**For stage 4 (forgedcc)**
- **A `.node` target is a CMake `MODULE`,** which gets no exports and no import library from `WINDOWS_EXPORT_ALL_SYMBOLS`. Make the `.def` file with `cmake -E __create_def`, link with `/implib:`,
  and pass that file as `IMPORT_LIBRARY`.
- **The image must be loaded under the name in the import library** (`forgedcc.node`). A copy under another name is refused, with a message.
- **Its own calls:** `FLAGS_FROM` a file with UberTopo's include folders; one `folder` for kept builds of the image; `readBuildDescription` in the process that compiles.
- **Not tested here:** the TypeScript `loadPlugin` on a host that can load. coredcc's addons are linked statically and export nothing, so the tests call the functions behind it from C++.

**Left as it is**
- A new header that hides another one of the same name, in a folder that comes earlier, isn't noticed by the kept build until something else changes.
- Kept builds stay loaded in a process that runs for long. They aren't deleted while they are.

## 15. Stage 3 as built, UberTopo (2026-12-26)
Pull request UberTopo#26. The guide is UberTopo's `docs/plugins.md`.
- **The handler** is `source/ubertopo/dcc/ts/plugin_build.ts`, an entry point that imports nothing. The host passes coredcc's function in,
  `addUbertopoBuildHandler(addPluginBuildHandler)`, because UberTopo doesn't know where the host's coredcc is.
- **`EditSession` checks after every single edit,** not only when it commits as section 5 says. After `on_commit()` it checks once, at the end.
- **An open mesh is valid,** so a face that a plugin forgets isn't refused. `ubertopo.complex.validate` gives `openEdgeCount`.
- The precompiled header includes `ubertopo/dcc/complex_ops.h`, and the precompiled header is 51.7 MB. With fewer headers a changed plugin takes longer: 2.3 to 2.4 s, or 3.7 to 4.0 s with coredcc's headers alone.
- **No CI configuration runs the test** `test_dcc_plugin`. It needs Windows, clang-cl and RelWithDebInfo with coredcc on.

## 16. Stage 4 as built, forgedcc (2026-12-26)
Pull request forgedcc#114. The guide is forgedcc's `docs/plugins.md`.
- **`forgedcc_plugin_host`** (`cmake/ForgedccPlugins.cmake`) makes the `.def` file, links with an import library and calls `coredcc_plugin_host`. Symbols of the renderer, Dawn and Slang are left out.
- **Claim 8 holds:** forgedcc starts as fast as before, and the DLLs that it loads late still work.
- **Loading is refused as `Busy` in `script.run`,** because a script there is one undo group. Clients use the methods of stage 5.
- The tests did not cover an MSVC build, because the builder only ran the MSVC configure step on the builder's machine.

**Measured** on an Intel Core Ultra 9 386H, 14 to 60 % busy with other work:

| | Limit | UberTopo's test | `forgedcc.node` |
|---|---|---|---|
| An unchanged plugin | 50 ms | 13 to 16 ms | 14 to 27 ms |
| A changed plugin of one file, not optimized | 6 s | 2.0 s | 1.8 to 2.2 s |
| The first plugin after a build of the host | — | 9.1 s | 9.4 s |
| A changed plugin, optimized | — | 5.9 s | 5.7 s |
| Starting the host with the exports, median of 40 | 50 ms more | — | 139.5 ms, and 139.3 ms before |
| Exported symbols | 50,000 | 19,459 | 25,358 |

- `forgedcc.node` grew from 21.4 to 27.5 MB. Each load of a plugin takes 2.6 ms and 0.3 MB.
- **Each link of `forgedcc.node` takes about 11 s longer.** The exports are 0.7 s of that. The rest is `cmake/plugin_host.mjs`, which starts ninja several times, and ninja reads forgedcc's large manifest each time.
- **Since then the script takes 0.45 s instead of 10.3 s** (medians of 6; 3.1 s for the first link after the manifest changed). For `coredcc_shared` it is 0.3 s instead of 5.2 s.
  - Ninja's five starts took 8.2 s, reading what it printed and hashing the headers 1.8 s.
  - Which object read which header now comes from ninja's own file, `.ninja_deps`. Ninja is asked if that file isn't as expected.
  - The list of objects and the compile command are kept under a hash of the manifest's contents. Hashes of headers aren't kept: reading all 866 takes 0.1 s.
  - **Found, not changed:** a header that is edited after its objects were compiled, and gets its old time stamp back, isn't compiled again by ninja. The next link then takes
    its new hash for the one it was compiled with. The old script did the same.

## 17. Stage 5 as built, forgedcc (2026-12-26)
Pull request forgedcc#116.
- **A method that the plan didn't have:** `cancel` takes back a waiting request, or ends the compiler of a running one. The MCP server does the same when its client cancels a call.
- **After a new build of forgedcc, plugins aren't compiled again by themselves.** Their source may have been edited since, so the client would get another version without knowing. A notice asks for `plugin.load`.
- **The text of `code` is kept in a file** beside the image, so that the compiler's errors name a file.
- **Measured through the pipes, as medians:** 26 ms for an unchanged plugin and 2.1 s for a changed one. A crash costs 0.55 to 0.65 s with two plugins to load again, and 0.49 to 0.55 s without.
- Nobody tested loading a plugin made of a folder of files through the headless pipes. A build that can't load plugins was only imitated.

## 18. The trial with a model (2026-12-26)
Two fresh sessions of Claude Code with Sonnet 5.6, which had only forgedcc's MCP tools.

| Task | Result | Time | Turns | Cost |
|---|---|---|---|---|
| A command that cuts off a corner of a solid | done | 7 min | 80 | $1.48 |
| Catmull-Clark subdivision of a closed solid | done | 12 min | 144 | $2.05 |

Both saved documents were opened again and checked apart from the models' own reports: the meshes are closed, the counts are right, and so is the volume of the first.

**What misled them, now corrected in forgedcc's guide (forgedcc#118)**
- No tool reads the headers that the guide points to. A script can, through Node's `fs`.
- A helper named `refuse` clashes with a private member of `EditCommand`.
- Faces have to be exactly flat, and only a mesh made as `projectable` accepts others.
- Values such as UVs are lost when a face is made again. Both models wrote about 40 lines to keep them.
- `split_edge` needs a point exactly on the edge, and it and `split_face` give new ids.

**Found in UberTopo**
- **Each lookup by key rebuilds the index** of a mesh that was just made or loaded, until its first edit: 22 ms at 6,400 faces. This isn't about plugins. Being fixed.
- **A write past the editor inside a transaction** can't be undone, but undo reports success. Being fixed.
- **No editor operation makes an existing mesh `projectable`.** The second model reached a private member to do it. Not planned yet.
