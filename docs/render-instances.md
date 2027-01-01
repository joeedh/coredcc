# Instances

How a block says "draw these few meshes at these many places", and how a renderer reads it. It adds to
[render geometry](render-geometry.md), where one block gives one mesh. The plan, with the reasons and the pressure test,
is [here](plans/2026-12-24-render-instances.md).

- `RenderInstances` is a capability that any block type may implement (`scene/render_instances.h`).
- `InstanceBuffers` is what a renderer keeps of one block's list (`scene/instance_buffers.h`).
- The meshes are kept in `GeometryBuffers`, one for each prototype that is in use.
- `InstanceIndex` finds the instances near a pixel or in a region, for the block's `Spatial` (`scene/instance_index.h`).

## What a block gives
- **Prototypes:** the meshes. Each has a key, a box in its own space, and optionally materials.
- **Instances:** for each one a transform, the number of its prototype, a key, and optionally a material.
- **Materials:** names, such as `timber`. What a name refers to is the host's matter.
- **An origin,** in doubles, which is added to every instance's position. Put it near the middle of the instances: the
  transforms are `float`, and an instance 1 km from the origin is placed to about 0.06 mm.

### Transforms
- Three rows of four numbers, m0 to m11. The prototype's point (x, y, z) goes to
  `origin + (m0 x + m1 y + m2 z + m3, m4 x + m5 y + m6 z + m7, m8 x + m9 y + m10 z + m11)` in the block's space.
  The object's `ObjectEval::dataWorld()` comes after that.
- `instanceMatrix(list, place)` gives this as a `mat4d`, with the origin.
- Any finite numbers are allowed, also uneven size, shear, and a matrix that flattens the mesh. Normals need the usual
  normal matrix.
- **Mirrored instances** have no flag. A negative determinant of the object's matrix and the instance's together
  reverses the winding of the triangles. So a mirrored instance in a mirrored object isn't mirrored.

### Keys
- **A prototype's key stands for its mesh.** Within one block type, equal keys mean equal meshes, whatever attributes are
  asked for, in every block and at any time.
  - The mesh is its triangles with their material numbers. Equal triangles with other numbers need another key.
  - The key doesn't stand for the prototype's materials. Two prototypes may have one key and different materials, and a
    renderer keeps one mesh for both.
  - A mesh with a key never changes. A prototype that changes gets another key.
  - A hash of all that the mesh is made from is such a key (`base/sip_hash.h`).
  - Two keys for equal meshes are allowed, and cost memory. One key may be in the list twice.
- **An instance's key identifies the instance** for as long as the block treats the instance as the same
  instance. Its place in the list may change with every version. A selection should store the key.
- A key is 128 bits. 0 isn't a key.

### Materials
- **A prototype's `materials`** has an entry for each material number that its mesh writes
  ([mesh-materials.md](mesh-materials.md)): an index into the list's `materials`, or -1 for none.
  - A mesh of one material writes no numbers, and its prototype has one entry.
  - A number past the end of the list has no material. That isn't an error.
- **An instance's own material** replaces all of its prototype's, also for triangles that have none there. -1 leaves the
  prototype's.
- **`instanceMaterial(list, place, number)`** applies these rules. If it gives -1, the object's own material is used.

## Implementing it
```cpp
struct MyRow {
  double instancesVersion() const;            /* as RenderGeometry::version */
  Status readInstances(InstanceList &out) const;
  Status fillPrototype(int32_t prototype, GeometrySink &sink) const;
  Hash128 instanceKey(int32_t place) const;   /* 0 for no such place */
};
registerImpl<RenderInstances, MyRow>(rt, "acme.Row");
```
- **`readInstances`** gets an empty list and writes all of it. Call `reserve_exact` on the arrays first: an array that
  grows by appending can hold up to twice the memory.
- **`fillPrototype`** writes one mesh through the sink that `RenderGeometry::fill` uses, and is always asked for
  everything. A renderer may ask again at any time, for example when a material needs another UV set.
- **`instanceKey`** is for picking: `pickScene` and `pickRegion` ask it for each instance that they found. It has to agree
  with the list.
- **A block may implement `RenderGeometry` too,** for triangles of its own. The two have separate versions. Both are
  implemented by one C++ struct, as all capabilities of a type are.
- **Instances belong on the data block.** An object may carry them itself, but if its data block has a `Spatial`, picking
  asks only that.
- `Spatial::localBounds` has to contain the instances. `instanceBounds(list)` gives their box. It needs no index, and the
  scene asks for bounds after every change, also when nobody picks.
- The example is `testapp/box_row.cc`: a plank of its own, and boxes on it, half of them mirrored. The tall boxes are of
  two materials.
- Scripts can't implement it.

## Using it
```cpp
InstanceBuffers instances;                                     /* one for each block */
const InstanceOwner owner = instanceOwner(lib, object);
Status s = instances.update(ctx, owner.block);                 /* each frame */
for (int32_t p = 0; p < int32_t(instances.list().prototypes.size()); p++) {
  GeometryBuffers &mesh = /* found by table, key and attribute names */;
  Status m = mesh.update(ctx, instances, p);
}
```
- **`instanceOwner`** finds the block as `geometryOwner` does, and independently of it. The two can be different blocks.
- **`InstanceBuffers::update`** asks for the version, and reads the list only when that changed.
  - It refuses a list with arrays of different lengths, a number outside its table, a number that isn't finite (in a
    transform, the origin or a prototype's bounds), a key that is 0, two instances with one key, or more than 4,194,304
    instances (`kInstancesMax`). The error names the place.
  - After an error it is empty. It gives the error again, and doesn't read the block, until the version changes.
  - `changed()` says that a list was read or dropped since `clearChanged()`. It doesn't say what differs between two
    lists.
  - `find(key)` gives an instance's place in the list, or -1.
