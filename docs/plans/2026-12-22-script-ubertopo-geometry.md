# Script geometry through UberTopo complexes (2026-12-22)

Draft 2, revised after one pressure test (§10). Nothing is built yet.
- **What it replaces.** `2026-12-22-script-data-types.md` (draft 3) proposed data block types defined by a script.
  The owner chose instead that scripts make their geometry as UberTopo complexes, which are data blocks
  already.
- **What it keeps from that plan.** Three pieces, because forgedcc already draws script *object* types
  (forgedcc PR #64, branch `script-object-geometry`, commit `8ca6e80`):
  - `script::hostGate`;
  - `coredcc::geometryVersion(rt, g)`;
  - a written account of what a failed read gives a host.
- **Where it sits.** This is the strategy's §8 item "Geometry from script objects" (§14, "Open forgedcc items",
  item 2).

## 1. Problem
- **The goal.** A script, in TypeScript through coredcc's bindings and running in forgedcc, should be able to
  make, edit, share, save and render UberTopo complexes as data blocks.
- **Script data has no way into a saved document.** Script object types are not saved, and the data block types
  of the old plan would have been Transient. Either way the host has to remake the geometry after a load.
- **Complexes solve the saving and sharing problems.** A complex is a native block with `Payload` storage, a
  datapath, render geometry and spatial queries. Several objects can point at one.
- **What is missing is the script's way in.** Today a script can't make a complex with undo. It can't change the
  topology. It can read and write only one element per path, and it can't map a pick result back to an element.

## 2. What exists

### 2.1 Making a complex
- **No UberTopo command makes a complex.** `register_complex` registers `ubertopo.complex.set`, `drag`,
  `setOccupancy`, `setOccupancyAt`, `unwrap`, the three layout commands and `newObject`, and nothing that creates
  a block (`UberTopo/source/ubertopo/dcc/complex_api.h:352-463`).
- **`create_complex_block`** is the only maker: a bare `Library::create`, with no undo (`complex_block.h:555-565`).
- **The Builder can already take positions and face loops.** `topo::Builder<C>` has `vertex(id, p)`,
  `face(id, keys, loop_sizes, ...)` and `wire(...)`, then an all-or-nothing `build(out, report, policy)`
  (`topo/builder.h:144-168`).
  - Every element needs a persistent ID from the caller.
  - Faces must be exactly planar, unless `BuildPolicy::allow_projectable_faces` is set (`builder.h:22-30`).
  - Regions aren't built (`builder.h:20`).
- **forgedcc's spike facades** (`forgedcc/source/forgedcc/host/box.cc`, `host.h:64-84`) are `addBox`, `addBoxAt`
  and `addSolid`. Each does the following:
  - It builds through the Builder, with IDs derived from the block's name (`box.cc:75`, `:105`).
  - It runs `build_regions` and makes the `weight` column the datapath needs before the editor runs
    (`box.cc:41-46`).
  - It calls `create_complex_block` and flags the block `Root` (`box.cc:49-53`).
  - It runs `ubertopo.complex.newObject` as a command (`box.cc:56-64`).
- **So the block is never undone.** `host.h:67` says the facade is "one undoable step", but only the object is
  undoable. Undo leaves the complex in `complexes`. A script command that called `addBox` would be refused, under
  the rule in `docs/script-hosts.md:393-398` ("makes blocks directly").
- **coredcc has what an undoable maker needs.** `CreatedBlocks` (`command/block_commands.h:40-67`) undoes and redoes
  created blocks with their ids, and `core.graph.new` uses it (`graph/commands.cc:93-153`). The rule for such
  commands is in `docs/embedding.md:813-823`.
- **Objects are made with `ubertopo.complex.newObject`** (`complex_object.h:57-80`):
  - It runs `core.object.new` as a sub-command, with `location` set to the complex's frame origin.
  - It takes `type`, `name`, `parent`, `data` and `select`. It has no `location` input of its own.

### 2.2 Editing a complex
- **What the datapath exposes** (`complex_api.h:358-445`):
  - `ubertopo.Complex` has two collections, `faces` and `verts`, keyed by 32-hex persistent ID. An integer index
    counts live elements, not rows (`nth_live`, `:112-128`).
  - `ubertopo.Face.weight` (float) can be written. `occupancyFront` and `occupancyBack` are read-only.
  - `ubertopo.Vertex.co` (vec3) can be written.
  - There is nothing else: no edges, no element ID or key as a value, no face-to-vertex lists, no frame origin.
- **How writes work.** A write goes through `setValueUndo`, which runs `ubertopo.complex.set`: one journal
  transaction per call, folded per gesture (`complex_api.h:193-305`). Moving 1000 vertices takes 1000 path
  writes.
- **The editor has many more primitives than there are commands** (`topo/edit/editor.h:191-271`):
  - `make_vertex`, `kill_vertex`, `make_edge`, `kill_edge`, `set_position`;
  - `split_edge`, `join_edge`, `make_face`, `kill_face`, `split_face`, `join_faces`, `flip_face`;
  - `imprint`, `unimprint`, `add_hole`, `remove_hole`, `connect_loops`, `disconnect_loops`, `weld`;
  - `set_attr` and `set_attr_bulk`;
  - the barriers `rebuild_regions` and `compact`.
  - None of them except `set_position` (through `co`) and `set_attr` (through `weight`) can be reached from a
    script.
- **The editor gives no new IDs.** `make_vertex` and `make_face` take the ID from the caller, and refuse one
  already in use in that complex with `DuplicateId` (`editor_impl_vertex_edge.h:58`, `editor_impl_face.h:91`).
  `split_face` derives its own (`editor_impl_split.h:83`).
- **Commands are cheap to add.** `EditCommand<C, Self>` (`dcc/edit_command.h:1-26`) owns journal transactions.
  A new command supplies `target` and `edit(EditSession&, ctx)`, and gets undo, redo and change notices.
