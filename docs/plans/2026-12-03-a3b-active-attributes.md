# A3b: active attributes (2026-12-03)

- **Status:** draft 2, revised after one pressure test (§9). The owner settled its four questions on
  2026-12-03 (§8). The revision has not been tested again, and nothing is built: claims 10 to 12 (§7) are
  checked before stage B1 starts.
- **Origin:** the owner, 2026-12-03, while deciding how attributes are named in
  [A3](2026-12-03-a3-render-geometry.md): each role needs an active attribute, kept in the document and not in
  the consumers that need it.
- **Verified against:** coredcc master `0e21e24` (A3's stages G1 and G2 are on it). Paths without a prefix are
  under `source/coredcc/`.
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
- A block never has to know which of its named sets is the default: a bare role is resolved to a named set
  before the block is asked.
- An editor's "the set I am showing" is that editor's own state, and is not this.

## 3. What exists today
- **Attachments** are data of one client on blocks of another (`lib/attachment.h`). A type has a provider and
  an optional datapath struct. coredcc registers none of its own: every registration is in `tests/`.
  - A persistent type needs `serialize` and `deserialize`. `DuplicatePolicy` is Drop unless the type says Copy
    and has `copy`. A block snapshot fails for a block that carries a persistent attachment without `assign`
    (`lib/assign.cc:127-135`).
  - Attaching and detaching move the Library's epoch (`lib/library.cc:617`, `:632`), which makes every watcher
    read again and the scene evaluator evaluate everything.
  - A file with an attachment of a type that isn't registered loads, keeps it opaque, and saves it back. So
    does one with a newer payload version; `hasAttachment` is then true and `attachment()` null.
- **coredcc saves an attachment only with a block it saves.** Two kinds of block that carry geometry are
  saved by their hosts today: script object types (`bind/foreign_object.h:24-26`) and UberTopo's complex,
  whose provider has no `serialize` yet (UberTopo `dcc/complex_block.h:310-319`).
- **By path:** a pointer member's getter gets the struct it is on, with its owner, and the Context
  (`api/struct.h:49-52`). One that returns data with no owner of its own keeps the block as owner, and the key
  grows by the member's name (`api/resolve.cc:113-119`); an object's `transform` member does this.
- **A write by path is undone** by, in this order: the member's own undo handler; the owner block type's
  `setUndo`; a `core.property.set` record (`command/set_property.cc:350-386`).
  - UberTopo's complex has a `setUndo`, which records its journal. A member that isn't in the journal is
    written and not undone.
  - A `core.property.set` record whose path doesn't resolve at redo is HistoryLost
    (`set_property.cc:144-155`), and a record is checked whole before any of it is redone
    (`command/executor/history.cc:221-230`).
- **`invoke` fills an input that isn't given from the last value used,** unless the input says
  `NotRemembered`.
- **Data blocks' structs** derive from `coredcc.ObjectData`, an empty struct (`scene/object.cc:593-595`).
- **`GeometryBuffers`** takes its attribute names once, in `init`. An update with the version it has returns
  at once, and one that failed isn't tried again until the version changes (`scene/geometry_buffers.cc`).

## 4. Design

### 4.1 The attachment
- **Type `coredcc.ActiveAttributes`,** registered by `registerSceneTypes`, in the kit `core`.
- **Data:** three strings, each a set's name.

  | Member | Means |
  |---|---|
  | `uvSet` | the set that `uv` means, and whose tangents `tangent` means |
  | `colorSet` | the set that `color` means |
  | `normalSet` | the set that `normal` means |

  - `tangent` has none of its own: `tangent:<set>` belongs to `uv:<set>`, so the active tangents are those of
    the active UV set.
  - The names end in `Set` so that a change of one can't be taken for a change of a block's own `color`.
- **A block has the attachment exactly while one of the three is set.** Clearing the last detaches it. So
  "none" is one state, in memory, in files and in snapshots.
- **Provider:** `create`, `destroy`, `copy` (with `DuplicatePolicy::Copy`), `serialize`, `deserialize` and
  `assign`. Payload version 1.

### 4.2 Functions
- **`std::string_view activeAttribute(lib, block, role)`:** the active set, or empty: for none, for a block
  without the attachment, and for `GeometryRole::None`. `Tangent` reads `uvSet`. The view lasts until the
  block's active sets next change.
- **`Status setActiveAttribute(lib, block, role, set)`:** writes it, attaching or detaching as §4.1 says, with
  no undo. For a host that loads its own blocks, and for the command.
  - InvalidArgument for `Tangent` and `None`.
  - FailedPrecondition for a block whose attachment was written by a newer coredcc and is kept opaque.
- **A change is announced** by `setActiveAttribute`: a change of the block, member `uvSet` (or the others).
  Until Track A step 7 it carries every aspect, as every datapath write does.

### 4.3 The command
- **`core.attribute.setActive`,** with inputs `block` (a pointer), `role` (an enum: `UV`, `COLOR`, `NORMAL`)
  and `set` (a string; empty clears). None of them is remembered between runs, and `set` has an explicit
  default of the empty string.
- **It owns its undo.** The record keeps the block's three names from before and after. Undo and redo call
  `setActiveAttribute`, which attaches and detaches as needed. It has a redo slot.
  - Draft 1 attached with one sub-command and wrote with another. That can be undone and not redone: the
    write's path doesn't resolve while the attachment is off, and a record is checked whole before redo.
- **It acts on the block it is given.** For an object with a data block, that is the data block: A3's
  `geometryOwner` names it.
- **It doesn't check that the block has such a set:** the block may gain it later, and nothing lists a
  block's sets yet (A3 §7).
- **The first set on a block, and its undo, move the Library's epoch** (§3), so they cost an evaluation of the
  scene. Later sets don't.

### 4.4 The path
- **`coredcc.ObjectData` gains a member `activeAttributes`,** a pointer to the struct
  `coredcc.ActiveAttributes`: `scene.activeObject.data.activeAttributes.uvSet`.
- **It always resolves,** attachment or not.
  - The pointer answers for the block, and the three members are accessors that find the attachment by the
    owner. They read empty for none.
  - Draft 1 pointed at the attachment's data, so the path failed until the command had run once. A widget
    bound to it couldn't make the first write, and showed an error again after an undo.
- **A write by path runs the command.** Each member has an undo handler that does, so it is one step with a
  redo, and it is undone on a block type with a `setUndo` of its own, UberTopo's complex among them.
- **Not on `coredcc.SceneObject`.** coredcc's own objects never carry geometry, and a member there would
  give two addresses for one thing. An object type that carries its own geometry (a script object type) uses
  the functions and the command.
- **The name is reserved:** a host's data struct with a member `activeAttributes` of its own stops
  registering once the optional-properties plan's check on overriding members lands. `docs/embedding.md` says
  so.

### 4.5 Blocks a host saves
- coredcc saves the attachment only with blocks it saves (§3). For a block type a host saves itself, the
  host saves the three names: `activeAttribute` to read them, `setActiveAttribute` to put them back.
- UberTopo's complex needs this until its `serialize` exists (Track B step 3). After that coredcc saves the
  attachment with the block.
- A script object type's attachment is likewise the script host's to save.

### 4.6 Resolving a name
- **`resolveGeometryName(lib, block, name, out)`** writes the name to ask the block for:
  - a name with a set, or with no role, as it is;
  - a bare role whose active set is named: `uv` becomes `uv:lightmap`, `tangent` becomes `tangent:lightmap`;
  - a bare role with no active set, as it is. A block with one unnamed set answers that (A3 §3.2).
- **A block with one unnamed set has nothing to make active.** Naming an active set on it asks for a set it
  doesn't have, which shows as a missing attribute.
- **A bare `tangent` goes with a bare `uv`.** A material that reads `uv:detail` asks for `tangent:detail`.
- **A renderer resolves each update.** It keeps the names its materials asked for and a map from each to an
  attribute of its `GeometryBuffers`.
  - Two names can resolve to one (`uv` and `uv:lightmap`, with `lightmap` active). The map then points both
    at one attribute; `init` refuses a name twice.
  - When the resolved names differ from what the buffers hold, the renderer calls `retarget`, or makes new
    buffers if their number changed.
  - The block's version doesn't change when an active set does, so this comparison is what notices, and no
    announcement is relied on.
- **`Status GeometryBuffers::retarget(attribute, name)`** gives an attribute another name with the same role
  and count. InvalidArgument for another role or count, or a name another attribute holds.
  - The next update fills everything again, whatever the block's version, and also after a failed update.
    Draft 1 had it fill that attribute alone, which the partial path can't do: whether the block has the new
    set isn't known until it is asked for everything.
  - Until that update, the attribute holds the old set's values under the new name.
- **An active set the block doesn't have** gets the default, and `attributeGiven` is false, which the
  renderer reports. Nothing can check a name against a block's sets until blocks can list them.

### 4.7 Renames and deletes
- The reference is a name, since sets have no ids. A rename or delete can leave it naming nothing.
- The command that renames or deletes a set runs `core.attribute.setActive` too, in the same undo group.
  UberTopo's layout commands are the first that have to.
- What bypasses that leaves a name the block doesn't have (§4.6's last point).

