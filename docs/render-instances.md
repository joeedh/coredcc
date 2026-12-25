# Instances

How a block says "draw these few meshes at these many places", and how a renderer reads it. It adds to
[render geometry](render-geometry.md), where one block gives one mesh. The plan, with the reasons and the pressure test,
is [here](plans/2026-12-24-render-instances.md). Picking an instance is its second stage and isn't built.

- `RenderInstances` is a capability that any block type may implement (`scene/render_instances.h`).
- `InstanceBuffers` is what a renderer keeps of one block's list (`scene/instance_buffers.h`).
- The meshes are kept in `GeometryBuffers`, one for each prototype that is in use.

## What a block gives
- **Prototypes:** the meshes. Each has a key, a box in its own space, and optionally a material.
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
  - A mesh with a key never changes. A prototype that changes gets another key.
  - A hash of all that the mesh is made from is such a key (`base/sip_hash.h`).
  - Two keys for equal meshes are allowed, and cost memory. One key may be in the list twice, for example with two
    materials.
- **An instance's key names the instance** for as long as the block says that it is the same one. Its place in the list may
  change with every version. A selection should store the key.
- A key is 128 bits. 0 isn't a key.

### Materials
- An instance's number overrides its prototype's, and -1 leaves the prototype's. `instanceMaterial(list, place)` applies
  this rule. If it gives -1, the object's own material is used.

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
- **`instanceKey`** is for picking. It has to agree with the list.
- **A block may implement `RenderGeometry` too,** for triangles of its own. The two have separate versions. Both are
  implemented by one C++ struct, as all capabilities of a type are.
- **Instances belong on the data block.** An object may carry them itself, but if its data block has a `Spatial`, picking
  asks only that.
- `Spatial::localBounds` has to contain the instances.
- The example is `testapp/box_row.cc`: a plank of its own, and boxes on it, half of them mirrored.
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
- **`GeometryBuffers::update(ctx, instances, prototype)`** fills the mesh of one prototype.
  - If the buffers hold that table and key already, under the same names, it returns at once and asks no block. So the
    first block that uses a mesh fills it for all.
  - After `retarget` it fills again.
  - A fill that failed isn't tried again for the same key and names, also when the list has another version.
  - If the block's list has another version by now, it is refused and the buffers stay as they are: update the list
    first. The number could mean another prototype.
  - Everything after the fill is the same as for a block: checks, computed normals, tangents, what changed.
- **Active UV sets:** `core.attribute.setActive` takes a block that has instances and no triangles of its own.

## What it costs
Measured on 2026-12-24 with `node tools/bench.mjs geometry -- --only instances` (clang, RelWithDebInfo, one thread), for
100,000 instances of 4 prototypes, in eight runs. The machine wasn't idle during all of them, so there is a range.

| What | Time |
|---|---|
| The first list, read and checked | 9 to 30 ms |
| Another list, read and checked | 4 to 8 ms |
| The list not changed | 36 to 72 ns |
| A prototype that the buffers hold already | 5 to 11 ns |

- An instance takes 101 bytes: 68 in the list, and 33 to find its key. A material for each instance adds 4.

## Limits
- One material for each prototype's mesh. A mesh with two materials is given as two prototypes.
- No attributes for each instance, such as a color.
- No instances from scripts.
- A hit doesn't say yet which instance it was (stage 2 of the plan).
