# Modules

What is in `source/coredcc/`, where to start reading, and what depends on what. The [architecture
plan](plans/2026-11-19-architecture.md) describes the design and gives the reasons for it (the § numbers below
refer to that plan). The comments at the top of the headers are the reference.

## Layers
A module uses those above it, and no others.

| Module | Target | Uses | What it is | § |
|---|---|---|---|---|
| `base/` | `coredcc_base` | litestl | `Status` and `Result`, ids, handles, signals, interfaces, `Runtime`, kits | 2a |
| `props/` | `coredcc_props` | `base` | properties: definitions, values, bags, units | 4 |
| `parse/` | `coredcc_parse` | `base` | the parsers of datapaths and of command invocations | 5, 6 |
| `bvh/` | `coredcc_bvh` | `base` | BVHs: building, refitting, queries | 9 |
| `lib/` | `coredcc_lib` | `props` | the document: blocks, references, garbage collection, files | 8a |
| `draw/` | `coredcc_draw` | `bvh` | `View`: cameras and projections; the DrawList; `OverlayDrawable` | 10, 11 |
| `api/` | `coredcc_api` | `lib`, `props`, `parse` | datapaths: structs, resolving, change notifications | 5 |
| `command/` | `coredcc_command` | `api` | commands, the executor, undo | 6 |
| `layout/` | `coredcc_layout` | `command` | descriptions of UIs | 12 |
| `plugin/` | `coredcc_plugin` | `command` | C++ plugins, loaded while a host runs | — |
| `graph/` | `coredcc_graph` | `command` | the dependency graph | 7 |
| `scene/` | `coredcc_scene` | `command`, `bvh`, `draw` | objects, transforms, scenes, picking | 8, 9 |
| `drive/` | `coredcc_drive` | `graph`, `scene` | graphs that drive objects: `SceneDrivers` | 7, 8 |
| `tool/` | `coredcc_tool` | `scene`, `layout`, `draw` | input events, tools, gizmos, element transforms, strokes | 11 |
| `bind/` | `coredcc_bind` | `drive`, `graph`, `layout`, `plugin`, `scene`, `tool` | bindings for scripts | 13 |
| `testapp/` | `coredcc_testapp` | `bind` | the test app's backend. Not part of the library | — |

`scene/` and `graph/` don't know each other. `drive/` connects them.

## Terms
- **Runtime:** one instance of coredcc, with all of its registries. Several may be in one process.
- **Library:** a document's blocks. **Block:** a record with an id, a type and the data that the type's
  provider owns.
- **Context:** what paths are resolved in and commands run in: the Library, the active scene, the ChangeBus.
- **Interface:** a contract that a client implements, natively or in a script (`base/iface`).
- **Epoch:** a number of the Library (or the ChangeBus) that moves when its structure changes.

## Where to start

### `base/`
- `runtime.h`: `Runtime`, and extensions of it (`rt.ext<T>()`).
- `kit.h`: kits (`rt.kits()`): units of code that register things under one id, and the owner of each
  registry entry.
- `status.h`: there are no exceptions. Everything that can fail returns a `Status` or a `Result<T>`.
- `iface/iface.h`: how interfaces are declared, implemented and called.
- `invalidate.h`: the kinds of changes to geometry.

### `props/` and `parse/`
- `props/def.h`: `PropertyDef`, and `coerce`, the one place where values are converted.
- `props/units.h` and `unit_text.h`: values are stored in base units, and shown in others. `parse` reads a bare
  number in the display unit, and takes no expressions.
- `parse/path.h` and `parse/invocation.h`: the syntax of `a.b[0]["key"]` and `object.add(name="x")`. A string's
  escapes are `\\`, `\"`, `\'`, `\n` and `\t` and no others. A NUL, raw or escaped, is an error, since litestl strings
  stop at one. `active` and `length` are plain member names to the parser; the resolver reads them as pseudo-members
  of collections only.

