# Several materials in one mesh

- **Status:** approved by the owner on 2026-12-24, with names and with scripts (section 11), after a pressure test (section 12). Both stages are built (2026-12-24): meshes (section 13), then instances and scripts (section 14).
- With this plan, a mesh can record which of its triangles are brick, glass or roof. Today a mesh has one material.
- **Who needs it first:** UberTopo's first generator, a simple building (built 2026-12-24). Its bodies keep a material for
  each face, by name. This is one of the two things missing before such a building can be seen in forgedcc (strategy, milestone K1).
  The other is a block that holds such a body, which is UberTopo's.
- **Also for** the prototypes of instances ([their plan](2026-12-24-render-instances.md), section 6): a
  timber pole with a steel cap has to be two prototypes today.
- Code was read at coredcc `b32c52b`, UberTopo `9ebcf9f` and forgedcc's master of 2026-12-24.

## 1. What is there

- **`RenderGeometry`** (`scene/render_geometry.h`) has `version`, `fill`, and optionally `changes`. A fill writes positions,
  indices, and attributes with a value for each vertex. Nothing has a value for each triangle.
- The closest existing feature is the attribute `face`, which stores a face number for each vertex. The three corners of a
  triangle must have the same face number, so only a mesh whose faces share no vertices can provide the `face` attribute.
- **`GeometryBuffers`** keeps the arrays, checks them and tracks what changed. Index counts have to be whole triangles, but a
  run of `changes` may start or end inside one.
- **Instances** (built 2026-12-24): `InstanceList::materials` has names, `InstancePrototype::material` is one index into
  them, and an instance can override it. Only coredcc's test app, tests and benchmarks use them.
- **UberTopo:**
  - The complex block writes its triangles face by face, and each face has its own vertices. It has no `changes`.
  - A generator's body has a number for each face and a list of names. An empty name means "not stated".
- **forgedcc:** an object is drawn with one material, from the object's `render.MaterialSlot`, else from its data block's.
  Its plan C3 (§3.4) already expects index ranges for each material from coredcc.

## 2. The design in short

- **Each triangle has a material number.** The block writes them in `fill`, next to the indices.
- **The block names its numbers:** 0 is `brick`, 1 is `glass`. What a name refers to is the host's matter, as with instances.
- **The block keeps its own order of triangles.** A renderer needs all triangles of a material together, so
  `GeometryBuffers` sorts them when asked, and says where each material starts.
- A block that gives no triangle numbers behaves as before. All triangles of such a block have the number 0, and the
  number 0 has no name, so the triangles are drawn with the object's own material.

### Why not another way
- **The block gives ranges that are already sorted** (as glTF and Unreal store them): every block would have to sort. One
  repainted face would move many triangles, so `changes` would be of little use.
- **An attribute for each vertex,** like `face`: a smooth mesh would have to split its vertices along every border between two
  materials, and its computed normals would get a crease there. The instances plan suggested this.
- **One mesh for each material:** the block would then have several meshes, each with its own version, bounds and errors.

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
  /** The runs of triangles whose numbers are wanted, when not everything is. */
  const GeometryRuns &materialRuns() const;

/* in GeometryChangeSink */
  /** The numbers of these triangles changed, and not the triangles. */
  Status materials(uint32_t firstTriangle, uint32_t count);

/* in RenderGeometry, optional */
  /** Adds the names in order: the first is what number 0 is called. */
  void materialNames(MaterialNames &out) const;

/** The names, for a host that wants them without a mesh. A script's throw becomes the
 * Status, as in geometryVersion(). No names for a block without the slot. */