- **Validation is per primitive.** A block's editor runs in `ValidateMode::Local`, which checks each primitive
  around what it touched (`complex_block.h:320-330`). `NonPlanarFace` is one of those checks
  (`topo/validate.h:49`).
  - So moving the four corners of a quad one at a time fails at the first move, which leaves the face
    non-planar.
  - `ValidateMode::OnCommit` checks once, at the end of the outermost transaction (`editor.h:82`).

### 2.3 Reading a complex
- **Paths read one element at a time.** For example: `complexes["b"].verts[i].co`
  (`forgedcc/tests/node/smoke.test.ts:67`).
- **Scripts can write render geometry but not read it.** The geometry facades are the sinks of a script object's
  `fill` (`bind/geometry_facades.h:1-12`).
  - `GeometryBuffers::update` (`scene/geometry_buffers.h:83`) reads any block's geometry in C++.
  - Only the test app's `geometryUpdate` uses it from a script, and that returns a report as text
    (`testapp/host.cc:535`).
- **Of the spatial queries, scripts have only `pick`** (`bind/ts/scene.ts:556`, `bind/scene_facades.h:216`).
  `nearestInScene` (`scene/nearest.h:138`) and `pickRegion` (`scene/pick_scene.h`) exist in C++ and have no
  facade.
- **A complex's spatial elements are rows** (`dcc/complex_spatial.h:11-12`), and so are the `face` numbers in its
  render geometry (`complex_render.h:15`).
  - A pick result's `element` is a row, but the datapath is keyed by ID and indexed by live ordinal. So a script
    can't turn a pick result into a path.
  - forgedcc's `faceAt` can, through the C++ `render_face_ref` (`complex_render.h:208`). But it only reads a
    render's id pixels.
- **Large number lists from TS go one item at a time when they mix whole and fractional numbers.** `listOf`
  (`bind/ts/core.ts:440-452`) sends a list in one call only when it is all Ints or all non-whole Floats.
  `[0, 0.5, 1]` goes item by item, even as a `Float64Array`.

### 2.4 Sharing
- **A complex can be any object's data.** `ubertopo.Complex`'s parent is `coredcc.ObjectData`
  (`complex_api.h:440-441`). So `core.object.new(data=...)` (`scene/membership_commands.cc:687`) and a write to
  `data` (`api/resolve_write.cc:80`) both accept it.
- **The frame origin is not added for those paths.** Spatial and render geometry are tile-local
  (`complex_spatial.h:8-10`), and only `newObject` puts the origin into `location`.
  - An object made with `core.object.new(data=complex)` and no `location` sits off by the origin.
  - `newObject` can be run twice on one complex, but both objects land at the origin, and there is no input to
    move the second.
- **`core.object.duplicate` shares the data by default** (`linkData`, `scene/duplicate_commands.cc:261`), and keeps
  the transform, so the origin comes along.
  - With `linkData=false` it copies the complex through `ComplexProvider::duplicate` (`lib/duplicate.cc:90-110`,
    `complex_block.h:367-380`), with an empty journal.
- **forgedcc reads each shared mesh once.** It keys meshes by the data block (`extract.cc:302`, `:323`).

### 2.5 Saving and loading
- **The storage.** `ubertopo.Complex` is `Payload`, with format `kComplexFormat` (`complex_block.h:546-547`). It
  serializes the complex's stream, and refuses while an edit is open (`:384-415`).
- **Every group's columns are in the stream** (`topo/io.h:1-22`). So the `weight` column, UV layouts and occupancy
  should survive. Only the active attributes are tested, and those live in coredcc's record
  (`tests/dcc/test_dcc_serialize.cc:253`).
- **forgedcc saves two complexes and loads them back** in a script (`smoke.test.ts:300-354`). It checks pixels,
  not datapath values.
- **What a script can't reach in a loaded document:**
  - the frame origin;
  - element IDs as values;
  - face topology;
  - the occupancy column, other than through its two read-only members;
  - the list of UV layouts, other than through `ubertopo.complex.listLayouts`.

### 2.6 The script layer and the dependency rule
- **coredcc can't depend on UberTopo.** `bind/` sits on `drive`, `graph`, `layout`, `scene` and `tool`, and nothing
  else (`docs/modules.md`, "Layers"). And this session treats UberTopo as read-only.
- **The strategy's rule:** "UberTopo gets no bindings of its own. Scripts reach it through commands and datapaths"
  (strategy, line 426).
- **Typed commands come from the runtime.** `gen-paths` turns a runtime's catalog into typed paths and commands
  (`bind/ts/typed.ts:1-12`). forgedcc runs it in `tests/node/run.mjs`, so `ubertopo.complex.*` is typed there with
  no hand-written TS.
- **Runtimes.** UberTopo is native and N-API only (DEC-005, UberTopo `CLAUDE.md:69`). forgedcc has native presets
  only. coredcc's own script facades are tested under N-API and WASM.

### 2.7 The three carried-over pieces today
- **Gates.** `kernelGate` and `slotGate` (`bind/facades.cc:71-147`) look only at the innermost frame.
  `ForeignBindings` keeps the whole stack, but in a private `frames_` with only `currentFrame()` public
  (`bind/foreign_command.h:88-116`).
- **forgedcc PR #64 built its own guards** (its `docs/plans/2026-12-22-script-object-geometry.md`):
  - a process-wide count of running renders;
  - a `Library::epoch()` check around `version` and `fill`;
  - a sticky-error check around each `version()` call (`read_mesh.cc:46`).
- **What it leaves to coredcc.** Its outcome section names one gap: a render started from a script's `read` inside
  a command passes its guard. It asks for `hostGate` and `geometryVersion` "once pinned".
- **`GeometryBuffers::update`** asks `version()` and then takes a sticky error itself
  (`scene/geometry_buffers.cc:294-300`). The rules for failures are in the code, not in
  `docs/render-geometry.md`.
- **One thing changed since the old plan:** forgedcc's extractor now skips a block whose read fails instead of
  aborting (`extract.cc:446-456`). It still aborts on any error from `evaluateScene` (`extract.cc:251`).

## 3. The gaps

