# DCC host integration strategy

- Status: draft 2, revised after one pressure test (see "Pressure test record" at the end). The revision
  itself has not been tested again. Waiting on the owner's decisions (§16).
- Date: 2026-12-01.
- Scope: strategy only. It says what is built where and in what order. Every step below gets its own plan,
  pressure-tested, in the repository that owns it.
- Working name for the new application: **forge**. It is a placeholder.

## 1. The request
A basic DCC application that agents use to build 3D models, with:
- UberTopo as the modeling kernel, in float, double and exact coordinates;
- a rendering engine with a basic PBR renderer, and shading networks;
- datablocks with schema-based serialization, schemas embedded in files, and support for drivers, animation
  and custom data;
- UX through path.ux, and agents working through the TS bindings;
- an addon system that keeps unrelated workflows (a game level editor, a test-environment tool for drone
  defense, an agentic modeling tool) out of each other's frontends;
- a division of responsibility that still lets coredcc embed in other hosts, Unreal first.

First priority: the data structures, the renderer, shading networks and UberTopo, which is what a test of
agent-driven modeling needs.

## 2. What the repositories have today
Surveyed 2026-12-01. Each line was read in code unless it says otherwise.

### coredcc
- **Datablocks exist** (`lib/`): `Library`, block records, `BlockProvider`, attachments (data that any client
  hangs on any block), references enumerated by the provider, garbage collection, placeholders for unknown
  types.
- **A file format exists** (`lib/io/format.h`, `CDCCLIB`, version 1): chunks, lz4, a checksum, a reference
  table per payload, a payload version per type, `TypeAliases` for renamed types.
  - A payload is free bytes that the provider writes (`BlockWriter::bytes()`), with optional named, tagged
    entries. `coredcc.GraphDef` mixes both.
  - A payload that is a property bag already loads by name, and keeps entries it doesn't know and writes them
    back (`BlockReader::bag`).
  - A save is one buffer in memory, and a load is bounded at 2 GiB by default.
- **Values are scalars and small vectors.** `PropValue` has 12 kinds and no list, struct or bytes. A command's
  inputs and outputs are bags of these, so a command can't take or return a set.
- **Drivers exist** (`drive/`): graphs that drive object channels, kept in a `coredcc.DriverList` block.
  `OverrideProvider` (`scene/overrides.h`) is the hook, and its comment names animation curves as a provider.
  It covers object channels only.
- **Animation does not exist.** It is on the architecture plan's deferred list, as are the Triangles and
  Attributes capabilities.
- **No addon registry exists.** Every registry is per `Runtime` (block types, commands, tools, node types,
  type aliases). There is no registry of menus, keymaps or editors, and a layout describes a property sheet
  only (`list`, `menu`, `include` and `slot` are reserved).
- **Script surface:** `bind/ts` has `openDocument`, `get`/`set`, `invoke`, undo, graphs, tools, and
  `apiCatalog`, which lists every registered struct and command with its metadata. Scripts pull changes with
  `flushChanges`; nothing calls them back.
- **Hosts so far:** a WASM page, Node and NW.js through one N-API `.node`, an Unreal Editor spike, and spikes
  with faberforge and UberTopo (P6b).
- **Native code in a second binary image can't implement coredcc interfaces** (`docs/embedding.md`,
  "Interfaces across binary images"). A call into a script from another thread fails.

### UberTopo (`C:\dev\UberTopo`, master `c541e05`)
- **The three coordinate types exist** and are instantiated: `double`, `float`, and `Lattice` (int64 fixed
  point, the exact one, |raw| ≤ 2^26 per tile). Curves evaluate in `double`. Conversion between coordinate
  types exists per point only.
- **Booleans are a stored tree, not an operation on a complex** (design 08, DEC-022):
  - "The CSG tree is what is stored and edited... A solid is always derived... and is never an operand itself."
  - Operands are immutable `Complex<Lattice>` in an `OperandStore`. A leaf places one by a signed axis
    permutation and an integer translation.
  - "Not done: applying a result to an existing complex."
  - The tree and the operand store have their own `write` and `read`. They are not in UTCX.
- **Serialization of one complex is complete:** `UTCX` format 5, reading back to format 1, with every user
  attribute layer, a content hash and round-trip tests. The undo journal isn't saved. There is no scene or
  document format.
- **Editing:** `Editor<C>` has low-level primitives (make and kill, split and join, imprint, weld), with
  transactions and a journal.
- **The coredcc adapter is on the `delegated-undo` branch,** 15 commits ahead of master. It holds `double`
  complexes only, has no `serialize` and no `Spatial`, and an open follow-up plan (`datapath-undo`) asks
  coredcc for changes to undo.
- **No render mesh.** `face_tess.h` says its triangulation "isn't a render mesh".
- **No bindings and no WASM.** DEC-005 chose a native N-API addon; design 06 says "WASM is not a target".
- **Its root CMake file adds its own litestl** unconditionally. In the P6b spike UberTopo supplied litestl
  and coredcc was added after it.
