# DCC host integration strategy

- Status: draft 3. Draft 2 was revised after one pressure test (see "Pressure test record" at the end), and
  draft 3 applies the owner's decisions of 2026-12-01 (§16). Neither revision has been tested again.
  - Spike S3 has run (2026-12-01) and passed. What it found is in §5, §13 and §14.
  - UberTopo's two designs of 2026-12-20, procedural generators and patch surfaces, are fitted in (§7, §14,
    §15, §16). That revision is not pressure-tested either; §7 says which of its statements were checked in
    code.
- Date: 2026-12-01.
- Scope: strategy only. It says what is built where and in what order. Every step below gets its own plan,
  pressure-tested, in the repository that owns it.
- The new application is **forgedcc**, in `C:\dev\forgedcc` (github.com/joeedh/forgedcc). It is meant to
  replace faberforge eventually.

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
- **No registry of kits (the request's addons) exists.** Every registry is per `Runtime` (block types,
  commands, tools, node types, type aliases). There is no registry of menus, keymaps or editors, and a layout
  describes a property sheet only (`list`, `menu`, `include` and `slot` are reserved).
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
  - **Since** (2026-12-20, UberTopo `a94828c`): designs exist for the procedural generators and for patch
    surfaces (§7). No plan is written and nothing is built.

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
1. **One rule decides where code goes:** what a workflow needs in both forgedcc and Unreal lives below the host,
   in coredcc, UberTopo or a portable kit. What Unreal already has (a renderer, a material system, a UI,
   asset files) lives in the host.
2. **forgedcc does not get its own datablock.** coredcc's blocks are the datablocks. Schemas in library files,
   custom properties, animation and the kit registry are added to coredcc, on a serializer in litestl.
3. **forgedcc is its own repository:** a C++ host that links coredcc, UberTopo and its renderer into one native
   image, with a TypeScript shell on path.ux.
4. **It runs headless first.** A script edits a model, asks questions about it, renders it to an image and
   saves it. The window comes after that works.
5. **The renderer is written in C++ against webgpu.h.** Natively that is Dawn, which serves headless use. In
   the window, the page replays the WebGPU calls that C++ recorded, so the window does not depend on getting
   a native picture into NW.js. The recording layer is not built until the window is (§5).
6. **The first step in each repository is a small one that this draft's pressure test showed is missing:**
   list values in coredcc, and a modeling vocabulary that fits UberTopo's actual Boolean model.
7. **Slang is adopted early as the shader language** if a short spike passes. Its autodiff is not built on yet.
8. **Kits (the request's addons, §11 "Naming") are split in two:** code that registers things (portable, in
   coredcc), and profiles that decide what a workflow's frontend shows. Loading a kit never adds UI by
   itself, and that includes the list of commands an agent is given.

## 4. Division of responsibility

| Concern | Owner | State today |
|---|---|---|
| Containers, bindings, attribute columns, byte IO | litestl | exists |
| Blocks, references, files, placeholders | coredcc `lib/` | exists |
| List, struct and bytes values | coredcc `props/` | to build (§6) |
| Schema serializer: field types, encoding, migration | litestl `io/record.h` | exists (step A5) |
| Schemas in library files: references, chunks, placeholders | coredcc `lib/io` | exists (step A5) |
| Custom properties on any block | coredcc | exists (step A5) |
| Properties, datapaths, commands, undo | coredcc | exists |
| Dependency graph, graph definitions | coredcc `graph/` | exists; gaps for shading (§8) |
| Objects, transforms, scenes, picking | coredcc `scene/` | exists |
| Render geometry as a capability (`Triangles`) | coredcc `scene/` | deferred there; to build (§8) |
| Drivers | coredcc `drive/` | exists, object channels only |
| Animation | coredcc, a new optional module | to build, later (§6) |
| Skeletons, poses and their animation curves | coredcc (decision 14) | to design, later (§6) |
| Deforming geometry by a pose | UberTopo, which takes the pose as plain data (decision 14) | to design, later |
| Tools, gizmos, overlay DrawList | coredcc `tool/`, `draw/` | exists |
| Property-sheet layouts | coredcc `layout/` | exists |
| Menus, keymaps, editor ids | coredcc `layout/` or the host (§11) | don't exist |
| Kit registry, manifests, profiles | coredcc, a new module | to build (§11) |
| Materials, lights, cameras as neutral blocks | a portable kit | to build (§6) |
| Modeling kernel, exact Booleans | UberTopo | exists |
| Kernel as blocks and commands | UberTopo `dcc/` | on a branch, `double` only |
| Modeling operators and queries | UberTopo | mostly to build (§7) |
| Render tessellation of a complex | UberTopo | to build (§7) |
| Procedural authoring | UberTopo, with its own graph evaluator; graphs edited as coredcc `GraphDef`s (decisions 10, 11) | designed (§7, "Procedural generators"); no plan, no code |
| Patch surfaces, trimming, intersection edges | UberTopo | draft design, not approved (§7, "Patch surfaces") |
| Reading STEP and IGES | UberTopo, with its own readers; forgedcc's import commands call them | last step of the patch-surface work |
| Instances: the list of them, for any renderer | coredcc's render-geometry capability (decision 15) | nothing exists; to plan |
| Drawing instances | each host's renderer | nothing exists |
| Renderer on webgpu.h, PBR, the page's player | forgedcc | to build (§8) |
| Shading networks: node types, compiler | forgedcc | built without images (C4, 2026-12-14); images and UVs are C4b, to build |
| Project file: the library, large data, host sections | forgedcc | to build |
| Import and export (glTF and others) | forgedcc | to build |
| Window, panels, editors | forgedcc, in TS on path.ux | to build (§12) |
| Loading kits, distributions | each host | to build |
| The agent harness and its tasks | forgedcc | to build (§10) |

### Checking the rule against Unreal
In Unreal the host half is replaced, and the lower half is the same code:
- Unreal renders, owns materials, owns undo (`UnrealHistory`) and draws the UI.
- A workflow kit's portable part (block types, commands, graph nodes, tools, property sheets) runs unchanged.
- This is why the datablock, its serialization and the kit registry can't be forgedcc's: a kit that defines
  a block type in forgedcc terms could not load in Unreal.
- **It also applies to materials, lights and cameras.** If they were forgedcc's block types, a level made in
  forgedcc would open in Unreal with placeholders where its material slots point. So their identity and plain
  parameters are neutral blocks in a portable kit. forgedcc attaches a shading network to a material; the
  Unreal host maps the same block to a `UMaterial`.