Status geometryMaterialNames(Runtime &rt, const RenderGeometry &geometry, MaterialNames &out);
```

### The numbers
- A block does not have to write triangle numbers. If a block never writes triangle numbers, every triangle has the number 0, and `GeometryBuffers` keeps no array.
- **A fill of everything** that writes some numbers has to write one for each triangle, as with positions.
- **A partial fill** follows the rule for attributes:
  - If the last fill of everything had numbers, `materialRuns()` says which are wanted, and all of those have to be written.
  - If it had none, `materialRuns()` is empty, and writing numbers fails. A block whose numbers appear or go says `all()`.
- **`changes`:**
  - A block that repaints a face lists its triangles with `materials()`. Normals and tangents that coredcc computed are
    kept. Listing indices for a repaint would make them all again, which takes 1.5 s for a million triangles with tangents.
  - A run of indices also covers the number of every triangle that it touches. Runs are rounded to whole triangles first and joined after that.
  - Triangles added at the end count as listed.
  - An update from no triangles, or to none, is a fill of everything, as it is for vertices today.
- **`writeMaterials` and `materialsOut` allocate the array** at their first use, with the same check for memory as `begin`.

### The names
- **A slot of their own,** not part of `fill`, so a panel that lists a block's materials needs no mesh.
- **They belong to the version,** as the triangles do. New names need a new version, and `changes` may then list nothing.
- coredcc treats a slot with no names like a missing slot. This matters for scripts: one C++ type serves all script types, so the slot is always there.
- **When there are names, every number has to have one,** or be `kGeometryNoMaterial`. More than `kGeometryMaxMaterials` names are refused.
- **An empty name** means that no material is stated. The host uses the object's own. Two numbers may have the same name.
- The triangles of a prototype's mesh (`RenderInstances::fillPrototype`) also have numbers. The names for a prototype's numbers come from the instance list (section 5).

## 4. What a renderer reads

```cpp
/* scene/material_groups.h */
struct MaterialGroup {
  uint32_t material; /* a number, or kGeometryNoMaterial */
  uint32_t firstIndex, indexCount;
};
struct GroupedIndices {
  /** The block's own array if its order is right already, else a sorted copy. */
  std::span<const uint32_t> indices;
  /** By number, kGeometryNoMaterial last. Only those that have triangles. */
  std::span<const MaterialGroup> groups;
  /** What to upload: all of `indices`, else these runs of it. */
  bool changedAll;
  std::span<const GeometryRun> changed;
};

/* in GeometryBuffers */
  /** Sorts when a triangle or a number changed since the last call. Valid until the next
   * update, retarget or clearChanged. */
  GroupedIndices groupedIndices();
  /** One number for each triangle in the block's order, or empty: then all are 0. */
  const Vector<uint32_t> &materials() const;
  const GeometryRuns &changedMaterials() const;
  /** Empty for a prototype, and for a block without names. */
  const Vector<string> &materialNames() const;
  bool materialNamesChanged() const;
  /** An empty string for a number without a name. */
  std::string_view materialName(uint32_t number) const;
