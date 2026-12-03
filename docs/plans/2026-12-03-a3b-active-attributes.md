# A3b: active attributes (2026-12-03)

- **Status:** draft 1. Not pressure-tested, and nothing is built.
- **Origin:** the owner, 2026-12-03, while deciding how attributes are named in
  [A3](2026-12-03-a3-render-geometry.md): each role needs an active attribute, kept in the document and not in
  the consumers that need it.
- **Verified against:** coredcc master `05447ad`. Paths without a prefix are under `source/coredcc/`.
- **Words:** an attribute's name is a role and an optional set (`uv:lightmap`), as A3 §3.2 has it. A block's
  *active set* for a role is the set a request for the bare role (`uv`) means.

## 1. Problem
- A material may ask for `uv` without naming a set, and a command may act on "the UV set" without being told
  which. Something has to say which set that is, for each block.
- UberTopo has no default layout, by design: every call names one. A script block may have several sets too.
- If each consumer keeps its own answer (a UV editor's map from block to set), the answer is lost on reload,
  the renderer and the editors can disagree, an agent can't see it, and a redo can't repeat it.

## 2. Decisions (owner, 2026-12-03)
- The active set is document data, stored with the block that carries the geometry.
- It is stored by coredcc, in an attachment, so that no block type has to store it.
- The capability deals in named sets only. A bare role is resolved to a named set before the block is asked.
- An editor's "the set I am showing" is that editor's own state, and is not this.

## 3. What exists today
- **Attachments** are data of one client on blocks of another (`lib/attachment.h`). A type has a provider and
  an optional datapath struct.
  - coredcc registers none of its own. Every registration is in `tests/`.
  - A persistent type needs `serialize` and `deserialize`. `DuplicatePolicy` is Drop unless the type says Copy
    and has `copy`. A block snapshot fails for a block that carries a persistent attachment without `assign`
    (`lib/assign.cc:127-135`).
  - `core.block.attach` needs the provider's `create`. `attachUndo(ctx, block, type, data)` attaches given
    data as an undo step.
  - A file with an attachment of a type that isn't registered loads, keeps it opaque, and saves it back.
- **By path:** `addAttachments(struct)` adds a collection `attachments`, keyed by the type's name
  (`api/attachments.h`). No struct of coredcc's has it: its one caller is a test fixture.
  - A member of an attachment has the block as its owner, so a write posts a change of the block
    (`api/resolve.cc:113-119`, `:824`).
- **A write by path is undone** by a `core.property.set` record, which stores the old and new values
  (`command/set_property.cc`).
- **A String property** has no "one of these" check. An empty string is the usual "none".
- **Data blocks' structs** derive from `coredcc.ObjectData`, and objects' from `coredcc.SceneObject`
  (`scene/object.h:61-68`).
- **`GeometryBuffers`** takes its attribute names once, in `init` (A3 §3.3).

## 4. Design

### 4.1 The attachment
- **Type `coredcc.ActiveAttributes`,** registered by `registerSceneTypes`, in the kit `core`.
- **Data:** three strings, each a set's name or empty for none.

  | Member | Means |
  |---|---|
  | `uv` | the set that `uv` means, and whose tangents `tangent` means |
  | `color` | the set that `color` means |
  | `normal` | the set that `normal` means |

  - `tangent` has no member of its own: `tangent:<set>` belongs to `uv:<set>`, so the active tangents are
    those of the active UV set.
- **Provider:** `create`, `destroy`, `copy` (with `DuplicatePolicy::Copy`, so a duplicate of a block keeps
  its active sets), `serialize`, `deserialize` and `assign`. Payload version 1.
- **Struct `coredcc.ActiveAttributes`** with the three String members, so that they have paths and appear in
  `apiCatalog`.

### 4.2 Where it sits, and its path
- It is attached to the block that carries the geometry: what `geometryOwner` names (A3 §3.1). That is an
  object's data block, or the object itself when it carries its own.
- **`coredcc.ObjectData` and `coredcc.SceneObject` gain a member `activeAttributes`,** a pointer to the
  attachment's struct: `scene.activeObject.data.activeAttributes.uv`.
  - It is empty for a block that has no attachment. Reading through it then fails to resolve, as any path
    through an empty pointer does.
  - A data block type whose struct doesn't derive from `coredcc.ObjectData` has no such path. The functions
    below work for it all the same.
- A block has no attachment until a set is first made active. Nothing is attached when a block is made.

### 4.3 Reading and writing
- **`std::string_view activeAttribute(const Library &lib, BlockHandle block, GeometryRole role)`:** the
  active set, or empty for none, for a block without the attachment, and for `Tangent` the `uv` member.
- **Command `core.attribute.setActive`,** with inputs `block` (a pointer), `role` (an enum: `UV`, `COLOR`,
  `NORMAL`) and `set` (a string; empty clears).
  - It attaches the attachment if the block has none, and writes the member, as one undo step.
  - It doesn't check that the block has such a set: the block may gain it later, and nothing lists a block's
    sets yet (A3 §7).
- **A write by path** (`set(ctx, "….activeAttributes.uv", "lightmap")`) works once the block has the
  attachment, and is undone like any property.
- **A change is announced** by the write: a change of the block, member `uv`. Until Track A step 7 it carries
  every aspect, as every datapath write does.

### 4.4 Resolving a name
- **`resolveGeometryName(lib, block, name)`** returns the name to ask the block for:
  - a name with a set, or with no role, as it is;
  - a bare role whose active set is named: `uv` becomes `uv:lightmap`, `tangent` becomes `tangent:lightmap`;
  - a bare role with no active set, as it is. A block with one unnamed set answers that (A3 §3.2).
- **A renderer resolves each update.** It keeps the names its materials asked for, resolves them, and
  compares with what its `GeometryBuffers` hold. The block's version doesn't change when an active set does,
  so this comparison is what notices, and no announcement is relied on.
- **`GeometryBuffers::retarget(attribute, name)`** gives one of its attributes another name, with the same
  role and count. The next update fills that attribute again: everything before A3's stage G2, that
  attribute alone after it.
- **An active set the block doesn't have** is a missing attribute like any other: it gets its default, and
  `attributeGiven` is false, which the renderer reports.

### 4.5 Renames and deletes
- The reference is a name, since sets have no ids. A rename or delete can leave it naming nothing.
- The command that renames or deletes a set writes the member too, in the same undo step. UberTopo's layout
  commands are the first that have to.
- What bypasses that leaves a name the block doesn't have, which §4.4's last point covers.

### 4.6 Scripts
- **TS:** `setActiveAttribute(ctx, block, role, set)` over the command, and `activeAttribute(ctx, block,
  role)`, which reads the path and gives `''` when it doesn't resolve.
- An agent sees the struct and the command in `apiCatalog`, and reads the path.

## 5. Edge cases
- **Two objects that share a data block** share its active sets.
- **An object that carries its own geometry and also has a data block with geometry:** the data block's
  geometry is the one drawn (`geometryOwner`), so the data block's attachment is the one read.
- **A block duplicated:** the copy has the same active sets. A block appended from another file brings its
  own.
- **A block snapshot** restores the members with the block, through `assign`.
- **The attachment detached** (`core.block.detach`): the block has no active sets, as before any was set.
- **A set name with a colon, or empty:** a name is stored as given. An empty one is "none".
- **`normal` with an active set, asked of a block with no such set:** normals are computed (A3 §3.3).

## 6. Stages
| Stage | What | Tests |
|---|---|---|
| B1 | The attachment type, its struct, `activeAttribute`, `core.attribute.setActive`, the `activeAttributes` member; `docs/render-geometry.md` | Set, undo and redo on a block without and with the attachment, one step each; the path reads and writes, and fails to resolve without the attachment; a save and a load keep it; a duplicate keeps it; a block snapshot restores it; a strict Runtime registers it in `core`; `apiCatalog` lists the struct and the command; `tangent` reads the `uv` member; an object that carries its own geometry |
| B2 | `resolveGeometryName`, `GeometryBuffers::retarget` | A bare role resolves to the active set, and stays bare without one; a renderer loop that resolves each update refills one attribute when the active set changes and nothing when it doesn't; a set the block lacks gives the default and `attributeGiven` false; `retarget` refuses another role or count |
| B3 | The TS functions | On N-API and WASM: set, read, undo; a watcher of the path fires once per change |

- B1 needs nothing of A3 but `GeometryRole` and `geometryOwner` (stage G1). B2 is best after G2. B3 is
  independent of G3.
- All of it is wanted before shading networks are edited (strategy step C4), and none of it for milestone 1.

## 7. Claims this design depends on
1. A pointer member on `coredcc.ObjectData` can answer with an attachment's data and struct, with the block as
   the owner of what is written through it, as the items of `addAttachments` do.
2. A path through that member, on a block without the attachment, fails to resolve and doesn't abort.
3. `attachUndo` and a property write can be one undo step inside a command.
4. coredcc can register an attachment type of its own in `registerSceneTypes` without breaking a host that
   calls it twice, or a strict Runtime.
5. A persistent attachment with `assign`, `copy` and `create` is saved, loaded, duplicated and snapshotted
   with its block, with no code beyond the provider.
6. A file with this attachment loads in a build without the type (an older coredcc), and saves it back.
7. Adding a member to `coredcc.ObjectData` and `coredcc.SceneObject` breaks no host struct that derives from
   them (UberTopo's, the test app's, script object types).
8. A renderer can afford to resolve its names for every block each frame: a lookup of the attachment and a
   string comparison per role.
9. After the optional-properties plan's stage O3, the command's inputs are valid as described: `block` and
   `role` required, `set` with an explicit default of the empty string.

## 8. Questions for the owner
1. **Three members: `uv`, `color`, `normal`,** with `tangent` following `uv`. Recommended.
2. **The path is `<block>.activeAttributes.<role>`.** Recommended; `attachments["coredcc.ActiveAttributes"]`
   is the alternative that needs no new member.
3. **`core.attribute.setActive` doesn't check the set exists.** Recommended until blocks can list their sets.

## 9. Pressure test record
Not done yet.
