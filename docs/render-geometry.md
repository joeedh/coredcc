# Render geometry

How a block gives a renderer its triangles, and how a renderer takes them. The plan, with the reasons, is
A3. All of it is built, and reviewed
([report](reports/feature-report-render-geometry-2026-12-03.md)).

- `RenderGeometry` is a capability, like `Spatial`: an interface that any block type may implement
  (`scene/render_geometry.h`).
- `GeometryBuffers` is what a renderer keeps for one block (`scene/geometry_buffers.h`).
- The renderer owns the arrays. The block writes into them through a `GeometrySink`.
- A mesh may have several materials: [mesh-materials.md](mesh-materials.md).
- A block that draws a few meshes at many places gives instances: [render-instances.md](render-instances.md).

## What a block gives
- **Vertices:** positions, three `float` each, in the block's own space. The block decides what a vertex is: a
  faceted solid gives each face its own, a smooth mesh shares them.
- **Indices:** `uint32`, three for each triangle, counter-clockwise seen from the front.
- **Attributes:** arrays of one to four `float` for each vertex, which the renderer asks for by name.
- **Optionally:** a box around its positions, and two counts for the renderer to report: parts left out
  (`setSkipped`), and parts given as stand-ins (`setApproximated`).

### Attribute names
- **A role, or a role and a set:** `normal`, `uv`, `uv:lightmap`, `tangent:lightmap`, `color:paint`.
  - The roles are coredcc's, each with its count: `normal` 3, `uv` 2, `color` 4 (linear RGBA), `tangent` 4
    (the sign last).
  - The set's name is the user's. `tangent:<set>` is the tangent basis of `uv:<set>`.
