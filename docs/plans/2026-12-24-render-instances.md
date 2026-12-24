# Instances in render geometry

- **Status:** draft 1, 2026-12-24. Not pressure-tested, not approved, nothing built.
- **What it is for:** a block can say "draw these 4 meshes at these 100,000 places". Today it can only give one mesh.
- **Decided before this plan** (strategy, decision 15): instances are part of coredcc's render-geometry capability, as a
  list of transforms over a prototype's mesh. forgedcc's renderer and Unreal read the same list.
- **Who needs it first:** UberTopo's generator G2 (poles, arms and insulators along a road). What its placement record
  asks for is in UberTopo's `docs/plans/2026-12-24-placement-record/host.md`.
- Code was read at coredcc `6905e03`.

## 1. What is there

- `RenderGeometry` (`scene/render_geometry.h`) describes one mesh of one block: `version`, `fill`, and optionally
  `changes`.
- `GeometryBuffers::update` takes a block's handle, so a mesh that isn't a block's own can't be read.
- `PickSink::instance` and `PickHit::instance` exist, as a number of 32 bits. Nothing sets them. The shapes have to be in
  the object's space, so a block would have to transform every shape of every instance itself.
- Region picks (`pickRegion`) give element numbers and no instances.
- A block type answers all its interfaces with one C++ struct, and slots are matched by name. Two interfaces that one
  type may implement can't both have a slot named `version`.

## 2. The capability

A second interface beside `RenderGeometry`, in a new header `scene/render_instances.h`:

```cpp
struct RenderInstances : IfaceRef {
  double instancesVersion() const;
  Status readInstances(InstanceList &out) const;
  Status fillPrototype(int32_t prototype, GeometrySink &sink) const;
};
```

- **Why its own interface:** a block may have both. Its own triangles (walls, wires) come from `RenderGeometry`, and its
  instances from here, each with its own version. A reader that doesn't know instances still draws the triangles.
- **`instancesVersion`:** the same rule as `RenderGeometry::version`. Equal numbers mean an equal list.
- **`readInstances`:** writes the whole list. The caller gives an empty one.
- **`fillPrototype`:** the mesh of one prototype of the list as it is now, through the sink that blocks use already. So
  normals, UV sets, tangents and face numbers work as they do for a block.
- **The rules of the other capabilities hold:** nothing is changed by a call, calls come on the thread that owns the
  Library, and nobody keeps the interface. The block keeps its prototypes and gives a mesh again whenever it is asked,
  for example when a material needs another UV set.
- **`InstanceOwner instanceOwner(lib, object)`** finds the block, as `geometryOwner` does: the object's data, or else the
  object. The two are found independently.

### The list

```cpp
struct RenderKey { uint64_t lo = 0, hi = 0; };

struct InstancePrototype {
  RenderKey key;
  Box3d bounds;
  int32_t material = -1;
};

struct InstanceList {
  double3 origin;
  Vector<InstancePrototype> prototypes;
  Vector<string> materials;
  /* One entry for each instance: */
  Vector<float> transforms;     /* 12 numbers */
  Vector<uint32_t> prototype;
  Vector<RenderKey> keys;
  Vector<int32_t> material;     /* empty, or one for each */
};
```

- **A transform** is three rows of four numbers. The point (x, y, z) of the prototype goes to
  `origin + (m0 x + m1 y + m2 z + m3, m4 x + ..., m8 x + ...)` in the block's space. The object's `dataWorld()` comes after
  that.
  - The origin is in doubles, so a block far from its own origin loses nothing. An instance 1 km from the list's origin
    is placed to about 0.06 mm. Blocks should put the origin near the middle.
  - Any matrix with finite numbers is allowed: size, uneven size and shear included. Normals then need the usual normal
    matrix. A matrix that flattens its prototype is allowed, and nothing has to be seen of it.
- **A mirrored instance** has a negative determinant. There is no flag beside it. The determinant of the object's matrix
  counts too: a mirrored instance in a mirrored object isn't mirrored. The documentation says that a negative one
  reverses the winding, and `instanceMatrix(list, place)` gives the matrix in doubles.
- **A prototype's key stands for its mesh.** Within one block type, equal keys mean that `fillPrototype` gives equal
  meshes, whatever attributes are asked for, in every block and at any time.
  - So a mesh with a key never changes. A prototype that changes gets another key, and needs neither a version nor
    `changes`. UberTopo asked for both; the key does their work.
  - Two tiles with the same pole give the same key, and a host keeps one mesh.
  - A host tells meshes apart by the block type's table and the key together. Two types can't get in each other's way.
  - Two keys for equal meshes are allowed. They only cost memory.
- **An instance's key** names it for as long as the block says that it is the same one. Its place in the list may change
  with every version.
- **`materials`** are names, such as `timber`. An instance's number overrides its prototype's; -1 means none given, and
  the object's own material is used. What a name refers to is the host's matter. A mesh has one material, as every mesh
  in coredcc has now (section 6).

## 3. Reading it

- **`InstanceBuffers`** holds a block's list and keeps it up to date, as `GeometryBuffers` does with a mesh:
  - `update(ctx, block)` asks for the version, and reads the list only if that is another one.
  - It refuses a list, with a message that names the place, if: the arrays have different lengths; a number points
    outside its table; a transform isn't finite; a key is 0; two instances or two prototypes have the same key; there
    are more than 4,194,304 (2^22) instances. After an error it is empty, and it asks again when the version changes.
  - `find(key)` gives an instance's place, or -1.
  - `changedPlaces()` gives the runs of places that differ from what was there before `clearChanged()`. It compares the
    two lists itself, so blocks have no `changes` slot to write. If the prototypes or materials differ, everything
    counts as changed.
