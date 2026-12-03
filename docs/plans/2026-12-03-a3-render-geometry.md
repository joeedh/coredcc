# A3: the render-geometry capability (2026-12-03)

- **Status:** draft 1. Not pressure-tested, and nothing is built.
- **Origin:** Track A step 3 of the [integration strategy](2026-12-01-dcc-host-integration-strategy.md)
  (§8, "Render geometry"). The architecture plan deferred it as the `Triangles` and `Attributes` capabilities
  "until a client needs them". forgedcc's renderer is that client.
- **Verified against:** coredcc master `16e1958`, forgedcc master `7b9635d`, UberTopo master `7871d83`, and
  the litestl that coredcc pins (`c88ed58`). Paths without a prefix are under `source/coredcc/`.

## 1. Problem
- A renderer needs triangles, positions, normals and named attribute layers from any block that has
  geometry, and needs to know what changed since it last looked.
- coredcc has no such interface. forgedcc's renderer reads UberTopo's complex through a stand-in of its own
  (`GeometrySource`, forgedcc `render/extract/extract.h`), written to be replaced by this capability.
- The capability sits below the host, because UberTopo implements it and a portable kit may too. A script
  block type may as well.

### What the renderer needs (strategy §8)
1. Triangles as `uint32` indices into per-vertex arrays.
2. Positions and normals in the block's own space.
3. Attribute layers asked for by name, with a default fill where a block has no such layer.
4. Local bounds.
5. A version per block, and the ranges that changed since a given version, or "all".
   - A block whose face changes size may answer "from here to the end" (UberTopo's cache numbers faces on
     demand, so a size change moves everything after it).
   - An attribute edit re-sends one layer and no indices.
6. Callable on the JavaScript thread. The renderer copies what it needs.

## 2. What exists today
- **Capabilities are interfaces** (`scene/capabilities.h`): `Transformable`, `Spatial`, `Invalidation`,
  `ElementAccess`. A block type implements one with `registerImpl<I, Impl>(rt, typeName)`; a host implements
  one for a type it doesn't own with `registerAdaptor` (UberTopo's `Spatial`, `dcc/complex_spatial.h:621-637`).
  `objectQuery<I>(lib, object)` finds it on an object's data block, else on the object.
- **Bulk results go through a sink.** `Spatial::pick(query, sink)` hands the implementer a `PickSink` that the
  caller owns. Native code calls `sink.triangle(a, b, c)`; scripts call `sink.triangles(…)` with arrays
  (`scene/pick.h:350-395`).
- **Arrays across the binding layer are slow in slots and fast in ordinary functions.**
  - A `Vector` that a script's slot returns is copied one element at a time, on both backends, typed array or
    not (litestl `binding/napi/napi_foreign.cc:536-587`, `typescriptRuntime/foreign.ts:282-309`).
  - A slot may not take a `Span` (`base/iface/iface.h:20-22`).
  - A `std::span` parameter of an ordinary bound function is zero-copy on N-API when the typed array's kind
    matches (`napi_runtime.cc:864-889`; float32 and uint32 are mapped). On WASM it is copied into the heap
    one element at a time (`typescriptRuntime/binding.ts:455-477`).
  - coredcc already reads bytes out this way (`drawListRead`, `bytesRead`).
- **A failed script call returns a value-initialised result and sets a sticky error** (`iface.h:223-253`). A
  slot that returns `Status` so returns ok. `AnyBvh::build` checks `rt.hasStickyError()` around its calls
  (`bvh/any_source.cc:32-67`).
