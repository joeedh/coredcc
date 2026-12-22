# coredcc documentation

## Guides
- [Building and testing](building.md): prerequisites, presets, the gates, the test app, benchmarks.
- [Modules](modules.md): what is where, what depends on what, and where to start reading.
- [Embedding](embedding.md): the rules for a host: files, graphs, layouts, threads, objects, scenes, picking.
- [Kits](kits.md): units of code that register things under one id: loading them, who owns what, strict mode,
  and kits in scripts.
- [Render geometry](render-geometry.md): how a block gives a renderer its triangles and attributes, and how a
  renderer keeps them up to date.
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
- [Debugging](debugging.md): problems that took effort to find, techniques, the build cache.
- [Naming](naming.md): how to name facades, TS functions, enums, command ids, counts and registry names.
- [DrawList format](drawlist-format.md): the bytes of what tools and overlays draw, for a host's renderer.

## State
- [Task list](implementation-tasklist.md): the phases, what is done and reviewed, what is open.
- [Shading networks: what is left](todo-shading-networks.md): a checklist of what milestone 3 left out, in
  forgedcc and in coredcc. None of it is scheduled.

## Plans
Each phase has one, pressure-tested before it was implemented, with notes on what was built differently.
- [Architecture](plans/2026-11-19-architecture.md): the design of all of it.
- [P0: scaffold and interfaces](plans/2026-11-19-p0-scaffold-interfaces.md)
- [P1: application spine](plans/2026-11-20-p1-application-spine.md): library, properties, datapaths, commands, bindings.
- [P2: layout and library IO](plans/2026-11-24-p2-layout-library-io.md)
- [P3: objects, transforms and BVH](plans/2026-11-24-p3-objects-bvh.md). "What P4 and P5c rely on" is the
  contract for overrides and drags.
- [P4: tools, overlay rendering and the Unreal spike](plans/2026-11-25-p4-tools.md)
- [P5: graph and instancing](plans/2026-11-24-p5-graph.md). It also has what P5c needs of it.
- [P5c: the scene evaluator](plans/2026-11-25-p5c-scene-evaluator.md): graphs that drive objects, and an
  incremental evaluation.
- [The naming pass](plans/2026-11-26-naming-pass.md): consistent names before P6 binds the API for N-API.
- [P6a: the N-API addon](plans/2026-11-28-p6a-napi-addon.md): one `.node` for Node and NW.js, and the test app on both
  backends; [risks and research](plans/2026-11-28-p6a-napi-addon-risks.md).
- [P6b: integration spikes](plans/2026-11-29-p6b-integration-spikes.md): faberforge, UberTopo's journal undo, and
  `UnrealHistory`, with what coredcc needs for them; [risks and research](plans/2026-11-29-p6b-integration-spikes-risks.md).
- [DCC host integration strategy](plans/2026-12-01-dcc-host-integration-strategy.md): a C++ host for agents (forgedcc),
  with UberTopo, a renderer and kits, and what of it belongs in coredcc. Strategy only; each step gets a plan.
  Since 2026-12-20 it also places UberTopo's procedural generators and patch surfaces (§7), and what they need
  of coredcc: instances in render geometry, pinned group versions, the skeletal system.
- [A1: kits](plans/2026-12-01-a1-kits.md): the first step of the host strategy's Track A. Which kit registered
  what, a kit's manifest, and loading one.
- [A3: the render-geometry capability](plans/2026-12-03-a3-render-geometry.md): Track A's step 3. An interface a
  block implements to give a renderer triangles, positions, normals and named attributes, and what changed.
- [A3b: active attributes](plans/2026-12-03-a3b-active-attributes.md): which set of a block a bare role (`uv`)
  means, kept with the block in an attachment. Built and reviewed.
- [A2: list, struct and bytes values](plans/2026-12-04-a2-list-struct-bytes-values.md): Track A's step 2.
  Three more types of `PropValue`, so that commands take and return sets and properties can be lists.
  Built.
- [A2 stage P1b: pointers that a block keeps](plans/2026-12-07-a2-p1b-kept-pointers.md): a List or Struct
  member that holds pointers into blocks, with cells, a file form and undo. Built.
- [A5: schemas in files and custom properties](plans/2026-12-11-a5-schemas-and-custom-props.md): Track A's
  step 5. A serializer in litestl, payloads with a schema that a file holds once, migrators, reading a block
  without its kit, and properties the user defines. Built; "F5 results" at its end has the measurements and
  the report on `coredcc.Object` for the owner.
- [`coredcc.Object` with a schema](plans/2026-12-12-object-schema.md): the owner's decision on that report. An
  object's payload becomes fields of a schema, one layout per transform type and version; objects in files
  from before it load as placeholders that are kept and saved unchanged. Built 2026-12-12; the
  measured table and the decisions are in its results.