- **`face`, the face a vertex belongs to** (2026-12-17): a role with one `float` and no sets (`face:x` is a
  name of the block's own). A renderer asks for it to draw lines between faces, or to say which face a pixel
  shows.
  - **Values:** a whole number from 0 to 16,777,215 (`kGeometryMaxFace`), or −1 for "no face". Anything else
    is refused, as a value that isn't finite is. A block that doesn't give it gets −1 for every vertex.
  - **A triangle's three vertices carry the same number.** So a block gives it only where its faces don't
    share vertices, as a faceted solid's don't. A block whose faces share vertices doesn't give it, and isn't
    to split its vertices for it. `GeometryBuffers` doesn't check this rule.
  - **Which face a number is, the block says,** by an API of its own. A number holds for the version the fill
    gave, and coredcc has no way from a number to a datapath.
  - It has no active set, and `core.attribute.setActive` doesn't take it.
- **Any other name is the block's own** (`weights`), with the count the renderer states.
- `parseGeometryName` takes a name apart.
- **A role with no set** is answered by a block that has one unnamed set, and not by a block whose sets all
  have names. Which named set a bare role means for a block is its active set ("Active attributes", below).
- **A block produces the same vertices whichever attributes the renderer asks for.** A block with several UV
  sets splits its vertices wherever any of the sets has a seam.

## Implementing it
```cpp
struct MyMesh {
  /** A whole number from 1 to 2^53. Equal versions mean equal content. */
  double version() const;
  Status fill(GeometrySink &sink) const
  {
    CDCC_TRY(sink.begin(vertexCount, indexCount));
    CDCC_TRY(sink.writePositions(0, positions));   /* a span of floats */
    CDCC_TRY(sink.writeIndices(0, indices));
    for (int a = 0; a < sink.attributeCount(); a++) {
      if (sink.attributeName(a) == "uv") {
        CDCC_TRY(sink.writeAttribute(a, 0, uvs));
      }
    }
    return Status();
  }
};
registerImpl<RenderGeometry, MyMesh>(rt, "acme.Mesh");
```
- A renderer can afford to ask a block every frame because the block reports **a version**. A counter that only
  grows works, and so does a number made from the content (the test app's box uses the bits of its size). A
  number that can come back for other content doesn't: an undo depth, say.
- **`fill` calls `begin` once,** then writes runs, in any order and any number of calls.
  - `begin` refuses more than 2^26 vertices or 3 * 2^26 indices (`kGeometryMaxVertices`,
    `kGeometryMaxIndices`), and sizes there is no memory for.
  - What is checked is how much was written, not which elements: a block that writes one run twice and
    leaves another out gets zeros there, or what an earlier fill left.
  - `positionsOut`, `indicesOut` and `attributeOut` give a span into the renderer's arrays, for converting
    in place.
  - An attribute the block doesn't have, it leaves alone.
- **No slot may change anything,** and all are called on the thread that owns the Library.
- **An implementation name is one C++ type.** A block type that already implements `Spatial` with a struct
  adds `version` and `fill` to that struct (as `testapp/boxes.cc` does); a second struct under the same name
  is refused.

### Saying what changed
Without this, every other version is a fill of everything. A block that can do better adds a third slot:
```cpp
  void changes(double since, GeometryChangeSink &sink) const
  {
    if (since != lastVersionIKnow) { sink.all(); return; }
    sink.vertices(first, count).ignore();          /* positions and every attribute */
    sink.attribute("uv", first, count).ignore();   /* one attribute */
    sink.indices(first, count).ignore();
  }
```
- **`since`** is a version the block gave earlier. Nothing orders two versions, so a block that can't say what
  happened between `since` and now says `all()`.
- **Runs are in the numbering the block has now.** When a size changed, `resize(vertexCount, indexCount)`
  comes first; what is past the old sizes counts as changed without being listed.
- **When a face changes size,** all the data after that face moves. List every triangle from that face to the
  end, or call `all()`.
- If `changes` **lists nothing**, the renderer takes it that the version changed but the geometry did not, and
  the renderer uploads nothing.
- **An attribute that appears or goes** needs `all()`.
- **`fill` is then asked for those runs:** `sink.wantsAll()` is false, and `positionRuns()`,
  `attributeRuns(a)` and `indexRuns()` say what to write. `begin` gives the sizes `changes` gave.
  - A block may write more than was asked, up to everything. It costs a copy and no upload: what `changes`
    listed is what gets marked, and what computed normals and tangents are made again for.
  - A box given with a partial fill has to hold every position, also those not written this time.
  - A block whose `changes` leaves something out gets a stale picture.

## From a script
A script's object type (`defineObjectType`, `bind/ts/object.ts`) gives geometry with `renderGeometry`:
```ts
defineObjectType(ctx, {
  id: 'host.mesh', transformType: 'core.transform.trs', read, writeChannels,
  renderGeometry: {
    version: (key) => meshes.get(key).version,
    fill(key, sink) {
      const m = meshes.get(key)
      sink.begin(m.positions.length / 3, m.indices.length)
      sink.writePositions(0, m.positions)      // a Float32Array
      sink.writeIndices(0, m.indices)          // a Uint32Array
      sink.writeAttribute('uv', 0, m.uvs)      // skipped if the renderer didn't ask for uv
    },
    changes(key, since, sink) { sink.vertices(first, count) },   // optional
  },
})
```
- **The same slots,** told which object by its key. `version` and `fill` come together; `changes` is
  optional, and without it every other version is a fill of everything. `materialNames` is optional too
  ([mesh-materials.md](mesh-materials.md), "From a script").
- **The script keeps the geometry** in its own state, as a script object type keeps its channels. Inside the
  slots every coredcc call that takes the context is Busy, reads too.
- **Positions and attributes are `Float32Array`s, indices and material numbers `Uint32Array`s.** Anything else is a
  `TypeError`.
  - With the N-API addon the array is read where it is, with no copy before the one into the buffers.
  - With the WASM module the values are copied in one at a time, which is slow for a large mesh.
- **`sink` is valid during the call only.** Kept and used later, it throws.
- **`writeAttribute` by name skips an attribute no renderer asked for,** and returns whether it was written:
  a script writes what it has, and each renderer takes what it wanted.
- **What is wanted:** `sink.attributeNames`, `sink.wantsAll`, and when not everything is, `sink.positionRuns`,
  `sink.attributeRuns(name)` and `sink.indexRuns`.
- **A script's failure is the update's failure:** a throw in any of the slots, a write that coredcc refuses
  (even when the script catches the error), a version that isn't a whole number from 1 to 2^53. The update
  returns the script's message, and no sticky error is left.
- The table shows what `update` returns when a script fails, and when coredcc asks the script again:

  | What fails | What `update` returns | When the script is asked again |
  |---|---|---|
  | `fill` throws | The script's message. A `ScriptError`'s code is kept; any other throw is Internal | When `version` gives another value or fails, after `retarget`, or when the buffers are given another block |
  | A write that coredcc refuses, even if the script catches it | That write's error | The same |
  | `changes` or `materialNames` throws | Internal, with the script's message | The same |
  | Too little stack left to call the script | OutOfRange | The same |
  | `version` throws, or gives a value that isn't a whole number from 1 to 2^53 | The error | On the next update: `version` is asked every time |

  - Each block has its own buffers, so its own Status: one block's failure doesn't stop the others. After a
    failure the buffers are empty, and `changed()` says so once.
  - While the version stays the same after a failed fill, `update` returns the same stored error. A host warns
    once for each block and version, not once a frame.
  - A `localBounds` throw is the scene evaluator's: the object gets an empty box and is asked again next time,
    and `evaluateScene` returns the error. A host that draws on after it names those objects.
- **A host that asks the version itself** uses `geometryVersion(rt, geometry)` (`scene/render_geometry.h`), not
  `geometry.version()`: a script's throw leaves a sticky error, which it takes and returns. It is
  FailedPrecondition while a sticky error is already pending, and leaves that one alone, as `update` does.
- **A host's own render, or command, started from inside a slot** is refused by `script::hostGate`
  ([script-hosts.md](script-hosts.md), "A host's own facades").
- **A host without the TS layer** registers the `ObjectModel` slots `geometryVersion`, `geometryFill`,
  `geometryChanges` and `geometryMaterialNames` (`bind/foreign_object.h`), and writes with the facades of
  `bind/geometry_facades.h`.
- **Only object types.** A script can't yet implement a data block type, so two script objects can't share one
  mesh through coredcc.
  - A script data block type (`defineDataType`) was designed on 2026-12-22 and not built. forgedcc draws script geometry
    from its own repo, and coredcc keeps `hostGate` and `geometryVersion`. If it is revisited:
    - its storage must be `Transient`: a save fails on `Unspecified` storage as soon as a script makes one block, and
      forgedcc saves through coredcc;
    - a reentry flag on `GeometryBuffers` was rejected, since a host that makes new buffers per read never trips
      it. Only a gate guarantees that no reentry happens, and the gate must check the whole call stack, as
      `hostGate` does;
    - a host keys its buffers by owner block to fill once per version for objects that share one block. coredcc doesn't key them for the host.

## Using it
```cpp
GeometryBuffers buffers;                       /* one for each block that carries geometry */
buffers.init(attributes);                      /* names and counts, once */
const GeometryOwner owner = geometryOwner(lib, object);
Status s = buffers.update(ctx, owner.block);   /* each frame */
if (buffers.changed()) { /* upload */ buffers.clearChanged(); }
```
- **`geometryOwner`** names the block that carries an object's geometry: its data block if that has the
  capability, else the object itself. Either way the geometry is placed with `ObjectEval::dataWorld()`.
  Objects that share a data block share one `GeometryBuffers`.
- **`update`** asks the block for its version, and only when that changed for its triangles. An unchanged
  block costs one lookup and one call.
- **One `GeometryBuffers` is for one block of one Library.** Given another block, a block of another Library,
  or a block whose implementation changed, it fills everything again. Buffers of a document that was closed
  are dropped with it.
- **An update from no vertices or no triangles, or to none, is a fill of everything,** whatever `changes` could
  say: what a block gives can't be told from an empty fill.
- **What `update` leaves true:**
  - whole triangles, and every index below the vertex count;
  - every value finite;
  - a `normal` of unit length: `update` scales a normal that has another length, and replaces a normal of zero
    length with 0, 0, 1;
  - bounds around every position: the block's own, widened to `float` and checked, or computed.
- **An attribute the block doesn't have** is filled, and `attributeSource(i)` says how: `Given` (the block
  wrote it), `Computed` or `Default`. `attributeGiven(i)` is true for `Given`.
  - `normal`, and any `normal:<set>` the block lacks, is computed from the triangles, weighted by area;
  - `tangent` is computed from the normals and its UV attribute ("Computed tangents", below);
  - `uv` is 0, 0; `color` 1, 1, 1, 1;
  - a name of the block's own gets the fill the renderer stated.
  - With no vertices nothing is given and nothing is missing: every source is `Default`.
- **What to upload:**
  - `changed()`: anything at all.
  - `changedAll()`: everything, as after a first fill or a failed one. The lists are then to be ignored.
  - `changedPositions()`, `changedAttribute(i)` and `changedIndices()`: runs, sorted and apart, and never
    past the sizes now. A tail that grew is in them.
  - `resized()` says a size changed. An uploader that has to make its own buffer anew for another size
    uploads all of it: the lists say what changed, not what a new buffer lacks.
  - They add up over updates until `clearChanged()`. One uploader reads them; two need two buffers.
- Whenever a position or an index changes, coredcc computes the **computed normals** again for every vertex and
  marks the whole attribute as changed. A block that wants cheap edits gives its own.
- **A failed update empties the buffers.** `valid()` is false and `error()` says why. The block isn't asked to
  fill again until its version changes. The renderer draws nothing for it and reports the error.
  - It marks a change only when there was something to drop: a block whose version is wrong on every frame
    doesn't.
- While a sticky error is pending, **`update` returns a failure** and changes nothing, so take the error before
  you call `update`.
- **`validate()`** checks everything above again. It reads every value, so it is for tests and debug builds.

## Computed tangents
A renderer that reads a normal map asks for `tangent`, or `tangent:<set>`. When the block doesn't write it,
coredcc computes it with MikkTSpace (`extern/mikktspace`), the method most bakers use.

- **Ask for what it is made from:** the tangent's UV attribute (`uv` for `tangent`, `uv:<set>` for
  `tangent:<set>`), which the block has to write, and a `normal`. The order of the names doesn't matter.
  - The normals used are those of the first attribute of the role `normal` that is asked for, `normal` or
    `normal:<set>`.
  - Without one asked for, normals computed from the triangles are used, whatever the block has.