### Two points where this differs from the request
- **"Faberforge would provide a datablock type."** It should not. coredcc's `lib/` is already that type, with
  a file format and tests, and the alternative in the request ("blocks support custom data and coredcc stores
  animation and drivers there") is what exists: attachments, and the `DriverList` block.
- **"The schema serializer lives in litestl."** It does, as a prototype (§2). Draft 2 proposed building the
  schema layer in coredcc instead. The owner decided otherwise: litestl's serializer is extended, or rewritten
  there if that is cleaner, and coredcc builds on it (§6).

## 5. Process architecture

### One native image
- coredcc, UberTopo, the renderer and every native kit are linked into one binary, `forgedcc.node`.
  - Interfaces don't cross binary images, so they can't be separate DLLs.
  - This settles UberTopo's open question in DEC-005 (its own addon or a combined one): combined.
- One litestl, and UberTopo's floating-point rules (`/fp:precise`, no fast-math).
- **Spike S3 built it** (forgedcc, `docs/plans/2026-12-01-s3-one-native-image.md`, 2026-12-01, clang-cl):
  - The layout: forgedcc's root adds UberTopo, which adds its litestl and then coredcc from forgedcc's submodule
    (`UBERTOPO_COREDCC_DIR`). coredcc's own `extern/litestl` stays uninitialized.
  - `forgedcc.node` loads under plain Node. A script builds a box with UberTopo, edits it through a datapath,
    and undoes it.
  - coredcc's suite and UberTopo's both pass under UberTopo's flags: 259 of 259 tests in RelWithDebInfo.
  - Exceptions and RTTI are off for the whole image. UberTopo had never been built that way, and nothing broke.
  - MSVC has not been run yet.
- **Rules for the image that S3 found:**
  - **No translation unit of coredcc or UberTopo may target FMA** (`/arch:AVX2`, `-mfma`, `-march`). clang-cl's
    `/fp:precise` allows contraction, so UberTopo's "no contraction" rule holds only while nothing targets FMA.
    The renderer's own files may, if they are compiled apart. forgedcc's build checks this on every run.
  - **The root's flags reach everything added under it,** third-party code included. Slang uses exceptions
    internally, so it and Dawn come in prebuilt, or as subdirectories with their own flags.
  - **S2 chose prebuilt DLLs with C interfaces:** Dawn in `forgedcc_dawn.dll`, behind webgpu.h, and Slang's
    compiler, with DXC beside them, all loaded by full path. The one-image rule is about C++ interfaces, and
    these are C. Dawn's DLL uses the release runtime, so a Debug build of the image needs no Debug Dawn.
  - **coredcc's warnings-as-errors did not hold in this layout,** because UberTopo's litestl is not a system
    include and its headers warn at `/W4`. coredcc's own targets now treat litestl's headers as system headers
    in any layout (`docs/embedding.md`, "Host build flags"), so a host can turn `COREDCC_WERROR` on.

### Ways to run it
| Mode | Process | Renders with | Used by |
|---|---|---|---|
| Headless | Node + `forgedcc.node` | the native backend, to image files | agents, tests, CI |
| Interactive | NW.js (or Electron) + `forgedcc.node` | see "The window" | people, and agents being watched |
| Embedded | Unreal + coredcc + portable kits | Unreal's renderer | workflows inside Unreal |

- Headless needs a GPU or a software adapter. CI uses the software one.
- WASM is not a target for forgedcc, because UberTopo rules it out. So forgedcc can replace faberforge's desktop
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
spike S1, and costs a browser in every agent run. The owner chose C++ (§16).

### The window
The renderer decides what is drawn, and talks to the GPU through webgpu.h and nothing of our own (spike S4;
the owner accepted it, §16). That header has two implementations:
- **Native:** Dawn, called directly, with a device in the process. Used headless.
- **Page:** a generated implementation of webgpu.h that records the calls, and a TypeScript player that
  replays them on the page's WebGPU device. It is built with the window, in milestone 4.
  - Nothing does this yet. faberforge's TypeScript reads sculptcore's C++ objects through bindings and
    caches what it read; no call is recorded.
  - Its 2 ms of main-thread time a frame came from four fixes together: that cache, uniforms written once per
    pipeline, render bundles and culling. It shows a page-side player can be cheap, not that a recorded
    stream is.
  - sculptcore's C++ backend does drive a browser's WebGPU, but as WASM, through emdawnwebgpu.
  - The page side is more than a thin executor: the asynchronous parts of WebGPU (mapping a buffer, errors,
    a lost device) have to behave on it as they do on Dawn.

So the window works with the page path, and showing a natively rendered picture is an optimization to
evaluate, not a requirement. The ways to do that, for spike S1:
- **Electron's shared-texture import** of a native texture into the page. Found by the pressure test's search,
  not checked here. It would mean Electron in place of NW.js; UberTopo's DEC-006 keeps Electron as a fallback.
- **Reading the frame back** into a canvas. It works everywhere and costs copies.
- **A native window under or inside the NW.js window.** Unpromising: NW.js windows belong to the browser
  process, it has no API for the native handle, and transparent windows have open defects.

Both paths take the same shaders, because the native one is Dawn, which is the WebGPU implementation
Chromium uses. That, and Slang testing its WGSL against Dawn's compiler only, is why Dawn was chosen over
wgpu-native.

### Threads
- coredcc's API is single-threaded, on the JavaScript thread, and scripts can't be called from another.
- The renderer draws an extracted copy of the scene (§8), so a render thread never touches the Library.
  - **The copy is taken on the thread that owns the data.** Sharing UberTopo's columns
    (`PagedStore::share`) writes to the source: reference counts, and page checksums in builds with
    `LITESTL_ATTR_CHECKS`. Once taken, the copy can be read from another thread (found by C2's plan).
- Long kernel operations block the UI thread at first. Moving them off it is later work.

### What crosses the TS boundary
- UI reads and writes of properties, through datapaths, with one `flushChanges` a frame to learn what changed.
- Input events, one call each.
- Commands and queries from scripts and agents.
- In the window: a frame's recorded calls, and buffer contents when geometry changes.

## 6. Data model

### Blocks
- Every persistent thing is a coredcc block.
- **Geometry is whatever implements the render-geometry capability** (§8), not UberTopo specifically. A
  complex, a plain triangle mesh (a 2M-triangle scan from glTF) and later a sculptcore mesh are all blocks
  that an object references as its data.
- **Materials, lights and cameras** are neutral blocks in a portable kit (§4).
- **Large data stays out of the library section.** A save is one buffer, and a load is bounded. Images and
  other large blobs are sections of the project file, or external files, that a block refers to. forgedcc's
  project file is a container around the library section.

### Values: lists, structs and bytes
`PropValue` has scalars and small vectors only. Three things in this strategy need more:
- commands that take or return a set (the faces to extrude, the shells of a complex);
- custom properties and node parameters that are lists (a color ramp's stops);
- schema fields that are arrays, nested structs or blobs.

So an early coredcc step is to give `props/` list, struct and bytes values, through `coerce`, the wire tags
and the TS conversion. It is a change to the core. Until it lands, a command works on the current selection,
and a query returns text.

### Schemas in files
What exists already: bag payloads load by name and keep unknown entries. What a schema in the file adds:
- names are written once per type, not once per record;
- a block whose kit is missing can be read and listed by tools and agents, not only round-tripped;
- migrators can rewrite a generic tree of values before the type sees it.

**Two layers** (owner's decision, 2026-12-01):

*litestl `io/`: the general serializer.* It knows nothing of blocks.
- Field types, the schema's own encoding, the packed data, and the generic tree of values that `binfile.h`
  already sketches (`StructData`).
- What the prototype lacks and coredcc needs:
  - dynamic arrays, which abort today, and blob fields;
  - names of any length, in place of 508 bytes each;
  - a hook for references. A pointer field is written as a raw address today. The client must say what a
    reference becomes in the file, since for coredcc it is an index into the payload's reference table;
  - comparing a file's schema with the program's, and the migration levels below;
  - errors returned, not `abort()`, and a budget for hostile input. coredcc's loader takes damaged files and
    bounds what they may allocate;
  - its own namespace. It is in `sculptcore::io` now.
- **Extend or rewrite** is decided in that step's plan. sculptcore calls only the header and primitive half
  of `BinFile`, and nothing but a test uses the schema half, so the schema half can be replaced without
  touching sculptcore. A wholly new system, with sculptcore migrated later, is allowed.
- The work is a litestl PR, made from the submodule checkout of the session that needs it (§14).

*coredcc `lib/io`: schemas in library files.*
- A schema chunk in `CDCCLIB`, which moves to version 2. Version 1 files still load.
- Block and attachment types declare a schema. A property bag maps onto one, so bag payloads get schemas with
  no change to their providers.
- **It is opt-in, a third payload shape** beside free bytes and bags. New types use it. Existing providers
  (`GraphDef` among them) keep their format until someone moves them; their payloads stay opaque to tools.
- References, type aliases and placeholders stay coredcc's.

**Two type systems result, and that is accepted:** litestl's field types for storage, and coredcc's
`PropValue` for the API. coredcc maps one onto the other in one place. Draft 2 tried to avoid this by
making a schema a table of property definitions, which would have kept the serializer out of litestl.

**Shared by both layers:**
- **A blob field** (a UTCX complex, a CSG tree) carries its own format tag and versioning. UberTopo keeps
  migrating its own formats.
- **Migration, tried in order:**
  1. By name, with no code: a new field takes its default, an unknown one is kept, a changed numeric type is
     converted when nothing is lost.
  2. Aliases for renamed fields, next to coredcc's `TypeAliases` for renamed types.
  3. Migrators registered per type and version, over the generic tree. Kits register their own.
  4. A missing type becomes a coredcc placeholder that keeps its schema and bytes.
- **The schema is declared separately from the datapath struct.** Datapath members are an API, with computed
  members and setters with side effects, and reshaping the API must not change files.

### Custom data, drivers, animation
- **Custom properties:** a built-in attachment type that holds a property bag, reached by a datapath. A bag's
  definitions come from code today, so user-defined ones are stored with it, which the schema chunk gives.
- **Kit data on blocks:** attachments, which exist.
- **Per-element data:** attribute columns, which UberTopo has and saves.
- **Drivers:** exist for object channels.
- **Animation:** a new optional coredcc module, an `OverrideProvider` asked before drivers.
  - Optional, because in Unreal Sequencer owns animation.
  - The real design work is driving any property by datapath, not only object channels. Materials and lights
    need that, and so do drivers.
  - It is not in the first priority and nothing in the first slice waits for it.
- **The skeletal system** is coredcc's too, and the code that deforms geometry is UberTopo's (decision 14). The
  owner said the exact system is designed later.
  - UberTopo reads "skeletal system" as skeletons, poses, animation curves and their editing. That is its
    reading, not the owner's words.
  - UberTopo's deformation code can't link coredcc (decision 12), so a pose reaches it as plain data: joint
    transforms and weights, say.
  - A procedural assembly takes its joint motion as an input of a run (§7). The skeletal system is one thing
    that supplies it, and a simulation is another.
  - This strategy places it with milestone 6, since it needs animation curves. The owner hasn't said when.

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
5. **Procedural authoring** is evaluated by UberTopo's own graph evaluator, not by coredcc's (decision 10).
   - People edit its graphs as coredcc `GraphDef`s, and no second graph editor is built (decision 11). They are
     of a compiled kind, as shading networks are, and a bridge translates them for UberTopo's evaluator.
   - Running a generator works without coredcc: only authoring links it (decision 12).
   - It is not in the first slice. Its design is summarized under "Procedural generators" below.
6. **Patch surfaces:** B-spline and analytic surfaces, trimmed faces, and edges that are the intersection of
   two surfaces. See "Patch surfaces" below.

UberTopo needs no bindings of its own so far. Scripts reach it through commands and datapaths, the same surface
the UI uses. It may get a TS binding API if one becomes necessary (the owner, 2026-12-22). forgedcc found that
scripts' batch edits and bulk reads of complexes need none (forgedcc
`docs/research/2026-12-22-script-geometry-api-gaps.md`, §10).

### Procedural generators (UberTopo's design of 2026-12-20)
Read at UberTopo `a94828c`: `docs/design/procedural-generators.md`, `docs/design/procedural-core.md`,
`docs/procedural-decisions.md` (PD-001 to PD-009) and `docs/plans/procedural-tasklist.md`.

- **Status:** a draft. The owner accepted the set of generators and their order. The lists of nodes are
  proposals. None of the tasklist's eleven plans is written.
- **The system is general.** Outdoor environments are its first users, and its nodes, evaluator and placement
  record are not to assume them.
- **Decided by the owner** (2026-12-20, as UberTopo recorded it):
  - Five generators, in this order: a simple building (G1), barriers and power lines (G2), a terrain tile with
    one road (G3), a vegetation stand (G4), a small fenced site (G5). Then the straight skeleton, then water.
  - Generators build in `Lattice` coordinates, which keeps Booleans possible on what they make.
  - A group's randomness comes from a seed input, so equal group instances can share cached results.
  - A building's interior is empty, with one region per storey.
  - Fastening and mating are one op.
  - The skeletal system is coredcc's (decision 14, §6).
- **UberTopo's order of work** (its tasklist):
  1. Move the road builders out of `curves/`.
  2. The bridge spike: from a `GraphDef` to IR text to a result, then the same text run without coredcc. This
     is the first test of decisions 11 and 12.
  3. The evaluator's core, then the placement record (instances, assemblies and joints in one structure).
  4. G1 to G5, one plan each, then the straight skeleton and water.

**What it needs from coredcc**
- **Nothing before the bridge spike.** forgedcc's boundary report (§3, reviewed here on 2026-12-16) found the
  bridge possible on `graph/` as it is, by reading. Whether `GraphDef::topology()` works for a compiled kind was
  not checked, and the spike should check it.
- **Known additive work, with no date:** a group instance that stays on a pinned version of its definition.
  Today an instance always follows the latest one. G5 is the first generator that calls groups.
- **The upgrade hook for node types** (A6's stage G6, which the owner put off) gets its first user here. Every
  op has a version, and coredcc keeps a node type's version as a number that nothing acts on. This is this
  session's reading; UberTopo hasn't asked for the hook.
- **Not coredcc's:** iteration over elements. `graph.foreach` doesn't belong to compiled kinds, so UberTopo has
  a node of its own (`group.map`).

**What it takes to see a generator's output**
UberTopo's tasklist lists this as later and not approved, and wants it before G1 can be looked at in forgedcc.
Three pieces are missing, and each was checked in code on 2026-12-20:
1. **A block that holds a `Lattice` complex.** UberTopo's adapter registers the `double` complex only
   (`dcc/complex_api.h`: "Only C = double"). Track B's step 2 already asks for the three coordinate types.
   - The boundary report's design is that output is derived, stays in the evaluator's store, and shows in the
     document through one Transient block, or one per tile. No tree or road segment is ever a block.
2. **Render tessellation (B3).** UberTopo has no plan for it yet.
   - Its first half is enough for a building with straight edges, and UberTopo has been asked to plan it
     (§14, Track B, "Asked by forgedcc").
3. **Instances.** G2 onward makes placement records: a prototype, a transform, a mirrored flag and attributes.
   G4 makes them in large numbers.
   - coredcc's render-geometry capability describes one mesh per block. Only a pick result carries an instance
     number (`scene/pick.h`).
   - forgedcc's renderer plan of 2026-12-17 doesn't mention instances.
   - **Decided** (decision 15): instances reach a renderer through coredcc's capability, as a list of
     transforms over a prototype's mesh. By §3's rule this belongs below the host, since Unreal draws
     instances too and would read the same list. A mirrored instance reverses winding, which the list has to
     say.
   - It has no plan yet. The plan has to fit UberTopo's placement record (its tasklist's plan 4), which isn't
     written either.
   - **What forgedcc's renderer session said** (2026-12-20, from reading its code; nothing measured):
     - Nothing in the renderer's design blocks instances. Objects already share meshes, and the shaders read
       each object's record from one buffer by instance index.
     - It takes a transform's mirroring from the determinant's sign, so it doesn't depend on a mirrored flag.
     - Large numbers need work there: each object has its own CPU record, id, draw item and shadow-caster
       entry. The cut view works object by object.
     - It asks three things of the capability's plan: say whether each instance can be picked by itself; keep
       the order of instances stable between evaluations, or give them keys, so a small change doesn't upload
       everything again; say which attributes a material may read per instance.

**What else follows**
- **An agent authors a generator as it does a shading network** (milestone 3): it edits a `GraphDef` from a
  script and runs a command. No new script surface is planned.
- **Input from the document** (a curve someone drew, a complex) goes into a run as a snapshot with its content
  hash, not as a block id (the boundary report, §3).
- **Parameters are inputs of a run,** not part of the IR, so dragging one translates nothing again.
  `structureVersion` and `contentVersion` already tell the two kinds of edit apart.

### Patch surfaces (UberTopo's draft of 2026-12-20)
Read at UberTopo `a94828c`: `docs/design/nurbs-surfaces.md` (draft v0.1) and
`docs/research/surface-intersection.md`.

- **Status:** a design, not reviewed by a fresh agent and not yet approved as a whole. The owner's direction
  and three acceptances in it are recorded there.
- **The owner's direction** (2026-12-20, as UberTopo recorded it):
  - An edge between two trimmed patches stores which branches and cuts of the intersection it is. Its curve is
    evaluated on demand, to a precision the user chooses. No high-degree polynomial is stored.
  - Importing NURBS is likely: STEP and IGES, with UberTopo's own readers, at the end.
  - Intersection is needed for later procedural work.
- **What the design adds:**
  - B-spline surfaces (non-rational first), and cylinder, cone, sphere, torus and surface of revolution as
    kinds of their own.
  - A third class of face, "parametric", for a face that projects onto no axis. It is the largest change.
  - The intersection edge, tolerant edges for faces that only nearly meet, and the operators intersect,
    imprint and trim.
  - A refusal that is data: a status with a named reason, where it happened and how close it came. Generators
    and agents can act on it.
- **Not in it:** curved Booleans. Booleans stay polyhedral (UberTopo's DEC-022), so the example above of a
  tilted cylinder as a Boolean operand still can't be done.
- **Its order of work:** analytic pairs; a plane against a heightfield; B-spline surfaces and parametric faces;
  intersection of patches that cross cleanly, with imprint and trim; declared tangent contacts; singular cases
  and rational surfaces; the STEP and IGES readers.
- **Where it meets the procedural work:** water (the tasklist's plan 11) needs shorelines, which is the second
  step here. Nothing in G1 to G5 needs it. Which generators need intersection first is open there (OI-NS-6).

**What it means outside UberTopo**
- **coredcc: nothing is asked.** All of it works without coredcc. As this session reads it, the render-geometry
  capability already carries what a curved face needs: positions, normals, the `face` role and changed runs.
- **§8's "coarse stand-in" needs another look** when the parametric face is planned. Its triangulation is
  refined until a certified bound is met, so it is no longer coarse. B3 is still what gives a renderer a mesh.
- **The agent's vocabulary** (Track B's step 1) grows by trimmed surfaces. A command returns a refusal as a
  value, and list and struct values (A2) can carry it.
- **forgedcc** gets import commands for STEP and IGES that call UberTopo's readers, and a setting for the
  precision. §4 had all import in forgedcc; these two readers are UberTopo's by the owner's direction.
- **litestl** may get interval arithmetic (UberTopo's OI-NS-3), which is a PR and pin bumps for every host.

## 8. Rendering and shading networks

### Render geometry
- The renderer reads geometry through a capability that any block may implement: triangles, normals and the
  attribute layers a material asks for, with a report of what changed. coredcc's architecture plan defers this
  as `Triangles` and `Attributes`; this strategy needs it early.
- It sits below the host because UberTopo implements it, and a portable kit may too.
- **What the renderer needs of it** (forgedcc's C2 plan, "For forge-planner"; step A3 starts from this list):
  - triangles as `uint32` indices into per-corner or per-point arrays;
  - positions and normals in the block's own space;
  - attribute layers asked for by name, with a default fill where a block has no such layer;
  - local bounds;
  - a version per block, and the ranges that changed since a given version, or "all";
  - callable on the JavaScript thread. The renderer copies what it needs.
- **Until A3 and B3 exist, the renderer does not use it.** C2 triangulates UberTopo's complex itself, with
  `FaceTess`, behind a source that has the capability's shape, so the swap stays local to it.
- **UberTopo plans one shared cache of face triangulations** (`topo::TessCache`; its UV plan,
  `docs/plans/2026-12-02-uv-generation.md` §4.3 and §14, at UberTopo `3b6b760`; a plan, not built).
  UberTopo's implementation of the capability reads it. This is the plan after A3's requests of 2026-12-02
  and a review in UberTopo:
  - **One cache, one owner** (the owner decided UberTopo's OI-UV-5, 2026-12-02). In `dcc/` the block owns it
    and is its only updater. Its spatial index, the render source and `FaceBvh` read it. `FaceBvh` keeps the
    per-tree bounds, tree count and bounds-changed signal coredcc uses.
    - **Revised by the owner, 2026-12-04** (UberTopo `b34ad0e`, the UV plan's §4.3, W1c and §13): one shared
      cache is the default, and a second copy of a face's triangles needs a reason written in the plan.
      `FaceGrid` moves to the cache too, and the copy the frozen caches kept is deleted. The type is
      `topo/tess_cache.h`; the editor owns the instance, which in `dcc/` is the block's one cache.
    - `changed_since` and the per-face box and normal (W1b), and the readers' move (W1c), are scheduled in
      UV phase 3, before the UV API, and wait on nothing.
    - **W1c is built** (UberTopo `6ff65fd`, 2026-12-04, as that session reported): `FaceBvh::bounds()` and
      `BvhUpdate::bounds_changed`. coredcc's `Spatial` needs no more than these: it asks a block for one box,
      `localBounds()`, and asks again only after `invalidateData` names positions or topology.
    - Nothing A3 asked for changes.
  - **One owning thread,** which runs every update and takes every copy: the thread coredcc calls the
    block's slots from. A copy, once taken, is never disturbed by a later update.
  - **An entry per face,** found through a per-face table: its corner positions, its triangles as `uint32`
    corner indices local to the face, and a corner-to-coedge map for straight-edged faces.
  - **No stored block-wide offsets.** A face whose corner count changes would shift every later face's
    offset. The cache numbers faces on demand, and a consumer that keeps a numbering (an index buffer) learns
    which faces' counts changed.
  - **"Changed since"** takes a generation the reader keeps, so several readers can ask. It lists rebuilt,
    new and deleted faces, and only real changes: an attribute write reports nothing.
    - It answers "all" after a full rebuild or drop (a Boolean, a tolerance change, compaction). An ordinary
      undo gives an exact list.
    - It is a later work item (W1b) than the cache. Until it is built, a reader is told "all" each time.
  - **Attribute columns are not in the cache's stamps,** so a UV edit re-sends one layer and no indices.
  - **Curved and surfaced faces** keep their straight triangulation, flagged as a coarse stand-in. B3's
    tessellation is a second layer beside it, read where it exists.
- **What this means for A3:**
  - The capability's changed ranges are in block-wide arrays, and a face that changes its corner count moves
    everything after it. The capability must let an implementation report "from here to the end", or "all".
  - Choosing between B3's layer and the stand-in happens inside UberTopo's implementation. The renderer
    sees one mesh.
  - A straight-edged face's render mesh is exactly its triangulation, the same on every machine. UV quality
    is judged on those triangles, so what is judged is what is drawn.

### Renderer
- **The GPU interface is webgpu.h,** with Dawn under it (§5, "The window"). There is no interface of our own
  to design first.
- **sculptcore's `gpu/` layer gives ideas and no code** (spike S4; the owner accepted it, §16). Its backend
  is wgpu-native and has no texture layer yet.
  - The ideas: retained draw lists with an id and a version, bundles built from them, dirty-range uploads,
    bindings grouped by how often they change, and attribute requests by name.
  - They are rewritten in the renderer, above webgpu.h.
- **Offscreen first.** The first target is an image file.
- **A render world:** the renderer draws an extracted copy of the scene (evaluated transforms, render
  geometry, materials, lights). UberTopo's copy-on-write columns are atomically reference-counted, so the
  mesh side of that copy is cheap, and safe to read across threads once it is taken. Taking it is the owning
  thread's job (§5, "Threads").
- **Basic PBR:** metallic-roughness with GGX, sun and point lights, one shadowed sun, image-based lighting,
  tone mapping.
- **Extra outputs:** depth, normals and ids, for picking and for agents (§10).
- **Overlays:** coredcc's DrawList. The test app's TypeScript renderer is the reference.

### What C2 built
The offscreen renderer exists (forgedcc `7b9635d`, 2026-12-02; its record is forgedcc's
`docs/plans/2026-12-01-c2-offscreen-pbr.md`, "Outcome"). The figures below are that session's, not checked here.
- **From a script:** under plain Node, a script builds a document and calls `forgedcc::render(host, settings)`.
  - It writes the picture (PNG), depth and normals (PFM), and the ids (raw `uint32`, with a PNG to look at).
  - It returns an id table that names each object as pointer text, with counts, times and warnings.
  - It uses the software adapter (WARP) by default, and the GPU with `FORGEDCC_ADAPTER=hardware`.
  - The camera and lights come from the call's settings until C3's blocks exist.
- **The PBR listed above is all there,** with 4x MSAA and up to 16 point lights. Shadows are one sun's, not
  cascaded. The optional HDR picture isn't written.
- **Ownership:** one renderer and one device for the process, made on the first render and never destroyed.
  Each document owns its extractor, render world and GPU cache, and drops them first.
- **Render world:** the extractor reads the evaluated scene's visible members through a `GeometrySource`
  interface shaped like the render-geometry capability. Its only source tessellates UberTopo's complex, keyed
  on `Complex::version()`, which the UberTopo session confirmed is safe until B3.
- **Draw lists** are one per material program and culled whole by their union bounds, so a list with one
  object in view draws all of its objects.
- **The rules hold, counted:** an unchanged frame writes 0 bytes and encodes no render bundle (it is still
  drawn and read back); one moved object writes 176 bytes; a mesh edit sends its changed range.
- **Times at 1024 by 1024, for 1 to 1,000 boxes:**

  | | Software adapter | RTX 5050 |
  |---|---|---|
  | First frame | about 1.1 s | 0.7 to 1.6 s |
  | Later frames | 31 to 82 ms | 7 to 16 ms |

  Most of a first frame is the renderer starting. C2's plan listed the software adapter's speed as a risk;
  it didn't happen.

### Framebuffer effects
What the owner asked for on 2026-12-17. It is a requirement, not a design: the design is a forgedcc plan.
- **One plan covers this section and the next** (owner, 2026-12-17): the pipeline, point light shadows, area
  lights and a frame accumulator. forgedcc-1 was asked for it the same day.
  - **The plan:** forgedcc `docs/plans/2026-12-17-renderer-pipeline.md`, draft 2, on the branch
    `renderer-plan` (forgedcc PR 13). Steps 1 to 3 below are done (2026-12-17); it waits for step 4.
  - It adds ten proposals the owner didn't ask for, mostly for what a CAD agent needs of a render, and five
    open questions.
  - **The owner's answers, as forgedcc-1 reported them** (2026-12-17; given in forgedcc's session, not this
    one): all ten proposals are in; an area light's brightness is the user's choice of candela or nits,
    candela by default; scattering waits for C4b's image textures; accumulation stays inside one call until
    there is a window. Whether the default picture stays as it is was still open.
  - **Of coredcc it asks one thing,** for its face ids: a standard attribute name in the render-geometry
    capability for the face a vertex belongs to.
    - **The role `face`** (owner confirmed, 2026-12-17; forgedcc-1 agreed the same day): one float for each
      render vertex, a whole number from 0, with the fill −1 for "no face". A triangle's three vertices carry
      the same number, so a block whose faces share vertices doesn't answer it and isn't asked to split them.
    - What a number means is the block's, for the geometry version it came with. coredcc has no method from
      a number to a face's datapath; that is between forgedcc and UberTopo.
    - **Built** (coredcc `c5b229e`, 2026-12-17, CI green), after the owner approved the renderer plan in
      forgedcc's session (forgedcc `3da3559`). The largest number is 16,777,215, and a given value that
      isn't a face number is refused. `docs/render-geometry.md` has the rules.
- **Its steps:**
  1. a high-level plan;
  2. a pressure test against two goals, basic PBR workflows and the rendering a CAD LLM agent might need;
  3. the results folded back in;
  4. the owner's review.
- **After the owner approves it,** an implementation plan is written and pressure-tested. Nothing is built
  before that.
- **The renderer needs a pipeline of passes that can be configured,** in place of the one fixed post pass.
- **At the least it serves:**
  - screen-space ambient occlusion, with its low-resolution pass, upsampling and denoising;
  - the passes subsurface scattering needs;
  - for CAD work, a cavity pass and a sharpening filter.
- **Later:** a system that computes a voxel radiance field.
- **What exists** (read in forgedcc at `70679c1`, 2026-12-17):
  - One post pass: exposure, a tone map and sRGB encoding (`render/shaders/post.slang`). It is one pipeline
    that reads the resolved radiance, with no chain and no intermediate targets.
  - A prepass that writes linear view depth, world normals and object ids. Nothing on the GPU reads them: they
    are outputs read back for picking and agents, and the prepass runs only when one is asked for.
  - The prepass always has one sample a pixel. The main pass has one or four (`FrameSettings::samples`, four by
    default), resolved before post. An effect that reads both must handle the difference.
  - The frame's order: the sun's shadow map, the prepass, the main pass with the background drawn at its end,
    then post. forgedcc-1 confirmed this list on 2026-12-17.
  - §11 says a kit's forgedcc part can bring render passes. Nothing registers one yet.
- **Shadows are one sun's,** from one orthographic map (2048 square by default) fitted to the receivers in view
  and filtered by 3×3 taps. No cascades, and no shadows from point lights.

### Shadows and accumulated frames
Also the owner's, on 2026-12-17. The plan named under "Framebuffer effects" covers it.
- **Point lights cast shadows,** from shadow maps of their own. A point light already has `castShadows`, on
  by default, which the renderer ignores today.
- **A picture can be accumulated from many samples when the user wants it,** as Blender's EEVEE does: each
  sample changes something at random and the frames are averaged.
  - The owner's example: on an area light, each sample moves the shadow map's origin to a random point of the
    light, so the average is a soft shadow of the right width.
  - It is optional. A single frame stays a complete picture.
- **What that needs that doesn't exist** (forgedcc at `70679c1`):
  - Area lights. The `render` kit's `LightKind` is sun, point or environment, and a light has no size.
  - A target that keeps the running average, and a count of samples that resets when anything the picture
    depends on changes. forgedcc's plan keeps the average inside one render call until there is a window,
    and asks the owner whether that is enough (its open question 5).
  - A source of random numbers for a sample that passes can read. The configurable pipeline should give its
    passes the sample's number, since ambient occlusion and the anti-aliasing of the main pass can use the
    same accumulation.

### Custom overlays (unscheduled)
The owner's, on 2026-12-17: at some point there is to be an API for custom overlays, for visualization of
several kinds. No plan is written, and it has no place in the order of work yet; its plan comes later.
- **What it is for,** in the owner's examples: debugging, and engineering data such as strain maps and the
  state of a finite element analysis.
- **Who would use it** isn't decided. Kits and scripts are the likely callers, as agents are for the
  renderer's other outputs (§10).
- **What exists to start from:**
  - coredcc's DrawList (`docs/drawlist-format.md`): lines, points, triangles with a color per corner, and
    shapes, with depth modes. It is what tools and gizmos draw. forgedcc doesn't draw it yet; C2 put that
    with the window.
  - The render-geometry capability's named attributes (A3), which is how a value per vertex or per corner
    reaches the renderer today.
- **Decided by the owner** (2026-12-17), in answer to forge-planner's first two questions: "both,
  configurable".
  - **An overlay's author chooses whether it takes part in the material system.** A field over a surface,
    such as a strain map, can be drawn over the picture or can shade the object itself.
  - **Users and agents choose which overlays are rendered,** offscreen and in a window alike.
  - **One overlay can be rendered on its own,** through the API. An agent either combines overlays in an
    ordinary render or renders them one at a time, as it wants. Nothing about overlays is saved separately:
    this replaced "save them independently" when forge-planner asked what that meant.
- **The API is forgedcc's** (owner, 2026-12-17). An overlay written against it runs on forgedcc's renderer,
  and not in Unreal. What a kit's portable part can ask of any host is the next section's.

### A render request any host answers (unscheduled)
The owner's decision on 2026-12-17, on forge-planner's recommendation: a narrow interface in coredcc, as an
item of its own, with no plan and no place in the order of work yet.
- **Why:** coredcc says what a renderer reads (render geometry, the DrawList, the evaluated scene, graphs for
  shading) and nothing about how one is asked to render. `forgedcc::render` is forgedcc's API, so a kit's
  portable part or an agent can't ask for a picture without knowing its host (§11, "A renderer is not
  portable").
- **What it is:** a request (a camera, a size, and which outputs and overlays are wanted, by name) and a
  result (images and an id table), which each host's renderer implements.
- **What it is not:** passes, shaders, effects' settings or GPU resources. Those stay each host's.
- **When:** not before forgedcc's renderer plan is approved, since that plan decides the names of the outputs
  and several of its proposals (readable data, named views, comparing two renders) are requests of this kind.

### Geometry from script objects
Set aside by forgedcc on 2026-12-21 (its `docs/plans/2026-12-21-render-geometry-source.md`, "Not in it"), and
handed out on 2026-12-22 (§14, "Open forgedcc items"). **It is forgedcc-2's task now** (the owner, to this session,
2026-12-22): that session works on it across forgedcc, UberTopo and coredcc as one piece of work. coredcc's
first part is built, and coredcc has no plan open for it.
- **What it is:** forgedcc drew any data block that gives render geometry, and skipped objects that carry
  their own, which are a script's object types (`defineObjectType`). Reading one calls a script in the middle
  of a render, where it can throw or start another render.
- **How it went on 2026-12-22,** in coredcc-1's session, as coredcc-1 reported and coredcc's history shows.
  The owner then told this session where the task ends up, which is the line above:
  - First a coredcc plan for data block types defined by a script (`2026-12-22-script-data-types.md`, now
    marked superseded). It would have left such blocks out of a saved document.
  - Then the owner chose UberTopo complexes for script geometry that is shared and saved, since a complex is
    a data block that coredcc already saves. A second coredcc plan covered it in four stages across the three
    repositories.
  - Then the owner moved all of that work to forgedcc. The second plan was deleted from coredcc (`5784a66`);
    its text is in coredcc's history at `eb3656f`,
    `docs/plans/2026-12-22-script-ubertopo-geometry.md`.
- **What coredcc built** (`ccb1696`; `docs/script-hosts.md`, `docs/render-geometry.md`):
  - `script::hostGate`, by which a host refuses a render or a command started from inside a script's slot;
  - `geometryVersion(rt, g)`, which gives a script's failure as a Status;
  - a table of what a failed read gives a host.
- **Not done in coredcc:** generic geometry reads for scripts (`readGeometry`, typed arrays as lists).
- **The owner's answers that the deleted plan recorded** (`eb3656f`, its §9). They are for whoever builds the
  UberTopo side, which is forgedcc-2 now:
  - UberTopo owns primitive commands such as box and cylinder.
  - No snapping of faces to a plane. `projectable` and the script's own rounding are enough.
  - A complex made by a script is kept with `FakeUser`, not `Root`.
  - A batch edit's default seed is the complex's content hash and the op's index.
  - UberTopo's half is tested under N-API only.
- **Still open with the owner:**
  - Whether a pick is turned into an element's path by a forgedcc helper or by a new slot on coredcc's
    `Spatial`.
  - Saving a document that holds a script object type. Their storage is `Unspecified`, so a coredcc save
    refuses the whole document, and forgedcc saves through coredcc. forgedcc's PR #64 draws such objects.

### Shading networks
- A network is a coredcc `GraphDef` block. That gives it serialization, groups and instancing, undoable edits,
  pointer parameters as references, canonical bytes to hash, and the TS graph API.
- forgedcc registers shader node types and a compiler that walks the definition and emits shader code.
- **`graph/` refuses several things a shading network needs.** These are coredcc changes, on Track A:
  - a node type with no outputs (a material output);
  - a node type with no kernel, since these are compiled and never evaluated;
  - list-valued parameters (a color ramp), which the list values of §6 allow;
  - a literal socket type of the host's own (color);
  - a kind on a definition, so a shading network can't be put in the driver list;
  - a hook to upgrade a node when its type's version changes. Today the version is only stored.
  - **Implicit conversion that a compiler can use** (added 2026-12-13). A link between two socket types is
    allowed when a conversion is registered, but a conversion is a C++ function over run-time values
    (`SocketTypeRegistry::addConversion`), which a compiler of nodes that are never evaluated can't call.
    - **The owner's choice (2026-12-13): Blender's implicit casting.** Value sockets convert without a node:
      float, int and bool to each other, a float to a vector or color, a vector or color to a float, a
      vector to a color and back.
    - **A shader closure socket converts to nothing and from nothing:** a closure links only to a closure.
      A socket type with no registered conversion already behaves so.
    - **One rule for every graph (the owner, 2026-12-13):** the same conversions hold in evaluated graphs,
      drivers included, as Blender has one rule for every node tree. Some links a driver graph refuses
      today (a vector into a float) become legal.
- None of forgedcc's node types is registered in Unreal.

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

### Spike S2's result
**It passed** (forgedcc, `docs/plans/2026-12-01-s2-slang-wgsl-dawn.md`, "Outcome", 2026-12-01).
- A PBR shader and generated network modules compile to WGSL that Dawn accepts: 17 programs, on a software
  adapter and on a GPU. CI can run it, since GitHub's runner has the software adapter.
- Slang's reflection agrees with the WGSL it emits, and a test checks that, so an upgrade of Slang that changes
  bindings fails a test.
- Numbers match C++: bit for bit on the software adapter, within 4.7e-7 on the GPU.
- **Times:** an edited network is ready to draw in 84 ms, and a cold start takes 110 ms. The owner accepted
  both, 2026-12-01.
- **The WGSL target's limits, as rules the shader generator follows** (the plan's "Shader rules"):
  - a generated network samples textures only in uniform control flow: it evaluates every node and selects at
    the end, and never returns early before a sample;
  - no `bool` or `half` in uniform data;
  - shadows use `DepthTexture2D` with comparison samplers;
  - layouts are made per pipeline, not per program.
- Not checked: the same WGSL on the page's own WebGPU, under NW.js.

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

### C++ plugins (before the window)
The owner's, on 2026-12-22. No plan is written. The system is designed and built at some point before the
frontend shell (§14, milestone 4).
- **What they are for:**
  - Agents implement missing functionality quickly, when they need it. What proves useful can then be added to
    UberTopo's API.
  - Agents manipulate a mesh directly, at a very low level. Scripts don't do fine-grained topology editing (forgedcc
    `docs/research/2026-12-22-script-geometry-api-gaps.md`, §7, "The owner's answers"), so plugins are where that
    work goes.
- **How they are built:**
  - coredcc gets an API that takes a path to a plugin's sources and compiles them.
  - It compiles them with the compiler that built the host. A plugin then uses the host's C++ API directly, and no
    intermediate C API is needed.
  - Kits register build handlers with that API, UberTopo's for example, for plugins built against them.
- **Lifetime:** a plugin can be unloaded or replaced.
- **Left for its design,** in the owner's example: how coredcc finds compilers, CMake and the rest. This session
  adds one: what becomes of the commands, types and undo records a plugin registered when it is unloaded or
  replaced.
- **What already fits it:** an UberTopo operator is a plain C++ function with a thin command (UberTopo
  `docs/procedural-decisions.md`, PD-005). That is also the shape a plugin adds, and the shape its work keeps when
  it moves into UberTopo.

## 11. Kits

### The problem
Unrelated workflows share a great deal of code and must not share a frontend. Some run in forgedcc and in Unreal.

### Three separate ideas
1. **A kit is code that registers things.** It has a manifest (id, version, what it depends on, what it
   needs from a host) and a registration function.
   - It registers into the per-Runtime registries: block types, attachment types, commands, tools, node types,
     structs, property sheets, schemas and migrators.
   - Each registration is tagged with its kit's id. Files record which kits their blocks came from, so a
     load can name the kit that is missing.
2. **A kit has parts.** A portable part, and parts for a host: for forgedcc (render passes, shader nodes,
   editors in TS), for Unreal (actor adapters, panels). A host loads the parts it can serve.
   - What a part needs from the host is declared, a GPU device for example. sculptcore's brushes run as GPU
     compute, so that part of a sculpting kit is a forgedcc part.
3. **A profile is what a workflow's frontend shows.** It names the kits it uses and which commands, tools and
   property sheets appear. The catalog an agent sees is filtered by it too.

### The rule that prevents clutter
**Loading a kit adds no UI.** UI appears only through a profile that names it.
- A *library* kit (UberTopo's procedural authoring, say) has no profile. Others build on it.
- A *workflow* kit (the level editor, the test-environment tool, the modeling tool) depends on library
  kits and supplies a profile.
- Data is never filtered: a file made in another workflow loads, with placeholders for what isn't installed.

### Two levels of selection
- **Distribution, at build time:** which kits a product ships. faberforge's `distributions/` does this now.
- **Profile, at run time:** which workflow the window shows, within a distribution.

### Where it lives
- **coredcc:** the registry, manifests, the ownership tags, and the part of a profile made of coredcc things:
  the kit set, and the visibility of commands, tools and property sheets.
- **Each host, for now:** menus, keymaps, editors and screen layouts. coredcc has no registry for any of them.
  - Moving menus and keymaps into coredcc, so that they are portable too, is a design question of its own.
    `menu` is a reserved layout node, and nothing is planned for keymaps.
  - Until then a profile has a portable half and a host half, and a workflow in Unreal brings its own menus.
- **Each host:** finding and loading kits. forgedcc maps a profile to path.ux screens; Unreal maps it to an
  editor mode.

### Limits to accept at the start
- **Native kits are linked in,** because interfaces don't cross binary images. A distribution is a build.
- **Script kits load at run time,** in script hosts only. Today a script can't provide a block or attachment
  type.
- **A renderer is not portable.** A workflow that needs rendered images in both hosts (a drone's camera) uses
  each host's renderer through its own part.
- **Unloading is deferred.**

### When
The registration function, the manifest and the ownership tag are the first thing built, before UberTopo's
adapter or forgedcc register anything. They are small. Retrofitting ownership onto registries that are already
full is the expensive order. Profiles come with the window.

### Naming
The unit is a **kit** (owner, 2026-12-01): `Kit`, `KitDef` for its manifest, a kit id. The request called it an
addon. The plan is [A1: kits](2026-12-01-a1-kits.md), built on 2026-12-01; [kits.md](../kits.md) describes
what exists: loading, owners, strict mode and kits in scripts. Profiles and a file's list of kits don't yet.
- "Addon" stays what coredcc's documents already use it for: the N-API `.node` file.
- "Extension" stays the Runtime's (`Runtime::ext`).
- `docs/naming.md` records all three.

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
  - a signal for the start and end of a drag, so one drag is one undo record. Sliders have had it since
    path.ux `cf153444` (2026-12-02). Still missing: the same for a vector's components (location, rotation,
    scale), and routing the signals to a plugged-in model (forgedcc's D1 plan, 2026-12-15);
  - unit text parsed by the model.
- Its node editor already has a seam for a host's commands (`editors/nodeeditor/delegate.ts`), which the
  shading network editor would use.
- Editors to write: viewport, property sheet, outliner, node editor. faberforge's are references, not ports.

### Visual design
What the window looks like is designed with the `frontend-design` skill (the plugin of that name, enabled in
forgedcc's and coredcc's `.claude/settings.json`; owner, 2026-12-02). The session that does the work invokes
it at these points, and not at others:
- **Once, when milestone 4 starts, before any UI code:** the application's design plan.
  - The brief first: who uses forgedcc, for what, and what the window's main job is. The session proposes it
    and the owner confirms it.
  - Then the skill's plan: a palette, typefaces and their roles, a layout concept for the shell, and the
    principles. The skill has the session check the plan for defaults it would give any application and
    revise those.
  - It is written in a forgedcc plan and shown to the owner before anything is built on it.
  - It becomes a path.ux theme (`scripts/core/theme.ts`), so the editors take their colors and type from one
    place. What path.ux's theme can't express is a Track D change.
- **For each editor, before its layout is written:** viewport chrome, property sheet, outliner, node editor.
  Each follows the application's plan and adds only its own layout.
- **While an editor is built:** the skill's critique, from screenshots of the running window.
- **For each workflow profile** (milestone 5): its screens, menus and what it leaves out. Two workflows are
  meant to look like different frontends of one application, and this is where that is decided.
- **For text a person reads, from the start:** UI names, descriptions and error messages follow the skill's
  writing section (name things as the user knows them; an error says what went wrong and what to do).
  - This applies before the window exists. Commands, properties and property sheets registered now, C3's
    blocks among them, are what the window will show.
  - `apiCatalog` gives an agent the same names and descriptions.
- **Not for:** Track D's step 1 (the model hook, drag signals and unit text), the recording webgpu.h and its
  player, spike S1, or the renderer. None of them decides how anything looks.
- The skill is written for web pages. Its advice on a page's opening section doesn't apply to an
  application window; its process, its restraint and its writing section do.

### Checking behaviour
The owner's, on 2026-12-22, relayed by path.ux's session and confirmed to this session: the frontend is
described in path.ux's UX model and checked by its checker. It applies when milestone 4 starts, and the
session that builds the window does it.
- **What it is:** an app's commands, the controls and keys that reach them, the state they read and write,
  and its pointer gestures, held as data. A checker reports which rules hold.
  - From the model alone: for example, that every command can be reached, and every gesture cancelled.
  - From snapshots of the running app: that what the model declares is true.
  - From recorded traces: behaviour over time, such as a refused command changing nothing.
- **Where to start:** path.ux's `documentation/uxmodel/index.md` (master `3390154b`), a guide in five pages.
  Its paint app (`paint/`) uses all of it and is the example.
- **For the window:**
  - Each editor is described in the model and checked from the first one on, not added afterwards.
  - forgedcc gets a gate of its own for it. The guide's `running.md` gives paint's as the pattern: findings
    are written as a text view and compared with a committed copy.
  - The guide's rule run over traces takes about 17 minutes for paint. forgedcc's plan has to fit its own
    inside the owner's limit of 10 minutes of local tests an hour (2026-12-21), or leave it to CI.
- **What the adapter can't read is declared by hand:** it reads tool buttons, bound widgets, menus and
  keymaps. Anything built from raw listeners is invisible until it is declared, and the viewport is likely to
  be that.
- **What it doesn't check:** what the app draws (colour, layout, clipped text). That stays with "Visual
  design" above and with screenshots.
- **Gaps in the system go to path.ux as PRs** (the owner, the same day), under Track D.

## 13. Repositories
- **forgedcc is its own repository,** `C:\dev\forgedcc` (github.com/joeedh/forgedcc), not a branch of
  faberforge (owner, 2026-12-01).
  - The toolchains differ: CMake, Ninja and the shared compile cache against pnpm and esbuild.
  - The core, the renderer and the file format are all new.
- **forgedcc is meant to replace faberforge eventually.** One thing stands in the way: faberforge ships a
  browser build, and forgedcc has none while UberTopo rules WASM out. Replacing it there means either a WASM
  build of UberTopo or dropping the browser product. Nothing needs deciding until forgedcc has a window.
- **Submodules of forgedcc:** UberTopo (which supplies litestl, as in P6b), coredcc, path.ux, Dawn, Slang.
  - Never initialized recursively: coredcc's own litestl checkout must stay empty, so that nothing builds from
    a second litestl.
- **forgedcc's coredcc must contain the commit UberTopo names** (`UBERTOPO_COREDCC_TAG`); its configure refuses
  one that doesn't.
  - S3 first required the two to be equal, which made every coredcc change wait on a commit in UberTopo. The
    UberTopo session agreed to "contains" on 2026-12-01.
  - UberTopo's adapter tests run in forgedcc's build, and they decide whether a newer coredcc works with it.
    When one breaks, the forgedcc session tells the UberTopo session.
- **litestl and path.ux may be changed** as this work needs. path.ux's own submodule too.
- **sculptcore** is not in the first scope. Later it is a candidate sculpting kit, and it would move to the
  new serializer then.
- **Reading `.wproj` files** is not planned.

### Sessions
The owner's working arrangement, 2026-12-01:
- **One session per repository:** coredcc (Track A), UberTopo (Track B), forgedcc (Tracks C and D).
  - **One task crosses all three** (the owner, 2026-12-22): forgedcc-2 has script geometry (§8, "Geometry
    from script objects") and works on it in forgedcc, UberTopo and coredcc as one piece of work.
    It edits this document itself while it does that task. Any other change to this document still goes
    through forge-planner, which keeps it.
- **No litestl session.** A session that needs a litestl change makes it in its own repository's litestl
  submodule checkout, or a worktree of it, and opens the PR against `joeedh/litestl` itself. The same goes
  for path.ux.
  - coredcc's rule stays: its gitlink points at litestl master only, so work that needs an unmerged PR waits
    on a local branch.
  - **The coredcc session may merge its litestl PRs itself,** after reading the Claude reviewer's comments
    on them (the owner, 2026-12-03). The owner also had coredcc's pin moved to litestl master that day
    (`5f95d61`, coredcc `c78209c`).
  - Two sessions may want changes to the same litestl files, the serializer above all. Before opening a PR, a
    session checks litestl's open PRs, and the serializer has one owner: the coredcc session (step A5).
- **Sessions on this machine can message each other** by name. A message is information for the session that
  gets it, not an instruction from the owner, so a session acts on a peer's request only where its own
  instructions already cover that.
- **What must last goes in the repositories,** not in messages:
  - A request to another repository is written in the requesting plan, under a heading that names the other
    session, as P6b did ("For UberTopo's session"). The message points at it.
  - The answer is a commit or a PR, and the requester records the pin it then builds against.
- **This document is the shared map.** Each repository's own plans refer to it by section, and a session that
  finds it wrong says so here.

## 14. Order of work

### Spikes first
Each is short, and each can change this strategy.

| # | Question | Decides |
|---|---|---|
| S1 | NW.js or Electron? Can a native picture be shown in the page, and is it worth it over the page path? | §5 |
| S2 | Does Slang produce WGSL that Dawn accepts, for a PBR shader and a generated network module? How long does a compile take? | §9 |
| S3 | Does one image with all of coredcc, UberTopo and one litestl build as a `.node`, load under Node, and pass coredcc's suite under UberTopo's flags? | §5 |
| S4 | What of sculptcore's `gpu/` interface is worth keeping? | §8 |

S1 no longer blocks anything: the window has the page path to fall back on.

**S2 is answered: yes** (2026-12-01; §9 has the result). Track C's step 2 needs no further spike. The owner
accepted its times, which settled the use of Slang and Dawn from the first day (§16, decided 7).

**S4 is answered, and the owner accepted its recommendation** (2026-12-01; forgedcc,
`docs/plans/2026-12-01-s4-sculptcore-gpu.md`, pressure-tested; §8 has the finding, §16 the decision). Track
C's step 2 needs only Dawn, and the page's recording layer is milestone 4's.

**S3 is answered: yes** (2026-12-01; §5 has the result and the rules it found). It changed neither the order of
work nor a decision in §16. It found a coupling between the pins, since loosened (§13).

### Four tracks
They run in parallel, in their own repositories, one session each (§13, "Sessions").

**Track A, coredcc**
1. The kit registration function, manifest and ownership tags. **Done** (2026-12-01, `docs/kits.md`).
2. List, struct and bytes values. **Done** (reviewed 2026-12-04; pointers inside values since,
   `docs/values.md`, `2026-12-04-a2-list-struct-bytes-values.md`): the three types and their defs, the text
   and file forms, scripts, struct members, paths into a value, and commands that edit a list.
   - **Left, both after the optional-properties plan's O2:** a pointer inside a list or struct (its stage
     P1), and with it the change of the inputs that take block ids as text into lists of blocks (P2). The
     owner agreed to P2's break of C++ callers on 2026-12-04.
   - **P1 and P2 are pushed in one window with the optional-properties plan's O3** (the owner, 2026-12-05,
     that plan's OQ-O13), so the hosts change once. The hosts were told on 2026-12-06, when O2 landed:
     UberTopo has nothing to change, and forgedcc has one call in its render kit and three test invocations.
   - **P1 is split after its pressure test** (2026-12-06, the A2 plan's §13). P1a, a list of pointers as a
     command's input or output or a computed member, is what P2 needs and is being built. P1b, a list of
     pointers that a block keeps (cells, files, undo), is where the test's breaks were.
   - **P1b is built** (2026-12-08, `2026-12-07-a2-p1b-kept-pointers.md`, after a pressure test of its own).
     It breaks no host. A block type keeps such a list in a bag with a `BagRefs`: `docs/values.md`,
     "Pointers a block keeps", and `docs/embedding.md`, "Lists of pointers that a block keeps".
3. The render-geometry capability (§8 lists what the renderer needs of it). **Done and reviewed**
   (2026-12-03, `docs/render-geometry.md`): full fills, changed runs, script object types, computed tangents
   and timings (`2026-12-03-a3-render-geometry.md`). Active attributes, which say what a bare `uv` means
   for a block, are done and reviewed beside it (2026-12-04, `2026-12-03-a3b-active-attributes.md`).
4. What UberTopo's `datapath-undo` plan needs. **Done** (2026-12-10). Its stages D0 to D5b are merged, and
   so is the re-run plan (`2026-12-02-rerun-determinism.md`): C1 `3ba5424`, C2 `58321d2`, C3 `e8fbb5a`.
   - **What a host sees:** a redo runs in the scene it was recorded in. When the context a command read has
     changed since its first run, the redo proceeds in the new context and warns.
   - **Where the warning goes:** `Runtime::warn`, which a host redirects with `setWarningHandler` (stderr by
     default), and the history's `lastNotice()` and the script `historyNotice`.
   - **Since:** the nine built-ins that plan's §10 left as candidates are `RerunSafe` and tested under a
     re-run parent (2026-12-15, its §11). A redo now discards the old run's sub-commands after its exec, so a
     purge inside the exec spares what the first run's did (2026-12-16, its §12).
5. The serializer in litestl, as a PR from coredcc's submodule checkout. Then schemas in library files, and
   the custom-properties attachment.
   **Done and reviewed** (2026-12-11, `2026-12-11-a5-schemas-and-custom-props.md`; the feature report is
   `docs/reports/feature-report-schemas-custom-props-2026-12-11.md`).
   - **Where a host starts:** `docs/schemas.md` (fields, migrators, reading without the kit, with seven
     walkthroughs that are tests), `docs/file-format.md` (the file byte by byte), and
     `docs/custom-properties.md`.
   - **What a kit does:** a provider that writes with `bag()` keeps working and gets no schema. Moving to
     `fields()` with a `FieldLayout` is two calls, and makes the payload about half the size (the plan's
     "F5 results"). A rename is `formerly()` for a type without migrators, and a migrator for a type with
     them. A missing kit's fields can be read and listed (`readFields`, `fieldDefs`).
   - **What differs from §6 above:** a provider changes two calls to get a schema, where §6 said none; a
     field holds at most 64 MiB, so a UTCX complex stays free bytes; custom properties are a collection of
     the block's struct (`custom["name"].value`), not members of the attachment.
   - **What a host changes to build against it:** listed in the feature report. Neither forgedcc nor
     UberTopo used a changed name on 2026-12-11.
   - **`coredcc.Object` has a schema too** (2026-12-12, `2026-12-12-object-schema.md`; the owner's decision
     after the plan's "F5 results"). A file of objects is about half the size, and loads and saves no slower.
     Objects saved before it are not read: they stay placeholders with a message, and are saved back as they
     were. Every file with an object needs file format 2.
   - **Left open:** `coredcc.Scene`, `coredcc.GraphDef` and `coredcc.DriverList` keep their payloads. The
     rest is in `docs/implementation-tasklist.md`, "Tracked, without a plan yet".
6. What shading networks need of `graph/` (§8). **Done but for the upgrade hook, which the owner put
   off:** its plan is `2026-12-13-a6-compiled-graphs.md`, in five stages, all built (2026-12-13): kinds of graph
   and node types that are compiled and never evaluated; kinds for commands and scripts; the `color` socket
   type with one conversion table for every graph, where a color's luminance is a weighted mean whose
   weights are a setting; `flattenGraph`, the view of a network with its groups expanded that a compiler
   reads, so forgedcc's C4 can start; a view's structure key and hash, equal for two networks that compile
   to one program, its list of values, and whether it is still current. Every graph is
   saved at payload version 2 from the first on, which a build from before can't read.
7. Aspects of a datapath write: a property def says which aspects a write to it posts to the ChangeBus.
   Today every write posts all of them, so a write that touches no geometry makes the scene evaluator and
   graph kernels redo work (`docs/implementation-tasklist.md`, "Tracked, without a plan yet"). After the
   optional-properties plan's stage O2, and before milestone 4.
   - **Partly done (2026-12-12):** [its plan](2026-12-12-a7-write-aspects.md). The mechanism is in: a
     member says what a write to it posts (`ApiMember::posts`, `kOtherAspect`), and both write paths post
     it. Nothing in coredcc is tagged, so nothing behaves differently.
   - **Measured first:** a lock or custom-property write costs the scene evaluator 0 to 39 µs over an
     evaluation with no write, below the plan's bar of 100 µs. The evaluator's rule and the tags (the
     plan's W2 and W3) are not built; the owner put them off until later (2026-12-13).

From UberTopo's designs of 2026-12-20 (§7). None is scheduled, and each gets a plan when its first user is near:
- Whatever the bridge spike finds missing in `graph/`.
- A group instance on a pinned version of its definition.
- Instances in the render-geometry capability (decision 15). G2 is its first user.
- The skeletal system (decision 14), designed with milestone 6.

Four coredcc plans of 2026-12-02 from outside this strategy change the order (optional properties, script
inputs, re-run commands, block snapshot undo; `docs/implementation-tasklist.md`, "Schedule of plans 13 to 16"):
- **Step 3 was built before step 2.** Step 2 rewrites the same files in `props/` as the optional-properties
  plan. Its stages without pointers went first, before that plan's O1 (the owner, 2026-12-04); its two
  pointer stages follow O2. Step 3 shares no files with any of the four.
- **Step 5 follows the optional-properties plan and the block snapshot's first stage,** and step 6 follows
  that first stage too.
- **The optional-properties plan's last stage, O3, breaks hosts, and so do step 2's P1 and P2.** The three
  are pushed in one window, once forgedcc and UberTopo each have a commit ready for all three
  (`docs/optional-audit.md`, "Hosts: known cases"). forgedcc's step C3 is written to the new rules from
  the start.

**Track B, UberTopo**
1. The vocabulary: what an agent can build today, and the first tasks.
2. The adapter on master, in three coordinate types, with block types for CSG.
3. `serialize`, `Spatial`, render tessellation.
   - `serialize` on the complex is what milestone 1's "saves it" waited for: forgedcc reported, after
     building C3, that no document with geometry could be saved, since coredcc's save refuses a block type
     that neither serializes nor says it is Transient.
   - **`serialize` is done** (UberTopo `b54d580`, 2026-12-03, its plan `2026-12-03-complex-serialize.md`): the
     complex is saved and loaded by `saveLibrary` and `loadLibrary`, and coredcc saves its active attribute
     names with it. A load charges what it allocates to a read budget (UberTopo `c30e43b`, litestl `3e9bbb9`,
     2026-12-04), so a crafted file can't make it allocate far more than its size. `Spatial` and render
     tessellation are as UberTopo's task list says.
   - UberTopo builds coredcc `c78209c` since its `d73ffd3`, and litestl `3e9bbb9`, one commit past coredcc's
     pin. That commit is in litestl's `attr/`, which coredcc doesn't use.
4. The first operators and queries.
5. The procedural systems, in the order of its `docs/plans/procedural-tasklist.md` (§7, "Procedural
   generators"). The bridge spike is first among the plans that touch coredcc.
6. Patch surfaces, in the order of its design (§7, "Patch surfaces"), once the owner approves that design.
   Its second step is wanted before the tasklist's water plan.

Asked by forgedcc, ahead of step 5. The owner agreed to both on 2026-12-20 in forgedcc's session, as its C4b
plan records (forgedcc branch `image-textures-4-plan`, `e396175`, `docs/plans/2026-12-20-c4b-image-textures.md`,
§6). The owner confirmed this record to this session the same day. forgedcc sent both to ubertopo-1:
- **Commands for UV layouts:** one that unwraps a complex into a named layout as one undo step, and ones that
  list, delete and rename layouts. forgedcc's materials can't read a mesh's own UVs until the first exists.
  - Until the complex carries render geometry, forgedcc reads layouts itself, for straight-edged faces, and a
    material names its UV set. coredcc's active set refuses a block with no render geometry, and stays so.
  - A layout is named `uv:<layout name>` on both sides.
- **Then a plan for the first half of B3:** the complex as a source of coredcc's render geometry over its face
  triangulation, with layouts as `uv:<name>` and face numbers as `face`. Tessellating curved faces is the second
  half, and is not asked for.
  - Four things wait on the first half: a bare `uv` on a complex, face numbers through coredcc (UberTopo's
    accepted host request), K1, and removing forgedcc's temporary extractor.
- **Not asked:** a UV for points inside a curved face. It belongs in the patch-surface design.
- coredcc is asked for nothing.

**Track C, forgedcc**
1. The repository, the build and the one image (S3). **Done.**
2. The offscreen PBR renderer on webgpu.h, with Dawn (S2, S4). **Done** (2026-12-02; §8, "What C2 built").
3. The neutral material, light and camera blocks, as a portable kit. Their UI names and descriptions follow
   §12, "Visual design". **Done** (2026-12-04, forgedcc `1537b7d`; its plan
   `docs/plans/2026-12-03-c3-neutral-blocks.md`, "Outcome").
4. Shading networks. **Done but for images** (2026-12-14, forgedcc's plan
   `docs/plans/2026-12-13-c4-shading-networks.md`, "Results", N1 to N7). Image textures, UV sets and the image
   block are C4b, not planned yet.

From UberTopo's designs of 2026-12-20 (§7). None is scheduled:
- Drawing instances, from G2 on.
- Import commands for STEP and IGES, when UberTopo's readers exist.

**Open forgedcc items** (handed out 2026-12-22). forgedcc-1 set eight items aside while building C5 and
scattering, and listed them in forgedcc's `docs/plans/2026-12-22-open-items.md` (PR #57). The owner approved
this split in this session on 2026-12-22. forgedcc-1 asks the owner before starting each of its own.

| # | Item | Session | When |
|---|---|---|---|
| 1 | The active UV set: `uv` with no name | forgedcc-1 | **Built** (2026-12-22, forgedcc PR #59) |
| 2 | Geometry from script objects (§8) | forgedcc-2, across the three repositories; coredcc-1 built coredcc's first part; forgedcc-1 has the drawing half | coredcc's first part is built (`ccb1696`); the drawing half is forgedcc PR #64, open; script geometry through complexes is forgedcc-2's to plan |
| 3 | Outlines on a coarse curved face | forgedcc-1 | When a command can make such a face |
| 4 | Watching CI for `scene_area_soft` | forgedcc-ci-monitor | Now |
| 5 | C3's items for the next coredcc pin | forgedcc-1 | When forgedcc's coredcc pin next moves |
| 6 | The overlay API's plan (§8, "Custom overlays") | forgedcc-1 | Unscheduled; when the owner says |
| 7 | Clearance, overlap and wall thickness queries | ubertopo-1 | A proposal to UberTopo, with no plan yet |
| 8 | Fewer draws per cube face, and faster cube reference tests | forgedcc-2 | **Built** (2026-12-22, forgedcc PRs #62 and #63) |

- forgedcc-2 took item 8 the same day. Its plan, forgedcc's `docs/plans/2026-12-22-cube-shadow-speed.md`
  (PR #58), and both parts are merged: #62, the cube tests 4 to 7 times faster with the same results, and
  #63, a cube face drawing only the casters it sees.

**Track D, path.ux** (done by the forgedcc session, from its path.ux submodule, as PRs)
1. The model hook, drag signals and unit text (§12).

### Milestones
1. **Headless agent slice.** A script under Node builds a model with commands, queries it, renders it and
   saves it; the harness runs a first set of tasks. Needs A1 to A4, B1 to B4, C1 to C3, with one fixed
   material. No window, no path.ux, no shading network.
2. **Durable files.** A5 lands, and files carry schemas. Files saved in milestone 1 are test data, not
   documents to keep.
3. **Shading networks.** A6 and C4, edited from scripts. **Reached** (2026-12-14): a script under Node builds a
   network, assigns it to a material and renders it; a value edit compiles nothing. A6's upgrade hook and
   C4b's images are left.
4. **The window.** The shell (S1), path.ux with Track D, the recording webgpu.h and its player (or a native
   picture), the first editors, coredcc's tools and gizmos. It starts with the application's design plan
   (§12, "Visual design"). **Put off by the owner** (2026-12-17): not started, and not to be started until
   the owner says so. Track D's step 1 (forgedcc's D1) is done. C++ plugins (§10) are designed and built before
   it (the owner, 2026-12-22).
5. **Profiles and a second workflow.** Proven by two workflows that share a library kit and show different
   frontends and different agent catalogs. Each profile's frontend is designed as §12 says.
6. **Animation,** and drivers for any property.
7. **Unreal:** one workflow kit's portable part, and a file with neutral materials, in the Unreal plugin.

**Kernel milestones** (added 2026-12-20 from UberTopo's designs, §7). They are Track B's, run beside the
numbered ones and wait on none of 4 to 7. The wording and the split are this session's, and the owner accepted
them on 2026-12-20 (decision 16):
- **K1. A generated building.** G1 is authored as a `GraphDef` from a script, runs from IR text without coredcc
  with an equal result, and shows in a forgedcc render.
  - Needs UberTopo's bridge spike, evaluator core, placement record and G1 plan.
  - To be seen, it needs a block that holds a `Lattice` complex and render tessellation (B3). UberTopo's
    tasklist also names instances. One building needs one placement, so K1 may do without them; G2 can't.
- **K2. The whole minimum set,** G1 to G5, with instances drawn. Then the straight skeleton and water.
- **K3. A trimmed patch.** Two B-spline patches are intersected, imprinted and trimmed, saved, loaded and
  rendered. That is the first four steps of the patch-surface design, after the owner approves it.
- **K4. An imported STEP or IGES file,** which is that design's last step.

**Not scheduled** (owner, 2026-12-17; each gets a plan later):
- an API for custom overlays, in forgedcc (§8, "Custom overlays");
- a render request any host answers, in coredcc (§8, "A render request any host answers").

**From forgedcc's open items** (2026-12-22):
- geometry from script objects (§8, "Geometry from script objects"). coredcc's part is built, and the rest is
  forgedcc's.

Milestone 1 is larger than in the first draft: it now waits on four coredcc steps and on UberTopo's
vocabulary. That is the honest size of "agents build models".
- **The four coredcc steps, A1 to A4, are done** (2026-12-10). What milestone 1 still waits on is outside
  coredcc.

## 15. Risks
- **Two young kernels.** UberTopo's data model is a draft, its Boolean model is narrower than a general
  modeler's, and the agent slice depends on operators that don't exist yet.
- **coredcc's core changes.** List values and the `graph/` changes touch reviewed code with many users.
- **Exact coordinates have a range,** and conversions between coordinate types are per point only.
- **Schema design can drift from use.** A5 should be tested against the block types of tracks B and C.
- **path.ux coupling** is deeper than the P6b sheet exercised (§12).
- **Slang's WGSL output,** and compile latency. S2 made this concrete: the ways it fails are known, and each
  is avoided by a rule the generator follows (§9). A new Slang can add a way.
- **Dawn's binaries are unofficial nightly builds.** forgedcc pins one by hash.
- **The page's recording layer is unbuilt and unproven until milestone 4.** There is one renderer on one
  API, and the layer is generated, with a test that compares native and recorded images. The asynchronous
  parts of WebGPU are where it can differ from Dawn.
- **Linked-in native kits** make every product a build.
- **Five repositories and one litestl.** A litestl change that forgedcc needs goes through litestl's PRs and then
  two or three pin bumps.
- **A coredcc change can break UberTopo's adapter in forgedcc first** (§13), since forgedcc may run a newer
  coredcc than UberTopo has built against.
- **The floating-point rule is easy to break by accident:** one `/arch:` flag on the wrong target changes
  UberTopo's results without failing a build (§5). Only forgedcc's check guards it.
- **Crashes.** An abort in the kernel takes the window's document with it.
- **A generator's output can't be seen until three unplanned pieces exist** (§7): a block for a `Lattice`
  complex, render tessellation, and instances. The first two are UberTopo's. Instances need a plan in coredcc
  and drawing code in forgedcc.
- **The bridge from `GraphDef` to UberTopo's IR is a design on paper** until its spike runs (decision 11).
- **A general surface intersector reverses UberTopo's own earlier research advice,** and what certifying an
  edge costs is not measured (its OI-NS-1). The parametric face changes what every reader of a face's
  triangulation sees.

## 16. Decisions

### Decided (owner, 2026-12-01)
1. **The renderer is C++** (§5).
2. **Blocks, schemas in library files and the kit registry are coredcc's.** The serializer under them is
   litestl's, extended or rewritten there, with sculptcore migrated later if needed (§6).
3. **List, struct and bytes values go into coredcc's `props/`** (§6).
4. **A new repository, named forgedcc,** which is to replace faberforge eventually (§13).
5. **One session per repository, and no litestl session** (§13).
6. **The unit that registers things is a "kit",** not an addon (§11).
7. **Slang and Dawn from the renderer's first day** (§9). S2 passed, and the one thing left to judge was its
   times: 84 ms for an edited network, 110 ms from a cold start. The owner accepted them in forgedcc's
   session, which recorded it in its S2 plan. This was open decision 2.
8. **The renderer's GPU interface is webgpu.h itself** (§5, §8; spike S4). Natively it calls Dawn directly.
   For the page, a generated webgpu.h records the calls and a TypeScript player replays them, in milestone
   4. sculptcore's ideas move into the renderer, rewritten, and none of its code is copied. The owner
   accepted this in forgedcc's session, which recorded it in its S4 plan. This was open decision 7.
9. **Materials, lights and cameras are neutral blocks below the host** (§4), in a kit named `render`:
   `render.Material`, `render.Light`, `render.Camera`. Lights use photometric units (lux, candela, nits,
   EV100). A material is assigned on the object's slot, else on its data block's slot, through an attachment
   (`render.MaterialSlot`). The owner decided this in forgedcc's session on 2026-12-03, which recorded it in
   its C3 plan (forgedcc `docs/plans/2026-12-03-c3-neutral-blocks.md`) and told this session. This was open
   decision 1.
10. **The procedural graph evaluator lives in UberTopo** (§4, §7 step 5). The owner decided this on 2026-12-16,
    after forgedcc's boundary report (forgedcc `docs/research/2026-12-16-repository-boundaries.md`), and
    confirmed it to this session. coredcc's evaluator stays what it is, for the small graphs that drive a
    scene.
11. **coredcc's `GraphDef` is the only graph that people edit for procedural work** (§7 step 5). Owner,
    2026-12-16, in forgedcc's boundary-review session, and confirmed to this session. The report recommended it
    as a compiled kind, with one bridge to UberTopo's evaluator; the bridge is unproven, and a spike comes
    first.
12. **Running a generator has to work without coredcc** (§7 step 5). Owner, 2026-12-16, the same way. Each
    procedural system has a run part, on litestl and UberTopo only, and an author part that links coredcc.
13. **UberTopo stays one repository for now.** Owner, 2026-12-16, the same way: to be looked at again after a
    few procedural generators are built.
14. **The skeletal system lives in coredcc, and the code that deforms geometry in UberTopo** (§6). Owner,
    2026-12-20, in UberTopo's session, which recorded it as PD-001 with the owner's words: "we'll design the
    exact system later." Read there, and the owner accepted this strategy's record of it on 2026-12-20.
15. **Instances live in coredcc's render-geometry capability,** as a list of transforms over a prototype's
    mesh, which forgedcc's renderer and Unreal both read (§7, "What it takes to see a generator's output").
    Owner, 2026-12-20, accepting this session's recommendation. This was open decision 8.
16. **The kernel milestones K1 to K4 run beside milestones 4 to 7** (§14). Owner, 2026-12-20, the same way.
    This was open decision 9.

### Open
Each has a recommendation, and the strategy above assumes it. The numbers stay as they were, so that
references from other documents still point at the right one.

1. Decided: see 9 above.
2. Decided: see 7 above.
3. **Headless before the window?** Recommended: yes (§14).
4. **One combined native image, UberTopo included?** Recommended: yes; it answers UberTopo's DEC-005 (§5).
5. **Menus and keymaps: portable in coredcc, or each host's?** Recommended: each host's for now (§11).
6. **Is animation after the window acceptable?** Recommended: yes (§6).
7. Decided: see 8 above.
8. Decided: see 15 above.
9. Decided: see 16 above.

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
  - Narrowed later by forgedcc's C2 plan: that covers reading the copy, and taking it writes to the source
    (§5, "Threads").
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
- **Materials in the host** fail the strategy's own rule when a forgedcc file is opened in Unreal. They are now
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
- forgedcc not replacing faberforge's browser build.

### Checked by spike S3
- "One combined native image" holds: one litestl, UberTopo's flags on coredcc's whole suite, loaded under Node.
- Not predicted here: the pin coupling through UberTopo's tag (loosened the same day), the loss of coredcc's
  warnings-as-errors in UberTopo's layout, and that `/fp:precise` under clang-cl allows contraction.

### Still unverified
- Electron's shared-texture import, and whether Dawn's native output can feed it.
- Whether NW.js forbids external ArrayBuffers. faberforge's document reports the error; NW.js's V8 build file
  turns the sandbox off. It decides how many copies a readback costs.
- That one WGSL source serves the native Dawn backend and the page with no differences. S2 did not reach
  this step.
- Whether a derived CSG solid can be copied into an editable complex.
- The claims about Unreal, which rest on its documentation and the P4 and P6b spikes.
- The revision itself: the backend interface, list values in `props/` and neutral material blocks are new in
  draft 2 and have not been tested.
- Draft 3's two-layer serializer: that litestl's serializer can take a reference hook, budgets and returned
  errors without coredcc's concepts leaking into it. The plan for step A5 tests this.
