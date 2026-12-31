# coredcc documentation

## Guides
- [Building and testing](building.md): prerequisites, presets, the gates, the test app, benchmarks.
- [Modules](modules.md): what is where, what depends on what, and where to start reading.
- [Embedding](embedding.md): the rules for a host: files, graphs, layouts, threads, objects, scenes, picking.
- [Graph evaluation](graph-evaluation.md): how a `GraphInstance` decides what to run (traces, early cutoff, the journal,
  cycles, foreach caches), why, and what it costs.
- [Kits](kits.md): units of code that register things under one id: loading them, who owns what, strict mode,
  and kits in scripts.
- [Replacing node types](replacing-node-types.md): replacing and removing node types of compiled kinds and API structs while a
  host runs, what nodes keep, and undo across it.
- [C++ plugins](plugins.md): writing, building and loading commands while a host runs, what a host has to do for it, and how a
  library offers plugins more than commands (parts).
- [Render geometry](render-geometry.md): how a block gives a renderer its triangles and attributes, and how a
  renderer keeps them up to date.
- [Several materials in one mesh](mesh-materials.md): how a block gives a material for each triangle, and how a
  renderer draws them in groups.
- [Instances](render-instances.md): how a block gives a few meshes and the many places to draw them at, how a
  renderer reads them, and how one is picked.
- [List, struct and bytes values](values.md): the three compound value types and their defs, what `coerce`
  takes, and which parts of coredcc handle them so far.
- [Schemas in files](schemas.md): payloads written as fields of a schema, the `SCHM` and `KITS` chunks, renames
  and migrators, defs as data, reading a block without its kit, and which builds read which files.
- [The library file format](file-format.md): a library file byte for byte, from the header to def data, with
  a hex dump of a small file that a test keeps current.
- [Custom properties](custom-properties.md): properties defined per block at run time, `custom["x"].value`,
  their commands, undo and files, and pointers to blocks and lists of them.
- [Script hosts](script-hosts.md): the rules for a TS host: Node and NW.js, `openDocument`, watching paths, a
  script's object types, following coredcc's history.
- [Scene evaluation](scene-evaluation.md): the transform solver that sets a world, FBX inherit types, `View` and rays, the
  BVHs, picking, the evaluator's passes, and the measured bar.
- [Debugging](debugging.md): problems that took effort to find, techniques, the build cache. The entries are in
  [build](debugging/build.md), [build cache](debugging/build-cache.md), [CI and tests](debugging/ci-and-tests.md),
  [test app](debugging/test-app.md), [scripts and undo](debugging/scripts-and-undo.md),
  [scene and graphs](debugging/scene-and-graphs.md) and [files and data](debugging/files-and-data.md).
- [Naming](naming.md): how to name facades, TS functions, enums, command ids, counts and registry names.
- [DrawList format](drawlist-format.md): the bytes of what tools and overlays draw, for a host's renderer.

## State
- [Task list](implementation-tasklist.md): the phases, what is done and reviewed, what is open.
- [Shading networks: what is left](todo-shading-networks.md): a checklist of what milestone 3 left out, in
  forgedcc and in coredcc. None of it is scheduled.

## Plans
Plans that are still open or unbuilt. Finished plans were retired on 2026-12-23: what they held is in the documents
above, and the files are in git history (see the task list).
- [Architecture](plans/2026-11-19-architecture.md): the design of all of it.
- [P6b: integration spikes](plans/2026-11-29-p6b-integration-spikes.md): faberforge, UberTopo's journal undo, and
  `UnrealHistory`, with what coredcc needs for them; [risks and research](plans/2026-11-29-p6b-integration-spikes-risks.md).
  Steps 6 to 11 are not yet reviewed.
- [DCC host integration strategy](plans/strategy/README.md): a C++ host for agents (forgedcc),
  with UberTopo, a renderer and kits, and what of it belongs in coredcc. Strategy only; each step gets a plan.
  Since 2026-12-20 it also places UberTopo's procedural generators and patch surfaces (§7), and what they need
  of coredcc: instances in render geometry, pinned group versions, the skeletal system.
- [A7: aspects of a datapath write](plans/2026-12-12-a7-write-aspects.md): Track A's step 7. A member of the
  data model says which aspects a write to it changes, so that a write that isn't geometry stops costing
  what a geometry edit costs.
