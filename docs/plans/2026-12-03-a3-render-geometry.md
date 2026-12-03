# A3: the render-geometry capability (2026-12-03)

- **Status:** draft 3. Draft 1 was revised after one pressure test (§11); the revision has not been tested
  again. The owner answered §8's questions and said to build it (2026-12-03).
- **Built:** all five stages (§12). [render-geometry.md](../render-geometry.md) describes it, with the
  timings. The feature review is `docs/reports/feature-report-render-geometry-2026-12-03.md`.
- **Origin:** Track A step 3 of the [integration strategy](2026-12-01-dcc-host-integration-strategy.md)
  (§8, "Render geometry"). The architecture plan deferred it as the `Triangles` and `Attributes` capabilities
  "until a client needs them". forgedcc's renderer is that client.
- **Verified against:** coredcc master `16e1958`, forgedcc master `420df0c`, UberTopo master `7871d83`, and
  the litestl that coredcc pins (`c88ed58`). Paths without a prefix are under `source/coredcc/`.
- **Words:** an *attribute* is a named array with a value for each vertex, such as normals or UVs. Draft 1
  called it a layer.

## 1. Problem
- A renderer needs triangles, positions, normals and named attributes from any block that has geometry, and
  needs to know what changed since it last looked.
- coredcc has no such interface. forgedcc's renderer reads UberTopo's complex through a stand-in of its own
  (`GeometrySource`, forgedcc `render/extract/extract.h`), written to be replaced by this capability.
- The capability sits below the host, because UberTopo implements it and a portable kit may too. A script
  block type may as well.

### What the renderer needs (strategy §8)
1. Triangles as `uint32` indices into per-vertex arrays.
2. Positions and normals in the block's own space.
3. Attributes asked for by name, with a default fill where a block has no such attribute.
4. Local bounds.
5. A version per block, and the ranges that changed since a given version, or "all".
   - A block whose face changes size may answer "from here to the end" (UberTopo's cache numbers faces on
     demand, so a size change moves everything after it).
   - An attribute edit re-sends one attribute and no indices.
   - An edit that touches scattered vertices sends those vertices, not the range that spans them (forgedcc's
     rule "a mesh edit sends its changed range").
6. Callable on the JavaScript thread. The renderer copies what it needs.

## 2. What exists today
- **Capabilities are interfaces** (`scene/capabilities.h`): `Transformable`, `Spatial`, `Invalidation`,
  `ElementAccess`. A block type implements one with `registerImpl<I, Impl>(rt, typeName)`.
  `objectQuery<I>(lib, object)` finds it on an object's data block, else on the object.
- **A slot may take a reference to an object the caller owns,** which a script receives as a bound object,
  valid for the call, that it passes back to facades: `NodeExecContext &` with `nodeSetOutput`
  (`bind/graph_facades.h:93-102`), `ChannelBlock &` (`bind/ts/object.ts:58-69`).
  - `Spatial::pick(query, sink)` has the same shape natively, but no script receives a `PickSink` today.
- **Arrays across the binding layer are slow in slots and fast in ordinary functions.**
  - A `Vector` that a script's slot returns is copied one element at a time, on both backends, typed array or
    not (litestl `binding/napi/napi_foreign.cc:536-587`, `typescriptRuntime/foreign.ts:282-309`).
  - A slot may not take a `Span` (`base/iface/iface.h:20-22`).
  - A `std::span` parameter of an ordinary bound function is zero-copy on N-API when the typed array's kind
    matches exactly (`napi_runtime.cc:877-889`; float32 and uint32 are mapped). Another kind, or a plain
    array, is copied one element at a time, silently.
  - On WASM it is always copied into the heap one element at a time (`typescriptRuntime/binding.ts:455-477`).
  - coredcc reads bytes out this way already (`drawListRead`, `bytesRead`), with `uint8` spans only.
- **A script call that throws returns a value-initialised result and sets a sticky error** (`iface.h:238-246`).
  A slot that returns `Status` so returns ok. The first sticky error wins (`base/runtime.cc:78-83`).
  `AnyBvh::build` checks `rt.hasStickyError()` around its calls.