### `lib/`
- `library.h`: `Library`. `block.h`: block records and their states.
- `relations.h`: the relations index, who references each block (`Library::usersOf`, `usesOf`, `mayReference`,
  `auditRelations`). `block_kinds.h`: the records by type and those with overrides (`Library::forEachOfType`,
  `forEachOverridden`).
- `change_log.h` (internal): which block each move of the Library's epoch was about (`Library::changeLog`,
  `changesSince`), so a reader can patch what changed instead of redoing everything
  (the evaluator plan §5.2). Every epoch move goes through
  `Library::changed` or `changedUnnamed`.
- `provider.h`: `BlockProvider`, which a block type implements: its data, references and serialization.
- `attachment.h`: data that other modules hang on blocks.
- `type_names.h`: `TypeAliases`, so that a renamed block, attachment, slot, transform, node or socket type
  loads from files that have its old name.
- `field_layout.h`: payloads written as fields of a schema, and a field's former names.
  `payload_migrators.h`: `PayloadMigrators`, which rewrite an older payload's fields before a provider
  reads them. `read_fields.h`: a payload's fields read without its provider. All of it is explained in
  [schemas.md](schemas.md).
- Saving and loading: `api/library_io.h`, and "Files" in [embedding.md](embedding.md#files). The file
  format is `io/format.h`; schemas and the `KITS` chunk in files are [schemas.md](schemas.md).

### `api/`
- `context.h`: `Context`. `struct.h`: `ApiStruct`, the members that paths go through.
- `resolve.h`: reading, writing and canonicalizing paths.
- `change_bus.h`: who is told what changed. `aspects.h`: `ChangeAspects`, which aspects of an owner a
  change touched.
- `format.h`: values as text and back, in the scene's units.
- `attachments.h`: `addAttachments`, the `attachments` collection of a block's struct, which the scene's three
  root structs have.

### `command/`
- `command.h`: `Command` and `CommandDef`. `executor.h`: running them, and undo groups (`beginGroup`,
  `rewindGroup`, `UndoGroup`). `record.h`: `CommandRecord`, a run and its sub-commands. `history.h`: `UndoHistory`
  and `LinearHistory`. Their sources are in `executor/`: `record.cc`, `history.cc`, `executor.cc`, `groups.cc` and
  `invoke.cc`.
- `set_property.h`: setting a path, undoably. `last_used.h`: the inputs of the last run.
- `undo_strategies.h`: what a command may use to undo, such as `SnapshotProvider`.
- `block_snapshot.h`: `BlockSnapshot`, the undo of changes to existing blocks by their bytes. `snapshot_store.h`:
  the content-addressed chunks it keeps them in. `snapshot_audit.h`: a check for tests that a command lists every
  block it changes.

### `plugin/`
- `plugin.h`: what a plugin includes: `PluginSetup` and `COREDCC_PLUGIN`. `registry.h`: `PluginRegistry`, loading and
  replacing plugins. `part.h`: `PluginPart`, what a library offers plugins besides commands.
  `host_build.h`: the build id of the host's image. See [plugins.md](plugins.md).
- `image.h` (internal): getting a plugin's DLL into the process, after its build id was compared.
- Building one is `bind/ts/plugin_build/`; the host's build description is written by `cmake/plugin_host.mjs`
  (`cmake/plugin_host_ninja.mjs` asks ninja for it).

### `layout/`
- `xml.h` reads layouts, `builder.h` makes them in C++, and `validate.h` checks them against a Context's struct.

### `bvh/`
- `geometry_bvh.h`: a BVH of triangles, capsules or spheres. `bvh.h`: the generic one.
- `any_source.h`: primitives that a client describes at run time.
- `BvhOptions::leafSize` is 8: see [bvh-leafsize.md](bvh-leafsize.md).

### `scene/`
- `capabilities.h`: what any block may implement: `Transformable`, `Spatial`, `Invalidation`,
  `ElementAccess`. A host's own objects take part with these.
- `render_geometry.h` and `geometry_buffers.h`: `RenderGeometry`, the capability that gives a renderer a
  block's triangles, and `GeometryBuffers`, what the renderer keeps ([render-geometry.md](render-geometry.md)).
  `geometry_tangents.h` computes tangents for it with MikkTSpace, which is in `extern/mikktspace` with a
  small change (its `README.md`). `material_groups.h` sorts triangles by material ([mesh-materials.md](mesh-materials.md)).
- `render_instances.h` and `instance_buffers.h`: `RenderInstances`, the capability that gives a few meshes and
  the places to draw them at, and `InstanceBuffers`, what the renderer keeps of the list
  ([render-instances.md](render-instances.md)). `instance_index.h`: `InstanceIndex`, with which a block finds
  the instances near a pixel or in a region.
- `active_attributes.h`: which named set of a block a bare `uv`, `color` or `normal` means, and the command
  that sets it ([render-geometry.md](render-geometry.md), "Active attributes").
- `custom_properties.h`: custom properties, the `custom` collection and `core.customProperty.*`
  ([custom-properties.md](custom-properties.md)). The inside is in `custom/`.
- `object.h` and `scene.h`: coredcc's own object and scene. `evaluateScene` computes world transforms and
  bounds.
- `evaluator.h` (internal): `SceneEvaluator`, what `evaluateScene` runs
  (the evaluator plan).
  - `evaluator.cc` looks objects up, and evaluates them in a full pass.
  - `evaluator_walk.cc` is the incremental pass: it visits only the places that changed and those below them, by
    depth.
  - `evaluator_dirty.cc` keeps what was notified.
  - `evaluator_patch.cc` patches the lookups for the blocks the Library's change log names.
  - `evaluator_places.cc` vacates, takes and appends places for it. Results are by place, a place keeps its
    object, and a vacant place has a null handle.
  - `evaluator_tree.cc` keeps each place's children, depth and cycle flag as a patch changes parents.
  - `evaluator_audit.cc` checks a patch against a fresh lookup (`SceneSettings::auditLookups`).
  - `evaluator_batch.cc` evaluates with `evaluateMany`; `evaluator_util.h` has the shared helpers.
- `transform.h`: `TransformModel`, for transform types. `models.h` has the built-in ones.
- `overrides.h`: `OverrideProvider`, for channels that something else drives.
- `pick.h`: picking. `pick_order.h` (internal) is the order in which objects and instances are asked, and
  when that stops. `commands.h`: `core.object.*` and `core.scene.*`.
- `children.h` (internal): how the commands find the objects below others through the relations index, and
  which blocks they read anyway (`declareParentReported`).

### `draw/`
- `view.h`: `View`, what a host says of a viewport, and `ViewMath`, conversions between the world and pixels.
- `drawlist.h`: the DrawList, what tools and overlays draw, as bytes a renderer reads.
  [drawlist-format.md](drawlist-format.md) is the format. `overlay.h`: `OverlayDrawable`.

### `tool/`
- `input.h`: `InputEvent`. `manager.h`: `ToolManager`, which a host gives events and asks for a DrawList.
- `tool.h`: `Tool`, `Modal` and `Gizmo`, and `ToolDef`. `builtins.h`: `core.tool.select` and
  `core.tool.transform`; `gizmos/` has the transform gizmo.
- `elements.h`: `TransformableElements` and `Symmetry`, and the element commands.
- `stroke.h`: `StrokeSampler`, `StrokeBrush`, `core.stroke.apply` and `core.tool.stroke`.

### `graph/`
- `node_type.h`: node types and `GraphKernel`. `def.h`: `GraphDef`, a graph's nodes and links.
- `kind.h`: `GraphKindRegistry`, the kinds of graph: the evaluated one, and those a host compiles.
- `replace_type.cc`: replacing and removing node types of compiled kinds
  ([replacing-node-types.md](replacing-node-types.md)). `set_value.h`: the undo step of a write by path to a node's
  param or input.
- `upgrade.h`: `GraphUpgrade`, with which a kind's function brings old nodes up to date when a graph is read.
- `socket_type.h`: `SocketTypeRegistry`, the socket types (`color` among the built-in ones, and the payload and
  enum types a host adds), the one table of conversions between them, and the luminance weights a color converts
  to a number by.
- `instance.h`: `GraphInstance`, evaluation. Only what a change reaches is evaluated again.
- `foreach.h`: a group for each element of a table. `interior.h`: links into groups, for programs that
  build graphs around a user's.
- `flat.h`: `flattenGraph`, a graph with its groups expanded as a compiler reads it (a shading network):
  each input linked, a value, the root's interface or nothing, with the chain of types it crosses. It walks
  a def by the evaluator's rules (`flat.cc` beside `evaluator.cc` and `frame.cc`). A view's structure key
  and hash pick the compiled program, its `values()` fill it, and `current()` says whether it is out of date
  (`flat_key.cc`); `NodeTypeDef::valueParam` marks a param that is a value, not structure.
- `cycles.h`: `graphCycles`, the inputs of a def that are on a cycle, found without evaluating it by the code
  `linkAll` refuses cycles with (`cycles.cc`). [embedding.md](embedding.md), "Checking a graph without evaluating
  or flattening it", has the other checks a reader that doesn't flatten makes.

### `drive/`
- `drive.h`: `SceneDrivers`, the Library's `OverrideProvider` for the graphs of the document's list of
  drivers, and `registerDriveTypes`.
- `driver_list.h`: that list, a block type (`coredcc.DriverList`), and the root collection `driverGraphs`.
- `node_types.h`: the adapters of users' graphs (`scene.time`, `scene.object.state`, `scene.drive.<kind>`)
  and the transform node types. `sync.cc` makes the generated graph; `provider.cc` answers from it.

### `bind/`
- `facades.h` and the other `*_facades.h`: the functions that scripts call. `manager.h` registers all of it.
  Their names follow [naming.md](naming.md).
- `foreign_object.h`: object types whose objects are a script host's (`registerForeignObjectType`,
  `newForeignObject`); `ts/object.ts` is its TS half, `defineObjectType`. See
  [script-hosts.md](script-hosts.md), "Objects of a script host".
