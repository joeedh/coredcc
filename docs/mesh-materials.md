# Several materials in one mesh

How a block says which of its triangles are brick and which are glass, and how a renderer draws them. It is a part of
the render-geometry capability ([render-geometry.md](render-geometry.md)). The plan, with the reasons, is
[here](plans/2026-12-24-mesh-materials.md).

It is built for meshes that C++ blocks give, for the prototypes of instances, and for scripts.

## In short
- **Each triangle has a material number.** The block writes them in `fill`, next to the indices.
- **The block names its numbers:** 0 is `brick`, 1 is `glass`. What a name refers to is the host's matter: coredcc has
  no materials.
- **The block keeps its own order of triangles.** `GeometryBuffers` sorts them by material when a renderer asks, and says
  where each material starts.
- **A block that writes no numbers has one material,** number 0, without a name. The object's own material is used.

## What a block gives
```cpp
  Status fill(GeometrySink &sink) const
  {
    CDCC_TRY(sink.begin(vertexCount, indexCount));
    /* ... positions, indices and attributes ... */
    return sink.writeMaterials(0, numbers);     /* one uint32_t for each triangle */
  }
  void materialNames(MaterialNames &out) const  /* optional */
  {
    out.add("brick").ignore();                  /* what number 0 is called */
    out.add("glass").ignore();
  }
```
The test app's box (`testapp/boxes.cc`) is a small example.

### The numbers
- **A number** is the place of its name in the list, or `kGeometryNoMaterial` for a triangle without a material.
- **If the block gives no names,** you may use any number below `kGeometryMaxMaterials` (65,536).
- **A fill of everything** writes a number for each triangle, or none at all. Writing an empty run counts as writing none.
- **`materialsOut`** gives a span into the renderer's array, for writing in place.
- **A fill of some runs** (`sink.wantsAll()` is false) writes the triangles in `sink.materialRuns()`, all of them.
  - If the last fill of everything had no numbers, that list is empty and writing numbers fails. A block whose numbers
    appear or go says `all()` in `changes`.

### What changed
- **A repainted face:** `sink.materials(firstTriangle, count)` in `changes`. Computed normals and tangents are then kept.
  Listing the triangles' indices has the same picture as a result, but makes all computed normals and tangents again.
- **A run of indices also covers the numbers** of every triangle that it touches. Added triangles count as listed.
- **For a mesh without numbers,** `materials()` asks for nothing.
- **To no triangles, or from none,** is a fill of everything, whatever `changes` lists.

### The names
- **They belong to the version,** as the triangles do. When only names change, the version changes and `changes` lists
  nothing.
- **A block that gives no names behaves like a block that has no slot for material names.** When a block does give
  names, every number needs a name, unless the number is `kGeometryNoMaterial`.
- **An empty name** says that no material is stated: the host uses the object's own.
- **Two material numbers may have the same name.** coredcc still keeps the two material numbers separate and
  puts their triangles in two separate groups.
- **More than `kGeometryMaxMaterials` names** fail the update, even if the block ignores what `add` returns.
- **A host that wants the names without a mesh** calls `geometryMaterialNames(rt, geometry, names)`. A failure of the
  block's slot is returned, and no sticky error is left.

### A prototype's mesh
- `RenderInstances::fillPrototype` may write numbers in the same way, and `GeometryBuffers` keeps and groups them.
- The mesh has no names. `InstancePrototype::materials` has the material of each number, as an index into the list's names,
  and `instanceMaterial(list, place, number)` gives the one to draw with ([render-instances.md](render-instances.md),
  "Materials").
- The prototype's key covers the numbers, and not the materials.

### From a script
```ts
renderGeometry: {
  version, changes,                              // changes may call sink.materials(firstTriangle, count)
  materialNames: (key) => ['brick', 'glass'],    // optional
  fill(key, sink) {
    /* ... begin, positions, indices ... */
    sink.writeMaterials(0, numbers)              // a Uint32Array, one for each triangle
  },
}
```
- **The rules are those above.** In a fill of some runs, `sink.materialRuns` lists the triangles to write.
  `kGeometryNoMaterial` is exported.