- **Stamps that scripts see are `double`** (`ElementAccess::topoStamp`), since a 64-bit integer reaches a script
  as a bigint. Native versions are `uint64_t` (`Runtime::nextVersion()`, UberTopo's `Complex::version()`).
- **No block has a data version** in coredcc beyond `topoStamp`. Changes are announced on the ChangeBus with
  aspects, but not every edit announces: `invalidateData` has one caller.
- **Script object types** go through `ObjectModel` (`bind/foreign_object.h:45-111`): one script object serves
  every block of the type, each slot takes the block's key, and one native class, `ForeignObject`, is the shim
  for all of them (`bind/foreign_object.cc:268-302`). A script object carries its capabilities itself; it has no
  data block. Inside a slot, every Context facade answers Busy (`bind/facades.cc:82-86`).
- **forgedcc's stand-in** has `version(block)` and `build(block, RenderMesh*, skipped*)`.
  - `RenderMesh` holds `Vector<float>` positions and normals, `Vector<uint32_t>` indices, float bounds, a
    version that only grows, and two lists of changed ranges where "both empty" means everything
    (forgedcc `render/world.h:58-97`).
  - The renderer validates every mesh before it draws: finite positions inside the bounds, unit normals
    (`render/world.cc:74-86`).
  - `skipped`, the faces left out, is a field of the render result that scripts read.

## 3. Design

### 3.1 The shape
The caller owns the arrays, and the block writes into them through a sink.
- A native block writes with one copy, or converts straight into the caller's memory.
- A script block hands over typed arrays through ordinary bound functions, which is the fast path the binding
  layer has.
- The caller keeps the arrays between calls, so a later call can rewrite parts of them.

```cpp
/** Triangles for a renderer. All coordinates are the block's own. None of the slots may change anything. */
struct RenderGeometry : IfaceRef {
  /** A whole number above 0. Never a value it had before for different content. */
  double version() const;
  /** Writes what `sink` asks for. */
  Status fill(GeometrySink &sink) const;
  bool hasChanges() const;
  /** (optional) Says what changed since `since`, a value version() gave earlier. */
  void changes(double since, GeometryChangeSink &sink) const;

  CDCC_INTERFACE(RenderGeometry, "coredcc::RenderGeometry") { … }
};
```
- **Files:** `scene/render_geometry.h` and `.cc` (the interface and the two sinks), `scene/geometry_buffers.h`
  and `.cc` (§3.3). `scene/capabilities.h` keeps what it has.
- **Finding it:** `geometryOwner(lib, object)` returns the block that carries the capability and the
  interface: the object's data block if that has it, else the object. A script object type carries its own.
  - Either way the geometry is in the data's space and is placed with `ObjectEval::dataWorld()`, as the
    object's `Spatial` bounds and its `OverlayDrawable` are (`scene/evaluated.h:16-36`, `draw/overlay.h:28`).
- **The version's rule** is what makes polling with `!=` safe: equal versions mean equal content. A counter
  that only grows satisfies it, and so does a value computed from the content. An undo depth doesn't.

### 3.2 What a block gives
- **Vertices:** one array of positions, three `float` each. The block decides what a vertex is: a faceted
  solid gives each face its own, a smooth mesh shares them.
- **Indices:** `uint32`, three per triangle, counter-clockwise seen from the front.
- **Attributes:** `float` arrays with one to four components per vertex, by name.
  - **A name is a role, or a role and a set:** `uv`, `uv:lightmap`, `tangent:lightmap`, `color:paint`.
    - The roles are coredcc's, with fixed component counts: `normal` (3), `uv` (2), `color` (4, linear RGBA)
      and `tangent` (4, the sign last).
    - The set's name is the user's. Each block maps it to what it stores: UberTopo answers `uv:lightmap` from
      its column `uv.lightmap.coord`. A material that names a set so works on any block that has one of
      that name.
    - **`tangent:<set>` is the tangent basis of `uv:<set>`,** and `tangent` that of `uv`.
    - A name with no role of coredcc's before the colon, or none at all, is the block's own, with the count
      the caller states.
  - **A role with no set is asked of the block as it stands.** A block with one unnamed set answers it (the
    test app's box, a small script block). A block whose sets all have names doesn't: UberTopo has no default
    layout. Which named set a bare role means for such a block is decided above the capability, by the
    block's active attributes ([A3b](2026-12-03-a3b-active-attributes.md)), before the block is asked.
  - **A block's vertices don't depend on what is asked for.** A block with several sets splits its vertices
    wherever any of them has a seam, or gives each face corner its own.
  - **Whether a block has an attribute changes only with a refill of everything:** `changes` answers `all()`
    when one appears or goes.
- **Bounds:** optional, a `Box3d` as `Spatial::localBounds` gives.
- **Two counts:** `skipped`, parts of the geometry left out (UberTopo's faces that don't triangulate), and
  `approximated`, parts given as stand-ins (its curved faces before B3). Both are totals for the block.
- **Not given:** lines and points, per-triangle material slots, integer attributes, instances. §7 has the
  reasons.

### 3.3 `GeometryBuffers`: what the caller keeps
One for each block that carries the capability. It is the storage, and what a renderer uploads from.
- `positions()`, `indices()`, `attribute(i)`, `bounds()`, `vertexCount()`, `indexCount()`, `skipped()`,
  `approximated()`, `valid()`, `error()`.
- **`attributeGiven(i)`:** whether the block gave attribute i, or it was filled or computed. A renderer
  reports a set a material names and the block lacks, so an agent or an editor can be told.
- **`Status init(attributes)`** sets the attributes it wants, once: name, component count, and a default fill
  for names that aren't coredcc's. coredcc's defaults, by role: `uv` 0, 0; `color` 1, 1, 1, 1; `normal` is
  computed; `tangent` is computed from stage G5 on, and 1, 0, 0, 1 before. A wrong count for one of coredcc's
  roles is InvalidArgument.
- **`Status update(Context &ctx, BlockHandle block)`**, for the block `geometryOwner` named:
  1. A sticky error is pending: FailedPrecondition, and nothing is touched.
  2. The block has no capability (a MissingBlock, a Detached block, a type without it): the buffers become
     empty and NotFound is returned.
  3. Another block, or another implementation, than last time: everything is refilled.
  4. `version()` equals the one it has: nothing else is called and nothing is marked.
  5. `version()` equals the one that last failed: the stored error is returned and nothing else is called.
  6. Otherwise `changes(since)` if the block has it and the buffers are valid, then `fill` for what it
     listed; or a `fill` of everything.
  7. It finishes (below), and records what changed.
- **Finishing, on every update that filled:**
  - Counts are whole triangles, and every index written is below the vertex count.
  - Every value written is finite.
  - A `normal` the block wrote that isn't unit length is scaled to it; one of zero length becomes 0, 0, 1.
  - An attribute the block doesn't have is filled with its default, for the vertices that are new.
  - Without `normal` from the block, all normals are computed again whenever positions or indices changed:
    area-weighted from the triangles, 0, 0, 1 for a vertex with none. The whole attribute is then marked.
  - Without `tangent:<set>` from the block, tangents are computed by MikkTSpace from the positions, the
    normals and `uv:<set>`, whenever one of those or the indices changed (stage G5; the owner chose
    MikkTSpace, 2026-12-03). If the caller didn't ask for `uv:<set>`, or the block lacks it, the tangent is
    1, 0, 0, 1.
  - Bounds: the block's if it gave them in this fill, widened to `float`. Every position written in that
    fill must lie inside them, or the update fails; positions the fill didn't write aren't looked at again.
    Without bounds from the block, if positions were written, they are computed from all positions.
- **A failed update empties the buffers.** `valid()` is false, `error()` holds the Status, and the version
  that failed is remembered so that the block isn't asked again until it changes. The renderer draws nothing
  for the block and reports the error.
  - Draft 1 kept the old arrays as "invalid". A partial fill writes in place, so they would be half old and
    half new, and forgedcc reads the bounds for culling every frame.
- **What changed** is kept until `clearChanged()`, adding up over updates:
  - `changed()`: anything at all.
  - `changedAll()`: everything, as after a first fill, a failed one, or a resize the block didn't list.
  - `changedPositions()`, `changedAttribute(i)`, `changedIndices()`: lists of runs.
  - One uploader reads them and its owner clears them. Two uploaders need two buffers.
- **A script error is a failed update.** `update` checks for a sticky error after each slot call, takes it,
  and returns it.

### 3.4 `GeometrySink`: what `fill` writes to
A view of one `GeometryBuffers` and of what this call wants.
- **The request:**
  - `attributeCount()`, `attributeName(i)`, `attributeComponentCount(i)`.
  - `wantsAll()`, or lists of runs (first and count): `positionRunCount()` and `positionRun(i)`,
    `attributeRunCount(a)` and `attributeRun(a, i)`, `indexRunCount()` and `indexRun(i)`.
  - A block may always write more than was asked, up to everything. It may not write less.
- **The answer, in this order:**
  1. `begin(vertexCount, indexCount)`, once: the sizes now. The arrays are resized, keeping what they had;
     new elements are zero. After `changes`, the sizes must be the ones `changes` gave.
  2. `writePositions(first, span<const float>)`, `writeIndices(first, span<const uint32_t>)`,
     `writeAttribute(a, first, span<const float>)`: any number of calls, in any order, each writing a run.
  3. Optional: `setBounds(box)`, `setSkipped(count)`, `setApproximated(count)`.
- **Native code may write in place:** `positionsOut(first, count)` gives a `std::span<float>` into the buffers,
  and `indicesOut`, `attributeOut` likewise. A request outside the arrays gives an empty span and fails the
  update.
- **Each write returns a Status,** and a failed one fails the update: a write before `begin`, a second
  `begin`, a run outside the arrays, an attribute index that doesn't exist, a span that isn't whole vertices.
- **What was wanted must have been written.** `update` adds up the lengths of the runs written to each array
  and compares with what it asked for. Two writes that overlap and leave a gap are not detected: the gap
  keeps its old values, or zero.
- **Scripts** call facades over the same methods (`geometrySinkWritePositions(sink, first, values)` and the
  rest). The TS wrappers take a `Float32Array` or `Uint32Array` only, so the slow path for other arrays (§2)
  can't be taken by accident.

### 3.5 `changes`, and partial fills
- `since` is a value that `version()` returned earlier. Nothing orders two versions; a block that can't say
  what happened between `since` and now answers `all()`.
- **`GeometryChangeSink`,** where every run is in the numbering the block has now:
  - `all()`: everything.
  - `resize(vertexCount, indexCount)`: the sizes now, called before any run when a size changed. Vertices and
    indices past the old sizes count as changed without being listed.
  - `vertices(first, count)`: positions and every attribute of these vertices.
  - `attribute(name, first, count)`: one attribute of these vertices. A name the caller didn't ask for is
    ignored.
  - `indices(first, count)`.
  - Nothing at all: the version changed and the geometry didn't. `update` keeps its arrays and takes the new
    version. A complex whose selection column changed answers this way.
- **A face that changes size** moves every vertex and index after it. The block reports the run from that
  face to the end, or `all()`.
- **Then `update` calls `fill`** with the runs that were listed, by array: a `vertices` run asks for positions
  and every attribute, an `attribute` run for that attribute only, so a UV edit rewrites no positions.
  - With no run to ask for (a shrink and nothing else), `fill` isn't called and `update` resizes.
  - A run outside the new sizes fails the update.
- **`update` marks the runs that were listed,** not what `fill` wrote. A block that ignores the request and
  writes everything is correct, and costs a copy but no upload. A block whose `changes` leaves something out
  gets a stale picture: that is the block's bug.
  - **A tail that grew is marked as runs** in `changedPositions()`, in every attribute's list and in
    `changedIndices()`, though the block didn't list it. An uploader that writes only listed runs then
    writes the tail.
  - **A report of nothing the caller holds leaves `changed()` false:** an attribute it didn't ask for, and
    nothing else.
- **Without the slot,** every version change is a fill of everything.
- **The saving is in the upload first.** A block may still walk all its geometry to answer a run. What it
  gains from the runs is its own business.

### 3.6 When a renderer calls it
- Once a frame, for each block it draws, `buffers.update(ctx, block)`. An unchanged block costs one `query`
  and one `version()` call.
  - A script object is its own block, so a scene of script objects costs one script call an object a frame.
    G4 measures it.
- The ChangeBus is a hint, not the trigger: not every edit announces (§2).
- Two objects that share a data block share one `GeometryBuffers`. The caller keys them by the carrying
  block's handle.

### 3.7 Scripts
- **`ObjectTypeSpec` gains `renderGeometry`** (`bind/ts/object.ts`), an object with `version(key)`,
  `fill(key, sink)` and optionally `changes(key, since, sink)`.
- **`ObjectModel` gains three optional slots:** `geometryVersion`, `geometryFill`, `geometryChanges`.
  - `registerWith` registers a `RenderGeometry` shim for the type when the first two are present. One without
    the other is InvalidArgument.
  - `ForeignObject` is one class for every script type, so its shim always has `changes`. It answers `all()`
    for a type whose script gave none.
- **A script can't read through the datapath while it fills,** since the Context is Busy inside a slot. It
  keeps its geometry in its own state, as script object types keep their channels.
- **TS classes** `GeometrySink` and `GeometryChangeSink` over the facades: `sink.begin`, `sink.writePositions`,
  `sink.writeIndices`, `sink.writeAttribute`, `sink.setBounds`, and the request's accessors.
- **On WASM** the same calls copy element by element (§2): tenths of a second for a million vertices, by a
  reading of the code. That is correct and slow. A heap view for the sink, as `DrawList::address()` gives the
  overlay, is left until a WASM host draws large meshes.
- **A script data block type** has no way to implement an interface today: the architecture's
  `rt.implement(block, iface, object)` was never built. Not in this step.

### 3.8 Threads
- Every slot is called on the thread that owns the Library, and `update` with it.
- The buffers stay with their owner between updates. A render thread gets a copy the owner makes, of
  everything or of the changed runs.

## 4. Edge cases
- **No geometry:** `begin(0, 0)` is valid. The buffers are empty and valid.
- **A block that never calls `begin`,** or returns ok having written less than was wanted: the update fails
  (FailedPrecondition, naming the block type and what is missing).
- **A version that isn't a whole number above 0** (0, a negative, NaN, a fraction): the update fails with
  InvalidArgument. It is asked again each frame, which costs one call.
- **A slot that edits the block:** not detected. The slots are documented as changing nothing, as `Spatial`'s
  are.
- **`changes` says one size and `begin` another:** the update fails.
- **Another layout of attributes is wanted:** a `GeometryBuffers` has one attribute list for life. A renderer
  whose materials start to ask for another attribute makes new buffers.
- **Positions far from the origin** lose precision in `float`. A block's own space is expected to be near
  its origin, with the object's transform carrying the rest, as UberTopo's tiles are.
- **More than 2^32 - 1 vertices or indices:** `begin` takes `uint32`, so a block can't say it.
- **Undo** gives the block the content it had before. A block whose versions come from its content has the
  old version again, and one with a counter has a new one; both keep the rule. `changes` answers what it can,
  or `all()`.
- **A sticky error left by something else:** `update` refuses and touches nothing, so one stray error doesn't
  refill every mesh.

## 5. Stages
| Stage | What | Tests |
|---|---|---|
| G1 | `RenderGeometry` with `version` and `fill`; `geometryOwner`; `GeometrySink` with `wantsAll()` only, bound for scripts since the slot's signature needs it; `GeometryBuffers`: `init`, full fills, finishing, `changed()` and `changedAll()`, the failure rules; the test app's box implements it natively with `normal` and `uv`, its version computed from its size; `docs/render-geometry.md`, linked from `docs/embedding.md` and `docs/modules.md` | A box fills to 24 vertices and 36 indices with unit normals and bounds equal to its `Spatial` box; an unchanged version calls `fill` zero times; a changed size refills and sets `changedAll()`; an attribute the box lacks gets its default; a test block without `normal` gets computed normals equal to the box's, and 0, 0, 1 for an unreferenced vertex; a normal of length 2 is scaled and a zero one replaced; each hostile native block (no `begin`, two `begin`s, short write, run past the end, index out of range, a NaN position, bad version, error Status) fails the update, empties the buffers and is not asked to fill again until its version changes; the next version recovers; empty geometry; NotFound for a block without it; a pending sticky error touches nothing; another implementation under the same handle refills |
| G2 | The `changes` slot, `GeometryChangeSink`, runs in the sink, the three changed lists | A test block that moves two vertices far apart marks two runs and no indices, and `fill` is asked for those two; an attribute edit asks for and marks that attribute only, and positions aren't written; a grown face marks from it to the end; a shrink alone calls no `fill`; "nothing changed" keeps the arrays and takes the version; `all()` and an unknown `since` refill everything; a block that writes everything for a small request is accepted and marks only the request; a run outside the sizes, or a `begin` that disagrees with `resize`, fails; an attribute that appears needs `all()`; changed lists add up over two updates until cleared |
| G3 | Scripts: the `ObjectModel` slots, the facades, the TS classes, `ObjectTypeSpec.renderGeometry`; a test-app facade that runs `update` for an object and returns counts, a checksum and the changed runs | On N-API and WASM: a script object type gives a tetrahedron; typed arrays reach the buffers unchanged; a script that throws in `fill`, writes a wrong length, or returns a bad version fails the update with the script's message and leaves no sticky error; `version` without `fill` is refused; a type without `changes` refills everything; an object type without `renderGeometry` has no capability |
| G5 | Tangents computed with MikkTSpace when a block gives none; the MikkTSpace source (`mikktspace.c`, zlib licence) under `extern/` | Tangents of a plane, a UV sphere and a mirrored quad pair match MikkTSpace's own answer for the same corners; a block that gives its own are left alone; without the UV set the default is written and `attributeGiven` is false; a moved vertex recomputes them and marks the attribute |
| G4 | Times, and the feature review | Native, in `tools/bench.mjs`: a fill of 1M triangles, and the poll of 10,000 unchanged blocks. From a script, as a timed test beside the 1,000-object one (`tests/wasm/object.test.ts`): a fill of 1M triangles on N-API, and the poll of 1,000 script objects. The feature report |

- Each stage is gated and pushed on its own.
- G1 and G2 are what forgedcc needs. G3 is what "a script may implement it" needs. G5 is needed when a
  shading network first reads a normal map (strategy step C4), and comes before G4.
- **G5 had a point to settle when it started:** MikkTSpace gives a tangent for each face corner, and two
  corners of one vertex can differ where the UVs are mirrored across an edge. `GeometryBuffers` can't split a
  vertex. A block that gives each corner its own vertex (UberTopo) is exact. §13 settles it: the first
  good corner's tangent is kept, and the vertices where another corner disagreed are counted.

## 6. Claims this design depends on
The pressure test read the code for each (§11).
1. A slot may take a reference to a class the caller owns, which a script receives as a bound object it can
   pass back to facades. **Survived,** with `NodeExecContext` and `ChannelBlock` as the working precedents.
2. A slot may return `double` and `Status`, natively and from a script. **Survived.**
3. `std::span<const float>` and `std::span<const uint32_t>` parameters of a bound function take a matching
   typed array without a copy on N-API, and work with a copy on WASM. **Survived;** coredcc has used only
   `uint8` spans so far.
   - G3's tests pass both kinds on both backends, with a view that starts inside its buffer.
4. A script call that throws in a `Status` slot returns ok with a sticky error pending. **Survived.**
5. Adding optional slots to `ObjectModel` breaks no existing script object type. **Survived.**
6. The test app's box can take another native implementation. **Survived;** its version has to come from its
   content, since the box has no room for a counter.
   - Found while building G1: an implementation name is bound to one C++ type (`base/iface/registry.h`,
     `registerImpl`), so the box's `version` and `fill` are on the struct that already answers `Spatial`.
7. UberTopo's `Complex::version()` stays a whole number below 2^53. **Survived:** one counter for the process,
   from 1.
8. `Library::query` plus one native slot call per block per frame is cheap enough to poll. **Unmeasured;** G4
   measures it. For UberTopo the call is a maximum over the columns of nine groups.
9. forgedcc's `RenderMesh` can be filled from a `GeometryBuffers`. **Broke as "with no loss";** §9 has the
   mapping that draft 2 makes possible.
10. Nothing else in coredcc needs to learn of this capability in this step. **Survived.**
11. Implementations of an interface are not recorded by kits. **Survived** (`docs/kits.md`).

## 7. Not in this step
- **Material slots per triangle.** Milestone 1 draws with one material. Where a material is assigned was
  decided with forgedcc's material blocks (strategy decision 9, 2026-12-03): on the object's slot, else on its
  data block's, so one material for a block's triangles still. Per-face materials would come as index ranges
  per slot, written to the sink.
- **Lines and points** (curves, wire geometry). Triangles only.
- **Integer attributes,** such as a face id per vertex for picking. The renderer's id picture is per object.
- **Listing a block's sets,** for a UV-map node to choose from. It becomes an optional slot when shading
  networks are edited (strategy step C4). Until then an agent reads UberTopo's layouts through its datapath.
- **Instances.** A million scattered copies are not blocks; the evaluator would give them, not this.
- **Evaluated geometry** that no block holds (a graph's output).
- **Announcing changes.** Whether every edit should post to the ChangeBus is a wider question than this one.
- **Normals recomputed for part of a mesh.** A block that wants cheap edits gives its own normals.
- **A consumer for scripts.** `GeometryBuffers` is C++; G3's facade is the test app's.

## 8. Questions for the owner
1. **The version is a `double`,** as `topoStamp` is, so that a script returns a plain number. **Decided
   (2026-12-03): yes.**
2. **How attributes are named. Decided (2026-12-03):** a role of coredcc's (`normal`, `uv`, `color`,
   `tangent`) and an optional set name of the user's (`uv:lightmap`, `tangent:lightmap`), so that a shading
   network can ask for several UV sets, each with its tangents. Draft 2 had four fixed names.
   - Tangents a block doesn't give are computed with MikkTSpace.
   - Which set a bare role means is kept as the block's active attributes, in an attachment
     ([A3b](2026-12-03-a3b-active-attributes.md)).
3. **Normals are computed when a block gives none. Decided (2026-12-03): yes.**
4. **Scripts are in this step** (stage G3), though milestone 1 doesn't need them. **Decided (2026-12-03):
   yes.**
5. **Build it. Decided (2026-12-03): yes.**

## 9. For forgedcc's session
- **The extractor keeps one `GeometryBuffers` for each carrying block** and calls `update` each frame. A
  `RenderMesh` is made from it like this:
  - `RenderMesh::version` stays forgedcc's own counter, which only grows. It is bumped when `changed()` is
    true after an update, and not otherwise. The block's version is not ordered and may come back after an
    undo.
  - `changedAll()` is `RenderMesh`'s "both lists empty". Otherwise `changedPositions()` and the changed
    attributes' runs become `changedVertices`, and `changedIndices()` becomes `changedIndices`.
  - The extractor calls `clearChanged()` after the cache has synced.
  - A selection click changes UberTopo's version and nothing else: `changed()` is false, and no mesh version
    moves.
- **An object without a data block may carry the capability itself** (script object types do). The extractor
  skips objects without data today; `geometryOwner` gives the block to key by.
- **`skipped` and `approximated`** come from the buffers, for the render result.
- **What `update` guarantees** matches what `RenderMesh::validate` checks, so a mesh from it passes: finite
  values, unit normals, and bounds around the positions. A block's own bounds are checked against the
  positions it wrote with them.
- **Checked by forgedcc's session, 2026-12-03** (its C2 plan, "For forge-planner", "A3's plan, §9", forgedcc
  `69a1005`): the rest of this section matches its code. Its four points are in §3.1 (the matrix), §3.3 (the
  bounds check) and §3.5 (the grown tail, and an attribute nobody asked for).
- **Until UberTopo implements the capability,** keep `GeometrySource` for the complex, and add the capability
  as the first thing the extractor asks. The complex's source goes when UberTopo's implementation arrives.
  - Draft 1 suggested forgedcc register the implementation with `registerAdaptor`. That fails: UberTopo's
    adaptor for the type exists, and a second registration under its name doesn't add slots
    (`base/iface/registry.h:215-246`).

## 10. For UberTopo's session
- The implementation belongs in `dcc/`, next to `complex_spatial.h`, reading the block's `TessCache`, with the
  slots added to the adaptor that `register_complex_spatial` makes.
- **`version()` must cover everything `fill` reads.** `Complex::version()` does today. Once B3's render layer
  exists it can change with no column write, so the block then needs a counter of its own.
- **`changes(since)` needs more than the cache's generation.** For the one version it answered last, the
  block keeps:
  - the cache generation;
  - the numbering it gave (each face's first vertex and index), to tell a face that changed size, and to
    report from it to the end;
  - the stamps of the columns behind each attribute it filled, since those are outside the cache's stamps.
  - It records these in `changes` as well as in `fill`, because the "nothing changed" answer calls no `fill`.
  - Any other `since` is answered `all()`.
- Until the cache's `changed_since` exists (the UV plan's W1b), every answer is `all()`, and a selection click
  costs a fill and an upload, as it does now.
- `uv:<layout>` is filled from the column `uv.<layout>.coord`, through the corner-to-coedge map. A bare `uv`
  is not given: the caller resolves it to a named set first (§3.2).
  - The columns are `float2` already (`uv/layout.h:97`).
  - **A corner with no UV holds a NaN** (`uv::is_unset_uv`), and `update` fails a fill that writes one. The
    implementation writes the default, 0, 0, for an unset corner.
  - **UberTopo has no default layout,** by design: every call names one (`uv/layout.h:17`). So `uv` with no
    layout named has no natural meaning there. The first name in byte order is deterministic and nobody's
    choice.
- `setSkipped` takes the faces with no triangulation, and `setApproximated` the curved and surfaced faces
  given as stand-ins.
- **Checked by UberTopo's session, 2026-12-03:**
  - Equal versions mean equal content on both undo paths. An undo from the log writes rows back, so the
    columns get new stamps. An undo across a barrier puts back a copy of the whole complex with the stamps
    it had, so `Complex::version()` returns to its old value with the old content.
  - So a version can go down, and is only ever compared for equality, as §3.5 has it.
  - `Complex::version()` leaves out the geometry pool. `fill` doesn't need it, unless it caches something
    keyed by raw pool references.

## 11. Pressure test record
One test, 2026-12-03, of draft 1, by a fresh agent given the plan and the three repositories and not the
author's reasoning. It read code and ran nothing.

### Survived
- Claims 1 to 7, 10 and 11 of §6, each against the code, with the notes given there.
- §2's citations.
- That WASM memory growth during a fill doesn't strand the views the binding layer writes through (read, not
  run).