- **`GeometryBuffers::update(ctx, instances, prototype)`** is a second entry, for the mesh of a prototype in an
  `InstanceBuffers`.
  - If the buffers already hold that table and key, nothing is asked.
  - If the block's list has another version by now, it is refused: update the list first.
  - Everything after the fill (computed normals, tangents, checks) is the code that blocks use.
- **What a host does:** update the list, update one `GeometryBuffers` for each key that is in use, draw each mesh at its
  places, and drop meshes whose key no list uses any more.

## 4. Picking

- **`PickHit::instance` is the place in the list** of the block as it is now, and `element` is the prototype's own number
  for the face or edge. A hit on the block's own triangles has `instance` -1.
- **A block doesn't transform shapes.** `PickQuery::placed(matrix, place)` gives the query for a prototype at a place, and
  `PickSink::add(other)` takes over what a sink for such a query found.
  - `PickQuery` already works for any matrix, and it already turns the normals of a mirrored object outward. A placed
    query is the same thing with the matrix `world * matrix`.
  - The block looks in the prototype's own search structure, which all instances share.
- **`InstanceIndex`** finds the instances that matter: a `Bvh` over their boxes, made from a list. A block builds it when
  it is first asked and again for another version.
  - `pick(query, sink, shapes)` calls the block's function `shapes(prototype, placedQuery, placedSink)` for each instance
    whose box is near the pixel.
  - `inRegion(region)` gives the places whose box may be in a region.
  - `bounds()` is for the block's `Spatial::localBounds`, which has to contain the instances.
- **Box selection:** `ElementDomain` gets `Instance = 3`. `pickRegion` with it gives places, through the slot
  `elementsInRegion` that is there now. No face is looked at.
  - Only region picks use the new domain. To click on an instance, a caller asks for faces and reads `instance`.
  - For the other domains a block gives only its own elements, never those of prototypes, since a number alone wouldn't
    say which instance.
- **What a selection stores: the key, never the place.** After an edit, the place can be another instance's.
  `InstanceBuffers` turns one into the other. coredcc keeps no selection of instances in this plan; the generator's block
  or its host does.

## 5. Costs to reach

For 100,000 instances of 4 prototypes, RelWithDebInfo, measured by `tests/bench`:

| What | Target |
|---|---|
| Nothing changed | 50 ns |
| Reading, checking and comparing a new list | 15 ms |
| Building `InstanceIndex` | 30 ms |
| A click, with the index built | 1 ms |
| Memory of a list | 72 bytes an instance; twice that in `InstanceBuffers`, which keeps the last one to compare |

## 6. Left out, and how it fits later

| What | Why not now | How it is added |
|---|---|---|
| **Several materials in one mesh** (a timber pole with a steel cap) | No mesh in coredcc can have them, a block's own neither. It should be solved once, for both | A plan of its own: a material number for each face as a mesh attribute, whose names come from the block. Until then a block gives such a part as two prototypes |
| **Attributes for each instance** (color variation, age) | No material can read one yet, in forgedcc or in coredcc | An optional slot `instanceAttribute(name, components, out)` |
| **Which keys came, went or moved** | A renderer uploads by place, and nobody reads it | `InstanceBuffers` has both lists and can say it. No block changes |
| **Assemblies as parts** (UberTopo PD-018) | Not built in UberTopo either | The block writes the inner instances out, each with a key made from the path. Or a prototype gets a list of its own, through an optional slot |
| **Snapping to a vertex of an instance** | `NearHit` has no instance | `NearHit::instance` and `NearQuery::placed`, as for picks |
| **Object types written in a script** | No script has asked | The facades that render geometry has (`bind/geometry_facades.h`) |
| **Moving an instance by hand** | It means an override in the generator's graph | UberTopo and the host, by key |

## 7. Stages

1. **The list and the meshes.** `scene/render_instances.h/.cc`, the second entry of `GeometryBuffers`, a data block
   `testapp.BoxRow` (its own triangles, and instances of two boxes, some mirrored), `docs/render-geometry.md`, the new
   header in `tests/compile_embed.cc`, the benchmark.
   - Tests: each refusal above; a version that doesn't change reads nothing (counted); a mesh shared by two blocks is
     filled once; a changed key fills again; places changed after an insertion, a move and a removal; a prototype asked
     for again with another UV set; an outdated list is refused; one type with both interfaces.
2. **Picking.** `PickQuery::placed`, `PickSink::add`, `InstanceIndex`, `ElementDomain::Instance`, `docs/`.
   - Tests against brute force, with random matrices (mirrored, uneven, sheared) in mirrored and plain objects: the same
     hits as an object of its own at each place would give, normals included; box selection against every corner of
     every instance; thin shapes and occlusion between instances.

Each stage is a pull request, or both are one if the first isn't merged when the second is done.

## 8. What the other repositories do

- **UberTopo** (`forgedcc-procedural`): the generator's Transient block implements `RenderInstances` and the picking slots
  from `read_assembly`'s rows. Its prototypes' hash is the key. It checks that nothing outside the hash changes the mesh,
  such as a tessellation setting; if something does, it goes into the key.
- **forgedcc** (Track C): the extractor makes one mesh for each key and one draw for each instance. The renderer stores
  object, instance and face for a pixel, and decides what a material name refers to. Large numbers need work there, as its
  session said on 2026-12-20: every object has a record, an id and a shadow entry of its own.
- **Unreal:** the list fits an instanced mesh component. Nobody has tried it.

## 9. For the owner

1. **Several materials in one mesh** aren't in this plan. K1, a single building with brick and glass, needs them before
   it needs instances. I recommend a plan of their own next.
2. **Attributes for each instance** wait until a material can read them. UberTopo asked for them now.

## 10. Pressure test

Not done yet.