| # | Gap | Repo |
|---|---|---|
| G1 | `hostGate`, which checks the whole stack of script calls | coredcc |
| G2 | `geometryVersion(rt, g)`, and `update` using it | coredcc |
| G3 | The rules for a failed read, written down | coredcc |
| G4 | A script can't read a block's render geometry as typed arrays | coredcc |
| G5 | `nearestInScene` and `pickRegion` have no script facades. Put off (§4.2) | coredcc |
| G6 | Number lists from typed arrays go item by item | coredcc |
| G7 | No undoable command makes a complex from positions and loops | UberTopo |
| G8 | No element key, frame origin or face topology on the datapath, and no bulk reads by row | UberTopo |
| G9 | No bulk move of vertices in one step, and per-primitive validation refuses the in-between states | UberTopo |
| G10 | No topology edits from scripts: make, kill or split faces, edges and vertices | UberTopo |
| G11 | `newObject` can't place a second object that shares the complex | UberTopo |
| G12 | The spike facades make a block with no undo. Scripts need helpers for keys and pick rows | forgedcc |
| G13 | forgedcc should adopt `hostGate` and `geometryVersion`, and keep drawing after a script's `evaluateScene` error | forgedcc |

## 4. Design

### 4.1 coredcc: the three carried-over pieces (G1-G3)
- **`Status script::hostGate(Context &ctx, const char *what, HostGate kind)`** goes in `bind/foreign_command.h`,
  with its `.cc`. `enum class HostGate { Read, Write }` is public.
- **`ForeignBindings` gets a read-only view of its stack,** `std::span<const Frame> frames() const`, so that the gate
  can walk it.
- **The model slots,** for the rules below: every slot of `ObjectModel`, `TransformModel` and `GraphKernel`.
  - For `ObjectModel` they are `read`, `writeChannels`, `localBounds`, `release`, `setParent`, `setFlags`, `setLocks`,
    `geometryVersion`, `geometryFill` and `geometryChanges` (`bind/foreign_object.h:47-140`).
  - These slots run in the middle of an evaluation or a read.
  - There is no pick slot: a pick is a native `Spatial` built from `localBounds`.
- **`Read` is Busy while any frame on the stack is a model slot.**
  - It passes everywhere else, a command's `canRun` and `check*`, tool and gizmo slots, and `StrokeBrush.apply`
    included.
  - A render started from a slot that runs during another render is not caught by the gate. forgedcc's process-wide
    count covers that case.
- **`Write` is Busy while any frame on the stack is one of these:**
  - a model slot;
  - a `StrokeBrush` slot;
  - a `Command` slot other than `exec`.
- **Otherwise the innermost frame decides.** `Write` passes outside every slot, in a tool's event slots (as in
  `slotGate`) and in a command's `exec`.
  - So a host command runs in an `exec` as a sub-command, as `invoke` does there.
  - Under `undo` or `redo` it is refused, however many frames lie between.
- **The message** names `what` and the outermost frame that refused, as `Interface.slot`.
- **`kernelGate` and `slotGate` keep looking at the innermost frame only.** coredcc's facades can't be reached from
  a model slot except through an ungated host facade, and that facade is the one that calls `hostGate`.
- **The gate is per Runtime.** It doesn't see a render of another document, so forgedcc keeps its process-wide count
  for that. The gate closes the gap PR #64 names: a render started from `read` inside a command.
- **`Result<double> geometryVersion(Runtime &rt, const RenderGeometry &g)`** goes in `scene/render_geometry.h`.
  - **While a sticky error is pending,** it returns FailedPrecondition, as `update` does
    (`geometry_buffers.cc:270-273`), and doesn't take the error or call `version`.
    - That error isn't the block's. Taking it would charge it to whichever block was probed, and swallow it.
  - **Otherwise** it calls `version`, takes any sticky error that call left, and returns it.
  - **It refuses a value that isn't a whole number from 1 to 2^53** with InvalidArgument, as `update` does now.
  - **`GeometryBuffers::update`** keeps its own pending-error check in front, then calls `geometryVersion` in place of
    `geometry.version()` (`geometry_buffers.cc:294`), so the two can't drift apart.
- **`docs/render-geometry.md`, "From a script,"** gets the old plan's §3.8 table, without its data-type rows:
  - what each failure returns, and when the script is asked again;
  - that each block has its own Status;
  - that a `localBounds` throw gives the object an empty box, and `evaluateScene` returns the error
    (`scene/evaluator.cc:909`);
  - what a host does so that the rest of the frame draws.
- **A test-app facade, `geometryUpdateGated`,** stands for a host's render. It is bound in the N-API and WASM builds.
- **The nested chain is tested in C++.**
  - From a script, a model slot reaches a host facade only if that facade is ungated, so the chain can't be built
    from TS through coredcc's facades alone.
  - `tests/bind/fake_host.h` builds it. The TS tests cover the direct cases.

### 4.2 coredcc: generic reads for scripts (G4, G6)
None of these know about UberTopo. Each works for any block with the capability.
- **`GeometryRead`, a block's render geometry as typed arrays:**
  - It is a bound class that TS owns: `geometry.ts` exports `readGeometry(ctx, block, {attributes})`, which returns
    one, with `Symbol.dispose`.
  - litestl passes typed arrays only as spans the caller supplies (`extern/litestl/binding/binding.h:117-119`). So
    C++ fills arrays that TS allocates, as `geometrySinkReadRuns` does (`bind/ts/geometry.ts:147-151`).
  - **The steps:**
    1. `update` runs once, at creation. It holds one `GeometryBuffers` with the wanted attributes. Given an object,
       it reads that object's `geometryOwner`.
    2. `vertexCount`, `indexCount`, `version`, `bounds`, `skipped` and `status` are then read.
    3. `readPositions(Float32Array)`, `readIndices(Uint32Array)` and `readAttribute(name, Float32Array)` copy into
       arrays of those sizes. The TS wrapper allocates them.
  - **The geometry is in the data block's own space,** as a renderer gets it. The object's placement is
    `ObjectEval::dataWorld()`, which the scene's results already give.
  - **`skipped`** is the block's `setSkipped` count: parts it left out.
  - **The default attributes** are none. Positions and indices are always there.
  - **Gated by `hostGate(Read)`,** since it calls back into a script's `fill`.
  - **No cache.** Each `readGeometry` is a full fill. A script that polls compares `version` first.
  - **Under WASM** the copy is one value at a time, as for fills.