- **Procedural authoring is research only.** The core data model design is still marked a draft.

### litestl
- **The schema serializer is `io/binfile.h`, and it is a prototype.** It writes the schema at the end of the
  file. It has no migration code, aborts on dynamic arrays, writes pointers as raw addresses, and stores each
  name in 508 bytes. Only its own test uses the schema half.
- sculptcore uses `BinFile` for headers and primitives only. Its mesh format is hand-written.
- It is not compatible with nstructjs, in script syntax or in bytes.

### faberforge (`C:\dev\webgl-app-framework`)
- About 78k lines of host TypeScript and 40k of addons, on about 120k of path.ux. 148 of the 327 host and
  addon files import path.ux, which is its UI, its undo and its datapath layer.
- **Files:** `.wproj` embeds the full nstructjs schema text in every file, with a registry of versioned
  migrators.
- **Rendering:** WebGPU from TypeScript, executing draw batches that sculptcore describes in C++. No GGX, no
  image-based lighting, and shadows are a constant 1.0, so there is no PBR renderer to port.
- **Its viewport cost was measured and fixed** (its profile of 2026-07-15, 1.5M polygons, not re-measured):
  - Before: 40 to 71 ms of main-thread time a frame, mostly property reads across N-API for each of 827 draw
    commands.
  - After caching per batch and using render bundles: 2.0 ms a frame, and sub-range buffer uploads.
- **Shading networks:** eight node types and a WGSL generator. Node groups are stubs.
- **Addons:** a real system (manifests, dependencies, a registration API, build-time `distributions`,
  enabling at run time, feature flags). No profile hides UI by workflow.
- It ships a WASM build for browsers and an embedding API.

### Slang (v2026.23, 2026-11-26)
From its documentation and issue tracker, not tested here.
- Stable: modules (`import`), reflection.
- Experimental: first-order autodiff; higher-order autodiff ("known holes in design"); link-time
  specialization; the generics and interface features.
- A WGSL target exists, without geometry, tessellation or mesh shaders or ray tracing. Slang tests its WGSL
  against Tint (Dawn's compiler) only, and has open issues with naga (wgpu's).
- The C++ target is "preliminary": compute only, with textures left to the client.
- Autodiff works on functions marked `[Differentiable]`. Loops need a bound, and textures and other global
  resources need hand-written derivatives.
- The Windows release package is about 64 MB.

## 3. The strategy in brief
1. **One rule decides where code goes:** what a workflow needs in both forge and Unreal lives below the host,
   in coredcc, UberTopo or a portable addon. What Unreal already has (a renderer, a material system, a UI,
   asset files) lives in the host.
2. **forge does not get its own datablock.** coredcc's blocks are the datablocks. Schemas in files, custom
   properties, animation and the addon registry are added to coredcc.
3. **forge is a new repository:** a C++ host that links coredcc, UberTopo and its renderer into one native
   image, with a TypeScript shell on path.ux.
4. **It runs headless first.** A script edits a model, asks questions about it, renders it to an image and
   saves it. The window comes after that works.
5. **The renderer is written in C++ behind a small GPU backend interface.** A native backend serves headless
   use. In the window, the proven way is for the page to execute the frame C++ describes, so the window does
   not depend on getting a native picture into NW.js.
6. **The first step in each repository is a small one that this draft's pressure test showed is missing:**
   list values in coredcc, and a modeling vocabulary that fits UberTopo's actual Boolean model.
7. **Slang is adopted early as the shader language** if a short spike passes. Its autodiff is not built on yet.
8. **Addons are split in two:** code that registers things (portable, in coredcc), and profiles that decide
   what a workflow's frontend shows. Loading an addon never adds UI by itself, and that includes the list of
   commands an agent is given.

## 4. Division of responsibility