```

- **Groups go by number only.** A number with an empty name has a group of its own, and so do two numbers with one name. Names
  never move a triangle, so a change of names needs no sort.
- If a mesh has no triangle numbers, all triangles form one group with the number 0. Without triangles there is no group.
- **The sort keeps the block's order inside each material.** Vertices aren't touched, so attributes, face numbers and runs of
  changed positions stay as they are.
- **What to upload:**
  - A renderer that uploads what `groupedIndices()` says, and then calls `clearChanged()`, has the right triangles in its buffer.
  - `changedAll` is true if a triangle or a number changed and either the order now or the one last uploaded is a sorted copy.
    Going from a copy back to the block's order is a change of everything too.
  - If the renderer called `clearChanged()` after a change without asking for the groups, the next answer is `changedAll`.
  - A renderer without materials goes on using `indices()` and `changedIndices()`. A repaint marks nothing there.
- **`changed()`** is also true when only numbers or names changed.
- **Checks in `update`:**
  - The names are read at every new version, before the fill, also when `changes` lists nothing. If that slot throws, the update fails as when `fill` throws.
  - Every number that was written is checked. All are checked when the list of names got shorter or went from none to some.
  - A failure names the triangle, its number and how many names there are.
  - After a failed update there are no numbers, names or groups. Names also go when the buffers are given another block or a prototype.
- **To draw:** one draw call for each group.
- **The sort counts** the triangles of each number, with counters up to the largest number used and not up to the limit. With
  65,537 counters for each, 10,000 small meshes took 592 ms instead of 0.9 ms.

## 5. Instances

The interface is new and only coredcc's own code uses it, so it is changed and not added to.

- **`InstancePrototype::material` becomes `Vector<int32_t> materials`:** for each number of the mesh, an index into
  `InstanceList::materials`, or -1.
  - A mesh with one material writes no numbers, and its prototype has one entry.
  - A number past the end has no material, so the object's own is used. The list is checked without its meshes, so this can't be an error.
- **A prototype's key stands for the triangles and their numbers,** but not for names. Two prototypes with one key may have
  different materials. Two meshes with equal triangles and different numbers need two keys, which the documentation has to say.
- **An instance's own material replaces all of its prototype's,** also for triangles that have none. -1 leaves the prototype's.
- `instanceMaterial(list, place)` becomes `instanceMaterial(list, place, number)`.
- `InstanceBuffers` checks each entry as it checks `material` now. `InstanceIndex` drops the lists, as it drops the names now.

## 6. Scripts

- **`renderGeometry`** in `defineObjectType` gets `materialNames?: (key) => string[]`. Without `version` and `fill` it is refused, as `changes` is.
- **The fill's sink** gets `writeMaterials(first, numbers)` with a `Uint32Array`, and `materialRuns`. **The changes' sink** gets `materials(first, count)`.
- **Underneath:** a slot `geometryMaterialNames(key, names)` in `ObjectModel`, and facades in `bind/geometry_facades.h` for the
  two writes, the runs, and adding one name. `MaterialNames` is opaque to scripts.
- Scripts still can't give instances.

## 7. What it should cost

For a mesh of 1,000,000 triangles, on one thread. "Measured" is from a standalone benchmark of the pressure test (clang-cl 22.1.3, `/O2`), not from coredcc.

| What | Target | Measured |
|---|---|---|
| A fill with numbers, over the same fill without | 5 ms | 1.9 ms |
| `groupedIndices` after a change, 8 materials in mixed order | 15 ms | 8.4 to 10 ms |
| The same, the order being right already | 2 ms, and no copy | 0.3 ms |
| `groupedIndices`, nothing changed | 50 ns | – |
| One face repainted, computed normals and tangents kept, without the sort | 1 ms | – |
| Memory for the numbers | 4 bytes for each triangle, none without numbers | – |
| Memory for a sorted copy | 12 bytes for each triangle | – |
| A block without materials | what it costs today | – |

A repaint in mixed order uploads all indices again, 12 MB for a million triangles.

## 8. Left out, and how it fits later

| What | Why | Later |
|---|---|---|
| **Which material block a name means** | The host decides, because coredcc has no materials | forgedcc's plan (section 10) |
| **The material in a pick result** | The hit has the triangle's face, and the block knows that face's material | A member of `PickHit`, if a host needs it |
| **Changing a face's material by hand** | The change edits the block's own data | A command of UberTopo's |
| **Several materials blended on one triangle** (terrain) | A single material can read blend weights | Attributes with names of their own carry weights today |

## 9. Tests, and the stages

**Stage 1: meshes**
- `geometry_buffers.cc` is at 32.7 KB, so what follows a fill (its checks, normals and tangents) moves to a file of its own first, in a commit that changes nothing else.
- Then the sinks, the slot, `GeometryBuffers`, the sort (`scene/material_groups.h`, without `GeometryBuffers`), and a block in the test app with several materials.
- **Tests:**
  - Random meshes with random numbers: each group has exactly the triangles with its number, in the block's order, and the groups cover all.
  - Random edits through `changes`, compared with a fill of everything: runs inside triangles, two runs in one triangle, sizes that grow, shrink and reach 0.
  - A model of a renderer's index buffer, which uploads only what `groupedIndices()` says: after every edit it equals a full upload. It also skips the groups sometimes.
  - A repaint leaves computed normals and tangents alone, and marks no index.
  - Numbers that appear and go, names that change alone or get fewer, no names, an empty name, a number without a name, too few numbers written, buffers used for another block and for a prototype.
  - A block without materials behaves as before: the tests there are.
- `material_groups.h` is added to `tests/compile_embed.cc`, and the costs to `tools/bench.mjs geometry`.

**Stage 2: instances and scripts**
- Sections 5 and 6, and `testapp.BoxRow` with a prototype of two materials.
- **Tests:** two prototypes with one key and different materials; an instance's own material; a script mesh with two materials on N-API and WASM; a script type without
  `materialNames` still draws; a `materialNames` that throws.

**Documentation:** materials get a page of their own, as [render-geometry.md](../render-geometry.md) is at 30 KB. That page also says that forgedcc keeps
its `GeometryBuffers`, which isn't so: it makes new ones for each read. Stage 1 corrects it.

## 10. What the other repositories do

- **UberTopo** (`forgedcc-procedural`): the block that will hold a generated body writes the number of each face for all of the
  face's triangles, and gives the body's names. Its complex block for modeling has no materials yet, and can get them later in the same way.
- **forgedcc** (Track C) needs a plan of its own:
  - **What a name means.** Recommended: the material slot of an object or its data gets a list of pairs, a name and a material. A
    name without a pair takes the slot's single material, as today, unless the next point applies. Assigning by name survives when a generator runs again, and
    a list by number doesn't.
  - **A name without a pair** could first look for a material of the document with the same name, and only then take the slot's single
    material. A new building then gets its brick as soon as the document has a material called `brick`. The owner liked this on 2026-12-24.
  - An object becomes several draws with one id, for pictures, shadows and the id image.
  - The cut view fills a cut wall with the object's material, and has to choose one.
- **Unreal:** the groups are its mesh sections.

## 11. For the owner

Both were decided on 2026-12-24 as recommended.

1. Should a mesh store material names or references to material blocks? I recommend names. A generator writes the name `brick`, and the host decides what brick looks like. I
   recommend names because UberTopo works without a document, and a building can get other materials without being made again. The cost is
   that a new building is drawn in one material until somebody assigns materials to its names.
2. **Scripts in this plan or later.** I recommend including them: it is little work, and otherwise a script's mesh keeps one material.

## 12. The pressure test

A fresh agent got draft 1 and the code, and tried to prove its claims false. It ran a benchmark and a small model of the upload.
The rest is from reading, and the main findings were then checked again in the code. coredcc itself wasn't built.

**What survived:**
- A number for each triangle, names in a slot of their own, and coredcc doing the sort.
- The statements in section 1 about coredcc, UberTopo and forgedcc were correct.
- The cost targets that were measured (section 7).

**What broke, and what changed:**

| Draft 1 | What went wrong | Draft 2 |
|---|---|---|
| Every number needs a name if the block has the slot | Every script object without names would have stopped drawing | No names is the same as no slot |
| Runs are good for the upload when the order is right | After a repaint made the order right again, the old sorted copy was still uploaded: one triangle was drawn twice and one was missing | `groupedIndices()` says what to upload, and knows what was uploaded last |
| A repaint lists indices | Computed normals and tangents were all made again, up to 1.5 s | `GeometryChangeSink::materials()` |
| Groups in a class of their own, with a serial number that no two buffers share | It needs a counter for the whole process, which coredcc doesn't allow itself, and groups could be used with the wrong buffers | `GeometryBuffers` has the groups |
| An empty name is "as if it had none" | It could be read as moving triangles to another group, which a change of names wouldn't have done | Groups go by number only |
| Names may change alone | An update that lists nothing returns before anything is read, and fewer names weren't checked against old numbers | Names are read at every new version, and all numbers checked when needed |
| Numbers follow the rule for attributes | A mesh that had vertices and got its first triangle would have failed | From or to no triangles is a fill of everything |
| Nothing about counters | One counter for each possible number made many small meshes 600 times slower | Counters up to the largest number used |
| The pole and the cap share a mesh | True for coredcc, but not for UberTopo's bodies: their names are sorted and are part of the key | Allowed, and no longer given as a gain |

**Not checked:** WASM and MSVC, memory use, the 50 ns target, and what forgedcc's cut view needs.

## 13. Stage 1, as built

Built on 2026-12-24. The guide is [mesh-materials.md](../mesh-materials.md).

**What the plan left open, and what was chosen:**
- **`materials()` listed for a mesh without numbers** asks for nothing, as `attribute()` does for an attribute that the block doesn't give.
- A block that writes an empty run of triangle numbers gets the same result as a block that writes no numbers.
- **From or to no triangles** is a fill of everything for every mesh, also one without numbers. That needs no knowledge of what the next fill will write.
- **A changed triangle is in `changedMaterials()` too,** also when its number is the same.
- **A call of `groupedIndices()` counts as an upload** at the next `clearChanged()`. `GeometryBuffers` can't see whether the renderer uploaded.
- **The sorted copy's memory** is freed when the order becomes right, and isn't checked before it is allocated. A failed allocation ends the process, as elsewhere in coredcc.
- **A prototype's mesh** keeps its numbers and gets groups already. `InstancePrototype::material` is unchanged until stage 2.
- **The test app's block** with several materials is `testapp.Box`. The test app's JSON (`geometryUpdate`) says nothing of materials yet; stage 2 needs it for scripts.

**Measured** with `node tools/bench.mjs geometry -- --only materials`, a million triangles:

| What | Target | Result |
|---|---|---|
| A fill with numbers, over the same fill without | 5 ms | 1.1 ms |
| `groupedIndices` after a change, 8 materials in mixed order | 15 ms | 4.9 ms |
| The same, the order being right already | 2 ms, and no copy | 0.5 ms, no copy |
| `groupedIndices`, nothing changed | 50 ns | 5 ns |
| One face repainted, computed normals and tangents kept, without the sort | 1 ms | 0.006 ms |
| Memory for the numbers | 4 bytes for each triangle | 4.0 bytes |
| Memory for a sorted copy | 12 bytes for each triangle | 12.0 bytes |

**Not checked:** WASM and MSVC builds, and what a block without materials costs against the build before.

## 14. Stage 2, as built

Built on 2026-12-24, as sections 5 and 6 say. The guides are [mesh-materials.md](../mesh-materials.md) and
[render-instances.md](../render-instances.md).

**What the plan left open, and what was chosen:**
- **A refused entry's message names the number:** "prototype 1 has the material 5 for the number 0, with 2 materials".
- The name list of a prototype may have more entries than the prototype's mesh uses numbers, and coredcc sets no maximum length for the list.
- **An instance's own material** is used for every number, `kGeometryNoMaterial` too.
- **`ForeignObject` always has the slot `materialNames`,** as it always has `changes`: one struct serves every script type. It gives no names
  where the script's type has no `materialNames`, which means the same as no slot.
- **What `materialNames` returns** has to be an array of strings. Anything else is a `TypeError`, which fails the update as a throw does.
- **`kGeometryNoMaterial`** is exported to scripts, which the plan didn't mention.
- **`testapp.BoxRow`:** the small box has one material and writes no numbers. The tall one has two. Its mesh key is also made from whether it has numbers.
- **The test app's JSON:** `geometryUpdate` has the names, whether they changed, the changed runs of triangles, the groups, and what to upload of the
  grouped indices. `geometryValues` gives the numbers and the grouped indices.

**Tested:**
- Native, RelWithDebInfo: all 298 tests, with the script suites on N-API and the NW.js test app. Debug: the instance, geometry and object tests.
- WASM (`wasm-st`, RelWithDebInfo): the same instance, geometry and object tests, the script suites, and the test app.
- Four faults were put in one at a time, and the tests found each: only the first number read, only the first entry checked, no names from
  a script, and the wrong runs for a script's numbers.
- `node tools/bench.mjs geometry`: lists of instances cost what [render-instances.md](../render-instances.md) says.

**One failure not explained:** in the first run of the test app under NW.js, the test of a crashed renderer found its profile not deleted. That
run took 159 s. The two after it passed, in about 20 s each.

**Not checked:** an MSVC build, WASM with threads, WASM in Debug, and by a test that `InstanceIndex` drops the lists (they are private).