- Requirements 1, 2, 4 and 6 of §1.

### Broke, and what changed
- **One window per array turned scattered edits into uploads of nearly everything.** UberTopo gives each face
  its own vertices, so moving one vertex touches faces far apart. → The request is lists of runs, and `update`
  marks the runs `changes` listed (§3.4, §3.5). Requirement 5's third point was added.
- **"`RenderMesh`'s pair of range lists" was false:** there, both empty means everything. → `changed()` and
  `changedAll()`, and §9's mapping.
- **Three things `RenderMesh` has were lost:** the count of skipped faces, the release-mode checks (finite
  values, unit normals), and the flags for stand-in faces. → The two counts, and finishing checks and repairs
  normals in every build (§3.3).
- **A failed update was retried in full every frame.** → The failed version is remembered.
- **A failed partial update left half-written arrays** that forgedcc reads for culling. → A failed update
  empties the buffers.
- **The version's contract allowed a value to come back for other content,** which a poll with `!=` never
  notices. → The rule in §3.1.
- **forgedcc can't register the complex's implementation with `registerAdaptor`.** → §9 keeps its source
  beside the capability until UberTopo implements it.
- **"Keep the last few (version, generation) pairs" wasn't enough for UberTopo.** → §10 lists what the block
  keeps, and says `Complex::version()` stops being enough with B3's layer.