- **Typed arrays become lists in one call.** `listOf` (`core.ts:440`) changes as follows:
  - A `Float32Array` or `Float64Array` becomes a Float list through `valueListOfNumbers`, whatever its values.
    - An untyped store of a `Float64Array` of whole numbers then keeps a Float list, where it kept an Int list before.
      That change is intended, and a test holds it.
  - An `Int32Array` or `Uint32Array` becomes an Int list. A `BigInt64Array` is a TypeError, as today.
  - Plain arrays keep today's rule.
  - **The vector rule for 2, 3, 4 or 16 numbers comes first and is unchanged.** A List-typed command input already
    accepts a vector as a list (`props/def_compound.cc:255-261`). So only an untyped store of a one-vertex
    `positions` needs `list(...)`, and the docs say so.
- **`nearest` and `pickRegion` facades (G5) are put off.** The goal doesn't need them, because `pick` exists. Their
  result shapes (distance and point; region hits per object) are worth designing against real use (§8).

### 4.3 UberTopo: `ubertopo.complex.new` (G7)
- **What it is.** A new `dcc/complex_new.h`, registered by `register_complex`. It is a native command, not an
  `EditCommand`: it makes the block, and the block's journal starts empty.
- **Inputs:**
  - `name` (string, default `"Complex"`);
  - `positions` (List of Float, three per vertex, tile-local);
  - `loops` (List of Int: vertex indices, loops back to back);
  - `loopSizes` (List of Int);
  - `faceLoops` (List of Int: loops per face, outer loop first). Empty means one loop per face;
  - `origin` (Vec3, the frame origin, default 0);
  - `seed` (string, default `""`);
  - `weldEqualPositions` and `projectable` (bool, default false), which map to `BuildPolicy`;
  - `object` (bool, default true), with `parent` and `select` passed on to `newObject`.
- **Outputs:** `complex` (pointer) and `object` (pointer; empty when `object=false`).
- **IDs:**
  - The root is `derive(GeneratorEmit, "ubertopo.complex.new", seed)`. A vertex's ID is
    `derive_generator(root, "v", i)`, and a face's is `derive_generator(root, "f", f)`.
  - IDs only need to be unique inside one complex (claim 5), so two complexes may share a seed.
  - Equal inputs give equal IDs, which keeps a re-run consistent.
- **`canRun`** refuses what can be known before building, which costs no history:
  - sizes that don't add up;
  - an index out of range;
  - a loop shorter than 3.
- **`exec`:**
  1. Build. A failed build is InvalidArgument, naming the first three issues: the build code's name, the face or
     vertex index, and the ID key.
  2. Set the frame origin, then run `build_regions`.
  3. Make the `weight` column, then call `create_complex_block`.
  4. Flag the block `Root`, as the spike does (question 3).
  5. Add it to `CreatedBlocks`.
  6. When `object` is true, run `newObject` as a sub-command.
- **Undo, redo and discard.**
  - Undo is `created.undo`, and redo is `created.redo`. coredcc undoes and redoes the sub-command.
  - `discard` destroys the block if it is undone. `byteSize` counts the block while it is undone.
- **Primitives.** A box or a grid is a few lines of positions and loops in TS (§4.8), so there are no primitive
  commands in this plan (question 1).

### 4.4 UberTopo: datapath reads (G8)
- **New read-only members on elements:**
  - `ubertopo.Vertex.key` and `ubertopo.Face.key`: String, the item's 32-hex key.
  - `ubertopo.Face.vertKeys`: List of String, its loops back to back.
  - `ubertopo.Face.loopSizes`: List of Int.
- **New read-only member on the complex:** `ubertopo.Complex.origin`, a Vec3. It is what `core.object.new` needs for
  `location`.
- **`ubertopo.Complex.rows`** is a pointer to a new struct, `ubertopo.ComplexRows`, marked `Private` so UIs skip it.
  Its members are read-only, by row, and are what Spatial and render geometry name:
  - `version`: the complex's version, which is also the render version;
  - `vertRows`: List of Int, the live vertex rows;
  - `positions`: List of Float, three per row. Dead rows are 0;
  - `vertIds`: Bytes, 16 per row: the ID's hi word then lo word, little-endian. Dead rows are 0;
  - `faceRows`: List of Int, the live face rows;
  - `faceIds`: Bytes, laid out as `vertIds`;
  - `faceLoops`, `faceLoopSizes` and `faceLoopCounts`: Lists of Int, with vertex rows, for the live faces in
    `faceRows` order.
  - **Read `version` before and after a set of reads.** Nothing changes between two `get`s unless the script edits
    in between.
- **Pick results to paths.** `faceIds` at a pick's `element` gives the key, and the key gives
  `<complex path>.faces["<key>"]`. The helper is forgedcc's (§4.8).

### 4.5 UberTopo: `ubertopo.complex.setPositions` (G9)
- **What it is.** An `EditCommand`: `setPositions(block, ids: Bytes, positions: List of Float)`. `ids` holds 16
  bytes per vertex, as `rows.vertIds` gives them.
- **One transaction of `set_position` calls, validated once at commit.**
  - The command switches the editor to `ValidateMode::OnCommit` for its own transaction, and puts the mode back
    after (claim 12).
  - This is what lets a quad's four corners move together.
- **`canRun` refuses before anything is written:**
  - a count that doesn't match;
  - an ID that is missing, or held by more than one element;
  - the same ID twice.
- **An invalid result** (`NonPlanarFace`, a self-crossing loop) is refused at commit. Nothing changes, and the error
  names the code and the element.
- **Folding.** With a gesture it folds like `ComplexSet`: one undo step per gesture and block.
- **A sibling, `setFaceWeights(block, ids, values)`,** goes through `set_attr_bulk` on `weight`. It is small, and
  listed so a script never needs one path write per face.