- **The value:** x, y, z of unit length at a right angle to the vertex's normal, and w of 1 or -1.
  - The bitangent is `w * cross(normal, tangent)`.
  - The tangent points the way `u` grows across a triangle and the bitangent the way `v` grows, in the UV
    values as the block gives them. A renderer that flips `v` for its textures flips the bitangent with it.
  - The sign comes from a triangle's winding in UV against its winding in space, not from the normal.
- **The tangents match MikkTSpace exactly only at vertices whose corners all get the same tangent.** MikkTSpace
  computes a tangent for each corner of each triangle, but coredcc stores one tangent per vertex. coredcc uses
  the tangent of the vertex's first corner in index order.
  - `tangentConflicts(i)` counts the vertices where a later corner wanted another tangent (another sign, or
    more than two degrees away). They are wrong for one of the sides.
  - It happens on a mirror seam whose vertices are shared, at a pole or an apex given as one vertex, where
    triangles touch at a point only, and all over a surface given twice with one set of vertices.
  - A block that needs those exact gives such vertices twice, or writes its own tangents. Only the block can
    split a vertex.
- coredcc ignores two kinds of triangle when it computes tangents: a triangle with two corners at one position,
  and a triangle whose three UVs enclose no area. A vertex that only such triangles use gets some vector at a
  right angle to its normal, and a w of 1.
  - **A block marks a face as having no usable UVs by writing one UV value for all its vertices** (0, 0, say).
    A NaN isn't a mark: it fails the update.