- **Wording and staging:** no script receives a `PickSink` today (§2 now cites the working precedents); G1
  tested "marks everything" before the lists existed (G1 has `changed()` and `changedAll()`); G4 measured
  no poll and named a script benchmark that `tools/bench.mjs` can't run (G4 now has both, the script ones as
  timed tests).

### Added from what it found undefined
- Which block `update` takes: `geometryOwner` (§3.1), and script objects without data (§9).
- What a request means for positions, and how runs of several kinds combine (§3.5).
- Attributes in a partial fill, component counts, and when an attribute may appear (§3.2, §3.3).
- Computed normals under partial updates, and the normal of a vertex with no triangle (§3.3).
- The type of the bounds and when they are computed (§3.2, §3.3).
- `changes` and `fill` disagreeing about sizes, a second `begin`, a shrink alone (§3.4, §3.5, §4).
- How an in-place write fails, and what the check for "everything was written" does and doesn't catch (§3.4).
- Which failures empty the buffers (§3.3).
- That the changed lists have one reader (§3.3).
- A swapped implementation under the same handle (§3.3).
- The shim's slot names, a type without `changes`, and the Busy Context inside a slot (§3.7).
- The box's version, the facade G3's tests need, and where the sinks are bound (§5).
- A render thread's copy (§3.8).
- Names: `attributeComponentCount`, `write…` for the sink's actions, `hasChanges` (§3.1, §3.4).
- `docs/embedding.md` is at the size limit, so the description goes in a document of its own (§5).