- **Keep one mesh for each combination of block type, key and attribute names:** `instances.table()`, the prototype's
  `key`, and the names after `resolveGeometryName`. Drop those that no list uses any more.
  - The names belong to it because two blocks can share a prototype and have different active UV sets. Then `uv` means
    `uv:a` in one and `uv:b` in the other.
- **To draw an instance:** one draw for each group of the mesh's `groupedIndices()`, with the material
  `instanceMaterial(list, place, group.material)`. The mesh itself has no names, since they are the list's.
- **`GeometryBuffers::update(ctx, instances, prototype)`** fills the mesh of one prototype.
  - If the buffers hold that table and key already, under the same names, it returns at once and asks no block. So the
    first block that uses a mesh fills it for all.
  - After `retarget` it fills again.
  - A fill that failed isn't tried again for the same key and names, also when the list has another version.
  - If the block's list has another version by now, it is refused and the buffers stay as they are: update the list
    first. The number could mean another prototype.
  - Everything after the fill is the same as for a block: checks, computed normals, tangents, what changed.
- **Active UV sets:** `core.attribute.setActive` takes a block that has instances and no triangles of its own.

## Picking
### What a caller gets
- **A hit on an instance** (`PickHit` of `pickScene`) has:
  - `element`: the prototype's own number of the face, edge or point;
  - `instance`: the instance's place in the block's list as it is now;
  - `instanceKey`: its key. Scripts get it as 32 hexadecimal digits.
- **Store the key, never the place.** The renderer may still hold an older list, in which the place is another instance.
  `InstanceBuffers::find(key)` gives the place in the list that was drawn, to highlight it.
- A hit on the block's own shapes has the instance -1 and the key 0. So does a hit on a block without instances. A block
  that names an instance and has no `RenderInstances` gives the key 0.
- **One hit for each object,** or one for each domain with `everyDomain`. Of several instances behind each other, the
  first is found.
- **A region:** `pickRegion` with `ElementDomain::Instance` gives places in `RegionHit::elements` and their keys in
  `RegionHit::instanceKeys`. An instance is in the region if its prototype's box may be, turned as the instance is. So it
  finds slightly more than a test of every triangle would.
- To click on an instance, ask for faces and read `instanceKey`. `Instance` is a domain for regions only.

### What a block does
```cpp
void pick(const PickQuery &query, PickSink &sink) const
{
  pickOwnShapes(query, sink);              /* first: what they hide isn't looked at below */
  index().pick(query, sink, [&](int32_t prototype, const PickQuery &placed, PickSink &found) {
    pickPrototype(prototype, placed, found); /* as if the prototype were the whole block */
  });
}
Vector<int32_t> elementsInRegion(const RegionQuery &query, ElementDomain domain) const
{
  return domain == ElementDomain::Instance ? index().inRegion(query)
                                           : ownElements(query, domain);
}
```
- **`index()` builds an `InstanceIndex`** at the first pick, and again at the first pick after the list has changed. Move
  the list into `build`: it keeps the transforms, and drops the keys and materials.
- **`domains()`** has the bit of `Instance`, if `elementsInRegion` answers for it.
- **`InstanceIndex::pick`** calls the function for the instances near the pixel, the nearest first, and stops when no other
  can have the block's hit. With `everyDomain` it asks all that are near, unless `maxHits` is 1.
  - The function works in the prototype's own space, so all instances share one search structure. `placed` turns the
    normals of mirrored instances outward.
- **Without an index,** `PickQuery::placed(matrix)` gives the query for shapes at another place in the block, and
  `PickSink::add(found, place)` takes over what the sink for that query found.
- For the domains `Point`, `Edge` and `Face`, `elementsInRegion` gives only the block's own elements. A prototype's face
  number wouldn't say which instance is meant.
- If the slot `instanceKey` throws, the object has no hit, as if its `pick` had thrown.

## What it costs
Measured on 2026-12-24 with `node tools/bench.mjs geometry -- --only instances` (clang, RelWithDebInfo, one thread), for
100,000 instances of 4 prototypes, in eight runs. The machine wasn't idle during all of them, so there is a range.

| What | Time |
|---|---|
| The first list, read and checked | 9 to 30 ms |
| Another list, read and checked | 4 to 8 ms |
| The list not changed | 36 to 72 ns |
| A prototype that the buffers hold already | 5 to 11 ns |
| The index for picking, built | 49 to 54 ms |
| A click along a row of a grid, from 5 steps above it: 7 instances visited | 0.02 to 0.03 ms |
| The same from 1.5 steps above: 674 visited, all near the pixel and in front of the hit | 2.1 to 2.8 ms |

- The last three are from `--only picks`, in two or three runs: boxes with 12 triangles each, and a radius of 10 pixels. The
  index is built on several threads.
- An instance takes 101 bytes: 68 in the list, and 33 to find its key. A material for each instance adds 4.

## Limits
- An instance can't have another material for one of its mesh's numbers only: its own replaces all of them. Give a second
  prototype with the same key and other materials for that.
- No attributes for each instance, such as a color.
- No instances from scripts.
- A pick doesn't give several instances of one block that are behind each other.
- `nearestInScene` (snapping) doesn't know instances: `NearHit` has no place for one.
