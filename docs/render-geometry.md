# Render geometry

How a block gives a renderer its triangles, and how a renderer takes them. The plan, with the reasons, is
[A3](plans/2026-12-03-a3-render-geometry.md). What is described here is built; the plan says what comes next
(changed ranges, scripts, computed tangents).

- `RenderGeometry` is a capability, like `Spatial`: an interface that any block type may implement
  (`scene/render_geometry.h`).
- `GeometryBuffers` is what a renderer keeps for one block (`scene/geometry_buffers.h`).
- The renderer owns the arrays. The block writes into them through a `GeometrySink`.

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
- **Any other name is the block's own** (`weights`), with the count the renderer states.
- `parseGeometryName` takes a name apart.
- **A role with no set** is answered by a block that has one unnamed set, and not by a block whose sets all
  have names.
- **A block's vertices don't depend on what is asked for.** A block with several sets splits its vertices
  wherever any of them has a seam.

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
- **The version** is what lets a renderer ask every frame. A counter that only grows works, and so does a
  number made from the content (the test app's box uses the bits of its size). A number that can come back
  for other content doesn't: an undo depth, say.
- **`fill` calls `begin` once,** then writes runs, in any order and any number of calls.
  - `positionsOut`, `indicesOut` and `attributeOut` give a span into the renderer's arrays, for converting
    in place.
  - An attribute the block doesn't have, it leaves alone.
- **Neither slot may change anything,** and both are called on the thread that owns the Library.
- **An implementation name is one C++ type.** A block type that already implements `Spatial` with a struct
  adds `version` and `fill` to that struct (as `testapp/boxes.cc` does); a second struct under the same name
  is refused.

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
- **What `update` leaves true:**
  - whole triangles, and every index below the vertex count;
  - every value finite;
  - a `normal` of unit length: one that isn't is scaled, and one of no length becomes 0, 0, 1;
  - bounds around every position: the block's own, widened to `float` and checked, or computed.
- **An attribute the block doesn't have** is filled, and `attributeGiven(i)` is false:
  - `normal` is computed from the triangles, weighted by area;
  - `uv` is 0, 0; `color` 1, 1, 1, 1; `tangent` 1, 0, 0, 1;
  - a name of the block's own gets the fill the renderer stated.
- **`changed()` and `changedAll()`** say what to upload. They add up over updates until `clearChanged()`. One
  uploader reads them; two need two buffers.
- **A failed update empties the buffers.** `valid()` is false and `error()` says why. The block isn't asked to
  fill again until its version changes. The renderer draws nothing for it and reports the error.
- **`update` refuses while a sticky error is pending,** and touches nothing: take the error first.
- **`validate()`** checks everything above again. It reads every value, so it is for tests and debug builds.

## Limits
- Triangles only: no lines or points.
- One material for a block's triangles: no slots.
- `float` attributes only.
- Every version change is a fill of everything, until the block can say what changed (the plan's stage G2).
- Scripts can't implement it yet (stage G3).