### Still unverified
- Nothing was compiled. The span paths, the adaptor failure and the WASM growth path were read from source.
- Whether a typed array that is a view into a larger buffer reaches a span with the right offset on the Node
  and NW.js versions in use. **Node: it does** (G3's test). NW.js isn't tested.
- The cost of the poll, and of a WASM fill of a million vertices.
- This revision itself.

## 12. What building it found
- **G1 and G2** (2026-12-03): an implementation name is one C++ type (claim 6). CI's debug builds caught a
  test that passed an object of the wrong type to `query`, which release builds don't check.
- **G3** (2026-12-03):
  - **The facade for the tests** returns JSON (`testapp::geometryUpdate`, `testapp::geometryValues`): the
    update's Status, the counts, the changed runs and the values. No checksum was needed.
  - **`setBounds` and the wanted runs are facades too:** `geometrySinkSetBounds` takes six numbers, and
    `geometrySinkRunCount` with `geometrySinkReadRuns` gives the runs of one array as pairs.
  - **Reads are Busy inside the slots, as writes are** (`getValue: not from a script's object type`). §3.7 had
    it right; the test holds it.
  - **A throw in `changes` keeps its message and loses its code:** the slot returns nothing, so the update
    fails with Internal and the script's text. A throw in `fill` keeps a ScriptError's code.
  - **A refused write fails the update even when the script catches the error,** as for a native block.
  - **The TS classes refuse plain arrays** (`TypeError`), so that one call has one cost on a backend.
  - **Not done:** a script data block type still can't implement an interface, so only object types give
    geometry from a script (§3.7).
- **G5** (2026-12-03):
  - **The first run of the tests passed,** so four deliberate breaks were made to see them fail: using
    the answers of triangles that don't count, not counting conflicts, not settling an answer against the
    normal, and no check for density. Each failed the test.
  - **A face without usable UVs** is marked by one UV value for all its vertices. UberTopo asked for a mark
    while this was built: its editor leaves corners unset inside a face that has UVs elsewhere
    (`uv/layout.h:20-27`), and 0, 0 beside real UVs would have given a real-looking wrong tangent. The rule
    that a triangle without UV area doesn't count already did it, so there is no new API.
  - **A fallback that stays a fallback marks only new vertices,** so a mesh without UVs doesn't upload its
    default tangents again on each edit.
  - **Each tangent is settled against its vertex's normal after MikkTSpace returns:** projected, made unit
    length, and replaced by a perpendicular if too little is left. MikkTSpace normalises a tangent that
    projects to almost nothing into a unit vector of noise.
  - **The library is `coredcc_mikktspace`,** not `mikktspace`, so a host with a target of that name has no
    clash either.
  - **Not tested:** `TooLarge` and `OutOfMemory`, as §13 says. The patch's three early returns are read, not
    run: nothing here makes an allocation fail.

## 13. Stage G5 in detail: computed tangents (2026-12-03)
Draft 2 of this section, revised after one pressure test (below). Built as written here, 2026-12-03,
with what building it found in §12.

### What MikkTSpace is, here
- **Its own header says not to do this:** "averaging/overwriting tangent spaces by using an already existing
  index list WILL produce INCORRECT results" (`mikktspace.h:86-88`). It gives a tangent for each corner of
  each face, and expects the mesh to be split wherever two corners of a vertex differ.
- **`GeometryBuffers` can't split a vertex:** the block decides what a vertex is. So what is computed here is
  exact for a block whose vertices are already split where it matters, and a counted stand-in elsewhere.
- **A block that needs it exact writes its own tangents.** Only the block can split its vertices.

### The source
- `extern/mikktspace/mikktspace.c` and `mikktspace.h`, from `github.com/mmikk/MikkTSpace` at commit `3e895b4`,
  with its zlib notice. A `README.md` beside them says where they are from and what was changed, and
  `coredcc.patch` is the change.
- **Changed, and marked as changed** as the licence asks: where an allocation fails, three places fall back
  to slower code instead of failing (`:496-504`, `:546`, `:1051-1053`). Two of those paths are quadratic in
  the mesh, and the third leaves an index list unset and then calls back with face -1. The patch makes each
  fail the whole call.
- A static library `mikktspace`, made with plain `add_library`: `coredcc_library` would give it coredcc's
  warning flags, under which it doesn't build. `coredcc_scene` links it privately.
- **Its two entry points are renamed by a compile definition** (`genTangSpaceDefault` to
  `cdcc_genTangSpaceDefault`, and `genTangSpace`), so a host that links a MikkTSpace of its own has no
  second definition.
- It keeps no state between calls, and can run for two Libraries at once.

### What is computed, and from what
- **For each wanted attribute of the role `tangent` that the block didn't write,** in finishing, after every
  attribute's normals are fixed or computed, whatever the order the attributes were asked in.
- **Its UV attribute** is `uv` for `tangent`, and `uv:<set>` for `tangent:<set>`. That attribute has to be
  wanted too, and written by the block.
- **Its normals** are those of the first wanted attribute of the role `normal`, written by the block or
  computed. When none is wanted they are computed from the triangles into an array the buffers keep for
  this, whether or not the block has normals: a renderer that reads a normal map asks for normals.
- **Each triangle is a face, each of its three indices a corner.** A corner's position, normal and UV are its
  vertex's.
- **Which triangles count:**
  - A triangle with two corners at one position is left out before MikkTSpace is called. MikkTSpace sets
    such triangles aside itself, and then looks for each of their corners in the whole mesh, one by one.
  - A triangle with no area in UV is given to it, since it joins its neighbours' groups, and what comes back
    for its corners is not used: a corner no neighbour reaches gets a made-up 1, 0, 0 with a sign of -1,
    which nothing tells apart from an answer.
  - The other triangles are *good*. Each corner of a good triangle gets an answer of its own.
- **A vertex gets the tangent of its first good corner,** in index order.
- **A vertex with no good corner,** and one whose answer isn't finite or has no length (a tangent along the
  normal projects to nothing), gets a unit vector at a right angle to its normal, and w of 1.