### 4.8 Scripts
- No new TS functions are needed for a data block: `get(ctx, path + '.activeAttributes.uvSet')` reads, and
  `set` writes with undo.
- `run(ctx, 'core.attribute.setActive', …)` reaches any block, a script object type's own among them.
- An agent sees the struct, its members and the command in `apiCatalog`.

## 5. Edge cases
- **Two objects that share a data block** share its active sets.
- **A block duplicated:** the copy has the same active sets. A block appended from another file brings its
  own.
- **A block snapshot** restores the names with the block, through `assign`.
  - A snapshot's image doesn't say which attachments a block has, and a restore refuses when the set differs
    (`command/block_snapshot.cc:312-320`). A first set made outside the history therefore makes earlier
    snapshot steps of that block fail. Inside the history, undo takes the attachment off again first.
  - A command that lists a block for a snapshot and also first-sets an active attribute on it, as a
    sub-command, meets the block-snapshot plan's stage S2 check with a block that has gained an attachment.
    S2's design has to allow for it; its plan is told (§10).
- **A block type that isn't saved** (Transient) has its record written to files once it carries this
  attachment, since the attachment is persistent.
- **The attachment detached by `core.block.detach`:** the block has no active sets.
- **A host that also adds the `attachments` collection** to its struct gives the names a second address.
  Watchers of either see changes.