- **Stamps that scripts see are `double`** (`ElementAccess::topoStamp`), since a 64-bit integer reaches a script
  as a bigint. Native versions are `uint64_t` (`Runtime::nextVersion()`, UberTopo's `Complex::version()`).
- **No block has a data version** in coredcc beyond `topoStamp`. Changes are announced on the ChangeBus with
  aspects (`Topology`, `Positions`, `Attributes`, …), but not every edit announces: `invalidateData` has one
  caller, and scripts post all aspects.
- **Script object types** go through `ObjectModel` (`bind/foreign_object.h:45-111`): one script object serves
  every block of the type, each slot takes the block's key, and native shims register `Transformable`,
  `Spatial` and `Invalidation` for the type (`bind/foreign_object.cc:268-302`).
- **forgedcc's stand-in** has `version(block)` and `build(block, RenderMesh*, skipped*)`. `RenderMesh` holds
  `Vector<float>` positions and normals, `Vector<uint32_t>` indices, bounds, a version, and changed ranges
  where "both empty" means all (forgedcc `render/world.h:58-97`). Its complex source gives each face its own
  vertices and one normal.

## 3. Design

### 3.1 The shape
The caller owns the arrays, and the block writes into them through a sink, as `pick` does.
- A native block writes with one copy, or converts straight into the caller's memory.
- A script block hands over typed arrays through ordinary bound functions, which is the fast path the binding
  layer has.
- The caller keeps the arrays between calls, so a later call can rewrite a part of them.

```cpp
/** Triangles for a renderer. All coordinates are the block's own. None of the slots may change anything. */
struct RenderGeometry : IfaceRef {
  /** Changes whenever anything fill() gives may have changed. A whole number above 0. */
  double version() const;
  /** Writes what `sink` asks for. */
  Status fill(GeometrySink &sink) const;
  /** (optional) Says what changed since `since`, a value version() gave earlier. */
  void changes(double since, GeometryChangeSink &sink) const;

  CDCC_INTERFACE(RenderGeometry, "coredcc::RenderGeometry") { … }
};
```
- It lives in `scene/render_geometry.h`, with the classes below. `scene/capabilities.h` keeps what it has.
- `objectQuery<RenderGeometry>(lib, object)` finds it, as for `Spatial`.

### 3.2 What a block gives
- **Vertices:** one array of positions, three `float` each. The block decides what a vertex is: a faceted
  solid gives each face its own, a smooth mesh shares them.
- **Indices:** `uint32`, three per triangle, counter-clockwise seen from the front.
- **Layers:** `float` arrays with one to four components per vertex, by name.
  - Four names are coredcc's: `normal` (3), `uv` (2), `color` (4, linear RGBA) and `tangent` (4).
  - Any other name is the block's own (UberTopo's `uv.<layout>.coord`). A material names the layers it reads.
- **Bounds:** optional. A block that knows them says so; otherwise the caller takes them from the positions.
- **Not given:** lines and points, per-triangle material slots, integer layers, instances. §7 has the reasons.

### 3.3 `GeometryBuffers`: what the caller keeps
One per data block. It is the storage, and what a renderer uploads from.
- `positions()`, `indices()`, `layer(i)`, `bounds()`, `vertexCount()`, `indexCount()`, `version()`.
- **The layers it wants** are set once: `GeometryBuffers buffers({{"normal", 3}, {"uv", 2}})`. Each has a
  default fill (`normal` has none: see below; `uv` 0, 0; `color` 1, 1, 1, 1; `tangent` 1, 0, 0, 1; another
  name the fill the caller gives).
- **`Status update(Context &ctx, BlockHandle block)`** brings it up to date:
  1. No capability on the block: NotFound.
  2. `version()` equal to the one it has: nothing is called and nothing is marked.
  3. Otherwise `changes(since)` if the block has it and the buffers are valid, then `fill` for what changed;
     or a `fill` of everything.
  4. It then fills what the block left out, checks the result, and records what changed.
- **What changed** is kept for the uploader until it calls `clearChanged()`: `changedVertices()` (ranges, for
  positions and every layer), `changedLayer(i)` (ranges, one layer), `changedIndices()` (ranges), and
  `resized()`. This is `RenderMesh`'s pair of range lists, with a layer's own list added.
- **Normals a block doesn't give are computed:** area-weighted from the triangles, per vertex. A script block
  with positions and indices then draws correctly, faceted if it shares no vertices.
- **Checks, on every update:** counts are whole triangles; every index is below the vertex count; every
  window written lies inside the arrays; every wanted array was written or filled. `validate()` also checks
  that positions and layers are finite and normals are unit length; it is for tests and debug builds.
