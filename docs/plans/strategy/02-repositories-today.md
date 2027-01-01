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
- **coredcc has no animation yet.** The architecture plan lists animation as deferred, along with the Triangles and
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
- **UberTopo has implemented and instantiated three coordinate types:** `double`, `float`, and `Lattice` (an int64
  fixed point type, which is the exact one, with |raw| ≤ 2^26 per tile). Curves evaluate in `double`. Conversion
  between coordinate types exists per point only.
- **Booleans are a stored tree, not an operation on a complex** (design 08, DEC-022):
  - UberTopo stores and edits the CSG tree, and derives every solid from that tree. Design 08 states that a derived
    solid "is never an operand itself".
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
- Scripts cannot call UberTopo, because UberTopo has **no bindings and no WASM** build. UberTopo's DEC-005 chose a
  native N-API addon, and UberTopo's design 06 says "WASM is not a target".
- **Its root CMake file adds its own litestl** unconditionally. In the P6b spike UberTopo supplied litestl
  and coredcc was added after it.
- **Procedural authoring is research only.** The core data model design is still marked a draft.
  - **Since** (2026-12-20, UberTopo `a94828c`): designs exist for the procedural generators and for patch
    surfaces (§7). No plan is written and nothing is built.

### litestl
- **UberTopo has a prototype schema serializer in `io/binfile.h`.** The serializer writes the schema at the end of the
  file. It has no migration code, aborts on dynamic arrays, writes pointers as raw addresses, and stores each name in
  508 bytes. Only its own test uses the schema half.
- sculptcore uses `BinFile` for headers and primitives only. Its mesh format is hand-written.
- It is not compatible with nstructjs, in script syntax or in bytes.

### faberforge (`C:\dev\webgl-app-framework`)
- About 78k lines of host TypeScript and 40k of addons, on about 120k of path.ux. 148 of the 327 host and
  addon files import path.ux, which is its UI, its undo and its datapath layer.
- **Files:** `.wproj` embeds the full nstructjs schema text in every file, with a registry of versioned
  migrators.
- **Rendering:** WebGPU from TypeScript, executing draw batches that sculptcore describes in C++. No GGX, no
  image-based lighting, and shadows are a constant 1.0, so there is no PBR renderer to port.
- **UberTopo measured and fixed its viewport cost** (UberTopo's profile of 2026-07-15, 1.5M polygons, not re-measured
  since):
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
