# A3b: active attributes (2026-12-03)

- **Status:** draft 3, revised after two pressure tests (§9). The owner settled its four questions on
  2026-12-03 (§8). **All three stages are built** (§11).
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
  - A provider's `create` is used by `core.block.attach` alone (`command/attachment_commands.cc:184`). Save,
    load, append, duplicate and snapshot don't need it.
- **coredcc saves an attachment only with a block it saves.** Two kinds of block that carry geometry are
  saved by their hosts today: script object types (`bind/foreign_object.h:24-26`) and UberTopo's complex,
  whose provider has no `serialize` yet (UberTopo `dcc/complex_block.h:310-319`).
- **By path:** a pointer member's getter gets the struct it is on, with its owner, and the Context
  (`api/struct.h:49-52`). One that returns data with no owner of its own keeps the block as owner, and the key
  grows by the member's name (`api/resolve.cc:113-119`); an object's `transform` member does this.
- **A write by path is undone** by, in this order: the member's own undo handler; the owner block type's
  `setUndo`; a `core.property.set` record (`command/set_property.cc:350-386`).
  - That is `setValueUndo`, which a script's `set` is. Two other writes never ask a member's handler: a raw
    `setValue` (a script's `write`), and `writeInteractive` when the interactive command doesn't take the
    path (`set_property.cc:402-414`).
  - A member without a `set` accessor is read-only in its metadata, though `setValueUndo` would still reach
    its handler (`api/struct.cc:17-18`, `api/resolve.cc:686-688`).
  - A command that a no-`redo` command runs as a sub-command has to be `RerunSafe`
    (`command/executor/executor.cc:142-164`). `core.property.set` is, which is why a script command without
    `redo` may call `set`.
  - A record folds into the one before it in a gesture only with a fold key (`executor/record.cc:338-354`).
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
- **Provider:** `destroy`, `copy` (with `DuplicatePolicy::Copy`), `serialize`, `deserialize` and `assign`.
  Payload version 1.
  - **No `create`,** so `core.block.attach` answers Unsupported for this type. With it, that command would
    attach three empty names: a second "none", which a later undo detaches under the command that made it.
  - `deserialize` and `assign` take three empty names as they come. Such a payload is never written by
    coredcc; it reads as none, and the next change of a name on that block detaches it.

### 4.2 Functions
- **`std::string_view activeAttribute(lib, block, role)`:** the active set, or empty: for none, for a block
  without the attachment, and for `GeometryRole::None`. `Tangent` reads `uvSet`. The view lasts until the
  block's active sets next change.
- **`Status setActiveAttribute(lib, block, role, set)`:** writes it, attaching or detaching as §4.1 says, with
  no undo. For a host that loads its own blocks, and for the command.
  - `block` is a `BlockHandle`. An empty `set` on a block without the attachment does nothing and is ok: the
    command's undo relies on it.
  - InvalidArgument for `Tangent` and `None`.
  - FailedPrecondition for a block whose attachment was written by a newer coredcc and is kept opaque.
  - **A host calls it when it makes or restores the block,** before the history holds a step of that block. A
    first set, or a clear of the last name, changes which attachments the block has; a block-snapshot step
    recorded before it then can't be undone, and a failed undo there drops the history below it (§5).
- **A change is announced** by `setActiveAttribute`: a change of the block, member `uvSet` (or the others).
  Until Track A step 7 it carries every aspect, as every datapath write does.

### 4.3 The command
- **`core.attribute.setActive`,** with inputs `block` (a pointer), `role` (an enum: `UV`, `COLOR`, `NORMAL`)
  and `set` (a string; empty clears). None of them is remembered between runs, and `set` has an explicit
  default of the empty string.
  - An omitted `role` is `UV`, the first item.
- **It owns its undo.** The record keeps the block's three names from before and after. Undo and redo call
  `setActiveAttribute`, which attaches and detaches as needed. It has a redo slot.
  - Draft 1 attached with one sub-command and wrote with another. That can be undone and not redone: the
    write's path doesn't resolve while the attachment is off, and a record is checked whole before redo.
  - The record pins its block as `core.block.attach`'s does (`HistoryBlock`), and has `checkUndo` and
    `checkRedo`: the block is there, and its attachment isn't an opaque newer one. A refused check leaves the
    history as it was; a failed undo without one drops what is below.
- **It is `RerunSafe`:** the record holds a block and names, and a re-run writes the same names. Without the
  flag a script command without `redo` couldn't write the path, nor run this as a sub-command.
- **In a gesture its records fold:** the fold key is the block, and the folded record keeps the first
  "before" and the last "after". A dragged or typed-through value is one undo step, as for other members.
- **It is registered by `registerSceneCommands`, and on first use by the member's undo handler,** as
  `core.property.set` is. A host that calls `registerSceneTypes` alone still gets a member that writes.
- **It acts on the block it is given, and redirects nothing.**
  - That block has to carry geometry: FailedPrecondition for a block without `RenderGeometry`, saying that an
    object's geometry is its data block's unless the object carries its own. A3's `geometryOwner` names the
    block a renderer reads, and a caller that starts from an object uses it.
  - `setActiveAttribute` doesn't check this: a host may restore names before it registers the capability.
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
- **A write without undo is refused.** Each member has a `set` accessor, so its metadata says it can be
  written, and that accessor returns FailedPrecondition, naming the command. The names change through the
  history, or through `setActiveAttribute` at load, and no other way.
  - A raw write that attached or detached would break earlier snapshot steps of the block (§5).
  - It also closes a route the first test's fix left open: a write during a drag (`writeInteractive`, and
    UberTopo's `ComplexDrag::apply`, which takes any path its complex owns) reaches the raw setter with no
    handler asked. It now fails where it would have changed a name that Escape and undo don't put back.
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
- **`resolveGeometryName(lib, block, name, out)`** writes the name to ask the block for (`block` a
  `BlockHandle`, `out` a `std::string &`):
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
  and count. InvalidArgument for another role or count, a name another attribute holds, or an index that
  doesn't exist; FailedPrecondition before `init`. The name it already has is ok and changes nothing.
  - It sets a flag that the next update reads before its three early returns (the same version, the failed
    version, and the partial path). Zeroing the kept version wouldn't do: a block with `changes` would be
    asked about a version it never gave.
  - The next update fills everything again, whatever the block's version, and also after a failed update.
    Draft 1 had it fill that attribute alone, which the partial path can't do: whether the block has the new
    set isn't known until it is asked for everything.
  - Until that update, the attribute holds the old set's values under the new name.
- **An active set the block doesn't have** gets the default, and `attributeGiven` is false, which the
  renderer reports. Nothing can check a name against a block's sets until blocks can list them.

### 4.7 Renames and deletes
- The reference is a name, since sets have no ids. A rename or delete can leave it naming nothing.
- The command that renames or deletes a set runs `core.attribute.setActive` too, as a sub-command, so one
  undo covers both. UberTopo's layout commands are the first that have to. A command can't open an undo group
  from its slots, and the sub-command works from a command without `redo` because of `RerunSafe` (§4.3).
- What bypasses that leaves a name the block doesn't have (§4.6's last point).

