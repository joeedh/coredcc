# Several materials in one mesh

- **Status:** draft 1, 2026-12-24. Not pressure-tested, not approved.
- **What it is for:** a mesh can say which of its triangles are brick, glass or roof. Today a mesh has one material.
- **Who needs it first:** UberTopo's first generator, a simple building (built 2026-12-24). Its bodies keep a material for
  each face, by name. It is one of the two things missing before such a building can be seen in forgedcc (strategy,
  §7 and milestone K1). The other is a block that holds such a body, which is UberTopo's.
- **Also for** the prototypes of instances ([the plan for them](2026-12-24-render-instances.md) left this out, section 6): a
  timber pole with a steel cap is two prototypes today.
- Code was read at coredcc `b32c52b`, UberTopo `9ebcf9f` and forgedcc's master of 2026-12-24.

## 1. What is there

- **`RenderGeometry`** (`scene/render_geometry.h`) has `version`, `fill`, and optionally `changes`. A fill writes positions,
  indices, and attributes with a value for each vertex. Nothing has a value for each triangle.
- **The attribute `face`** is the nearest thing: a face number for each vertex, the same at a triangle's three corners. So
  only a mesh whose faces share no vertices can give it.
- **`GeometryBuffers`** keeps the arrays, checks them and tracks what changed. `begin` and `resize` refuse index counts that
  aren't whole triangles. A run of `changes` may start or end inside a triangle.
- **Instances** (built 2026-12-24, no user outside the test app yet): `InstanceList::materials` has names,
  `InstancePrototype::material` is one index into them, and an instance can override it.
- **UberTopo:**
  - The complex block writes its triangles face by face. A face's triangles are together, and each face has its own vertices.
  - A generator's body has a number for each face and a list of names. An empty name means "not stated".
- **forgedcc:** an object is drawn with one material, from the object's `render.MaterialSlot`, else from its data block's.
  forgedcc's plan C3 (§3.4) already says that this becomes a list "with index ranges per slot from the render-geometry
  capability".

## 2. The design in short

- **Each triangle has a material number.** The block writes them in `fill`, next to the indices.
- **The block names its numbers:** 0 is `brick`, 1 is `glass`. What a name refers to is the host's matter, as with instances.
- **The block keeps its own order of triangles.** A renderer needs all triangles of a material together, so coredcc has a
  helper that sorts them and says where each material starts.
- **Nothing changes for a block that says nothing.** All its triangles have the number 0, which has no name, and the object's own
  material is used.

### Why not another way
- **The block gives ranges that are already sorted** (as glTF and Unreal store them): every block would have to sort its
  triangles. One repainted face would then move many others, so `changes` would be of little use.
- **An attribute for each vertex,** like `face`: a smooth mesh would have to split its vertices along every border between two
  materials, and its computed normals would get a crease there. The earlier plan suggested this. A number for each triangle avoids both.
- **One mesh for each material:** a block could give only one object's worth of picking, bounds and versions for all of them
  by itself. That is what instances are for, and a wall with a window isn't an instance of anything.

## 3. What a block gives

```cpp
/** A triangle without a material: the object's own is used. */
inline constexpr uint32_t kGeometryNoMaterial = 0xFFFFFFFFu;
/** The most materials one mesh may have. Numbers are below it. */
inline constexpr uint32_t kGeometryMaxMaterials = 65536;

/* in GeometrySink */
  /** One number for each triangle, from triangle `first`. */
  Status writeMaterials(uint32_t first, std::span<const uint32_t> numbers);
  std::span<uint32_t> materialsOut(uint32_t first, uint32_t count);
  /** The runs of triangles wanted, when not everything is. */
  const GeometryRuns &materialRuns() const;

/* in RenderGeometry, optional */
  /** The names of the numbers: names[0] is what number 0 is called. */
  void materialNames(MaterialNames &out) const;
```

- **`writeMaterials` is optional.** A block that never calls it has the number 0 everywhere, and `GeometryBuffers` keeps no array.
  - So a block with one named material only has the slot `materialNames`, with one name.
  - A fill of everything that writes some numbers has to write one for each triangle, as with positions.
  - Whether a block writes numbers may only change together with `all()`, as for attributes.
- **`materialNames` is a slot of its own,** not part of `fill`. A panel that lists a block's materials then needs no mesh.
  - `MaterialNames` is a small struct with a list of strings.
  - The names belong to the version, as the triangles do. New names need a new version, and `changes` may then list nothing.
  - An empty name means that no material is stated: the triangle is treated as if it had none.
  - Two numbers may have the same name.
- **`changes` gets nothing new.** A run of indices covers the numbers of every triangle that it touches. A block that
  repaints a face lists that face's indices.
- **For a mesh of a prototype** (`RenderInstances::fillPrototype`) the numbers are written in the same way. Their names come from the
  list (section 5).

## 4. What a renderer reads

```cpp
/* in GeometryBuffers */
  /** One number for each triangle, or empty: then all are 0. */
  const Vector<uint32_t> &materials() const;
  /** Empty for a prototype, and for a block without the slot. */
  const Vector<string> &materialNames() const;
  /** The name of a number, or an empty string for none. */
  std::string_view materialName(uint32_t number) const;
  bool materialNamesChanged() const;
  /** Another value whenever an index or a material number changed. No two buffers share one. */
  uint64_t trianglesSerial() const;

/** scene/material_groups.h: the triangles of one GeometryBuffers, sorted by material. */
class MaterialGroups {
public:
  struct Group {
    uint32_t material; /* a number, or kGeometryNoMaterial */
    uint32_t firstIndex, indexCount;
  };
  /** Does nothing if the serial is the one it has. */
  void update(const GeometryBuffers &buffers);
  /** By number, those without a material last. Only those that have triangles. */
  std::span<const Group> groups() const;
  /** The buffers' own indices when their order is right already, else a sorted copy. */
  std::span<const uint32_t> indices(const GeometryBuffers &buffers) const;
};
```