- **The value, for a computed attribute:** x, y, z of unit length, at a right angle to the vertex's normal to
  within a thousandth, and w of 1 or -1.
  - The bitangent is `w * cross(normal, tangent)`.
  - The tangent points the way `u` grows across the triangle, and the bitangent the way `v` grows, in the UV
    values as the block gives them. coredcc doesn't say which way an image's rows run: a renderer that flips
    `v` for its textures flips the bitangent with it.
  - The sign comes from the triangle's winding in UV against its winding in space, and not from the normal.
    Where a block's normal opposes the winding, the bitangent points the way `v` shrinks.
- **A block's own tangents are left as written,** checked only for being finite. The value above is promised
  for computed ones.

### One vertex, several corners
- **A later good corner of a vertex whose tangent differs from the one kept** (another sign, or more than two
  degrees away: a dot product under 0.9994) is counted, once for each vertex:
  `GeometryBuffers::tangentConflicts(attribute)`. It is 0 for an attribute that wasn't computed, and after a
  failed update; an update that didn't compute again leaves it.
- **Where this happens,** given that a vertex has one position, normal and UV:
  - a mirror seam along which the UVs join: the two sides want opposite tangents, so an average would be near
    nothing, and one side's is kept;
  - triangles that touch at the vertex and share no edge there, or share an edge with three or more
    triangles;
  - a pole or an apex given as one vertex with one UV, where the triangles around it want opposite tangents;
  - a surface given twice with one set of vertices, once for each side: every vertex.