- **A failed update leaves the buffers invalid:** `valid()` is false, `version()` is 0, and the next update
  fills everything. The renderer keeps drawing what it uploaded before.
- **A script error is a failed update.** `update` refuses to start while a sticky error is pending, and checks
  for one after each slot call, as `AnyBvh::build` does.

### 3.4 `GeometrySink`: what `fill` writes to
A view of one `GeometryBuffers` and of what this call wants. The block reads the request from it and writes
the answer to it.
- **The request:**
  - `layerCount()`, `layerName(i)`, `layerComponents(i)`: the layers wanted.
  - `wantsAll()`, or the windows wanted: `vertexWindow()` and `indexWindow()` (first and count), and
    `layerWanted(i)`.
  - A block may always write more than was asked, up to everything. It may not write less.
- **The answer, in this order:**
  1. `begin(vertexCount, indexCount)`: the sizes now. The arrays are resized, keeping what they had.
  2. `positions(first, span<const float>)`, `indices(first, span<const uint32_t>)`,
     `layer(i, first, span<const float>)`: any number of calls, in any order, each writing a run.
  3. `bounds(box)`: optional.
- **Native code may write in place:** `positionsOut(first, count)` gives a `std::span<float>` into the
  buffers, and `indicesOut`, `layerOut` likewise. UberTopo converts its doubles straight into it.
- **Each write returns a Status** and a failed one fails the update: a write before `begin`, a run outside
  the arrays, a layer index that doesn't exist, a span whose length isn't whole vertices.
- **Scripts** call facades over the same methods (`geometrySinkPositions(sink, first, values)` and the rest),
  whose `std::span` parameters take a `Float32Array` or `Uint32Array` without a copy on N-API.

### 3.5 `changes`, and partial fills
- `since` is a value that `version()` returned earlier. Nothing orders two versions; a block that can't say
  what happened between `since` and now answers `all()`.
- **`GeometryChangeSink`:**
  - `all()`: everything.
  - `resize(vertexCount, indexCount)`: the sizes now. Vertices and indices past the old sizes count as
    changed without being listed.
  - `vertices(first, count)`: positions and every layer of these vertices.
  - `layer(name, first, count)`: one layer of these vertices.
  - `indices(first, count)`.
  - Nothing at all: the version changed and the geometry didn't. `update` keeps its arrays and takes the new
    version. A complex whose selection column changed answers this way.
- **A face that changes size** moves every vertex and index after it. The block reports the run from that
  face to the end, or `all()`.
- **Then `update` calls `fill`** with the union of what was listed as its windows, and marks as changed what
  `fill` wrote. A block that ignores the windows and writes everything is correct, and uploads everything.
- **Without the slot,** every version change is a fill of everything.
- **The saving is in the upload first.** A block may still walk all its geometry to answer a window. What it
  gains from the windows is its own business; UberTopo's cache can answer a window from its per-face table.

### 3.6 When a renderer calls it
- Once a frame, for each data block it draws, `buffers.update(ctx, block)`. An unchanged block costs one
  `query` and one `version()` call.
- The ChangeBus is a hint, not the trigger: not every edit announces (§2). A renderer may skip the poll for
  blocks nobody announced only once every implementer it draws announces, which isn't so today.
- Two objects that share a data block share one `GeometryBuffers`. The caller keys them by the data block's
  handle, as forgedcc's extractor does.

### 3.7 Scripts
- **`ObjectTypeSpec` gains `renderGeometry`** (`bind/ts/object.ts`), an object with `version(key)`,
  `fill(key, sink)` and optionally `changes(key, since, sink)`.
- `ObjectModel` gains the three as optional slots, and `registerWith` registers a `RenderGeometry` shim for
  the type when `version` and `fill` are present, as it does `Spatial` for `localBounds`.
- **TS wrappers:** `GeometrySink` and `GeometryChangeSink` classes over the facades, with
  `sink.positions(first, Float32Array)`, `sink.indices(first, Uint32Array)`, `sink.layer(i, first,
  Float32Array)`, and the request's accessors.