- **`materialNames`** returns an array of strings, and is asked for at each new version. A type without it goes on drawing.
- **A throw in it,** or something else than an array of strings, fails the update as a throw in `fill` does.
- **A host without the TS layer** registers the slot `geometryMaterialNames`, and uses the facades
  `materialNamesAdd` and `geometrySinkWriteMaterials` (`bind/geometry_facades.h`).
- Scripts can't give instances.

## What a renderer does
```cpp
Status s = buffers.update(ctx, owner.block);
if (buffers.changed()) {
  const GroupedIndices g = buffers.groupedIndices();
  if (g.changedAll) { /* upload all of g.indices */ } else { /* upload the runs in g.changed */ }
  /* ... positions and attributes, as without materials ... */
  buffers.clearChanged();
}
for (const MaterialGroup &group : buffers.groupedIndices().groups) {
  /* draw group.indexCount indices from group.firstIndex, with what
   * buffers.materialName(group.material) means */
}
```
- **`groupedIndices()`:**
  - One group for each number that has triangles, by number, with `kGeometryNoMaterial` last. Inside a group the
    triangles keep the block's order.
  - If the block's order is right already, `indices` is the block's own array and nothing is copied.
  - It sorts when a triangle or a number changed since the last call, and else costs nothing.
  - What it returns is valid until the next `update`, `retarget` or `clearChanged`.
- **What to upload:**
  - Upload what `changedAll` and `changed` say, and then call `clearChanged()`. Don't use `changedIndices()` for a
    buffer that holds sorted triangles.
  - `changedAll` is also set when the order went back from a sorted copy to the block's own.
  - A call of `groupedIndices()` counts as an upload at the next `clearChanged()`. If `clearChanged()` was called after a
    change and the groups weren't asked for, the next answer is `changedAll`.
- **A renderer without materials** goes on using `indices()` and `changedIndices()`. A repaint marks nothing there, though
  `changed()` is true.
- **Names:**
  - `materialNames()` has them in order, and `materialName(number)` is empty for a number without one.
  - `materialNamesChanged()` says that the list is another one. No triangle is marked for it.
- **`materials()` and `changedMaterials()`** have the numbers and their changed runs, in triangles and in the block's order.
- **`groupByMaterial`** (`scene/material_groups.h`) is the sort alone, for triangles that aren't in a `GeometryBuffers`.

### What fails an update
- Fewer numbers than were asked for.
- A number without a name when there are names, or one that isn't below `kGeometryMaxMaterials`. The message has the
  triangle, its number and how many names there are.
- A `materialNames` that throws.

As after any failed update, the buffers are then empty: no numbers, no names and no groups.

## What it costs
Measured on 2026-12-24 with `node tools/bench.mjs geometry -- --only materials` (clang, RelWithDebInfo, one thread), for a
grid of a million triangles with 8 materials.

| What | Time |
|---|---|
| Numbers in a fill, over the same fill without | 1.1 ms |
| `groupedIndices` after a change, materials in mixed order | 4.9 ms |
| The same, the order being right already | 0.5 ms |
| `groupedIndices`, nothing changed | 5 ns |
| One triangle repainted, computed normals and tangents kept, without the sort | 0.006 ms |

- **Memory:** 4 bytes for each triangle with numbers, and 12 more while a sorted copy is needed.
- **A repaint in mixed order** uploads all indices again: 12 MB for a million triangles. A block whose triangles are in the
  order of their materials avoids the copy.

## Limits
- **Each triangle has one material.** To blend several materials, as terrain does, use a single material that
  reads blend weights from attributes.
- **A pick result has no material.** It has the face, and the block knows that face's material.
- **The memory for a sorted copy isn't checked first.** As elsewhere in coredcc, a failed allocation ends the process.