### 4.6 UberTopo: `ubertopo.complex.edit` (G10)
- **One `EditCommand` that runs a list of editor primitives as one undo step:**
  `edit(block, ops: List of Struct, seed: string)`.
- **Each op** is `{op: string, ...}`. Elements are named by key, or by `"$n.k"`: part `k` of what op `n` of this
  batch made. The first ops:

  | op | fields | editor primitive |
  |---|---|---|
  | `makeVertex` | `co`, optional `id` | `make_vertex` |
  | `killVertex` | `vert` | `kill_vertex` |
  | `makeEdge` | `a`, `b` | `make_edge` (its ID derives from the vertex IDs) |
  | `killEdge` | `edge` (`"a:b"` vertex keys) | `kill_edge` |
  | `setPosition` | `vert`, `co` | `set_position` |
  | `makeFace` | `verts`, `loopSizes`, optional `id` | `make_face` |
  | `killFace` | `face` | `kill_face` |
  | `splitFace` | `face`, `a`, `b` | `split_face` |
  | `joinFaces` | `edge` | `join_faces` |
  | `splitEdge` | `edge`, `co` | `split_edge` |
  | `flipFace` | `face` | `flip_face` |
  | `weld` | `pairs` | `weld` |

- **New IDs** come from the op's `id` when given, and otherwise from
  `derive_generator(derive(GeneratorEmit, "ubertopo.complex.edit", seed), "op", n, k)`.
  - A seed used twice on one complex can collide. The editor then refuses with `DuplicateId`, and the error says
    to change the seed.
  - Question 4 asks whether the default seed should come from the complex instead.
- **Validation.** All ops run in one transaction under `ValidateMode::OnCommit`, so the steps between need not be
  valid.
  - Then `rebuild_regions` runs as a second transaction of the same command, as `setOccupancy` does.
  - A failure anywhere rolls the whole batch back.
- **Outputs:**
  - `made`: List of Struct, one per op, with the keys it made;
  - `faces` and `verts`: the counts after the edit.
- **Not in the first set:** `imprint`, `unimprint`, holes, `connect_loops`, curves, surfaces and embedding. Each can
  be added later as another op.
- **Replacing all of a complex** is not a command here. A script that regenerates a model does this, which is
  all undoable today:
  1. Run `ubertopo.complex.new(object=false)`.
  2. Write `objects[...].data` and `location` (`origin`).
  3. Delete the old block with `core.block.delete`.

### 4.7 UberTopo: `newObject` places shared objects (G11)
- **`newObject` gains `location`:** Vec3, `Optional`. It defaults to the frame origin, which is today's behavior.
  - Given, it is where the frame origin goes in the parent's space. So two objects of one complex sit apart.
- **The `core.object.new(data=complex)` path still doesn't add the origin.** coredcc can't know about it. The docs
  point to `newObject`, or `location = <complex>.origin`, until coredcc has `dataMatrix` (`scene/object.h:115`).

### 4.8 forgedcc: scripts on complexes (G12, G13)
- **The spike facades.** `addBox`, `addBoxAt` and `addSolid` become wrappers that run `ubertopo.complex.new`, so
  they are one undoable step. They can be removed once no test calls them.
- **A small TS module of helpers for complexes.** Its place in forgedcc is forgedcc's to choose (question 6). It
  holds:
  - `box`, `grid` and `prism`, which give positions and loops;
  - `keyToBytes`, `bytesToKeys` and `idsOf(ctx, complexPath)`;
  - `pickElementPath(ctx, view, x, y)`, which maps a pick's row through `rows.faceIds` or `rows.vertIds` to a path.
  - The commands themselves need no wrapper, because `gen-paths` types them.
- **The three changes the old plan's §9 named:**
  - probe with `coredcc::geometryVersion(rt, g)` in place of its own sticky-error check (`read_mesh.cc:46`);
  - call `script::hostGate(ctx, "forge.render", Read)` at a render's entry, and `Write` at forgedcc's own
    commands;
  - draw on after a script's error from `evaluateScene` (`extract.cc:251`).
  - Its process-wide render count and epoch check stay.

## 5. Stages
- Each stage is one commit or a few, and each runs its repository's pre-commit gate once.
- Run single tests while working: at most 10 minutes of local tests an hour, builds included.
- Stages 2 and 3 don't need stage 1, so UberTopo's session can start them at once. Stage 4 needs the pins of all
  three.

### Stage 1, coredcc (this session)
Stage 1 doesn't by itself let scripts make or save complexes: that is stage 2. It comes first because forgedcc PR #64
needs 1a now.
- **1a: the carried-over pieces** (§4.1):
  - `ForeignBindings::frames()`, `script::hostGate` and `HostGate`;
  - `geometryVersion(rt, g)`, used by `update`;
  - the test-app facade `geometryUpdateGated`;
  - `docs/render-geometry.md`'s failure table.
  - Tests:
    - `tests/bind/test_bind_host_gate.cc` (new), with `fake_host.h`:
      - `Read` and `Write` are Busy inside each model slot of §4.1, and inside `TransformModel` and `GraphKernel`
        slots. That holds also with a tool's `onEvent` or a script command's `exec` between the slot and the gate;
      - `Write` is Busy under a command's `undo` and `redo` with a tool's slot between;
      - `Read` passes in a command's `exec` and `canRun`, and in a tool's event slot;
      - `Write` passes in a command's `exec` and a tool's event slot;
      - the message names the frame that refused.
    - `tests/scene/test_scene_geometry.cc`:
      - `geometryVersion` with a native test block: a valid version, and 0, NaN and 2^53+1 refused;
      - a pending sticky error gives FailedPrecondition, and is still pending afterwards.
    - `tests/bind/test_bind_geometry.cc`:
      - a script object whose `geometryVersion` throws gives that error from `geometryVersion`, and leaves no
        sticky error;
      - `update` still records the failure as it did, and asks `geometryFill` again only as the table says.
    - `tests/wasm/geometry.test.ts`, under WASM and N-API: `geometryUpdateGated` called directly from
      `geometryFill`, and from `read` during a command's `exec`, is Busy.
