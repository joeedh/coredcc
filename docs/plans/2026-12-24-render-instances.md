# Instances in render geometry

- **Status:** draft 2, 2026-12-24, after one pressure test (section 10). Approved by the owner on 2026-12-24, with
  both points of section 9 as recommended. **Both stages are built** (2026-12-24, sections 11 and 12).
- This plan lets a block ask coredcc to "draw these 4 meshes at these 100,000 places". Today it can only give one mesh.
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
  Hash128 instanceKey(int32_t place) const;
};
```

- **Why its own interface:** a block may have both. Its own triangles (walls, wires) come from `RenderGeometry`, and its
  instances from here, each with its own version. A reader that doesn't know instances still draws the triangles.
- **`instancesVersion`:** the same rule as `RenderGeometry::version`. Equal numbers mean an equal list.
- **`readInstances`:** writes the whole list. The caller gives an empty one.
- **`fillPrototype`:** the mesh of one prototype of the list as it is now, through the sink that blocks use already. So
  normals, UV sets, tangents and face numbers work as they do for a block.
- **`instanceKey`:** the key of the instance at a place of the list as it is now. Picking needs it (section 4).
- **One list for each block.** A block with several tables, such as poles, arms and insulators, joins them under one origin.
  Their keys must differ, which UberTopo's reader checks already.
- The instance capability follows the same rules as the other capabilities: a call changes nothing, the caller makes calls on the thread that owns the
  Library, and no caller keeps the interface pointer. The block keeps its prototypes and gives a mesh again whenever it is asked,
  for example when a material needs another UV set.
- **`InstanceOwner instanceOwner(lib, object)`** finds the block, as `geometryOwner` does: the object's data, or else the
  object. The two are found independently.
  - Picking asks the data block's `Spatial` first. So instances on an object whose data block has a `Spatial` of its own
    are drawn but can't be picked. Instances belong on the data block.
- **Active UV sets:** `core.attribute.setActive` refuses a block without `RenderGeometry`. It has to accept one with
  `RenderInstances` too.

### The list

```cpp
struct InstancePrototype {
  Hash128 key;                  /* base/sip_hash.h */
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
  Vector<Hash128> keys;
  Vector<int32_t> material;     /* empty, or one for each */
};
```

- Each instance transform consists of three rows of four numbers. The point (x, y, z) of the prototype goes to
  `origin + (m0 x + m1 y + m2 z + m3, m4 x + ..., m8 x + ...)` in the block's space. The object's `dataWorld()` comes after
  that.
  - The origin is in doubles, so a block far from its own origin loses nothing. An instance 1 km from the list's origin
    is placed to about 0.06 mm. Blocks should put the origin near the middle.
  - Any matrix with finite numbers is allowed: size, uneven size and shear included. Normals then need the usual normal
    matrix. A block may give a matrix that flattens its prototype, and coredcc does not have to make the flattened prototype visible.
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
  - One key may be in the table twice, for example with two materials.
- An instance's key identifies the instance for as long as the block reports the instance as the same instance. Its place in the list may change
  with every version.
- **`materials`** are names, such as `timber`. An instance's number overrides its prototype's; -1 means none given, and
  the object's own material is used. What a name refers to is the host's matter. A mesh has one material, as every mesh
  in coredcc has now (section 6).

## 3. Reading it

- **`InstanceBuffers`** holds a block's list and keeps it up to date, as `GeometryBuffers` does with a mesh:
  - `update(ctx, block)` asks for the version, and reads the list only if that is another one.
  - It refuses a list, with a message that names the place, if: the arrays have different lengths; a number points
    outside its table; a transform isn't finite; a key is 0; two instances have the same key; there are more than
    4,194,304 (2^22) instances. After an error it is empty, and it asks again when the version changes.
  - `find(key)` gives an instance's place in the list that it holds, or -1.
  - It doesn't say what changed between two lists. forgedcc's renderer compares what it is about to write with what the
    GPU has, for each object's slot, and finds the slot by an id. With an id for each key, a row that is inserted at the
    front uploads one record, although every later place changes.
- **`GeometryBuffers::update(ctx, instances, prototype)`** is a second entry, for the mesh of a prototype in an
  `InstanceBuffers`.
  - If the buffers already hold that table and key with the same attribute names, nothing is asked. After `retarget` they
    fill again, as they do for a block.
  - A fill that failed isn't tried again for the same key and names. The error is given again.
  - If the block's list has another version by now, it is refused: update the list first.
  - Everything after the fill (computed normals, tangents, checks) is the code that blocks use.
- **What a host does:** update the list, keep one mesh for each combination of table, key and attribute names that is in
  use, draw each mesh at its places, and drop those that no list uses any more.
  - The names are those after `resolveGeometryName`, which depends on the block. Two blocks may share a prototype and
    have different active UV sets. Then `uv` is `uv:a` in one and `uv:b` in the other, and they need two meshes.

## 4. Picking

- **A hit gives the instance's key.** `PickHit` gets a field `instanceKey`, which `pickScene` fills by asking the block
  right after the pick. Scripts get it as 32 hexadecimal digits.
  - `PickHit::instance` is the place in the block's list as it is now. The host may still hold the list that it drew,
    where that place can be another instance. The key is right in both. UberTopo asked for the place in the list that was
    drawn, but a block doesn't know which that was.
  - `element` is the prototype's own number for the face or edge. A hit on the block's own triangles has `instance` -1
    and the key 0.
- **One hit for each object, as today.** Of several instances behind each other, the first is found. Section 6 says how
  the others can be.
- **A block doesn't transform shapes.** `PickQuery::placed(matrix, maxViewDistance)` gives the query for a prototype at
  a place, and `PickSink::add(other, place)` takes over what a sink for such a query found.
  - `PickQuery` already works for any matrix, and it already turns the normals of a mirrored object outward. A placed
    query is the same thing with the matrix `world * matrix`.
  - The block looks in the prototype's own search structure, which all instances share.
- **`InstanceIndex`** finds the instances that matter: a `Bvh` over their boxes, made from a list. A block builds it at
  the first pick, and again at the first pick of another version.
  - `pick(query, sink, shapes)` calls the block's function `shapes(prototype, placedQuery, placedSink)` for instances near
    the pixel, **the nearest first, and stops** when no other can win. `pickScene` does the same with objects, and its rule
    moves to where both can use it. Without this, a click along a row of 100,000 instances visited 642 of them, and
    with it 33.
  - `inRegion(region)` gives the places whose prototype's box may be in a region. The box is tested as the instance has
    turned it. That finds slightly more than testing triangles would, and a block that wants to be exact goes on from there.
- **`instanceBounds(list)`** is for the block's `Spatial::localBounds`, which has to contain the instances. It needs no
  index, because the scene asks for bounds after every change, also when nobody ever picks.
- **Box selection:** `ElementDomain` gets `Instance = 3`. `pickRegion` with it gives places, through the slot
  `elementsInRegion` that is there now, and `RegionHit` gets their keys. No face has to be looked at.
  - Only region picks use the new domain. To click on an instance, a caller asks for faces and reads `instance`.
  - For the other domains a block gives only its own elements, never those of prototypes, since a number alone wouldn't
    say which instance.
- **What a selection stores: the key, never the place.** `InstanceBuffers::find` gives the place to highlight.
  coredcc keeps no selection of instances in this plan; the generator's block or its host does.

## 5. Costs to reach

For 100,000 instances of 4 prototypes, RelWithDebInfo, on an idle machine, measured by `tests/bench`. The third column is
from the pressure test's own program, on a machine that was fully loaded. The last one is from eight runs of
`node tools/bench.mjs geometry -- --only instances` on 2026-12-24. The machine wasn't idle during all of them.

| What | Target | Pressure test | Built |
|---|---|---|---|
| Nothing changed | 50 ns | | 36 to 72 ns, 58 ns in the middle |
| Reading and checking a new list, the first | 15 ms | 10 to 11 ms | 9 to 12 ms in five runs, 19 to 30 ms in three |
| Reading and checking a new list, the memory being there | 15 ms | | 3.8 to 7.8 ms |
| Building `InstanceIndex`, at the first pick after a change | 60 ms, in parallel | 64 ms | 49 to 54 ms |
| Instances visited by a click along a row of a grid | 50 | 33 | 7 of 19 near the pixel, from 5 above the grid; 674 of 1,137 from 1.5 above |
| The time of that click, without the prototypes' own search | 1 ms | | 0.01 ms; 0.8 to 1.0 ms when 1,100 instances are visited |
| Memory for an instance in `InstanceBuffers` | 110 bytes: 72 for the list and about 33 to find keys | calculated | 101 bytes, with no material for each instance (4 more) |

- **"Nothing changed" misses its target a little.** It is a lookup of the block's interface and one call, the same as for
  a block's mesh, which took 69 to 82 ns in the same bench (`--only poll --blocks 1`).
- **The two rows about a click** are from `node tools/bench.mjs geometry -- --only picks`, with boxes of 0.6 in a grid with a
  step of 1, and a radius of 10 pixels. Three runs for the index and the time of whole clicks, one for the time
  without the search.
- **A very flat view misses the target for visits.** From 1.5 above the grid the ray first hits a box about 240 steps away,
  and 674 instances in front of it are within 10 pixels of the ray. Each of them might have hidden that box, so the
  nearest first can't leave them out. The whole click takes 2.1 to 2.8 ms there, with the 12 triangles of each box.

## 6. Left out, and how it fits later

| What | Why not now | How it is added |
|---|---|---|
| **Several materials in one mesh** (a timber pole with a steel cap) | No mesh in coredcc can have them, a block's own neither. It should be solved once, for both | A plan of its own: a material number for each face as a mesh attribute, whose names come from the block. Until then a block gives such a part as two prototypes |
| **Attributes for each instance** (color variation, age) | No material can read one yet, in forgedcc or in coredcc | An optional slot `instanceAttribute(name, components, out)` |
| **Which keys came, went or moved** | forgedcc's renderer finds that out for itself (section 3) | `InstanceBuffers` keeps the last list and compares by key. No block changes |
| **Several instances of one block as hits** (selecting what is behind) | One hit for each object is the rule of all picks | An option `everyInstance`, beside `everyDomain` |
| **Assemblies as parts** (UberTopo PD-018) | Not built in UberTopo either | The block writes the inner instances out, each with a key made from the path. Or a prototype gets a list of its own, through an optional slot |
| **Snapping to a vertex of an instance** | `NearHit` has no instance | `NearHit::instance` and `NearQuery::placed`, as for picks |
| **Object types written in a script** | No script has asked | The facades that render geometry has (`bind/geometry_facades.h`) |
| **Moving an instance by hand** | It means an override in the generator's graph | UberTopo and the host, by key |

## 7. Stages

1. **The list and the meshes.** `scene/render_instances.h/.cc`, the second entry of `GeometryBuffers`, a data block
   `testapp.BoxRow` (its own triangles, and instances of two boxes, some mirrored), `docs/render-geometry.md`, the new
   header in `tests/compile_embed.cc`, the benchmark.
   - Tests: each refusal above; a version that doesn't change reads nothing (counted); a mesh shared by two blocks is
     filled once; two blocks that share a key and have different active UV sets; a changed key fills again; a failed
     prototype is asked once; a prototype asked for again with another UV set; an outdated list is refused; one type
     with both interfaces; `setActive` on a block with instances only.
2. **Picking.** `PickQuery::placed`, `PickSink::add`, `InstanceIndex`, `instanceBounds`,
   `ElementDomain::Instance`, the keys in `PickHit`, `RegionHit` and the script facades, `docs/`.
   - Tests against an object of its own at each place, with random matrices (mirrored, uneven, sheared) in mirrored and
     plain objects: the same first hit, normals included, and with `everyDomain` the same first hit of each domain. Box
     selection against every triangle: nothing is missing. Thin shapes and occlusion between instances. A list that
     changed after it was drawn: the key is that of the instance that was hit.

Each stage is a pull request, or both are one if the first isn't merged when the second is done.

## 8. What the other repositories do

- **UberTopo** (`forgedcc-procedural`): the generator's Transient block implements `RenderInstances` and the picking slots
  from `read_assembly`'s rows. The hash of a prototype's *content* is the key, as its `prototypes.md` says, so
  prototypes that differ only in connectors share a mesh. It checks that nothing outside the hash changes the mesh, such
  as a tessellation setting; if something does, it goes into the key. Nobody has checked this yet.
  - It also has to say which face of a prototype a face number means. `faceRef` does that only for a complex block.
- **forgedcc** (Track C) needs a plan of its own:
  - The extractor skips a block without `RenderGeometry`. It has to ask for instances too, and find meshes by table, key
    and names instead of by block.
  - Materials are assigned to blocks there. What a material name refers to has to be decided.
  - A pixel has to give object, instance and face. Every object has a record, an id and a shadow entry of its own, so
    large numbers need work, as its session said on 2026-12-20.
  - The cut view's open rooms come from the complex block, so prototypes don't have them.
- **Unreal:** the list fits an instanced mesh component. Nobody has tried it.

## 9. For the owner

1. **Several materials in one mesh** aren't in this plan. K1, a single building with brick and glass, needs them before
   it needs instances. I recommend a plan of their own next.
2. **Attributes for each instance** wait until a material can read them. UberTopo asked for them now. I recommend waiting,
   since adding them later changes no block that has instances by then.

## 10. Pressure test

One, on draft 1 (2026-12-24), by an agent that had the plan and the code but not the reasoning. It read the code, and measured
with a program of its own.

**Held:** slots are matched by name, so the two interfaces need different ones; a pick query works for any matrix and turns
mirrored normals outward (read, not run); the precision; the determinant is enough for mirroring; the time to read a list.

**Broken, and what changed:**

| What draft 1 said | What is wrong with it | Now |
|---|---|---|
| A hit gives a place, and the host looks the key up | After an insertion the host's older list has another instance there | The hit has the key |
| Every instance near the pixel is asked | 642 instances and 276 ms for one click along a row; 33 and 5.3 ms with the nearest first, most of it in the prototype's search | The nearest first, and it stops |
| The same hits as separate objects | A block gives one hit | One hit, said openly; the test compares the first |
| One mesh for each key | Two blocks can have different active UV sets | One for each key and set of names |
| Any block with instances can have UV sets | `setActive` refuses one without `RenderGeometry` | It accepts both |
| A prototype's key can't be there twice | Two prototypes can differ in connectors or material only | It can |
| Bounds come from the index | The scene would build it after every change | A function without the index |
| `changedPlaces()` for the renderer | forgedcc compares each slot itself, by id | Left out, with the second copy of the list |
| Nothing about a prototype whose fill fails | A key never changes, so nothing says when to try again | Not again for the same key and names |
| An index in 30 ms | 64 ms in parallel under load | 60 ms, and only at a pick |

**Not settled:** whether anything outside UberTopo's content hash changes a mesh; whether `InstanceList` can be bound as a slot's
argument (it can: section 11); Unreal and WebAssembly; undo with a real Transient block, since none exists yet.

## 11. Stage 1, as built

How to use it is in [render-instances.md](../render-instances.md).

- **`InstanceList` can be bound as a slot's argument.** It has a descriptor without members, as `GeometrySink` has.
  So a script couldn't read it, which fits section 6.
- **`Hash128` has a descriptor now,** since `instanceKey` returns one by value.
- **Two headers instead of one:** `scene/render_instances.h` is what a block needs, and `scene/instance_buffers.h` what a
  renderer needs. `RenderGeometry` and `GeometryBuffers` are divided in the same way.
- **A document of its own,** `docs/render-instances.md`, because `docs/render-geometry.md` is near the limit for its size.
- In addition to the cases in section 3, coredcc also refuses an origin that isn't finite and a prototype whose bounds aren't finite. An empty
  box is allowed.
- **`GeometryBuffers::update` for a prototype also refuses,** with nothing touched, instances that have no list, a number
  outside the list, and a `Context` of another Library than the instances were read from.
- **Added:** `instanceMaterial(list, place)`, the rule for materials in one place, and
  `InstanceBuffers::changed()` and `clearChanged()`, as `GeometryBuffers` has. `changed()` only says that a list was read
  or dropped.
- **`testapp.BoxRow`** is registered in the test app's host. Nothing in the app makes one yet.
- **Tests:** `tests/scene/test_scene_instances.cc` has all that section 7 lists.
- **For stage 2:**
  - `InstanceBuffers::find`, `instanceMatrix` and the slot `instanceKey` are there. `instanceKey` gives the key 0 for a place
    outside the list.
  - `BoxRow`'s `Spatial` has bounds that contain its instances, and no domains yet.

## 12. Stage 2, as built

How to use it is in [render-instances.md](../render-instances.md), "Picking".

- **The rule for stopping** is `detail::PickSoFar` in `scene/pick_order.h`, with the sorting that belongs to it.
  `pickScene` and `InstanceIndex::pick` both use it. For objects it is what it was.
- **A block may stop with any `maxHits`,** because one object has one hit. Only `everyDomain` with `maxHits` other than 1
  makes it ask everything near the pixel.
- Stopping the search early could lose a hit. In the failing case, a block has a thin hit in front and, farther back, a surface that is only
  near the cursor. In the block alone the thin hit comes first, so `pickScene`'s rule, taken as it was, would stop looking for
  such surfaces. But another object can hide the thin hit, and then the surface is the block's hit.
  - So a thin hit ends that search only if one hit is wanted in all, or if `occlusion` is off.
  - `testHiddenByOthers` has this case, with the other object in front, behind and absent.
- **Beyond section 4:**
  - `PickQuery::placed` also takes `nearSurfaces`, the second limit that a query has.
  - `RegionQuery::placed`, `PickQuery::options` and `PickQuery::leastViewDistance`, which the index needs.
  - Of hits that are equal in all that ranks them, the block's own is kept, or that of the first instance in the list.
    Otherwise the result would depend on the order in which the instances are asked.
- **A key that can't be read:** if `instanceKey` throws, the object has no hits and hides nothing, as when `pick` throws.
- **The key comes from the block whose `Spatial` answered.** That can be the object itself, when its data block has
  no `Spatial`.
- **Not for scripts:** `placed` and `add` aren't bound, since scripts can't give instances. Scripts read
  `PickedObject.instanceKey`.
- **`testapp.BoxRow`** can be picked now: the faces of its plank and of its boxes, and boxes in a region.
- **Tests:** `tests/scene/test_scene_instance_pick.cc`. It compares with an object of its own at each place, as section 7
  says, also with flat matrices, far from the world's origin, and with other objects around the instances.
- **Picking without instances** costs what it did, by `node tools/bench.mjs scene` (100,000 objects). The machine wasn't
  idle, so `--against` never found the quiet that it waits for, and single runs are compared.

  | Best time of a pick | Before, one run | After, four runs |
  |---|---|---|
  | Radius 10, 36 objects near | 0.10 ms | 0.10 to 0.15 ms |
  | Radius 200, 7,078 objects near | 58 ms | 31 to 60 ms |