### 4.8 Scripts
- For a data block no new TS functions are needed: `get(ctx, path + '.activeAttributes.uvSet')` reads, and
  `set` writes with undo. `write` is refused (§4.4).
- `run(ctx, 'core.attribute.setActive', …)` reaches any block that carries geometry, a script object type's
  own among them.
- **Two functions for a script host's own objects,** which have no path (§4.4) and are saved by the host
  (§4.5): `activeAttribute(ctx, block, role)` and `setActiveAttribute(ctx, block, role, set)`, over the C++
  ones. The second pushes no undo and is for load, with §4.2's rule on when.
- An agent sees the struct, its members and the command in `apiCatalog`.

## 5. Edge cases
- **Two objects that share a data block** share its active sets.
- **A block duplicated:** the copy has the same active sets. A block appended from another file brings its
  own.
- **A block snapshot** restores the names with the block, through `assign`.
  - A snapshot's image records which attachment types the block had, and a restore refuses when the block
    has others now (`command/block_snapshot.cc:162-167`, `:312-320`). A first set, or a clear of the last
    name, made outside the history therefore makes earlier snapshot steps of that block fail. A snapshot
    command has no `checkUndo`, so that failure drops the history below it. Inside the history, undo puts the
    attachment back as it was first. This is why the raw setter refuses (§4.4), and why
    `setActiveAttribute` is for load (§4.2).
  - A command that lists a block for a snapshot and also changes whether it has this attachment (a first
    set, or a clear of the last name), as a sub-command or as the next command of one group, meets the
    block-snapshot plan's stage S2 check with another set of attachments than its image has. S2's design has
    to allow for it; its plan is told (§10).
- **An object type that carries its own geometry and also has a data block without it:** the renderer reads
  the object (`geometryOwner`), and `<object>.data.activeAttributes` is the data block's. The command on the
  data block is refused (§4.3), so the mismatch is an error and not a write with no effect. No type is like
  this today.