- It is a count of its own and not part of `approximated()`, which is the block's count of stand-in parts and
  is replaced whole by each fill.

### When nothing is computed
The attribute then holds the default, 1, 0, 0, 1, the update succeeds, and
`TangentFallback tangentFallback(attribute)` says why:

| Value | When |
|---|---|
| `None` | It was computed, or the block wrote it |
| `NoUv` | Its UV attribute isn't wanted, or the block doesn't have it |
| `NoUvArea` | No triangle is good: no triangles, or UVs that are all one value (UberTopo's unset corners) |
| `TooDense` | More than 1024 corners at one position, or squares of those counts that add up past 64 times the corners (added in G4, §12) |
| `TooLarge` | More than 2^24 triangles |
| `OutOfMemory` | MikkTSpace couldn't allocate |

- **`TooDense`:** MikkTSpace recurses once for each triangle around a vertex, and compares the triangles
  around it pair by pair. A fan of tens of thousands would overflow the stack or take minutes. The count is
  by position, taken in one pass before the call, and is never under what MikkTSpace would weld.
- **`TooLarge`:** its sizes are 32-bit products on WASM, which wrap from about 59 million triangles, and it
  needs about 300 bytes for each triangle while it runs: 5 GB at the limit.

### What a renderer can tell
- **`AttributeSource attributeSource(attribute)`:** `Given` (the block wrote it), `Computed` (normals from the
  triangles, tangents from MikkTSpace) or `Default`. `attributeGiven` stays, and is `Given`.
  - The pressure test found `GeometrySource` taken, by `bvh/sources.h`.
  - With no vertices nothing is given and nothing is missing: every source is `Default`, and a renderer has
    nothing to warn about.
- A renderer warns for a `tangent` that is `Default` on a mesh with triangles, with `tangentFallback` as the
  reason, and reports `tangentConflicts` above 0.

### Partial updates
- Tangents are computed again, for every vertex, when the update changed any position, any index, the
  normals used, or the UV attribute. The whole attribute is then marked changed, as computed normals are.
  - A fill that wrote outside the runs it was asked for changes nothing by that: what `changes` listed
    decides. Draft 2 had it count as a change of everything; the feature review's finding 8 undid that, since
    it made a block that always writes whole arrays pay for MikkTSpace on every edit.
- A change of another attribute alone leaves them, and `tangentConflicts` with them.
- A block that wants cheap edits writes its own.

### Cost
- It runs only for a renderer that asks for a `tangent` the block doesn't write.
- About 300 bytes for each triangle while it runs, eight times the mesh, and much longer than the fill. G4
  measures a regular mesh and one with fans at the limit.

### Tests
The test links `mikktspace` too, with its header as a system include.
- **Values:** a plane with `uv` of x and y gives 1, 0, 0, 1 everywhere, to a millionth; with `u` of -x,
  -1, 0, 0, -1. Every computed tangent of every mesh below is unit length and at a right angle to its normal.
- **Against MikkTSpace called directly** for the same corners: the plane, a UV sphere whose seam and poles
  are split, and a pair of quads mirrored in `u` with the seam's vertices given twice. No conflicts in any.
- **Conflicts:** the mirrored pair with the seam shared: two, and the first side's tangents on the seam; with
  the other side first in the indices, the other side's. A vertex with three disagreeing corners: one. A
  sphere with each pole as one vertex: valid tangents, whatever MikkTSpace makes of the triangles around a
  pole (the count isn't pinned: it puts them in one group, and gives them one answer of no length).
- **Triangles that don't count:** a first triangle with one UV for its corners, sharing a vertex with a good
  one: that vertex has the good triangle's tangent and sign, and no conflict. A triangle with two corners at
  one position, alone: `NoUvArea`. A vertex in no triangle, beside a good mesh: a perpendicular, w of 1. A
  normal along dP/du: a perpendicular.
- **Fallbacks:** no triangles and all UVs equal (`NoUvArea`); the UV attribute not wanted, and not written
  (`NoUv`); a fan of 1025 at one position (`TooDense`), and of 1024 (computed). Each leaves the update ok,
  the attribute 1, 0, 0, 1, and the source `Default`. `TooLarge` and `OutOfMemory` are not tested: the first
  needs a mesh of gigabytes, the second a failing allocator.
- **Sources:** `Given`, `Computed` and `Default` for a tangent; `Given` and `Computed` for a normal; every one
  `Default` with no vertices.
- **Which inputs:** `tangent:lightmap` reads `uv:lightmap` and not `uv`. `tangent` asked for before `uv` and
  `normal`. Normals the block wrote at length 2. With `normal` not wanted, a block without normals gives the
  same tangents as with it.
- **A block that writes its own:** left as written.
- **Changes:** a moved vertex, a change of the UV attribute alone, of a block's own normals alone, and of
  the indices alone each compute again and mark the whole attribute. A change of `color` alone doesn't, and
  the conflict count stays. A block that writes everything for a `color` request doesn't compute again (the feature
  review's finding 8; draft 2 had it compute). A failed
  update leaves no conflicts.

### Pressure test record
One test, 2026-12-03, of draft 1 of this section, by a fresh agent given the plan, the code and MikkTSpace's
two files, and not the author's reasoning. It read and ran nothing.

**Survived**
- MikkTSpace keeps no state between calls.
- The sign on the plane, both ways round.
- It builds as C on the three compilers, by reading; and it does need to be built without coredcc's flags.
- Its result depends only on positions, normals, UVs and indices, so "compute again when one changed" holds.
- Where the computation goes in `finish` and `finishChanged`, the choice of normals and of the UV attribute,
  and that the changed lists can carry it.

**Broke, and what changed**
- **"Unit length, at a right angle to the normal" was false for corners MikkTSpace doesn't reach,** which get
  1, 0, 0 with a sign of -1 and can be a vertex's first corner. → Only good triangles' corners are used, and
  the rest get a perpendicular.
- **"Only a mirror seam, and triangles that touch at a point"** left out poles, edges with three triangles and
  two-sided surfaces. → The list above; the count catches them all.
- **"It returns false when it can't allocate"** was true for some allocations only; others fall to quadratic
  code, one of which is broken in this copy. It also returns false for no triangles, and may when every
  triangle is degenerate. → The patch; no call without a good triangle; a fallback instead of a failed
  update.
- **The 2^29 limit** can't be reached, since `begin` refuses that many indices first; the real limit is the
  32-bit sizes on WASM. → `TooLarge`.
- **"Several arrays of the mesh's size"** is about 300 bytes a triangle, and four paths are worse than
  linear: the triangles around one vertex (twice), degenerate triangles, and corners at one position. →
  `TooDense`, leaving out degenerate triangles, and the cost stated.
- **A failed tangent failed the whole update,** so a large mesh on WASM would vanish for want of tangents. →
  Fallbacks leave the mesh.
- **`GeometrySource`** is taken. → `AttributeSource`.
- **"With `normal` not wanted: the same tangents"** holds only for a block without normals of its own. →
  Said so, and tested so.
- **A block that writes everything for a small request:** undefined. → It counts as a change of everything.

**Still unverified**
- That the patched file builds without warnings at default levels on the three compilers.
- The depth at which MikkTSpace's recursion would overflow, so how much room 1024 leaves.
- Real timings: the costs are estimates from loop counts.
- What forgedcc's `RenderMesh::validate` expects of tangents.
- This revision itself.
- **G4** (2026-12-03), the timings (`tests/bench/bench_geometry.cc`, and a timing test in
  `tests/wasm/geometry.test.ts`); the numbers are in `docs/render-geometry.md`, "What it costs".
  - **Claim 8 held:** asking 10,000 unchanged native blocks takes a quarter of a millisecond, 25 ns each.
  - **The limit of 1024 corners at a position didn't bound MikkTSpace's time.** A million triangles in fans
    of 1024 took 24 seconds, about 20 ns for each pair of corners at a position. §13's `TooDense` was written
    for the recursion's depth and for one fan's cost, and not for a mesh that is all fans.
    → A second limit: the squares of the corners at each position, added up, may be 64 times the number of
    corners, with everything under 2^24 let through. The worst mesh still computed (fans of 128) takes 4
    seconds for a million triangles, three times a grid; fans of 1024 are refused in 60 ms.
  - **Computed tangents take 1.4 seconds for a million triangles,** a hundred times the fill, and again on
    each edit. The document says who should write their own.
  - **A script object's poll is a call into the script:** 1 microsecond with the N-API addon, forty times a
    native block. Fine for thousands of objects, and the document says what a host with more would do.
  - **A fill of a million triangles from a script takes 24 ms with the addon,** against 14 ms natively. The
    WASM cost of a large fill is still unmeasured: the test fills 20,000 triangles there, to keep CI short.
  - **The numbers are from a machine that was building other things.** They are for orders of magnitude.
- **The feature review** (2026-12-03, `docs/reports/feature-report-render-geometry-2026-12-03.md`): eleven
  findings, nine fixed and two left with their reasons.
  - The three that broke a promise of the document: a block that starts empty lost its attributes on its
    first growth; changed runs could reach past the end after a shrink; a box given with a partial fill
    wasn't checked against the positions it didn't write.
  - §4's "more than 2^32 - 1 vertices or indices" is now 2^26 vertices and 3 * 2^26 indices, which `begin`
    refuses past, and it tries the allocation first.