| Concern | Owner | State today |
|---|---|---|
| Containers, bindings, attribute columns, byte IO | litestl | exists |
| Blocks, references, files, placeholders | coredcc `lib/` | exists |
| List, struct and bytes values | coredcc `props/` | to build (§6) |
| Schemas in files, migration | coredcc `lib/io` | to build (§6) |
| Custom properties on any block | coredcc | to build (§6) |
| Properties, datapaths, commands, undo | coredcc | exists |
| Dependency graph, graph definitions | coredcc `graph/` | exists; gaps for shading (§8) |
| Objects, transforms, scenes, picking | coredcc `scene/` | exists |
| Render geometry as a capability (`Triangles`) | coredcc `scene/` | deferred there; to build (§8) |
| Drivers | coredcc `drive/` | exists, object channels only |
| Animation | coredcc, a new optional module | to build, later (§6) |
| Tools, gizmos, overlay DrawList | coredcc `tool/`, `draw/` | exists |
| Property-sheet layouts | coredcc `layout/` | exists |
| Menus, keymaps, editor ids | coredcc `layout/` or the host (§11) | don't exist |
| Addon registry, manifests, profiles | coredcc, a new module | to build (§11) |
| Materials, lights, cameras as neutral blocks | a portable addon | to build (§6) |
| Modeling kernel, exact Booleans | UberTopo | exists |
| Kernel as blocks and commands | UberTopo `dcc/` | on a branch, `double` only |
| Modeling operators and queries | UberTopo | mostly to build (§7) |
| Render tessellation of a complex | UberTopo | to build (§7) |
| Procedural authoring | UberTopo, on coredcc's graph | research only |
| GPU backends, renderer, PBR | forge | to build (§8) |
| Shading networks: node types, compiler | forge | to build (§8) |
| Project file: the library, large data, host sections | forge | to build |
| Import and export (glTF and others) | forge | to build |
| Window, panels, editors | forge, in TS on path.ux | to build (§12) |
| Loading addons, distributions | each host | to build |
| The agent harness and its tasks | forge | to build (§10) |

### Checking the rule against Unreal
In Unreal the host half is replaced, and the lower half is the same code:
- Unreal renders, owns materials, owns undo (`UnrealHistory`) and draws the UI.
- A workflow addon's portable part (block types, commands, graph nodes, tools, property sheets) runs unchanged.
- This is why the datablock, its serialization and the addon registry can't be forge's: an addon that defines
  a block type in forge terms could not load in Unreal.
- **It also applies to materials, lights and cameras.** If they were forge's block types, a level made in
  forge would open in Unreal with placeholders where its material slots point. So their identity and plain
  parameters are neutral blocks in a portable addon. forge attaches a shading network to a material; the
  Unreal host maps the same block to a `UMaterial`.