- [A7: aspects of a datapath write](plans/2026-12-12-a7-write-aspects.md): Track A's step 7. A member of the
  data model says which aspects a write to it changes, so that a write that isn't geometry stops costing
  what a geometry edit costs.
- [A6: what shading networks need of `graph/`](plans/2026-12-13-a6-compiled-graphs.md): Track A's step 6. Kinds
  of graph, node types that are compiled and never evaluated, a color socket type, Blender's implicit
  conversions, and an expanded view of a definition with a structure hash, for forgedcc's shader compiler.
- [Integration test app](plans/2026-11-19-test-app.md)
- [Build cache and worktrees](plans/2026-11-23-build-cache-worktrees.md)
- [Faster CI gates](plans/2026-12-01-ci-speed.md): a build cache in CI, and tests that time themselves no longer run
  alone.
- [Re-run commands](plans/2026-12-02-rerun-determinism.md): a command without a `redo` slot is redone by running
  its exec again. Block-making stays under `redo` slots at every level, and a re-run's context is locked (the
  scene, context-bound inputs) or checked (a drift hash). UberTopo's OQ-D10.
- [Block snapshot undo](plans/2026-12-02-block-snapshot-undo.md): a command lists the blocks it changes; undo and
  redo deserialize them back in place through a new `assign` slot, and unchanged bytes are shared between
  steps, as in Blender's memfile undo.
  - [Script commands that fold](plans/2026-12-17-script-command-folding.md): runs of a `snapshotUndo` command in one
    gesture, such as key repeat, are one undo step. v3, built on its branch, not merged.
- [A stack guard for calls into scripts](plans/2026-12-20-script-call-stack-guard.md): under N-API, coredcc
  refuses to call a script when too little stack is left, in place of V8 aborting the process now and then;
  and smaller frames on the command path. The floor it checks against is measured in litestl's N-API host.
  Built 2026-12-21; its section 9 has the results.
- [Script geometry through UberTopo complexes](plans/2026-12-22-script-ubertopo-geometry.md): scripts make, edit,
  share, save and draw UberTopo complexes. coredcc's stage gives hosts `hostGate` and `geometryVersion` and scripts
  `readGeometry`; UberTopo's add `ubertopo.complex.new` and edits. Draft 2, pressure-tested once.
  - [Data block types defined by a script](plans/2026-12-22-script-data-types.md): superseded by the above.
- [Optional properties](plans/2026-12-02-optional-props.md): one absence value, `Undefined`, in place of `None`
  and the null pointer; any property can be Optional, and an input without a default that isn't Optional is
  required; an audit of the Pointer defs and of value inputs without a default.
  - [Optional audit](optional-audit.md): which Pointer defs may be empty, and the evidence. Preliminary until its
    stage O3.
- [Script inputs](plans/2026-12-02-script-inputs.md): script commands get Pointer, Optional and required
  inputs; `fromContext` binds an input to a context path, for C++ and scripts; typed in TS. Builds on Optional
  properties.
- [Relations index](plans/2026-12-08-relations-index.md): the Library keeps who references whom up to date as
  references change, instead of rebuilding it after every command, so that deleting one object no longer costs a
  walk of the whole library.
- [Evaluator: structural changes](plans/2026-12-13-evaluator-structural-changes.md): `evaluateScene` patches its
  lookups for the blocks a change names, from a Library change log, and keeps places stable, so that an evaluated
  delete, reparent or selection click no longer redoes every object. Draft v3, after two pressure tests.
- [Tests on a shared library](plans/2026-12-16-tests-on-a-shared-library.md): the native tests link one DLL
  instead of the static libraries, so that the libraries' debug info is written once and not into each test's
  PDB; then tests are removed until they are 20% smaller. Step 1 is done (2026-12-16); the owner dropped the removal.
  Its data: [per-test sizes](reports/shared-test-lib-per-test-sizes-2026-12-16.csv), and the
  [removal candidates](reports/shared-test-lib-step2-candidates-2026-12-16.md) that were not removed.
- [Attachments on the datapath, and unit families for light](plans/2026-12-16-attachments-on-the-datapath.md):
  `attachments` as a member of objects, scenes and data blocks, so that a material slot is a path with undo;
  and illuminance, luminous intensity and luminance as unit families. Pressure-tested once and revised
  (2026-12-16); the owner answered its open questions as recommended. All stages built
  (2026-12-16).
- [What is wrong in a graph, without evaluating it](plans/2026-12-16-compiled-graph-validity.md): `graphCycles(def)`
  lists the inputs of a def that are on a cycle, for readers of compiled graphs that don't flatten; a tested example
  of the other checks such a reader makes; and tests of `topology()` on compiled kinds. Pressure-tested once and
  made smaller (2026-12-16). Both stages built (2026-12-16).
- [Editing a custom property's definition in place](plans/2026-12-17-edit-custom-property.md):
  `core.customProperty.edit` and `CustomProperties::edit` change a range, UI name, default or items and keep the
  value, with undo. Pressure-tested and built (2026-12-17).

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