- **A block type that isn't saved** (Transient) has its record written to files once it carries this
  attachment, since the attachment is persistent. It loads as a placeholder that holds the attachment; a host
  that makes such blocks again under new ids would leave that placeholder in each later save. No Transient
  type carries geometry today.
- **The attachment detached by `core.block.detach`:** the block has no active sets.
- **A host that also adds the `attachments` collection** to its struct gives the names a second address.
  Watchers of either see changes.
- **A set name with a colon:** stored as given.
- **`normal` with an active set the block lacks:** normals are computed (A3 §3.3).

## 6. Stages
| Stage | What | Tests |
|---|---|---|
| B1 | The attachment type and struct; `activeAttribute`, `setActiveAttribute`; `core.attribute.setActive`; the `activeAttributes` member with its accessors and undo handlers; `docs/render-geometry.md`, the reserved name in `docs/embedding.md`, the new defs in `docs/optional-audit.md` | The command sets, undoes and redoes on a block without and with the attachment, one step each; clearing the last name detaches, and undo attaches again; the path reads empty without the attachment, writes with undo and redo, and a watcher of it fires once per change; a write by path on a block type with its own `setUndo` is undone; a raw write and a `writeInteractive` of the path are refused and change nothing; a command without `redo` writes the path, and runs the command as a sub-command; writes in one gesture are one undo step, and a cancelled gesture puts the first name back; the member writes in a Runtime that only called `registerSceneTypes`; `core.block.attach` of the type is Unsupported; a block without the capability is refused; after a snapshot command on a block, a first set and its undo leave that command undoable; an omitted `set` clears and doesn't take the last name; a save and a load keep it, and so does an append; a duplicate keeps it; a block snapshot restores it; a newer payload refuses the command, and `checkUndo` refuses without dropping history; a strict Runtime registers it in `core`, twice; `apiCatalog` lists the struct and the command; `Tangent` reads `uvSet` |
| B2 | `resolveGeometryName`, `GeometryBuffers::retarget` | A bare role resolves to the active set, and stays bare without one; `tangent` follows `uvSet`; a renderer loop that resolves each update refills when the active set changes and not when it doesn't; a retarget after a failed update recovers; a retarget of a block with `changes` fills everything and doesn't ask `changes`; a set the block lacks gives the default and `attributeGiven` false; `retarget` refuses another role, another count, a name already held, a bad index, and a call before `init` |
| B3 | TS: the path and the command from a script; `activeAttribute` and `setActiveAttribute` | On N-API and WASM, with the test app's box as the data block: set by path, read, undo, redo; `write` is refused; a watcher fires once per change; a script command without `redo` sets it in `exec`; the command on a script object type that gives geometry, read back with `activeAttribute`; `setActiveAttribute` restores names and pushes no undo |

- B1 needs only `GeometryRole` of A3. B2 needs A3's stage G2, and B3 its stage G3; both are built.
- New tests are run in the Debug preset before a push: the pre-commit gate builds release only, and CI's
  debug builds have caught a test that release let through.
- All of it is wanted before shading networks are edited (strategy step C4), and none of it for milestone 1.

## 7. Claims this design depends on
The first pressure test read the code for the first nine as draft 1 had them, and the second for 10 to 12
(§9).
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
    **Survived** (`api/resolve.cc:119`, `:132`; the callers at `:585`, `:822`, `set_property.cc:237`).
11. A member's undo handler is used before the block type's `setUndo`, and can run a command. **Survived for
    `setValueUndo`** (`set_property.cc:357-365`). **Broke for the other two writes,** which ask no handler:
    §4.4's refusing setter. And the command it runs has to be `RerunSafe`: §4.3.