### Two points where this differs from the request
- **"Faberforge would provide a datablock type."** It should not. coredcc's `lib/` is already that type, with
  a file format and tests, and the alternative in the request ("blocks support custom data and coredcc stores
  animation and drivers there") is what exists: attachments, and the `DriverList` block.
- **"The schema serializer lives in litestl."** It does, but it is not a base to build on (§2). The schema
  layer belongs in coredcc, on the file format that already handles references, renames and unknown types.

## 5. Process architecture

### One native image
- coredcc, UberTopo, the renderer and every native addon are linked into one binary, `forge.node`.
  - Interfaces don't cross binary images, so they can't be separate DLLs.
  - This settles UberTopo's open question in DEC-005 (its own addon or a combined one): combined.
- One litestl, and UberTopo's floating-point rules (`/fp:precise`, no fast-math). In the layout that P6b
  built, UberTopo supplies litestl and coredcc is added after it.
- **What P6b did not show:** it built that layout with the N-API target off, linked two coredcc modules, and
  ran 32 tests. Spike S3 builds all of it as a `.node` and runs coredcc's whole suite under UberTopo's flags.

### Ways to run it
| Mode | Process | Renders with | Used by |
|---|---|---|---|
| Headless | Node + `forge.node` | the native backend, to image files | agents, tests, CI |
| Interactive | NW.js (or Electron) + `forge.node` | see "The window" | people, and agents being watched |
| Embedded | Unreal + coredcc + portable addons | Unreal's renderer | workflows inside Unreal |

- Headless needs a GPU or a software adapter. CI uses the software one.
- WASM is not a target for forge, because UberTopo rules it out. So forge can replace faberforge's desktop
  application at most, not its browser build.

### Why a C++ renderer, stated honestly
The first draft argued from faberforge's measured viewport cost. That cost was fixed in TypeScript (§2), so it
is not the reason. The reasons that remain:
- **One renderer for both modes.** Headless rendering needs no browser, so an agent run or a CI job is a Node
  process.
- **Render features don't grow the binding surface.** faberforge's fix was a cache layer that hides property
  reads across N-API; each new feature that reads C++ state from TypeScript needs the same care.
- **It is the direction the request gives.**

The cheaper alternative is to keep rendering in TypeScript (write PBR there, on faberforge's render graph) and
run agents in headless NW.js, which P6b showed can draw and take a screenshot. It saves the GPU layer and
spike S1, and costs a browser in every agent run. This is decision 1 in §16.

### The window
The renderer decides what is drawn, and talks to the GPU through a backend interface with two implementations:
- **Native:** a device in the process. Used headless.
- **Page:** C++ encodes the frame, and a small TypeScript executor issues it on the page's WebGPU device. This
  is what sculptcore and faberforge do now, at 2 ms of main-thread time a frame once cached.

So the window works with the page backend, and showing a natively rendered picture is an optimization to
evaluate, not a requirement. The ways to do that, for spike S1:
- **Electron's shared-texture import** of a native texture into the page. Found by the pressure test's search,
  not checked here. It would mean Electron in place of NW.js; UberTopo's DEC-006 keeps Electron as a fallback.
- **Reading the frame back** into a canvas. It works everywhere and costs copies.
- **A native window under or inside the NW.js window.** Unpromising: NW.js windows belong to the browser
  process, it has no API for the native handle, and transparent windows have open defects.

Both backends take the same shaders if the native one is Dawn, which is the WebGPU implementation Chromium
uses. That, and Slang testing its WGSL against Dawn's compiler only, is why Dawn is preferred to wgpu-native.

### Threads
- coredcc's API is single-threaded, on the JavaScript thread, and scripts can't be called from another.
- The renderer draws an extracted copy of the scene (§8), so a render thread never touches the Library.
- Long kernel operations block the UI thread at first. Moving them off it is later work.

### What crosses the TS boundary
- UI reads and writes of properties, through datapaths, with one `flushChanges` a frame to learn what changed.
- Input events, one call each.
- Commands and queries from scripts and agents.
- With the page backend: the encoded frame, and buffer contents when geometry changes.

## 6. Data model

### Blocks
- Every persistent thing is a coredcc block.
- **Geometry is whatever implements the render-geometry capability** (§8), not UberTopo specifically. A
  complex, a plain triangle mesh (a 2M-triangle scan from glTF) and later a sculptcore mesh are all blocks
  that an object references as its data.
- **Materials, lights and cameras** are neutral blocks in a portable addon (§4).
- **Large data stays out of the library section.** A save is one buffer, and a load is bounded. Images and
  other large blobs are sections of the project file, or external files, that a block refers to. forge's
  project file is a container around the library section.

### Values: lists, structs and bytes
`PropValue` has scalars and small vectors only. Three things in this strategy need more:
- commands that take or return a set (the faces to extrude, the shells of a complex);
- custom properties and node parameters that are lists (a color ramp's stops);
- schema fields that are arrays, nested structs or blobs.

So the first coredcc step is to give `props/` list, struct and bytes values, through `coerce`, the wire tags
and the TS conversion. It is a change to the core, and it is small next to building a second value system for
files. Until it lands, a command works on the current selection, and a query returns text.

### Schemas in files
What exists already: bag payloads load by name and keep unknown entries. What a schema in the file adds:
- names are written once per type, not once per record;
- a block whose addon is missing can be read and listed by tools and agents, not only round-tripped;
- migrators can rewrite a generic tree of values before the type sees it.

The shape:
- **A schema is a table of property definitions** (name, kind, list or struct or blob, reference kind), written
  once per type in a schema chunk. With list, struct and bytes values, it uses the value system that exists.
  `CDCCLIB` moves to version 2, and version 1 files still load.
- **It is opt-in, a third payload shape** beside free bytes and bags. New types use it. Existing providers
  (`GraphDef` among them) keep their format until someone moves them; their payloads stay opaque to tools.
- **A blob field** (a UTCX complex, a CSG tree) carries its own format tag and versioning. UberTopo keeps
  migrating its own formats.
- **Migration, tried in order:**
  1. By name, with no code: a new field takes its default, an unknown one is kept, a changed numeric kind goes
     through `coerce`.
  2. Aliases for renamed fields, next to `TypeAliases` for renamed types.
  3. Migrators registered per type and version. Addons register their own.
  4. A missing type becomes a placeholder that keeps its schema and bytes.
- **The schema is declared separately from the datapath struct.** Datapath members are an API, with computed
  members and setters with side effects, and reshaping the API must not change files.

litestl's `binfile.h` contributes the idea and no code.

### Custom data, drivers, animation
- **Custom properties:** a built-in attachment type that holds a property bag, reached by a datapath. A bag's
  definitions come from code today, so user-defined ones are stored with it, which the schema chunk gives.
- **Addon data on blocks:** attachments, which exist.
- **Per-element data:** attribute columns, which UberTopo has and saves.
- **Drivers:** exist for object channels.
- **Animation:** a new optional coredcc module, an `OverrideProvider` asked before drivers.
  - Optional, because in Unreal Sequencer owns animation.
  - The real design work is driving any property by datapath, not only object channels. Materials and lights
    need that, and so do drivers.
  - It is not in the first priority and nothing in the first slice waits for it.

### Undo
UberTopo's `datapath-undo` plan asks coredcc for undo modes per member, undo groups, preflight slots,
roll-forward and an interactive write slot. That is coredcc work that the adapter waits on, and it is on
Track A.

## 7. UberTopo as the kernel

### The vocabulary comes first
The first draft assumed "Boolean" is a command on a complex. It isn't (§2). An agent has two ways to model,
and the document must hold both:
- **Direct editing** of a complex through `Editor<C>`.
- **A CSG tree** over immutable exact operands, whose solid is derived.

What that means for the document:
- Block types for a complex in each coordinate type, for a CSG tree and for its operands, each with
  `serialize` over UberTopo's own formats.
- A derived solid is a result to show and to query. Editing it means copying it into a complex first, and
  whether that is supported is UberTopo's to say.
- A task such as "union a box with a cylinder tilted 30°, then extrude a face of the result" can't be done
  today: a leaf is placed by axis permutations only, and a result can't be edited in place.

So Track B starts by writing down what an agent can build with UberTopo as it is, and choosing the first
tasks from that, not from what a general modeler offers.

### Then, in order
1. **The adapter:** the `delegated-undo` branch finished and on master, with what its follow-up plan needs
   from coredcc. Generalized from `double` to the three coordinate types.
2. **Saving:** `serialize` for each block type.
3. **Capabilities:** `Spatial` for picking, and the render-geometry capability, through a tessellator that
   follows curved carriers to a tolerance and reports what changed.
4. **Operators and queries** as coredcc commands: primitive solids, the edits the first tasks need, and
   queries (counts, bounds, validity, measurements, regions and shells). Sets go in and out as list values.
5. **Procedural authoring** builds on coredcc's graph. It follows UberTopo's own research and is not in the
   first slice.

UberTopo gets no bindings of its own. Scripts reach it through commands and datapaths, the same surface the
UI uses.

## 8. Rendering and shading networks

### Render geometry
- The renderer reads geometry through a capability that any block may implement: triangles, normals and the
  attribute layers a material asks for, with a report of what changed. coredcc's architecture plan defers this
  as `Triangles` and `Attributes`; this strategy needs it early.
- It sits below the host because UberTopo implements it, and a portable addon may too.

### Renderer
- **The backend interface and the native Dawn backend first.** sculptcore's `gpu/` layer is the model for the
  interface. Its own backend is wgpu-native, with no texture layer yet, so little of it carries over (S4).
- **Offscreen first.** The first target is an image file.
- **A render world:** the renderer draws an extracted copy of the scene (evaluated transforms, render
  geometry, materials, lights). UberTopo's copy-on-write columns are atomically reference-counted, so the
  mesh side of that copy is cheap and safe across threads.
- **Basic PBR:** metallic-roughness with GGX, sun and point lights, one shadowed sun, image-based lighting,
  tone mapping.
- **Extra outputs:** depth, normals and ids, for picking and for agents (§10).
- **Overlays:** coredcc's DrawList. The test app's TypeScript renderer is the reference.

### Shading networks
- A network is a coredcc `GraphDef` block. That gives it serialization, groups and instancing, undoable edits,
  pointer parameters as references, canonical bytes to hash, and the TS graph API.
- forge registers shader node types and a compiler that walks the definition and emits shader code.
- **`graph/` refuses several things a shading network needs.** These are coredcc changes, on Track A:
  - a node type with no outputs (a material output);
  - a node type with no kernel, since these are compiled and never evaluated;
  - list-valued parameters (a color ramp), which the list values of §6 allow;
  - a literal socket type of the host's own (color);
  - a kind on a definition, so a shading network can't be put in the driver list;
  - a hook to upgrade a node when its type's version changes. Today the version is only stored.
- None of forge's node types is registered in Unreal.

## 9. Slang

### What it would be used for
1. **The shader language of the renderer and of generated network code.** One source for WGSL, SPIR-V and HLSL.
   - Modules replace shader text in template strings, and reflection replaces hand-kept binding and attribute
     tables. Both are marked stable.
   - The HLSL target is a way to take a network into an Unreal material later.
2. **Autodiff.** Fitting material or procedural parameters to a target image, and other inverse problems. It is
   the natural tool for an agent that must match a reference.

Evaluating a network on the CPU through the C++ target was a third use in the first draft. That target is
preliminary and compute-only, so it is not counted.

### Assessment
- **Use 1 is worth adopting from the renderer's first day.** The node library is written once, and moving it
  from WGSL to Slang later means rewriting it.
- **Use 2 is not needed by the first slice, and is marked experimental.** Nothing should depend on it yet.
  Writing node functions as plain functions of their inputs keeps them differentiable later at no cost.
- **Stay on the stable features:** `import`, structs, functions, reflection. Networks compile by generating a
  small module that imports the node library, which needs no link-time specialization and no interfaces.
- **Costs:** a 64 MB third-party compiler in the host, compile latency while editing a network, and a WGSL
  target that is tested against one WebGPU implementation. The "no third-party libraries" rule is coredcc's and
  UberTopo's, and Slang would be in neither.

### Verdict
Useful, and early integration is right, behind spike S2 and together with Dawn. If the spike fails, the
renderer starts on WGSL and the node library is written to be portable.

## 10. Agents
- **Same surface as the UI.** An agent calls commands and reads datapaths. Nothing is agent-only, so everything
  an agent does is undoable, saved and visible in the UI.
- **Self-description.** `apiCatalog` lists every command with its inputs, outputs, ranges and descriptions.
  Tool descriptions for a model are generated from it.
  - It lists everything in the Runtime. It must be filtered by profile (§11), or an agent in a product with
    several workflows is given all of their commands.
- **A text form.** The invocation syntax (`object.add(name="x")`) is a compact way for a model to write calls.
- **Feedback an agent can act on:**
  - errors as `Status`, which carries suggestions;
  - query commands, which need list values (§6);
  - renders from chosen views, with depth, normal and id images;
  - undo, to back out of a bad step;
  - UberTopo's validation, and its content hash to compare results exactly.
- **Reproducible in content, not in bytes.** UberTopo's content hash is deterministic. Block ids are random, so
  two runs save different files. The harness compares hashes and queries.
- **One process per session.** UberTopo aborts on a broken invariant, which ends the process and the document.
  The harness treats that as a result, and a session saves often.
- **A watched agent** drives the window's document from inside the page or over CDP, as faberforge's tests do.
  A second process can't share the document.
- **The harness** is a set of modeling tasks with geometric acceptance checks, run headless.
- **MCP** can come later as a thin wrapper over the same TS functions.

## 11. Addons

### The problem
Unrelated workflows share a great deal of code and must not share a frontend. Some run in forge and in Unreal.

### Three separate ideas
1. **An addon is code that registers things.** It has a manifest (id, version, what it depends on, what it
   needs from a host) and a registration function.
   - It registers into the per-Runtime registries: block types, attachment types, commands, tools, node types,
     structs, property sheets, schemas and migrators.
   - Each registration is tagged with its addon's id. Files record which addons their blocks came from, so a
     load can name the addon that is missing.
2. **An addon has parts.** A portable part, and parts for a host: for forge (render passes, shader nodes,
   editors in TS), for Unreal (actor adapters, panels). A host loads the parts it can serve.
   - What a part needs from the host is declared, a GPU device for example. sculptcore's brushes run as GPU
     compute, so that part of a sculpting addon is a forge part.
3. **A profile is what a workflow's frontend shows.** It names the addons it uses and which commands, tools and
   property sheets appear. The catalog an agent sees is filtered by it too.

### The rule that prevents clutter
**Loading an addon adds no UI.** UI appears only through a profile that names it.
- A *library* addon (UberTopo's procedural authoring, say) has no profile. Others build on it.
- A *workflow* addon (the level editor, the test-environment tool, the modeling tool) depends on library
  addons and supplies a profile.
- Data is never filtered: a file made in another workflow loads, with placeholders for what isn't installed.

### Two levels of selection
- **Distribution, at build time:** which addons a product ships. faberforge's `distributions/` does this now.
- **Profile, at run time:** which workflow the window shows, within a distribution.

### Where it lives
- **coredcc:** the registry, manifests, the ownership tags, and the part of a profile made of coredcc things:
  the addon set, and the visibility of commands, tools and property sheets.
- **Each host, for now:** menus, keymaps, editors and screen layouts. coredcc has no registry for any of them.
  - Moving menus and keymaps into coredcc, so that they are portable too, is a design question of its own.
    `menu` is a reserved layout node, and nothing is planned for keymaps.
  - Until then a profile has a portable half and a host half, and a workflow in Unreal brings its own menus.
- **Each host:** finding and loading addons. forge maps a profile to path.ux screens; Unreal maps it to an
  editor mode.

### Limits to accept at the start
- **Native addons are linked in,** because interfaces don't cross binary images. A distribution is a build.
- **Script addons load at run time,** in script hosts only. Today a script can't provide a block or attachment
  type.
- **A renderer is not portable.** A workflow that needs rendered images in both hosts (a drone's camera) uses
  each host's renderer through its own part.
- **Unloading is deferred.**

### When
The registration function, the manifest and the ownership tag are the first thing built, before UberTopo's
adapter or forge register anything. They are small. Retrofitting ownership onto registries that are already
full is the expensive order. Profiles come with the window.

### Naming
coredcc's documents call the N-API `.node` an addon, and the Runtime has "extensions". `docs/naming.md` defines
neither word. One of them needs settling before the new module is written.

## 12. UI on path.ux
- path.ux stays TypeScript, in the page. coredcc is the one model: its datapaths, its history, its commands.
- **path.ux's own objects stay, as a facade over coredcc.** Its widgets and screens expect them:
  - a context with an `api`, a `toolstack` and a `screen`;
  - property metadata as `ToolProperty` objects;
  - path watching and resolve errors on `DataAPI`;
  - menus that run tool paths;
  - screens saved through nstructjs, which stays the format of UI state.
- What P6b step 11 showed: a property sheet from a coredcc layout, drawn with path.ux widgets, editing and
  undoing through coredcc. It wrapped four methods of `DataAPI` and covered four kinds of widget.
- **Changes path.ux needs,** which no track owned in the first draft and Track D now does:
  - a way to plug in a model;
  - a signal for the start and end of a slider drag, so one drag is one undo record;
  - unit text parsed by the model.
- Its node editor already has a seam for a host's commands (`editors/nodeeditor/delegate.ts`), which the
  shading network editor would use.
- Editors to write: viewport, property sheet, outliner, node editor. faberforge's are references, not ports.

## 13. Repositories
- **A new repository for forge** is recommended, over a branch of faberforge.
  - The toolchains differ: CMake, Ninja and the shared compile cache against pnpm and esbuild.
  - A branch would share history and nothing else. The core, the renderer and the file format are all new.
- **faberforge continues.** forge has no browser build, so it can't replace faberforge there.
- **Submodules of forge:** UberTopo (which supplies litestl, as in P6b), coredcc, path.ux, Dawn, Slang.
- **sculptcore** is not in the first scope. Later it is a candidate sculpting addon.
- **Reading `.wproj` files** is not planned.

## 14. Order of work

### Spikes first
Each is short, and each can change this strategy.

| # | Question | Decides |
|---|---|---|
| S1 | NW.js or Electron? Can a native picture be shown in the page, and is it worth it over the page backend? | §5 |
| S2 | Does Slang produce WGSL that Dawn accepts, for a PBR shader and a generated network module? How long does a compile take? | §9 |
| S3 | Does one image with all of coredcc, UberTopo and one litestl build as a `.node`, load under Node, and pass coredcc's suite under UberTopo's flags? | §5 |
| S4 | What of sculptcore's `gpu/` interface is worth keeping? | §8 |

S1 no longer blocks anything: the window has the page backend to fall back on.

### Four tracks
They run in parallel, in their own repositories.

**Track A, coredcc**
1. The addon registration function, manifest and ownership tags.
2. List, struct and bytes values.
3. The render-geometry capability.
4. What UberTopo's `datapath-undo` plan needs.
5. Schemas in files, and migration. The custom-properties attachment.
6. What shading networks need of `graph/` (§8).

**Track B, UberTopo**
1. The vocabulary: what an agent can build today, and the first tasks.
2. The adapter on master, in three coordinate types, with block types for CSG.
3. `serialize`, `Spatial`, render tessellation.
4. The first operators and queries.

**Track C, forge**
1. The repository, the build and the one image (S3).
2. The backend interface, the Dawn backend and the offscreen PBR renderer (S2, S4).
3. The neutral material, light and camera blocks, as a portable addon.
4. Shading networks.

**Track D, path.ux**
1. The model hook, drag signals and unit text (§12).

### Milestones
1. **Headless agent slice.** A script under Node builds a model with commands, queries it, renders it and
   saves it; the harness runs a first set of tasks. Needs A1 to A4, B1 to B4, C1 to C3, with one fixed
   material. No window, no path.ux, no shading network.
2. **Durable files.** A5 lands, and files carry schemas. Files saved in milestone 1 are test data, not
   documents to keep.
3. **Shading networks.** A6 and C4, edited from scripts.
4. **The window.** The shell (S1), path.ux with Track D, the page backend or a native picture, the first
   editors, coredcc's tools and gizmos.
5. **Profiles and a second workflow.** Proven by two workflows that share a library addon and show different
   frontends and different agent catalogs.
6. **Animation,** and drivers for any property.
7. **Unreal:** one workflow addon's portable part, and a file with neutral materials, in the Unreal plugin.

Milestone 1 is larger than in the first draft: it now waits on four coredcc steps and on UberTopo's
vocabulary. That is the honest size of "agents build models".

## 15. Risks
- **Two young kernels.** UberTopo's data model is a draft, its Boolean model is narrower than a general
  modeler's, and the agent slice depends on operators that don't exist yet.
- **coredcc's core changes.** List values and the `graph/` changes touch reviewed code with many users.
- **Exact coordinates have a range,** and conversions between coordinate types are per point only.
- **Schema design can drift from use.** A5 should be tested against the block types of tracks B and C.
- **path.ux coupling** is deeper than the P6b sheet exercised (§12).
- **Slang's WGSL output,** and compile latency.
- **Two GPU backends** to keep in step, if the window uses the page backend.
- **Linked-in native addons** make every product a build.
- **Five repositories and one litestl.** A litestl change that forge needs goes through litestl's PRs and then
  two or three pin bumps.
- **Crashes.** An abort in the kernel takes the window's document with it.

## 16. Decisions for the owner
Each has a recommendation, and the strategy above assumes it.

1. **Is the renderer C++, given that faberforge's viewport cost is already fixed in TypeScript?** The
   alternative is PBR in TypeScript and agents in headless NW.js (§5). Recommended: C++, for browser-free
   headless runs. It is the closest call here.
2. **Do blocks, schemas and the addon registry go in coredcc, not in forge?** Recommended: yes (§4).
3. **Do materials, lights and cameras become neutral blocks below the host?** Recommended: yes (§4).
4. **List, struct and bytes values in coredcc's `props/`?** Recommended: yes; three parts of this need them (§6).
5. **A new repository, or a branch of faberforge?** Recommended: a new repository (§13). Its name.
6. **Slang and Dawn from the renderer's first day, if S2 passes?** Recommended: yes (§9).
7. **Headless before the window?** Recommended: yes (§14).
8. **One combined native image, UberTopo included?** Recommended: yes; it answers UberTopo's DEC-005 (§5).
9. **Menus and keymaps: portable in coredcc, or each host's?** Recommended: each host's for now (§11).
10. **Is animation after the window acceptable?** Recommended: yes (§6).
11. **Which word is the addon's** (§11)?

## Pressure test record
One test, 2026-12-01, by a fresh agent that had the first draft and the five repositories, and not the
author's reasoning. It read code and documents and built nothing. Four of its findings were checked again in
the source before this revision: the fixed viewport cost, the Boolean model, free-byte payloads and the value
kinds.

### Survived
- coredcc: the file format's features, `OverrideProvider` covering object channels only, per-Runtime
  registries, `apiCatalog`, interfaces not crossing images, scripts not providing block types.
- Custom properties as an attachment: `attachments` is a datapath collection.
- `GraphDef` for shading: groups, pointer parameters as references, unknown node types kept, undoable edits,
  canonical bytes to hash, closure sockets as payload types.
- The render-world copy across threads: litestl's copy-on-write pages are atomically reference-counted.
- UberTopo: three `Editor` instantiations, UTCX format 5, the `face_tess.h` quote, "WASM is not a target",
  DEC-005's open question, the ±2^26 range.
- litestl's `binfile.h` as described.
- faberforge: no GGX or image-based lighting, eight node types, group stubs, the P6b step 11 facts.
- Slang's version, maturity rows, and the WGSL and autodiff limits.
- Offscreen rendering with software adapters exists for `webgpu.h` implementations.

### Broke, and what changed
- **The performance case for a native renderer.** The 20 to 25 fps figure was fixed in faberforge the day it
  was measured. §5 now gives the reasons that remain and names the TypeScript alternative, and it is decision 1.
- **The viewport as the first risk.** With the page backend as the baseline, S1 blocks nothing. The native
  window options were found unpromising in NW.js; Electron's shared texture was added as an option.
- **"Boolean is a command on a complex."** UberTopo stores a CSG tree over immutable exact operands. §7 now
  starts from the vocabulary, with block types for trees and operands.
- **"A payload is a list of tagged values", and "no second type system".** Payloads are free bytes, and values
  have no lists. §6 now adds list, struct and bytes values first, and makes schemas an opt-in payload shape.
- **"Each operator is a command with no further work."** Not for sets. The same list values fix it.
- **Profiles made of coredcc things.** coredcc has no menus, keymaps or editor ids. §11 now splits a profile
  into a portable half and a host half.
- **"S3 is mostly done."** P6b built two modules with N-API off. S3 is restated in full, and the layout in §13
  is corrected: UberTopo supplies litestl.
- **"Merge the adapter."** The branch has an open follow-up plan that needs coredcc changes. Track A has them.
- **"Node type versions"** are a stored number with no hook. §8 lists it with five other `graph/` gaps.
- **Slang:** the package is 64 MB, not 30; the C++ target is preliminary and was dropped as a use; WGSL is
  tested against Tint only, which is now a reason for Dawn.
- **Materials in the host** fail the strategy's own rule when a forge file is opened in Unreal. They are now
  neutral blocks in a portable addon.
- **Geometry as UberTopo only** left no place for an imported scan. The renderer now reads a capability.
- **Milestone order:** milestone 1 needed a light and a camera, the window needed path.ux changes that no
  track owned, and the adapter was scheduled beside the addon registration it should follow. All three fixed.
- **Smaller corrections in §2:** changes are pulled with `flushChanges`; path.ux is about 120k lines;
  faberforge enables addons at run time and has feature flags; `naming.md` defines neither "addon" nor
  "extension".

### Added from its omissions
- The shell choice (NW.js or Electron) as part of S1.
- Large data outside the library section, because a save is one buffer.
- One process per agent session, because the kernel aborts.
- How a watched agent reaches the window's document.
- The agent's catalog filtered by profile.
- path.ux's deeper coupling, and Track D.
- forge not replacing faberforge's browser build.

### Still unverified
- Electron's shared-texture import, and whether Dawn's native output can feed it.
- Whether NW.js forbids external ArrayBuffers. faberforge's document reports the error; NW.js's V8 build file
  turns the sandbox off. It decides how many copies a readback costs.
- That one WGSL source serves the native Dawn backend and the page with no differences.
- Slang's compile latency.
- Whether a derived CSG solid can be copied into an editable complex.
- The claims about Unreal, which rest on its documentation and the P4 and P6b spikes.
- The revision itself: the backend interface, list values in `props/` and neutral material blocks are new in
  draft 2 and have not been tested.