- **A set name with a colon:** stored as given.
- **`normal` with an active set the block lacks:** normals are computed (A3 §3.3).

## 6. Stages
| Stage | What | Tests |
|---|---|---|
| B1 | The attachment type and struct; `activeAttribute`, `setActiveAttribute`; `core.attribute.setActive`; the `activeAttributes` member with its accessors and undo handlers; `docs/render-geometry.md`, the reserved name in `docs/embedding.md`, the new defs in `docs/optional-audit.md` | The command sets, undoes and redoes on a block without and with the attachment, one step each, in Debug too; clearing the last name detaches, and undo attaches again; the path reads empty without the attachment, writes with undo and redo, and a watcher of it fires once per change; a write by path on a block type with its own `setUndo` is undone; an omitted `set` clears and doesn't take the last name; a save and a load keep it; a duplicate keeps it; a block snapshot restores it; a newer payload refuses the command; a strict Runtime registers it in `core`, twice; `apiCatalog` lists the struct and the command; `Tangent` reads `uvSet` |
| B2 | `resolveGeometryName`, `GeometryBuffers::retarget` | A bare role resolves to the active set, and stays bare without one; `tangent` follows `uvSet`; a renderer loop that resolves each update refills when the active set changes and not when it doesn't; a retarget after a failed update recovers; a set the block lacks gives the default and `attributeGiven` false; `retarget` refuses another role, another count and a name already held |
| B3 | TS: the path and the command from a script | On N-API and WASM: set by path, read, undo, redo; a watcher fires once per change; the command on a script object type |

- B1 needs only `GeometryRole` of A3. B2 needs A3's stage G2, which is built.
- All of it is wanted before shading networks are edited (strategy step C4), and none of it for milestone 1.