- **When nothing is computed** the attribute is 1, 0, 0, 1, its source is `Default`, the update still succeeds,
  and `tangentFallback(i)` says why:

  | `TangentFallback` | When |
  |---|---|
  | `NoUv` | The UV attribute isn't asked for, or the block doesn't write it |
  | `NoUvArea` | No triangle counts: no triangles, or UVs that are all one value |
  | `TooDense` | More than 1024 corners at one position, or a mesh crowded with large fans (below) |
  | `TooLarge` | More than 2^24 triangles (`kTangentMaxTriangles`), or three times as many vertices |
  | `OutOfMemory` | MikkTSpace couldn't allocate. coredcc's own arrays for it are not covered: as everywhere in coredcc, a failed allocation of those ends the process, with litestl's "allocation error" line on stderr |

  - A renderer warns for a `Default` tangent on a mesh that has triangles, and reports conflicts above 0.
  - `TooDense` is there because MikkTSpace recurses once for each triangle around a vertex, and compares
    them pair by pair. So there are two limits, both counted by position before it is called:
    - 1024 corners at one position (`kTangentMaxCornersAtPosition`), for the recursion;
    - the squares of those counts, added up, at most 64 times the number of corners
      (`kTangentMaxMeanCorners`), for the time. A sum under 2^24 always passes, so one large fan in a small
      mesh is computed. An ordinary mesh has about 6 corners at a position.
    - They bound the time and the depth for meshes that weren't made to defeat them. MikkTSpace's sort and
      its comparison of the triangles around a vertex have worse cases that only a mesh built for it reaches.