- **1b: generic reads** (§4.2): `GeometryRead` and typed arrays as lists.
  - Tests:
    - `tests/bind/test_bind_geometry.cc`:
      - `GeometryRead` of a script object, and of a native data block through its object. The counts, positions and
        `face` match a `GeometryBuffers` read;
      - a failed fill is that error, in `status`;
      - it is Busy from inside a model slot.
    - `tests/wasm/geometry.test.ts` and `values.test.ts`, under both builds:
      - `readGeometry` and its disposal;
      - a `Float64Array` of mixed values becomes one Float list, checked through the value's kind;
      - a `Float64Array` of whole numbers stored untyped is a Float list;
      - a `Float64Array(3)` is still a Vec3, and `list()` of it is a List.
- **1c: docs:**
  - `docs/script-hosts.md`: the gate, and reading geometry;
  - `docs/modules.md`, if a file is added;
  - the strategy's §8 "Geometry from script objects" and §14, item 2;
  - `2026-12-22-script-data-types.md`, marked superseded at its top, with a link here;
  - `docs/index.md`.

### Stage 2, UberTopo (UberTopo's session; read-only from here)
- **What it adds:** `ubertopo.complex.new` (§4.3), the datapath reads (§4.4) and `newObject`'s `location` (§4.7).
  - It needs no coredcc change: `CreatedBlocks` and List inputs are at the current pin, `868c6cf`.
- **Tests:**
  - `tests/dcc/test_dcc_new.cc` (new):
    - a box from 8 positions and 6 loops: counts, regions and the `weight` column;
    - a face with a hole, through `faceLoops`;
    - each `canRun` refusal;
    - a non-planar face refused, naming the face. With `projectable` it is accepted;
    - equal seeds give equal keys;
    - undo removes the block and its object, and redo brings both back with their ids, with `Root` still set;
    - `object=false` makes no object;
    - run as a sub-command of a command with a redo that does nothing.
  - `tests/dcc/test_dcc_datapath.cc`:
    - `key` equals the canonical path's key;
    - `origin`;
    - `rows.*` after an edit that leaves dead rows, and again after undo;
    - `faceIds` at a pick's row is that face's key (with `pick_fixtures.h`).
  - `tests/dcc/test_dcc_serialize.cc`: a complex made by `new`, with a weight set, an unwrapped layout and an
    occupancy set, saved and loaded. The members read the same values afterwards.
  - `tests/dcc/test_dcc_commands.cc`: `newObject(location=...)` and two objects of one complex.
- **From the pressure test, for UberTopo's session:**
  - **The order of redo.** A record redoes its sub-commands before its own `redo` (`command/record.h:262-266`).
    So redo of `new` restores the object, through `newObject` → `core.object.new`, while the complex is still in
    the history.
    - Test redo with an evaluation and a render straight after it, and `checkRedo` of the sub-command.
    - Test discard, since both the parent and the sub-command destroy deleted blocks. Or make the complex in a
      sub-command of its own, ahead of `newObject`.
  - **`Root` is lost on a duplicate.** `duplicateBlocks` copies `FakeUser` and drops `Root` (`lib/duplicate.cc:161`).
    The recommendation for question 3 is therefore `FakeUser`, which a duplicate keeps.
  - **`newObject`'s `location` is a world target,** solved through `solveWorld`, as `core.object.new`'s is
    (`membership_commands.cc:693-731`). It is not in the parent's space as §4.7 says.
  - **To regenerate a complex,** re-point the objects' `data` before deleting the old one. A delete cascades along
    a Strong reference, and would delete the objects too (`block_commands.h:17-26`).

### Stage 3, UberTopo (UberTopo's session)
- **What it adds:** `setPositions`, `setFaceWeights` (§4.5) and `ubertopo.complex.edit` (§4.6).
- **Tests:**
  - `tests/dcc/test_dcc_commands.cc`:
    - a box's top face's four corners move up in one step, and undo returns the content hash;
    - each refusal;
    - one corner moved off the plane is refused, and nothing changed;
    - a gesture folds two runs into one step;
    - `setFaceWeights` reads back by path.
  - `tests/dcc/test_dcc_edit_ops.cc` (new):
    - an extrude of a box's top face (kill the face, make four vertices, make the edges, make five faces) as one
      step, with valid regions;
    - `$n.k` references;
    - an invalid op in the middle rolls back everything;
    - `DuplicateId` on a reused seed;
    - undo and redo give the content hashes;
    - a re-run under a re-run parent gives the same keys.
  - `tests/dcc/test_dcc_random.cc`: random `edit` batches on every compiler, as for the other edits.
- **From the pressure test, for UberTopo's session:**
  - **The default seed of `edit` can't be `""`.** The first new element of every batch would get the same id, so
    the second batch on a complex fails with DuplicateId. Derive it from the complex's content hash and the op
    index.
    - Not from its version, which only grows, so undo and re-run would give other ids.
  - **`setPositions` refuses while an outer transaction is open** (`ed.depth() > 0`). A nested commit only pops
    (`editor_impl_txn.h:156-159`), so restoring `Local` validation inside a drag would skip the check.
  - **Rotations go through the object's transform.** A rigid rotation of the positions in floating point is
    refused under any validation mode (`builder.h:22-30`).
  - **What has to be defined:**
    - the op struct of `edit`: one struct holding the union of every op's fields. `listProp(structProp)` gives
      missing fields their defaults, and refuses unknown ones (`props/def_compound.cc`, `coerceStruct`);
    - the order of `k` in `$n.k` for each op (`splitFace` makes two faces and an edge);
    - which id survives a weld.
  - **Edges:**
    - Edge names such as `"a:b"` are ambiguous where two edges join the same vertices, and edges have no path.
    - Either add `edgeIds` to `rows` and an `edges` collection, or leave edge picks out of scope.