- [A6: what shading networks need of `graph/`](plans/2026-12-13-a6-compiled-graphs.md): Track A's step 6. Kinds
  of graph, node types that are compiled and never evaluated, a color socket type, Blender's implicit
  conversions, and an expanded view of a definition with a structure hash, for forgedcc's shader compiler.
- [Enum sockets](plans/2026-12-24-enum-sockets.md): graph sockets that hold one of a list of names, so that a group can
  offer a choice, and payload sockets registered by name, both for UberTopo's procedural graphs. Built.
- [Instances in render geometry](plans/2026-12-24-render-instances.md): a block gives a few meshes and a list of the
  places to draw them at, for UberTopo's generators, with picking by instance. Both stages are built.
- [Several materials in one mesh](plans/2026-12-24-mesh-materials.md): material numbers for triangles, names for the
  numbers, and triangles sorted by material for a renderer. Both stages are built: meshes, then instances and scripts.
- [C++ plugins](plans/2026-12-26-cpp-plugins.md): compiling a few C++ functions and loading them as commands while a host runs, and
  replacing them. Approved (2026-12-26). Stage 1, replacing and removing commands, and stage 2, building and loading, are built.
- [Integration test app](plans/2026-11-19-test-app.md)
- [Faster CI gates](plans/2026-12-01-ci-speed.md): a build cache in CI, and tests that time themselves no longer run
  alone.
- [Script commands that fold](plans/2026-12-17-script-command-folding.md): runs of a `snapshotUndo` command in one
  gesture, such as key repeat, are one undo step. v3, built on its branch, not merged.
- [A stack guard for calls into scripts](plans/2026-12-20-script-call-stack-guard.md): under N-API, coredcc
  refuses to call a script when too little stack is left, in place of V8 aborting the process now and then;
  and smaller frames on the command path. Built 2026-12-21; its section 9 has the results.

### Supporting data of retired plans
- [Optional audit](optional-audit.md): which Pointer defs may be empty, and the evidence.
- Shared test library: [per-test sizes](reports/shared-test-lib-per-test-sizes-2026-12-16.csv), and the
  [removal candidates](reports/shared-test-lib-step2-candidates-2026-12-16.md) that were not removed.

## Feature reports
A fresh review of each feature's API, and what became of each finding.

| Phase | Reports |
|---|---|
| P0 | [interfaces](reports/feature-report-interfaces-2026-11-20.md) |
| P1 | [properties and parsers](reports/feature-report-props-parse-2026-11-21.md), [library and datapaths](reports/feature-report-lib-api-2026-11-21.md), [commands and undo](reports/feature-report-command-2026-11-21.md), [script bindings](reports/feature-report-bind-2026-11-22.md), [TypeScript spike](reports/feature-report-ts-spike-2026-11-22.md), [test app TA1](reports/feature-report-ta1-2026-11-23.md) |
| P2 | [library IO](reports/feature-report-library-io-2026-11-24.md), [layout](reports/feature-report-layout-2026-11-25.md) |
| P3 | [objects and transforms](reports/feature-report-scene-2026-11-25.md), [BVH, View and picking](reports/feature-report-bvh-2026-11-25.md) |
| P4 | [tools and overlay](reports/feature-report-tools-overlay-2026-11-26.md) |
| Naming | [naming audit](reports/naming-audit-2026-11-26.md) (the pass's input), [naming pass](reports/feature-report-naming-2026-11-26.md) |
| P5 | [graph](reports/feature-report-graph-2026-11-25.md) |
| P5c | [scene evaluator](reports/feature-report-scene-evaluator-2026-11-25.md) |
| P6a | [N-API addon](reports/feature-report-napi-2026-11-28.md) |
| P6b | [API for script hosts](reports/feature-report-p6b-2026-11-30.md) |
| A3 | [The render-geometry capability](reports/feature-report-render-geometry-2026-12-03.md) |
| A3b | [Active attributes](reports/feature-report-active-attributes-2026-12-04.md) |
| A2 | [List, struct and bytes values](reports/feature-report-values-2026-12-04.md) |
| A5 | [Schemas in library files, and custom properties](reports/feature-report-schemas-custom-props-2026-12-11.md) |

## Measurements and research
- [BVH leaf size](bvh-leafsize.md), written by `tools/bench-bvh.mjs`.
- [Prior art](research/prior-art.md): what the sibling repositories have, as of 2026-11-19.