- `foreign_command.h`: commands written in a script. `snapshot_command.h`: the native command around one that undoes
  by snapshot. See [script-hosts.md](script-hosts.md), "Script commands that undo by snapshot".
- `geometry_facades.h`: what a script object type's render geometry writes with; `ts/geometry.ts` is its TS
  half. See [render-geometry.md](render-geometry.md), "From a script".
- `document.h`: `ScriptDocument`, a document for a host with only scripts (`openDocument` in TS). See
  [script-hosts.md](script-hosts.md), "A document of coredcc's own".
- `ts/`: the TypeScript layer, with plain values in and out and errors as exceptions. `ts/index.ts` has its
  rules.
- `napi/` (`coredcc_bind_napi`, when `COREDCC_NAPI` is on): the N-API addon. `addon.h`'s `install` puts a
  binding manager into an addon's exports; `coredcc_addon.cc` is `coredcc.node`. See [embedding.md](embedding.md),
  "Node and NW.js".

## Examples
There is no tutorial yet. These tests are small and complete:
- `tests/command/`: commands and undo.
- `tests/scene/scene_fixture.h` and `pick_doc.h`: a document with a scene.
- `tests/graph/test_graph_scene.cc`: a graph that drives transforms.
- `tests/tool/tool_fixture.h`: a headless host of tools, driven by events.
- `tests/wasm/spike.test.ts`, `scene.test.ts`, `ui.test.ts` and `tool.test.ts`: all of it from TypeScript.
- `source/coredcc/testapp/`: a host, as a WASM module and as an N-API addon. `apps/unreal-spike/`: an Unreal Editor host of the history and the tools.