### Stage 4, forgedcc (forgedcc's session)
- **What it changes:**
  - It pins coredcc (stage 1) and UberTopo (stages 2 and 3).
  - It adopts §4.8: the facades as wrappers, the TS helpers, `geometryVersion`, `hostGate`, and drawing on after an
    `evaluateScene` error.
- **Tests:**
  - `tests/node/script_complex.test.ts` (new), under N-API with the GPU:
    - make two boxes by `ubertopo.complex.new` and render them;
    - extrude a face with `edit`, and the picture changes;
    - `setPositions` with undo and redo;
    - two objects of one complex give one mesh built (`meshesBuilt`);
    - `pickElementPath` names the face under a pixel, and agrees with `faceAt`;
    - `readGeometry` of the complex matches the counts of what was drawn;
    - save and load: the members and pixels are the same;
    - undo of `new` removes the complex from `complexes`.
  - `tests/node/script_geometry.test.ts`: a render from a script object's `read` inside a command is now refused
    by `hostGate`.
  - `smoke.test.ts`: unchanged, through the wrappers.
- **From the pressure test, for forgedcc's session:**
  - **`pickElementPath` reads `rows.version` in the same tick as the pick.** Rows are freed and reused, and a pick
    carries no version, so a pick read after an edit names the wrong element.
  - **A script command that runs `new` or `edit` defines a `redo` that does nothing.** No `EditCommand` may run as a
    sub-command of a parent without a redo slot (`docs/script-hosts.md`, "Script commands that make blocks").
    The docs say so.
  - **Performance:** each `get` of `rows.positions` or `rows.faceIds` rebuilds the whole list, and `toJs` copies it
    twice (`core.ts:375-380`). Read them once per tick.

## 6. Claims this plan depends on
After one pressure test, by reading the code:
- 1, 2, 4, 5, 7, 8, 9, 10, 11 and 13 hold;
- 3 is unverified, with a risk to test (the order of redo, stage 2);
- 6 holds for faces and vertices, and breaks for edges;
- 12 holds, except inside an outer transaction;
- 14 holds.
1. `ubertopo.Complex` derives from `coredcc.ObjectData`, so `core.object.new(data=...)` and `data` writes take a
   complex (`complex_api.h:441`, `membership_commands.cc:687`).
2. A command outside coredcc can use `CreatedBlocks` (a public header). A block's `Root` flag survives
   `created.undo` and `created.redo`.
3. A command that makes a block in `exec`, adds it to `CreatedBlocks`, and runs `newObject` as a sub-command undoes
   and redoes as one step. It passes the "makes blocks in its own exec" rule with its redo slot.
4. List inputs from TS reach a native command's inputs in one value. An Int list given where a Float list is
   wanted is coerced item by item (`props/def_compound.cc:243-290`).
5. Persistent IDs need to be unique only inside one complex: `id_used` is per editor, and paths are scoped by
   block.
6. The `element` of a pick, a nearest hit and a region hit on a complex is a row. A face's render `face` number is
   its row too (`complex_spatial.h:11`, `complex_render.h:15`).
7. `topo::write` saves every column of every group, so the weight, UV layout and occupancy columns survive a save.
   The active UV set is in coredcc's record.
8. forgedcc reads a shared complex once per frame, keyed by the data block (`extract.cc:302`, `:323`).
9. `core.object.duplicate(linkData=false)` copies a complex through `ComplexProvider::duplicate`.
10. Every call into a script goes through `ForeignBindings::call` and is on its frame stack, under N-API and WASM.
    So `hostGate` sees a slot under any number of frames.
11. A one-shot `GeometryBuffers::update` of a block, from outside any render, needs nothing the host keeps.
12. An `EditCommand` can set its editor's `ValidateMode` to `OnCommit` for its own transaction and restore it.
    `OnCommit` then checks everything the transaction touched, planarity included.
13. One `EditCommand` may own two transactions, an edit and a `rebuild_regions` barrier, as one undo step.
14. An axis-aligned box from whole-number positions passes the Builder's exact planarity check. A box rotated by a
    script in floating point generally won't (edge cases).

## 7. Edge cases
- **Exact planarity.** A face whose corners came out of floating-point maths (a rotation, say) is usually not
  exactly planar, and the Builder and the validator refuse it.
  - `projectable=true` accepts faces that project to a simple polygon, as a CDT.
  - Otherwise the script must round to a plane itself. This is the largest usability risk (question 2).
- **Moving vertices one path at a time** still fails on a quad, as today. `setPositions` is the way to move them.
- **A complex with no objects** is kept, because it is `Root`. `core.block.purge` doesn't take it, and
  `core.block.delete` does.
- **A save during a drag** is refused as Busy (`complex_block.h:390`). This is unchanged.
- **Undo of `new` while a later `edit` holds journal transactions on the block:** the history undoes the `edit`
  first, so the order holds.
- **An object moved from one complex to another by a `data` write** keeps its location, and the origins may
  differ. `origin` lets the script correct it.
- **Rows change after edits.** `rows.*` and pick results are valid for the `version` they were read at. Keys stay
  valid.
- **Vectors from typed arrays.** A `Float64Array` of 3 is a Vec3, so a one-vertex `positions` needs `list(...)`.
- **WASM.** UberTopo is native only (DEC-005), so the UberTopo half is tested under N-API only. coredcc's facades are
  tested under both.
- **Two documents.** `hostGate` sees only its own Runtime's stack. forgedcc's process-wide count covers a render
  of another document.

## 8. Not in this plan
- Script data block types, and `DataModel` (the old plan). Superseded.
- Saving script object types. They stay `Unspecified` (question 8).
- `nearest` and `pickRegion` facades for scripts (G5): put off until a script needs them (§4.2).
- Primitive solid commands in UberTopo (question 1).
- Replacing a whole complex as one command (§4.6 gives the pattern instead).
- `imprint`, holes, loops, curves and surfaces as `edit` ops.
- A generic coredcc way for a Spatial to name its elements as paths. This plan uses `rows.faceIds` (question 5).
- `TransformableElements` on complexes, and selections inside a complex. These are for tools, not scripts.
- CSG trees and booleans (strategy §7).
- A WASM build of UberTopo.