- **Changes:** tangents are computed again for every vertex when an update changed a position, an index, the
  normals used or the UV attribute, and the whole attribute is marked. A change of another attribute alone
  leaves them. A block that wants cheap edits writes its own.
- **Cost:** about 300 bytes for each triangle while it runs, and a hundred times the fill ("What it costs").
  It runs only for a renderer that asks for a tangent the block doesn't write.
- **A block's own tangents are taken as written:** finite, and otherwise unchecked.

## Active attributes
A material may ask for `uv` without naming a set. If every UV set of a block has a name, the block needs a
setting that says which named set a plain `uv` means. It is said per block, kept with the block, and so saved,
undone and seen by agents (`scene/active_attributes.h`).

- **Three names for each block that carries geometry:** `uvSet`, `colorSet` and `normalSet`. Tangents have
  none of their own: `tangent:<set>` belongs to `uv:<set>`, so the active tangents are the active UV set's.
- **By path:** `<data block>.activeAttributes.uvSet`, for example
  `scene.activeObject.data.activeAttributes.uvSet`. It always resolves, and reads empty for none.
  - It is the names' one address. The attachment type has no data struct, so the data block's
    `attachments` doesn't list it, and `attachments["coredcc.ActiveAttributes"]` is NotFound
    (the attachments plan, §3).
  - Every struct that derives from `coredcc.ObjectData` has the member. The name `activeAttributes` is
    reserved: a data type's own struct must not have a member called that. Nothing checks this yet, and such
    a member would hide coredcc's.
  - It is there, and says it can be written, also on data that carries no geometry (a camera's): a write
    then fails and says why.
  - Objects don't have it. An object type that carries its own geometry uses the command.
- **By command:** `core.attribute.setActive(block=…, role=UV|COLOR|NORMAL, set="…")`. An empty `set` clears,
  an omitted `role` is `UV`, and nothing is remembered between runs.
  - `block` has to carry geometry or instances. For an object with a data block that is the data block:
    `geometryOwner` names it.
  - It doesn't ask whether the block has such a set. A name the block doesn't have shows as a missing
    attribute (`attributeSource` says `Default`, or `Computed` for a normal).
- **Writing a name:**
  - With undo (`setValueUndo`, a script's `set`): it runs the command, so it is one undo step with a redo,
    also on a block type that undoes its own members itself. Writes of one gesture to one block are one
    step.
  - Undo and redo put back the names the step changed, and leave the block's other names as they are.
  - Without undo (`setValue`, a script's `write`, a write during a drag): refused. A name that appeared or
    went outside the history would break the undo of earlier steps on that block.
- **In C++:** `activeAttribute(lib, block, role)` reads; `setActiveAttribute(lib, block, role, set)` writes
  with no undo.
  - The second is for a host that saves its own blocks (a script's objects): it reads the three names when
    it saves and puts them back when it makes or restores the block, before the history holds a step of
    that block.
  - UberTopo's complex is not such a block since UberTopo `b54d580` (2026-12-03): coredcc saves it, and its
    names with it.
  - A set's name can't hold a NUL. Any other text is kept as given, a colon too.
  - The view `activeAttribute` returns is for copying at once.
- **Where they are kept:** in an attachment of coredcc's, `coredcc.ActiveAttributes`, which a block has
  exactly while one of its names is set. coredcc saves it with a block it saves, copies it with a
  duplicate, and brings it with an append. `core.block.attach` can't make one.
  - `core.block.detach` of it clears the three names, and can be undone. Listeners are then told of
    `attachments` and not of the three members; watchers read again either way.
  - One in a file that can't be read (from a newer coredcc, or damaged, or with no names at all) is kept as
    it is and written back. The block's names then read empty and can't be set.
  - **A block type that isn't saved** (Transient) gets a record in the file once it has names, since the
    attachment is saved. It loads as a placeholder that holds the names. A host that makes such blocks anew
    under new ids at each load leaves that placeholder in every later save: such a host saves the names
    itself, and clears them before a save.
- **A command that renames or deletes a set** runs `core.attribute.setActive` too, as a sub-command, so that
  one undo covers both. It may do so even if it has no `redo`.
- **How a renderer uses the active names.** The renderer never asks a block which set is the default. Before the
  renderer asks the block for data, it turns a bare role (such as `uv`) into a named set.
  ```cpp
  std::string name;
  for (size_t i = 0; i < asked.size(); i++) {           /* the names the materials asked for */
    resolveGeometryName(lib, owner.block, asked[i], name);
    Status s = buffers.retarget(int(i), name);           /* nothing, when it has that name */
    if (!s.ok()) { /* two asked names became one: make new buffers (below) */ }
  }
  Status s = buffers.update(ctx, owner.block);
  ```
  - `resolveGeometryName` gives `uv:lightmap` for `uv` when `lightmap` is active, `tangent:lightmap` for
    `tangent`, and the name itself when it has a set, isn't a role's, or the block has no active set.
  - `GeometryBuffers::retarget(i, name)` gives an attribute another name of the same role. The next update
    then fills everything, whatever the block's version: a block's version doesn't change with its active
    set, so this comparison each frame is what notices.
  - Two names a material asks for can resolve to one (`uv` and `uv:lightmap`). `init` and `retarget` refuse
    a name twice, so the renderer keeps a map from each asked name to one attribute. When the number of
    distinct names changes, it makes new buffers.
  - A bare `tangent` goes with a bare `uv`: a material that reads `uv:detail` asks for `tangent:detail`.
- **From a script:**
  - For a data block nothing new is needed: `get(ctx, path + '.activeAttributes.uvSet')` reads, `set` writes
    with undo, and `write` is refused. `invoke(ctx, 'core.attribute.setActive(…)')` reaches any block that
    carries geometry.
  - A script's own object has no such path. `activeAttribute(ctx, block, role)` reads its names, and the
    command sets them.
  - `setActiveAttribute(ctx, block, role, set)` writes with no undo, for a script host that saves its own
    objects: it puts the names back when it makes or restores an object. It is refused for a block of a
    type that coredcc saves, whose names are saved with it.
- The plan, with its two pressure tests, is A3b; the review of
  what was built is [here](reports/feature-report-active-attributes-2026-12-04.md).

## What it costs
Measured on 2026-12-03 with `node tools/bench.mjs geometry` (clang, RelWithDebInfo, one thread, on a machine
that was also building), and for scripts with the timing test at the end of `tests/wasm/geometry.test.ts`.
The mesh is a grid of a million triangles with shared vertices.

| What | Time |
|---|---|
| A fill: positions and indices | 9 ms |
| A fill with `uv` and the block's normals | 14 ms |
| A fill with `uv`, normals computed | 17 ms |
| A fill with `uv`, normals and tangents computed | 1.4 s |
| The same in fans of 128, the most crowded mesh tangents are computed for | 4.2 s |
| The same in fans of 1024: tangents refused (`TooDense`) | 60 ms |
| One vertex moved, the block's normals | 0.4 ms |
| One vertex moved, normals computed | 4 ms |
| One vertex moved, normals and tangents computed | 1.5 s |
| A frame over 10,000 blocks, none changed | 0.25 ms (25 ns a block) |
| A fill from a script, N-API | 24 ms |
| A frame over 1,000 unchanged script objects, N-API | 1 ms (1 us an object: one call into the script) |

- **Asking every block every frame is cheap,** natively: 10,000 unchanged blocks cost a quarter of a
  millisecond.
- **A script object costs a call into the script each frame,** about forty times a native block. A script host
  with tens of thousands of objects would ask only those it knows changed.
- **Computed normals cost little on a fill and ten times a small edit,** since every normal is made again.
- **Computed tangents are for meshes that are edited rarely.** A second and a half for a million triangles, on
  the thread that owns the Library, on every change of a position, an index, a normal or a UV. A block that is
  edited interactively and needs tangents writes its own, for the vertices that changed.
- **From a script the fill is not the bottleneck** with the N-API addon: typed arrays are read where they are.
  With the WASM module each value is copied on its own; the timing test fills 20,000 triangles there.

## Attribute sources, hosts and rejected options
- **`attributeSource(i)`** says where an attribute came from: `Given` (the block wrote it), `Computed` (normals from
  the triangles, tangents from MikkTSpace) or `Default`. `attributeGiven` is true for `Given` only. With no vertices,
  every attribute is `Default` and nothing is missing.
- **Hosts.** forgedcc's extractor makes a new `GeometryBuffers` for each read of a block, so each of its reads is a fill
  of everything. It asks for the version first, and reads only a block whose version changed.
- **The contract set for UberTopo's implementation** (2026-12-03):
  - `version()` covers everything `fill` reads. It can go down after an undo, so it is compared only for equality.
  - `changes(since)` answers from what the block keeps for its last answered version: the cache generation, each
    face's first vertex and index, and the stamps of the columns behind each attribute. Any other `since` answers `all()`.
  - `uv:<layout>` reads column `uv.<layout>.coord`. A bare `uv` is resolved to a named set by the caller first. An
    unset corner (a NaN) is written as 0, 0.
  - `setSkipped` counts faces that don't triangulate; `setApproximated` counts stand-in curved faces.
- **Rejected:**
  - `registerAdaptor` for a host's complex: a second registration under an existing adaptor's name adds no slots
    (`base/iface/registry.h:215-246`).
  - The ChangeBus as the trigger: not every edit announces, so a renderer polls `version()` each frame.
  - Keeping the old arrays after a failed partial update: a partial fill writes in place, so they would be half old
    and half new. The buffers are emptied instead.
  - One window per array: a face's vertices are far apart, so scattered edits uploaded nearly everything. Requests are runs.
  - Averaging MikkTSpace's corners into one vertex: its header warns that this gives wrong results over a shared
    index list. Vertices can't be split here, so conflicts are counted (`tangentConflicts`).
  - Failing the whole update when tangents can't be computed: a large mesh would vanish on WASM. The fallback keeps the mesh.
- **Not built:** a script data block type implementing this capability (the architecture's `rt.implement` was never built).

## Limits
- Triangles only: no lines or points.
- One mesh for a block. To draw more meshes (or one mesh at many places), use [instances](render-instances.md).
- One material for a triangle, and several for a mesh ([mesh-materials.md](mesh-materials.md)).
- `float` attributes only.
- From a script, object types only (above).
- A renderer written in a script has no `GeometryBuffers`: they are C++'s.