- **On WASM** the same calls copy element by element (§2). That is correct and slow for large meshes. A heap
  view for the sink, as `DrawList::address()` gives the overlay, is left until a WASM host draws meshes.
- **A geometry block that isn't an object type** (a script data block type) has no script path today:
  the architecture's `rt.implement(block, iface, object)` was never built. Not in this step.

### 3.8 Threads
- Every slot is called on the thread that owns the Library. `GeometryBuffers` is plain data afterwards: a
  renderer may move or copy it to another thread.

## 4. Edge cases
- **No geometry:** `begin(0, 0)` is valid. The buffers are empty and valid.
- **A block that never calls `begin`,** or returns ok having written less than was wanted: the update fails
  (FailedPrecondition, naming the block type and what is missing). Layers are the exception: an unwritten
  layer is filled with its default.
- **A version that isn't a whole number above 0** (0, a negative, NaN, a fraction): InvalidArgument.
- **A version that changes during the update** (a slot that edits the block): not detected. The slots are
  documented as changing nothing, as `Spatial`'s are.
- **`changes` lists a run outside the new sizes,** or a layer name that wasn't asked for: the first fails the
  update; the second is ignored.
- **The wanted layers differ from the last update's:** a `GeometryBuffers` has one layer list for life. A
  renderer whose materials start to ask for another layer makes new buffers.
- **Positions far from the origin** lose precision in `float`. A block's own space is expected to be near
  its origin, with the object's transform carrying the rest, as UberTopo's tiles are.
- **More than 2^32 - 1 vertices or indices:** `begin` takes `uint32`, so a block can't say it.
- **A MissingBlock, a Detached block, a block without the capability:** NotFound from `update`; the buffers
  are left as they were.
- **Undo** gives the block a state it had before, under a version nobody has seen. `changes` answers what it
  can, or `all()`.

## 5. Stages
| Stage | What | Tests |
|---|---|---|
| G1 | `RenderGeometry` with `version` and `fill`; `GeometryBuffers` (full fills, default fills, computed normals, checks, `validate`); `GeometrySink`; the test app's box implements it natively, with `normal` and `uv`; `docs/embedding.md` and `docs/modules.md` | A box fills to 24 vertices and 36 indices with unit normals and bounds equal to its `Spatial` box; an unchanged version calls `fill` zero times; a changed one refills and marks everything; an unknown layer gets its default; without `normal` from the block, computed normals match the box's; each hostile native block (no `begin`, short write, run past the end, index out of range, bad version, error Status) fails the update and leaves `valid()` false, and the next update recovers; empty geometry; NotFound for a block without it |
| G2 | The `changes` slot, `GeometryChangeSink`, windows in the sink, the changed lists | A test block that moves one vertex marks one vertex range and no indices; a layer edit marks that layer only; a grown face marks from it to the end and `resized()`; "nothing changed" keeps the arrays and takes the version; `all()` and an unknown `since` refill everything; a block that ignores the window and writes everything is accepted; a run outside the sizes fails |
| G3 | Scripts: the `ObjectModel` slots, the facades, the TS classes, `ObjectTypeSpec.renderGeometry` | On N-API and WASM: a script object type draws a tetrahedron through `GeometryBuffers`; typed arrays reach the buffers unchanged; a script that throws in `fill`, writes a wrong length, or returns a bad version fails the update with the script's message and no sticky error left; an object type without `renderGeometry` has no capability |
| G4 | Times, and the feature review | `tools/bench.mjs` gains a fill of 1M triangles natively and from a script on N-API; the feature report |

- Each stage is gated and pushed on its own.
- G1 and G2 are what forgedcc needs. G3 is what "a script may implement it" needs.

## 6. Claims this design depends on
1. A slot may take a reference to a class the caller owns, which a script receives as a bound object it can
   pass back to facades (as `PickSink` is).
2. A slot may return `double` and `Status`, natively and from a script.
3. `std::span<const float>` and `std::span<const uint32_t>` parameters of a bound function take a matching
   typed array without a copy on N-API, and work (with a copy) on WASM.