## 9. Questions for the owner

Answers, 2026-12-22:
1. Yes: UberTopo owns primitive commands.
2. No snapping. `projectable` and the script's own rounding are enough.
3. `FakeUser`.
4. Yes.
5. Open; explained to the owner.
6. Recommended: `source/forgedcc/ts/`, like coredcc's `source/coredcc/bind/ts/`, tested from `tests/node`.
   forgedcc decides.
7. Yes: N-API only.
8. Open; explained to the owner.

The questions as asked:
1. **Primitives:** should UberTopo own primitive commands (box, cylinder, ...), or are positions and loops from TS
   helpers enough for now?
2. **Planarity:** should `new`, `setPositions` and `edit` snap faces to a plane within a tolerance? That is
   UberTopo's call (exact predicates). Or is `projectable` plus rounding by the script enough?
3. **Root or FakeUser:** the spike flags its block `Root`. A duplicate drops `Root` and keeps `FakeUser`, so the
   recommendation is `FakeUser`. Or should a complex with no objects be collectable?
4. **IDs in `edit`:** the recommended default seed is the complex's content hash and the op index, which never
   collide and repeat on a re-run. A script can still give its own. Is that right?
5. **Pick to path:** is `rows.faceIds` plus a forgedcc helper enough? Or should coredcc's `Spatial` get an optional
   slot that names an element as a path, for every host?
6. **TS helpers:** where in forgedcc do they live? There is no library TS outside `tests/node` today.
7. **The goal says N-API and WASM.** UberTopo is N-API only by DEC-005. Is the UberTopo half tested under N-API
   only, as planned?
8. **Script object types and saving** (raised by forgedcc-1 through forge-planner):
   - forgedcc PR #64 draws script object types, and forgedcc saves through `saveLibrary`. A document holding one
     can't be saved, because their storage is `Unspecified`.
   - They could be `Transient`, with an optional id on `newForeignObject` to remake them after a load.
   - The catch: faberforge saves its own objects. A coredcc save of its documents would then succeed and leave
     them out silently, where today it fails loudly.
   - Should they change, in a plan of their own?

## 10. Pressure test record

One pressure test, by a fresh subagent that had the plan and the code, and read only.

### Survived
- **Stage 1 needs no UberTopo dependency.** `bind/` depends on drive, graph, layout, scene and tool only
  (`docs/modules.md:25`), and no coredcc CMake file names UberTopo.
- **Claims 1, 2, 4, 5, 7, 8, 9, 10, 11, 13 and 14** (§6), each by reading the code.
- **`CreatedBlocks` keeps `Root` through undo, redo, save and load.** An append turns it into `FakeUser`.

### Broke, and what changed
- **`geometryVersion` took a pending sticky error** that wasn't the block's.
  - That would have skipped a good block and swallowed the real error.
  - Change: it returns FailedPrecondition, as `update` does, and leaves the error (§4.1).
- **`hostGate`'s `Write` looked only at the innermost frame** below the model slots.
  - A chain from `undo` through a tool's slot let a write pass.
  - Change: `Write` walks the whole stack for `Command` slots other than `exec`, and for `StrokeBrush` slots (§4.1).
- **The slot names were wrong** (`fill` and `version` for `geometryFill` and `geometryVersion`), and "pick" isn't a
  slot. Change: §4.1 lists the real ones.
- **The nested chain can't be built from TS** through coredcc's facades. Change: it is tested in C++ with
  `fake_host.h`.
- **`readGeometry` can't return typed arrays** across litestl's binding.
  - Change: a `GeometryRead` that TS owns fills arrays that TS allocates (§4.2).
- **`readGeometry` was gated by `kernelGate`,** but it calls a script's `fill`. Change: `hostGate(Read)`.
- **`nearest` and `pickRegion` lost the distance and point,** and flattened region hits. Change: they are put off
  (§8).
- **Claim 12 breaks inside an outer transaction.** Change: `setPositions` refuses there (stage 3).
- **`Root` is lost on a duplicate.** Change: question 3 now recommends `FakeUser`.
- **`edit`'s default seed `""` collides on the second batch.** Change: a seed from the content hash (stage 3,
  question 4).
- **`newObject`'s `location` is a world target,** not in the parent's space. Change: noted for stage 2.
- **Edge picks can't become paths.** Change: stage 3 adds edges or leaves them out.

### Added from what it found undefined
- **The order of redo for `new`,** and its discard (stage 2).
- **The order of a regeneration:** re-point `data` before the delete (stage 2).
- **`edit`'s op struct, `$n.k` and ids after a weld** (stage 3).
- **For forgedcc** (stage 4):
  - `rows.version` read with a pick;
  - a no-op `redo` in script commands that run `new` or `edit`;
  - the cost of reading `rows`.
- **The stored kind of an untyped `Float64Array`,** and `BigInt64Array` (§4.2).

## 11. What building it found
- **Stage 1a** (2026-12-22):
  - **`hostGate` is in `bind/facades.cc`,** beside `slotGate`, whose helpers for tool event slots it shares. It is
    declared in `bind/foreign_command.h`, as planned.
  - **The C++ test pushes frames through `ForeignBindings::call` directly,** with a fake host whose every slot
    calls the next in a chain (`tests/bind/test_bind_host_gate.cc`). So no real tool, command or kernel is
    needed to build a chain of any depth.
    - It passed on its first run. A gate that looked only at the innermost frame failed it, as it should.
  - **`geometryVersion` and `update` share one function,** `detail::askGeometryVersion`, which puts its caller's
    name in front of its own messages. So `update`'s messages are unchanged.
  - **The `geometryVersion` tests are in `test_bind_geometry.cc`,** not `test_scene_geometry.cc`. The fake host's
    script object covers a throw, every refused value, and a pending error from someone else.
  - **The TS test covers the direct cases,** `geometryFill` and `geometryVersion`. Nested chains are the C++
    test's, as §4.1 says.