## 7. Claims this design depends on
The pressure test read the code for the first nine as draft 1 had them (§9). Claims 10 to 12 are new.
1. A pointer member on `coredcc.ObjectData` can answer for the block, with the block as owner of what is
   written through it. **Survived** (`object_struct.cc`'s `transform` does it).
2. A path through an empty pointer fails to resolve and doesn't abort. **Survived;** draft 2 no longer has an
   empty pointer.
3. Attach and a property write as one undo step. **Broke:** undone, not redone. §4.3.
4. coredcc can register an attachment type in `registerSceneTypes`, twice, and in a strict Runtime.
   **Survived.**
5. A persistent attachment with `assign`, `copy` and `create` is saved, loaded, duplicated and snapshotted
   with its block. **Survived for blocks coredcc saves;** §4.5 for the others.
6. A file with this attachment loads in a build without the type, and saves it back. **Survived;** each load
   reports the unknown type.
7. A member `activeAttributes` on `coredcc.ObjectData` collides with nothing in coredcc, the test app, UberTopo
   or forgedcc. **Survived.**
8. Resolving names for every block each frame is cheap. **Survived by reading;** unmeasured.
9. After the optional-properties plan's O3 the inputs are valid. **Survived,** with `NotRemembered` added.
10. A value member's accessor gets its struct's owner, and so can find the block and its attachment.
11. A member's undo handler is used before the block type's `setUndo`, and can run a command.
12. A pointer member can answer with data that isn't the attachment's (the block's own record, say) when the
    members it leads to are all accessors.

## 8. The owner's answers (2026-12-03)
The owner took the recommendation on each of the four questions draft 2 asked.
1. **Three members: `uvSet`, `colorSet`, `normalSet`.** `tangent` follows `uvSet`.
2. **The path is `<data block>.activeAttributes.uvSet`.** Objects don't have it.
3. **`core.attribute.setActive` doesn't check that the set exists,** until blocks can list their sets.
4. **A block with one unnamed set still answers a bare role** (A3 §3.2), so a simple block needs no names and
   no active set.

## 9. Pressure test record
One test, 2026-12-03, of draft 1, by a fresh agent given the plan, the A3 plan and the repositories, and not
the author's reasoning. It read code and ran nothing.

### Survived
- Claims 1, 2, 4, 6, 7, 8 and 9 of §7, and claim 5 for blocks coredcc saves.
- Watchers across attach, detach and undo: each moves the epoch, so they read again.
- `core.block.detach` and its undo.
- Attaching inside a command doesn't trip the check on commands that make blocks.
- `scene/` may use `command/`, so the type, the struct and the command can all be in `scene/`.
- The names against `docs/naming.md`.

### Broke, and what changed
- **Attach plus a property write could be undone and not redone.** → The command owns its undo (§4.3).
- **A write by path on an UberTopo complex made a history step whose undo did nothing,** because the
  complex's own undo handler took it. → The members have undo handlers of their own (§4.4).
- **The attachment isn't saved for the two kinds of block that carry geometry today,** since their hosts save
  them. → §4.5 says who saves, and `setActiveAttribute` is the means.
- **`retarget` "fills that attribute alone"** contradicted A3's stage G2 as built, and a retarget after a
  failed update never recovered. → It fills everything, also after a failure (§4.6).
- **Two requested names can resolve to one,** which `init` refuses, and a bare `tangent` could get another
  set's tangents. → The renderer's map, and "a bare `tangent` goes with a bare `uv`" (§4.6).
- **The member was an empty pointer without the attachment,** which the optional-properties plan turns into an
  Internal error after O3, and which a widget couldn't make the first write through. → The path always
  resolves (§4.4).
- **An omitted `set` took the last name used.** → No input is remembered (§4.3).
- **`coredcc.Object` had the member though it never carries geometry.** → Only data blocks have it (§4.4).
- **A change named `uv` could be a block's own member.** → `uvSet`, `colorSet`, `normalSet` (§4.1).
- **Decision 3 read as "the capability deals in named sets only",** against A3's rule that a block with one
  unnamed set answers a bare role. → Reworded in §2, and asked in §8.

### Added from what it found undefined
- "None" as one state: no attachment (§4.1). A newer payload kept opaque (§4.2).
- What the functions return, and for which roles (§4.2).
- The cost of a first set (§4.3).
- Snapshots when the attachment set changes, and a Transient block type (§5).
- The reserved member name, and the audit's new defs (§4.4, §6).
- What a script uses (§4.8).

### Still unverified
- Nothing was built or run. The redo failure and the UberTopo undo failure follow from the lines cited.
- Claims 10 to 12, which the revision added.
- Whether an append of a file brings attachments as a load does.
- The cost of resolving each frame.
- This revision itself.

## 10. For other sessions
- **UberTopo:** until the complex has `serialize`, its host saves the three names (§4.5). The layout rename and
  delete commands run `core.attribute.setActive` (§4.7).
- **The block-snapshot plan (stage S2):** a snapshot command that first-sets an active attribute on a block
  it lists gains that block an attachment between its before image and its preflight (§5).
- **forgedcc:** the renderer resolves names each update and keeps a map from a material's name to a buffer
  attribute (§4.6).