12. A pointer member can answer with data that isn't the attachment's (the block's own record, say) when the
    members it leads to are all accessors. **Survived** (`api/resolve.cc:113-119`, `:572-575`).
13. A struct and an attachment type may share the name `coredcc.ActiveAttributes`. **Survived:** they are ids
    of different kinds (`api/struct.cc:113`, `lib/attachment.cc:45`).
14. An attachment type needs no `create`. **By reading:** only `core.block.attach` calls it. B1's tests hold
    it.

## 8. The owner's answers (2026-12-03)
The owner took the recommendation on each of the four questions draft 2 asked.
1. **Three members: `uvSet`, `colorSet`, `normalSet`.** `tangent` follows `uvSet`.
2. **The path is `<data block>.activeAttributes.uvSet`.** Objects don't have it.
3. **`core.attribute.setActive` doesn't check that the set exists,** until blocks can list their sets.
4. **A block with one unnamed set still answers a bare role** (A3 §3.2), so a simple block needs no names and
   no active set.

## 9. Pressure test record
Two tests, both 2026-12-03, each by a fresh agent given the plan, the A3 plan and the repositories, and not
the author's reasoning. Both read code and ran nothing. The first was of draft 1, the second of draft 2.

### First test: survived
- Claims 1, 2, 4, 6, 7, 8 and 9 of §7, and claim 5 for blocks coredcc saves.
- Watchers across attach, detach and undo: each moves the epoch, so they read again.
- `core.block.detach` and its undo.
- Attaching inside a command doesn't trip the check on commands that make blocks.
- `scene/` may use `command/`, so the type, the struct and the command can all be in `scene/`.
- The names against `docs/naming.md`.

### First test: broke, and what changed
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

### First test: added from what it found undefined
- "None" as one state: no attachment (§4.1). A newer payload kept opaque (§4.2).
- What the functions return, and for which roles (§4.2).
- The cost of a first set (§4.3).
- Snapshots when the attachment set changes, and a Transient block type (§5).
- The reserved member name, and the audit's new defs (§4.4, §6).
- What a script uses (§4.8).

### Second test: survived
- Claims 10 and 12, and claim 11 for a write with undo.
- The command and the path through run, undo, redo and undo, with and without the attachment.
- A snapshot command with `setActive` as a sub-command, as the executor orders undo and redo today.
- A watcher across attach and detach: it fires once, since values are compared.
- A newer payload: opaque, read as empty, left out of snapshots.
- `retarget`'s stale change lists (a forced fill sets `changedAll`), `tangent` with no `uvSet`, and a set name
  with a colon.
- An append of a file brings attachments as a load does (`lib/io/load.cc:179-214`).
- The names `uvSet`, `colorSet`, `normalSet` and `core.attribute.*` collide with nothing in the three
  repositories.

### Second test: broke, and what changed
- **A script command without `redo` couldn't write the path,** nor run the command as a sub-command: the
  command wasn't `RerunSafe`. → It is (§4.3).
- **The raw setter was undefined.** Without one the member's metadata said read-only; with one that wrote, a
  script's `write` could attach or detach outside the history, after which an earlier snapshot step fails to
  undo and the history below it is dropped. → A setter that refuses (§4.4).
- **A write during a drag on an UberTopo complex changed the name with no undo:** the first test's failure by
  another door, since `writeInteractive` and `ComplexDrag::apply` ask no handler. → The same refusing setter.
- **`create` in the provider** let `core.block.attach` make a block with three empty names, a second "none",
  whose own undo then failed after a later undo had detached it. → No `create` (§4.1).
- **A script object type could set its active set and never read it,** and its host couldn't restore names
  at load without an undo step. → Two TS functions (§4.8).
- **The path and the renderer could name different blocks** for an object type with geometry of its own and
  a data block without. → The command refuses a block without the capability, and redirects nothing (§4.3,
  §5).
- **Writes in a gesture made one undo step each.** → The records fold (§4.3).
- **A host that registered the scene types alone had the member without the command.** → Registered on
  first use (§4.3).
- **§3 said a snapshot's image doesn't record a block's attachments.** It does, and compares them at
  restore; the consequence drawn was right. → Reworded (§5).
- **"In the same undo group"** for renames: a command can't open a group. → A sub-command (§4.7).

### Second test: added from what it found undefined
- How the record holds its block, and its `checkUndo` and `checkRedo` (§4.3).
- An omitted `role` (§4.3). The argument types (§4.2, §4.6).
- `retarget` before `init`, with a bad index, and with the name it has; the flag it needs (§4.6).
- An empty name on a block without the attachment, and an all-empty payload (§4.1, §4.2).
- When a host may call `setActiveAttribute` (§4.2).
- A Transient block's placeholder (§5).

### Still unverified
- Nothing was built or run by either test.
- What draft 3 added: the refusing setter's effect on widgets that read a member's metadata, the fold of the
  command's records, and registration on first use. B1's tests are where they are held.
- Whether UberTopo's layout rename and delete commands exist yet, and whether they have `redo`.
- The cost of resolving each frame.

## 10. For other sessions
- **UberTopo:** until the complex has `serialize`, its host saves the three names (§4.5). The layout rename and
  delete commands run `core.attribute.setActive` as a sub-command (§4.7). A write of
  `<complex>.activeAttributes.*` during `ubertopo.complex.drag` is refused by coredcc (§4.4), so
  `ComplexDrag::apply` sees an error for that path and nothing changes.
- **The block-snapshot plan (stage S2):** a command that changes whether a block has this attachment (a
  first set, or a clear of the last name), run as a sub-command of a snapshot command that lists the block
  or as the next command of its group, leaves the block with another set of attachments than the image has
  (§5).
- **forgedcc:** the renderer resolves names each update and keeps a map from a material's name to a buffer
  attribute (§4.6).

## 11. What building it found
- **B1** (2026-12-03): `scene/active_attributes.h` and `.cc`, with `tests/scene/test_scene_active_attributes.cc`
  and `test_scene_active_attributes_io.cc`.
  - **Claims 10, 11 and 12 hold when run,** not only when read: the accessors find the block by the owner
    from both addresses, a member's handler comes before a block type's own, and the pointer answers for a
    block without the attachment.
  - **What draft 3 added holds too:** the refusing setter leaves the member writable in its metadata; a
    gesture's writes fold into one step, and a cancelled gesture puts the first name back; the member writes
    in a Runtime that only registered the scene's types.
  - **`tests/scene/test_scene_rerun.cc` wants a decision for every built-in with a redo slot,** and tests each
    RerunSafe one under a parent without `redo`. The command is in it. The test document's description of a
    document now includes the active names, so undo and redo are compared on them.
  - **An omitted input is no value at all,** not the def's default: reading `role` or `set` as their type
    aborted. The command reads them as "given or not".
  - **Not tested, and why:**
    - *A write during an interactive command.* It reaches the same setter as a raw write, which is tested.
    - *A block snapshot of a block with names, and a snapshot step followed by a first set.* Both need a
      block type that carries geometry and can be snapshotted, which no test has; the block-snapshot plan's
      stage S2 is where the second matters, and its session was told.
    - *A payload from a newer coredcc.* It needs a file with a higher payload version, which nothing here can
      write. The check is one line (`unread`), read and not run.
    - *The strict Runtime and "twice".* The existing kit tests register the scene's types and commands under
      a strict Runtime, and twice, and they pass.
- **B2** (2026-12-03): `resolveGeometryName` (`scene/active_attributes`), `GeometryBuffers::retarget`, and
  `tests/scene/test_scene_active_resolve.cc`.
  - Built as §4.6 has it. `retarget` sets a flag that `update` reads before its three short ways, and clears
    when it fills everything.
  - The test's renderer is the loop of §4.6: resolve each asked name, retarget, update. It fills again when an
    active set changes and not otherwise, and a block that can say what changed isn't asked.
  - `resolveGeometryName` returns nothing: it can't fail.
- **B3** (2026-12-03): the facades `activeAttribute` and `setActiveAttribute` (`bind/geometry_facades`), their
  TS functions (`bind/ts/geometry.ts`), and a test in `tests/wasm/geometry.test.ts` that runs on both
  backends.
  - The test app's box is the data block: by path it reads, sets with undo and redo, and refuses `write`.
  - A script command without `redo` sets a name in its `exec`, and redo runs the exec again.
  - On a script's own object the command sets and `activeAttribute` reads; a type that gives no geometry is
    refused; `setActiveAttribute` leaves the history as it was.
  - `setActiveAttribute` is Busy inside a slot and while a scene evaluates, as other writes are.
  - **Not tested from a script:** a watcher of the path. The native test has it.
- **The feature review** (2026-12-04, `docs/reports/feature-report-active-attributes-2026-12-04.md`): no
  crash or leak, and nineteen findings at the edges. What changed in the design:
  - **The record keeps the names it changed,** not all three (§4.3 had "the block's three names from before
    and after"). Undo of a UV step wrote over a color a host had set since.
  - **`checkUndo` and `checkRedo` ask only whether the document is there,** and answer HistoryLost when it
    is gone. Asking about an unread attachment broke the rule that a check doesn't read what an earlier
    step of the same redo changes.
  - **A payload of no names is refused,** and so kept unread (§4.1 had it "taken as it comes"): kept as an
    attachment, the undo of a first name removed an attachment that was there before it.
  - **A name with a NUL is refused.** A file can't hold one.
  - **The script `setActiveAttribute` is for a host's own blocks:** refused for a type coredcc saves. It
    was the door the refusing setter had closed.
  - **`retarget` to a name and back costs no fill.**
- **Left for later, and written down:**
  - The tests §11's B1 entry lists as not written.
  - UberTopo's side (§10), which is that session's: its host saving the three names, and its layout rename
    and delete commands running `core.attribute.setActive`.