4. A failed script call in a `Status` slot returns ok with a sticky error pending, so `update` must check the
   Runtime, and can clear what it reports.
5. Adding optional slots to `ObjectModel` breaks no existing script object type: `registerWith` passes the
   names of the slots that are present.
6. The test app's box can take a second native implementation the way it takes `Spatial` and
   `OverlayDrawable` (`testapp/boxes.cc:75-138`).
7. UberTopo's `Complex::version()` stays a whole number below 2^53, so it survives as a `double`. (It is a
   maximum over column-group versions, which are said to be "never-before-seen" values.)
8. `Library::query` plus one native slot call per data block per frame is cheap enough to poll: well under a
   microsecond each natively. Unmeasured.
9. forgedcc's `RenderMesh` can be filled from, or replaced by, a `GeometryBuffers` with no loss: positions,
   normals, indices, bounds, version, changed vertex and index ranges.
10. Nothing else in coredcc needs to learn of this capability in this step: the scene evaluator, picking and
    the BVH keep using `Spatial`.
11. Implementations of an interface are not recorded by kits (`docs/kits.md` lists nine registries, and the
    interface registry isn't one), so this step adds nothing to the kit ledger.

## 7. Not in this step
- **Material slots per triangle.** Milestone 1 draws with one material. Where a material is assigned (object,
  face, block) is decided with forgedcc's material blocks (strategy step C3). It would come as index ranges
  per slot, written to the sink.
- **Lines and points** (curves, wire geometry). Triangles only.
- **Integer layers,** such as a face id per vertex for picking. The renderer's id picture is per object today.
- **Listing a block's layers,** for a material editor. An agent reads UberTopo's layouts through its datapath.
- **Instances.** A million scattered copies are not blocks; the evaluator would give them, not this.
- **Evaluated geometry** that no block holds (a graph's output).
- **Announcing changes.** Whether every edit should post to the ChangeBus is a wider question than this one.
- **Windows that save the block's own work** are allowed by the design, and no implementer has to use them.

## 8. Questions for the owner
1. **The version is a `double`,** as `topoStamp` is, so that a script returns a plain number. The alternative
   is `uint64_t`, which scripts would see as a bigint. Recommended: `double`.
2. **Four layer names belong to coredcc** (`normal`, `uv`, `color`, `tangent`), and any other name is the
   block's own. Recommended as written.
3. **Normals are computed when a block gives none.** The alternative is to require them. Recommended: compute,
   so that a small script block needs only positions and indices.
4. **Scripts are in this step** (stage G3), though milestone 1 doesn't need them. Recommended: keep G3, after
   G1 and G2, since the test app runs it on WASM and it proves the interface can be implemented from a
   script.

## 9. For forgedcc's session
- `GeometryBuffers` takes the place of `GeometrySource::build` and of the arrays in `RenderMesh`. The
  extractor keeps one per data block and calls `update` each frame; `changedVertices()`, `changedLayer(i)` and
  `changedIndices()` are what `RenderMesh`'s range lists were.
- Until UberTopo implements the capability (its B3), forgedcc can register the complex's implementation
  itself, with `registerAdaptor<RenderGeometry, …>`, from what `complex_source.cc` does now. A type has one
  implementation of an interface, so forgedcc's goes when UberTopo's arrives.
- `skipped` (faces left out) has no place in the capability. If the renderer's warnings need it, say so and
  it becomes a count the sink takes.

## 10. For UberTopo's session
- The implementation belongs in `dcc/`, next to `complex_spatial.h`, reading the block's `TessCache`.
- `version()` may be `Complex::version()`. It changes for edits that leave the triangles alone, and `changes`
  then lists nothing.
- `changes(since)` needs the cache generation that went with `since`. The block can keep the last few pairs
  of (version given, generation), and answer `all()` for one it no longer has.
- A face whose corner count changed is reported as a run from its first vertex and index to the end.
- A layer the renderer asks for by name (`uv.<layout>.coord`) is filled through the corner-to-coedge map.
  `uv` alone means the layout UberTopo treats as the first.

## 11. Pressure test record
Not done yet.