- **Checks in `update`:**
  - every number is below `kGeometryMaxMaterials`, or `kGeometryNoMaterial`;
  - if the block has `materialNames`, every number has a name. Otherwise the update fails with the triangle and the number.
- **The sort keeps the block's order inside each material.** Vertices aren't touched, so all attributes, runs of changed positions
  and face numbers stay as they are.
- **What to upload:** positions and attributes by their runs, as before. When the groups were sorted into a copy and the serial changed, all indices are uploaded again.
  With one material, or when the block's order is right already, the runs of indices are good as before.
- **To draw:** one draw call for each group. A host that finds one material for several groups may draw each by itself.
- Computed normals and tangents are what they are today: they depend on the triangles, and not on materials.

## 5. Instances

The interface is a day old, and only the test app implements it, so it is changed and not added to.

- **`InstancePrototype::material` becomes `Vector<int32_t> materials`:** for each number of the mesh, an index into
  `InstanceList::materials`, or -1.
  - A mesh with one material writes no numbers, and its prototype has one entry.
  - A number past the end has no material: the object's own is used. It can't be an error, since the list is checked without its meshes.
- **The names stay outside the mesh.** A prototype's key stands for the triangles and their numbers. So a timber pole with a
  steel cap and a steel pole with a timber cap can share a mesh, with the same key and two lists of materials.
- **An instance's own material replaces all of its prototype's,** as UberTopo asked for. -1 leaves them.
- `instanceMaterial(list, place)` becomes `instanceMaterial(list, place, number)`.
- `InstanceBuffers` checks each entry as it checks `material` now.

## 6. Scripts

- An object type's `renderGeometry` (`defineObjectType`) gets `materialNames?: (key) => string[]`, and its sink
  `writeMaterials(first, numbers)` with a `Uint32Array`, and `materialRuns`.
- Scripts still can't give instances.

## 7. What it should cost

For a mesh of 1,000,000 triangles, on one thread:

| What | Target |
|---|---|
| A fill with numbers, over the same fill without | 5 ms |
| `MaterialGroups::update`, 8 materials in mixed order | 15 ms |
| The same, the order being right already | 2 ms, and no copy |
| The same, nothing changed | 50 ns |
| Memory for the numbers | 4 bytes for each triangle, and none without numbers |
| Memory for a sorted copy | 12 bytes for each triangle |
| A block without materials | what it costs today |

## 8. Left out, and how it fits later

| What | Why | Later |
|---|---|---|
| **Which material block a name means** | It is the host's matter, and coredcc has no materials | forgedcc's plan (section 10) |
| **The material in a pick result** | The hit has a face number, and the block knows the face's material | A member of `PickHit`, if a host needs it |
| **Changing a face's material by hand** | It is an edit of the block's own data | A command of UberTopo's |
| **Several materials blended on one triangle** (terrain) | It is one material that reads weights | Attributes with names of their own can carry the weights today |
| **Fewer draw calls for many materials** | A renderer's matter | – |

## 9. Tests, and the stages

**Stage 1: meshes**
- The sink, the slot, `GeometryBuffers`, `MaterialGroups`, and a block in the test app with several materials.
- **Tests:**
  - random meshes with random numbers: each group has exactly the triangles with its number, in the block's order, and the groups cover all;
  - random edits through `changes`, compared with a fill of everything, with runs that start and end inside a triangle, and sizes that grow and shrink;
  - numbers that appear and go, names that change alone, an empty name, a number without a name, too many, too few written;
  - a block without materials behaves as before, checked by the tests there are.
- `geometry_buffers.cc` is at 32.7 KB, so what follows a fill (its checks, normals and tangents) moves to a file of its own first.

**Stage 2: instances and scripts**
- Sections 5 and 6, and `testapp.BoxRow` with a prototype of two materials.
- **Tests:** two prototypes with one key and other materials share one fill; an instance's own material; a script mesh with two materials, on N-API and WASM.

Both stages update [render-geometry.md](../render-geometry.md) and [render-instances.md](../render-instances.md). The first is at 30 KB, so materials get a page of their own.

## 10. What the other repositories do

- **UberTopo** (`forgedcc-procedural`): the block that will hold a generated body writes the number of each face for all of the face's triangles,
  and gives the body's names. Its complex block for modeling has no materials yet. A column of the faces can hold them later, in the same way.
- **forgedcc** (Track C) needs a plan of its own:
  - **What a name means.** Recommended: the material slot of an object or its data gets a list of pairs, a name and a material. A name
    without a pair takes the slot's single material, as today. Assigning by name survives when a generator runs again, which a
    list by number doesn't.
  - An object becomes several draws with one id, for pictures, shadows and the id image.
  - The cut view fills a cut wall with the object's material, and has to choose one.
- **Unreal:** the groups are its mesh sections.

## 11. For the owner

1. **Names, and not references to material blocks.** A generator writes `brick`, and the host decides what brick looks like. I recommend
   it: UberTopo works without a document, and one building can then get other materials without being made again. The cost is that a new building is
   grey until somebody assigns materials to its names.
2. **Scripts in this plan or later.** I recommend including them: it is little work, and scripts could otherwise give only meshes with one material.
