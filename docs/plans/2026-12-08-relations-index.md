# Relations index: who references a block, kept current as references change (2026-12-08)

- **Status:** done (2026-12-13): S0-S5 are built, and §10 records what each stage found. The design is
  draft v2, revised after review 1 (§9); v1 was committed as `26224d3`.
- **Verified against:** coredcc master `12d674e`. Line numbers are from that commit. Hosts read (read only):
  `C:\dev\UberTopo` and `C:\dev\forgedcc` as of 2026-12-08.

## 1. Problem

- `core.object.delete` on one object costs 50 us at 400 blocks, 180 us at 1600 and 1.46 ms at 6400 (clang
  release, measured 2026-12-08). Deleting objects one at a time is O(n²).
- Two whole-library walks run on every delete:
  - `DeleteObjects::children` (`scene/transform_commands.cc:422-466`) looks at every Live block to find the
    children of the deleted objects.
  - `deletePreview` (`command/block_commands.cc:31-79`) calls `Library::usersOf`, which rebuilds the whole
    reverse table (`Library::buildRelations`, `lib/gc.cc:13-35`) whenever `epoch_` moved since the last
    build. `epoch_` moves on every `writeRef`, every `noteRefsChanged()`, every `setState`, every record made
    and every sweep, so after any command the next `usersOf` is a full rebuild.
- A third O(n) cost hides in `deletePreview`: for each user of a deleted block it enumerates all of that
  user's references once (`block_commands.cc:61-73`), to learn whether the user holds a `Strong` one. The scene
  is a user of every object, so each delete enumerates every member of the scene. A reverse table without
  reference kinds would not remove this.
- Other whole-library walks that answer "who references X": `strongUserOf`, `strongUsersOf`
  (`lib/lifetime.cc`), `noticeWeakLost` (`lib/gc.cc`), `KeptWorlds::remember` (`scene/kept_worlds.cc`) and
  `listsNaming` (`drive/commands.cc`). §3.3 lists them all.
- The budget case of `test_scene_growth` is stuck at 100/1600 because building 6400 blocks with one delete each
  takes about a minute (`docs/debugging.md`, "CI: `test_scene_growth` fails ...").

## 2. Decisions (owner, 2026-12-08)

- **An index of references maintained incrementally**, not rebuilt on each change. An "epoch split" (a
  separate epoch for references) was considered and rejected.
- **Memory is not a concern.** Blocks are coarse, so the index may keep a per-block copy of each block's
  outgoing references (a forward table) next to the reverse table.
- **OQ1 and OQ11 settled as recommended** (2026-12-08): the two-argument `writeRef` stays through S5 and is then
  removed, once forgedcc and UberTopo have moved; Transformables whose parent isn't a reported reference are found
  through the fallback set of §4.7.

## 3. What exists today

### 3.1 The cache and its audit

- `Relations` is `Map<BlockIdKey, Vector<BlockHandle>>`: canonical target id to its users
  (`lib/library.h:405`). It lives in `relations_`, valid while `relationsEpoch_ == epoch_`
  (`library.h:475-476`).
- `buildRelations` (`gc.cc:13-35`) runs `forEachRef` over every record that isn't Doomed (`Library::forEach`,
  `library.h:115-123`), skips null cells, keys by `keyOf(clients_.canonical(cell.target))`, and appends each
  user once. Users come in pool order, which is ascending handle index (`base/handle_pool.h:148-156`).
  Reference kinds are dropped.
- So the table holds Live, InHistory, Detached and Placeholder users; readers filter by state themselves.
- `usersOf` (`gc.cc:37-51`) rebuilds when the epoch moved. A build that fails (a foreign provider threw) is
  not cached (`relationsEpoch_ = 0`), but `relations_` is left partly built and is still read.
- The audit (`gc.cc:107-120`): with `audit_` on (the default in debug builds, `library.cc:62-66`), `collect()`
  builds a fresh table and fails with Internal ("a reference was written without Library::writeRef or
  noteRefsChanged") if it differs. It only runs when the cache is current (`relationsEpoch_ == epoch_`), so
  a stale cache that nobody read since the last change is never checked.
- The epoch is also read outside the relations: `Scene::objects`, `Scene::selected`, `Scene::indexOf`
  (`scene/scene.cc:55-60, 90-113, 350-365`), `DriverList::graphs` (`drive/driver_list.cc:78-96`), and graphs and
  `evaluateScene` (`docs/embedding.md:204-206`). The epoch's behavior must not change.

### 3.2 How `forEachRef` enumerates (`lib/library.cc:468-514`)

The index must agree with exactly this enumeration, because the audit compares it with a fresh build.

- **The data's references** (`forEachDataRef`, `library.cc:468-489`):
  - if `dataState()` is Placeholder (`block.h:247-251`: for InHistory and Doomed records, the state it was
    deleted in), the rows of `placeholderData_.refs`, null rows and repeats included;
  - otherwise the provider's `forEachRef`, if the type has a provider; a sticky error raised inside becomes
    an Internal status (`forEachRefWith`, `library.cc:448-466`).
  - It doesn't look at `state_` otherwise: InHistory, Detached and Doomed records enumerate their data.
- **The slots** (`slots_`, `library.cc:496-498`).
- **The attachments** whose provider has `forEachRef` (`library.cc:499-505`).
- **The opaque attachments' ref tables** (`library.cc:506-512`).
- Null cells are visited; the relations skip them. One block may reference one target many times.
- What the in-repo providers report:
  - Object: `parent`, `data`, and the refs of `file_->fields`, plus those of `file_->unread` only while the file
    data is of the current transform type (`scene/object.h:144-154, 189-192`).
  - Scene: every member cell (`cells_`, OptStrong), the active cell (Weak), the selection (Weak), and the refs of
    unread fields (`scene/scene.h:191-204`).
  - DriverList: its cells (`drive/driver_list.h:66`, `driver_list.cc:215-219`).
  - GraphDef: for each node, `group_` (group and foreach nodes only), `refs_`, and the refs of `extras_`
    (`graph/def.cc:645-660`).
  - ForeignObject: its parent cell only (`bind/foreign_object.cc:175-180`).
  - Hosts: UberTopo's `ComplexProvider` reports none (`ubertopo/dcc/complex_block.h:274`); forgedcc's renderkit
    reports camera, light and material refs, and the attachments `SceneView` (camera) and `MaterialSlot`
    (material) (`kits/renderkit/src/camera.cc:97, 168`, `light.cc:84`, `material.cc:127`, `slot.cc:57`).

### 3.3 Readers that walk the whole library to answer "who references X"

| Reader | Where | Callers | What it needs from an index |
|---|---|---|---|
| `usersOf` (via `buildRelations`) | `gc.cc:37-51` | `deletePreview` (`block_commands.cc:52`) | users of one target, in handle order |
| `deletePreview`'s per-user scan | `block_commands.cc:61-73` | `core.block.delete` exec and redo (`block_commands.cc:293, 345`), `DeleteObjects` (`transform_commands.cc:473`) | whether a user holds a `Strong` (exactly) ref to the target |
| `strongUserOf` | `lifetime.cc:97-113` | `releaseOneDoomed` (`lifetime.cc:231`) | any non-InHistory user with a `Strong` ref |
| `strongUsersOf` | `lifetime.cc:115-138` | `destroyFromHistory` (`lifetime.cc:154`) | per block, the first non-InHistory `Strong` user in pool order (it names it in the error) |
| `noticeWeakLost` | `gc.cc:174-219` | `destroyBlocks` (`gc.cc:228`), `doom` (`lifetime.cc:197`) | users with a `Weak` ref to a dying block, then their hooks |
| `DeleteObjects::children` | `transform_commands.cc:422-466` | `DeleteObjects::exec` (`transform_commands.cc:477`) | Live Transformables whose parent is a deleted block |
| `KeptWorlds::remember` | `kept_worlds.cc:36-64` | `SetParent` (`transform_commands.cc:193`), `SetTransformType` (`:299`), `DeleteObjects` (`:483`) | Live Transformables below a set of objects |
| `listsNaming` | `drive/commands.cc:76-89` | driver commands (`drive/commands.cc:169, 256, 269`) | Live DriverLists that reference a graph |

- `collect()`'s mark phase (`gc.cc:122-153`) walks everything by nature and stays as it is.
- Walks that are type or state queries, not reference queries, are out of scope: `DriverList::allLists`
  (`driver_list.cc:62-76`), `SceneDrivers::State::scanLists` (`drive/sync.cc:104-120`), `resolvePlaceholders`
  (`lib/io/load.cc:289`), the save's walks (`lib/io/save.cc:220-265`), the test app's (`testapp/host.cc:154, 166`,
  `testapp/items.cc:101`), and `validate`.
- `Ancestry` (`scene/state_cache.h:47-76`) walks up from given objects and is not a whole-library walk.
- `DuplicateObjects` with `children` walks every member of the scene (`scene/duplicate_commands.cc:139-150`):
  O(scene), not a library walk. Out of scope; noted as a follow-up.
- `children()` and `KeptWorlds::remember` also answer a question the relations can't always answer: today they
  ask every Live block whether it is Transformable and who its parent is, through the interface, so they find
  children whose parent isn't a reference at all (§4.7, C7).

### 3.4 Every way a block's outgoing references change

Who reports each change today, and how the owner (the block whose `forEachRef` reports the cell) would be named.

**A. Library calls that change a block's reference storage** (owner known: the call takes the handle)

| Call | Where | Today |
|---|---|---|
| `writeRef(RefCell &, BlockId)` | `library.cc:368-379` | epoch. **Takes no owner.** |
| `setSlot` (may also change the kind) | `library.cc:388-415` | epoch |
| `removeSlot` | `library.cc:431-446` | epoch |
| `relinkRef` / `unlinkRef` (placeholder or opaque ref table row) | `placeholder.cc:78-105`, `library.h:221-224` | epoch |
| `attach` | `library.cc:595-619` | epoch |
| `detach` | `library.cc:621-637` | epoch |
| `attachOpaque` | `library.cc:670-688` | epoch |
| `detachOpaque` | `library.cc:649-668` | epoch |
| `adoptData` (data appears; or is severed and destroyed when `keep` is false) | `library.cc:706-729` | epoch |

**B. Records and states** (owner known)

| Change | Where | Effect on the enumeration |
|---|---|---|
| `addRecord` (from `create`, `createWithId`, `reviveAs`) | `library.cc:100-116` | a new user; `clientData` may already hold refs |
| `addPlaceholder` | `placeholder.cc:22-46` | a new user with `placeholderData_.refs`; sets `state_` directly after `addRecord` |
| MissingBlock filled in place: `adopt` | `adopt.cc:58-85`, from `library.cc:160` | Placeholder rows → the provider's refs |
| `unadopt` | `adopt.cc:108-149` | `b` goes back to Placeholder with the old rows, slots and attachments; the data moves to a new Doomed record |
| `readopt` | `adopt.cc:151-202` | the reverse; the Doomed record is freed |
| `markDeleted`, `restoreFromHistory` | `library.cc:246-274` | none (the data state stays) |
| `onHostDestroyed`, `onHostRestored` (`hostChanged`) | `library.cc:286-327` | none in coredcc's providers; a host provider may report differently once its data is gone |
| `renormalizeIds` (a record's own id re-keyed after an alias appears) | `library.cc:197-230` | none for the record's refs; see §4.6 |
| `doom` (InHistory → Doomed) | `lifetime.cc:191-208` | leaves the relations (Doomed isn't enumerated) |
| `releaseOneDoomed` (Doomed → InHistory) | `lifetime.cc:222-250` | comes back |
| `destroyBlocks` (from `collect`, `destroyFromHistory`, `releaseOneDoomed`, `~Library`, `LibraryFiller::destroy`) | `gc.cc:221-260`; `library.cc:69-75`; `fill.cc:147-150` | leaves; phase 1b severs the garbage's cells directly (`gc.cc:231-236`) |
| Detached blocks | — | enumerated like Live (`library.cc:475-477`) |

**C. Load, append, duplicate, assign** (all inside a `LibraryFiller::Scope`, `loading_` set, except assign)

| Change | Where | Owner |
|---|---|---|
| `LibraryFiller::addRecord` (new placeholder, or refill of a MissingBlock) | `fill.cc:78-100` | the handle |
| `addSlot`, `addOpaque` (no epoch bump of their own) | `fill.cc:102-124` | the handle |
| `addAttachment`, `readAttachment` | `fill.cc:126-130, 286-324` | the handle; `readAttachment` takes only `Datablock &`, so its caller marks |
| `fillAttachments` rewrites `opaque_` (read ones leave it, failed ones stay) | `fill.cc:326-349` | the handle it is given |
| `setData` / `read` / `fill` (payload read into the record) | `fill.cc:196-284` | the handle |
| `makeMissing` (MissingBlock placeholders) | `fill.cc:366-387` | `addPlaceholder` |
| `placeRefs` (remaps a parsed file's rows) | `io/plan_ids.cc:285-310` | none: the rows aren't in a record yet |
| Duplicate: slots, opaque attachments copied | `duplicate.cc:162-169` | `copy.to` |
| Duplicate: attachments copied (`finish`) | `duplicate.cc:173-196` | `c.to` |
| Duplicate: `remapAll` rewrites every copy's cells, then `noteRefsChanged()` | `duplicate.cc:198-214` | `made_` |
| `assignPayload`, `assignAttachmentPayload` (snapshot restore) | `assign.cc:140-159, 180-209` | `h`; the caller notes (below) |

**D. The 17 `noteRefsChanged()` calls in `source/`**, after data changed in place

| # | Where | What changed | Can it name the owner? |
|---|---|---|---|
| 1 | `api/resolve.cc:820` | a Pointer member's `set` (safety net; the setter may write the cell itself) | yes: `rp.canonical.owner` (Block kind; a Runtime owner has no relations) |
| 2 | `api/resolve.cc:925` | a Value member whose def holds pointers (`BagRefs`) | yes: same |
| 3 | `command/block_snapshot.cc:369` | blocks restored by `assign` | yes: each restored `h` |
| 4 | `command/snapshot_undo.cc:169` | a host's opaque snapshot was restored | **no**: the blob doesn't say what it touched |
| 5 | `drive/driver_list.cc:124` | `insertCell` appended a cell | not today: `DriverList` methods get only `Library &`; callers know the list's handle |
| 6 | `drive/driver_list.cc:141` | `remove` dropped cells | same |
| 7 | `graph/def.cc:568` | `typeAdded`: `matchParamRefs` added param cells | yes: `self_` |
| 8 | `graph/def_edit.cc:200` | a node restored, with its extras' refs | yes: `self_` |
| 9 | `graph/def_edit.cc:239` | `removeNode` | yes: `self_` |
| 10 | `graph/def_edit.cc:935` | `setExtras` (restore) | yes: `self_` |
| 11 | `lib/duplicate.cc:213` | `remapAll` | yes: `made_` |
| 12 | `scene/object.cc:486` | `writeTransformType`: which `unread` refs are reported | yes: `object` |
| 13 | `scene/object.cc:539` | `writeParent` → `setParentId` wrote the cell directly | yes: `object` |
| 14 | `scene/object_struct.cc:137` | the `parent` Pointer member's `set` → `setParentId` | yes: `p.owner.block` |
| 15 | `scene/scene.cc:205` | `Scene::removeMany` dropped cells | not today: `Scene` methods get only `Library &`; callers (`SceneOf::handle`) know it |
| 16 | `scene/scene.cc:337` | `Scene::prune` dropped cells | same |
| 17 | `scene/scene.cc:379` | `Scene::setSelection` replaced the selection | same |

**E. The 18 two-argument `writeRef` calls in `source/`**, and the owner each would pass

| Where | Cell | Owner |
|---|---|---|
| `command/set_property.cc:281` | a Pointer member's cell (undo of a link to a non-Live block) | `rp->canonical.owner` |
| `drive/driver_list.cc:115` | a local cell, then appended | the list's handle (new parameter) |
| `graph/def_edit.cc:194, 198` | a restored node's ref cells and `group_` | `self_` |
| `graph/def_edit.cc:384` | an existing param cell | `self_` |
| `graph/def_edit.cc:392` | a local cell, then appended to `refs_` | `self_` |
| `graph/def_edit.cc:512, 960` | `group_` (`setGroup`, `restoreRef`) | `self_` |
| `scene/membership_commands.cc:506` | the scene's active cell (`SetActive`) | `s->handle` |
| `scene/membership_commands.cc:742` | a new object's `data` cell | `*h` |
| `scene/membership_commands.cc:774` | the scene's active cell (`NewObject::chosen`) | `s.handle` |
| `scene/object_struct.cc:37` (`setCell`) | an object's cell, from a Pointer setter | `p.owner.block` (callers have `p`) |
| `scene/scene.cc:127` (`Scene::add`) | a local cell, then appended | the scene's handle (new parameter) |
| `scene/scene.cc:235` (`putBack`) | local cells, then spliced in | same |
| `scene/scene.cc:313` (`addMany`) | local cells, then appended | same |
| `scene/scene.cc:616, 624` | the active cell (`activeObject` setter) | `p.owner.block` |
| `testapp/items.cc:92` | an item's pointer cell | `self.owner.block` |

- Tests: 86 `writeRef` calls, 41 `noteRefsChanged` calls, 58 `usersOf` calls under `tests/`.
- Hosts (source only; build trees excluded):
  - forgedcc: `writeRef` at `kits/renderkit/src/camera.cc:246, 255` (owner: the scene with the `SceneView`
    attachment, `ctx.scene()` / `lib.find(scene)`) and `slot.cc:136, 145, 224` (owner: the block with the
    `MaterialSlot`, `*t` / `lib.find(target)` / `self.owner.block`). It also sets `camera.target` and
    `material.target` directly on data it then attaches (`camera.cc:239`, `slot.cc:129`), which `attach` covers.
  - UberTopo: `writeRef` in two tests (`tests/dcc/pick_fixtures.h:95`, `tests/dcc/test_dcc_spatial.cc:652`;
    owner: the object).
  - **Neither calls `noteRefsChanged`** (grep of all their sources, 2026-12-08). The brief expected they did.

**F. Cells written directly, reported by the caller**

| Write | Where | Reported by |
|---|---|---|
| `Object::setParentId` | `object.cc:84-88` | D12/D13/D14 |
| `ForeignObject::setParentId` | `foreign_object.cc:88` | same callers |
| `BagRefs::store`, `reset` | `bag_refs.cc:128-186` | D2, or the host (`docs/embedding.md:418`) |
| Payload readers (`takeRef`, `takeRefs`, `DriverList::readFrom`, `BlockReader`) | `scene/payload_fields.cc:48`, `scene/scene_io.cc:67`, `driver_list.cc:175`, `lib/block_io.cc:179-283` | C (load, duplicate) or D3 (assign) |
| Severing before a destroy | `gc.cc:231-236`, `library.cc:718-721`, `fill.cc:18-22, 316` | the destroy itself |
| `SetProperty`'s undo through a `ValueAccessor::Stored::restore` | `command/set_property.cc:268-273` | nobody: `restore` then `written()`, no ref report. Latent: `ApiRegistry::add` refuses `save` on a member whose def holds pointers (`api/struct.h:52-60`) |

- **Nothing enforces any of this.** Public mutable accessors hand out cells: `Scene::activeCell()`
  (`scene.h:106-109`), `Library::data()` and `Library::attachment()` (the client's data), and the mutable
  `RefCell &` that `forEachRef` passes to its visitor. C6 ("a Scene's cells change only through its methods") is a
  contract, not a guarantee; the audit is what checks it.

**G. Undo that the host drives**

- `SnapshotUndo::restore` (`command/snapshot_undo.cc:147-172`): D4.
- `DelegatedUndo` (`command/undo_strategies.h:22-75`): the host's undo and redo callbacks. coredcc reports nothing;
  a host that changes refs there must report them itself.

### 3.5 Places where references may change with no report at all (pre-existing)

Status after review 1 (read the code; no failing test written yet; S1 and S2a add the tests):

| Gap | Status |
|---|---|
| Client aliases | confirmed; narrow. A debug `collect()` then fails "the relations cache is stale" |
| Block snapshot and attachment refs | confirmed in code; latent (no such attachment type) |
| `Object::writeChannels` drops `unread` | confirmed in code (`object.cc:73-81`); whether a ref can be there is unconfirmed |
| `Object::resolve` | confirmed in code; depends on the host's `upgrade` |
| `usersOf` during sweep or load | confirmed: no `busy()` check |
| `keyOf(t->id_)` not canonical | confirmed (`gc.cc:49`) |

- **Client aliases don't invalidate the relations.** `ClientRegistry::add` bumps only `generation_`
  (`lib/registry.cc:42-48`). `renormalizeIds` bumps the epoch only when it re-keys a record (`library.cc:227`).
  `usersOf` checks the epoch alone (`gc.cc:43`). A cell naming `old:x` (an alias registered later) whose block
  has a record `new:x` is keyed under `old:x` until something else moves the epoch, and `usersOf(new:x)` misses
  it. Scene's own index checks the generation (`scene.cc:36-38`), so the pattern is known.
- **Block snapshot restore compares only the data's refs.** `refsOf` uses `forEachDataRef`
  (`block_snapshot.cc:56-64`), but `assignAll` also restores attachments (`block_snapshot.cc:254-260`). An
  attachment whose refs change in a restore is not reported. Latent: no attachment type today has both
  `forEachRef` and `assign` (ActiveAttributes has `assign` and no refs; forgedcc's `SceneView` and
  `MaterialSlot` have refs and no `assign`).
- **`Object::writeChannels` drops `unread`** (`object.cc:74-79`) when the file data is pending (the transform
  type wasn't known at load). `unread` cells are reported (`object.h:151-153`) and may hold refs (an entry a newer
  build wrote in the channel section, `object_io.cc:133-143`). `writeTransform` (`object.cc:455-467`) reports no
  ref change. Suspected; whether such an entry can carry refs needs a test.
- **`Object::resolve`** (`object_io.cc:224-238`), reached from the const `Object::read` (`object.cc:66-68`),
  rewrites `unread` through the type's `upgrade`. No report. Every reader that calls `readObject` can trigger it,
  including `children()` and `KeptWorlds` today (they read every Live object) and after S4 (they read candidates).
  §4.7 moves it out of the const read.
- Not a staleness bug, but a hazard: `usersOf` called during a sweep or load rebuilds through the providers,
  on half-destroyed or half-read data (`gc.cc:43-48`).
- `usersOf` looks up `keyOf(t->id_)` (`gc.cc:49`), not the canonical id. They differ only for a record that
  `renormalizeIds` couldn't re-key (`library.cc:213-221`, which already sets a sticky error).

## 4. Design

### 4.1 What the index holds

A new class `detail::RelationsIndex` in `lib/relations.h` and `lib/relations.cc`, owned by the Library. It
replaces `relations_`, `relationsEpoch_`, `Relations` and `sameRelations`.

- **Forward table:** per indexed block (by handle index, with the generation to catch reuse), a map from
  canonical target key (`BlockIdKey`) to `RefCounts { uint32_t strong, optStrong, weak; }`: how many cells of
  each kind the block's `forEachRef` reports for that target. Plus a `dirty` flag.
- **Reverse table:** canonical target key to the set of users (`Map<BlockHandle, char>`). The counts live only in
  the forward table, so the two can't disagree on them; the reverse table says only who.
- **Dirty list:** handles whose forward table must be rebuilt by enumerating them (§4.5).
- **`full_`:** everything must be rebuilt (no-argument `noteRefsChanged()`, the two-argument `writeRef`, a
  client generation change, the first use).
- **`generation_`:** the `ClientRegistry` generation the keys were made under (§4.6).
- **`settling_`** and a queue of reports made while it is set (§4.5).
- **The Transformable fallback set** (§4.7): blocks whose parent may not be a reported reference.
- **Stats** for tests: full builds, block rescans, cells enumerated, deltas applied.
- Kinds are kept because the readers need them: `deletePreview` and `strongUserOf(s)` test `Strong` exactly,
  `collect` treats `Strong` and `OptStrong` as strong, `noticeWeakLost` wants `Weak`.

### 4.2 Which blocks are in it

- **Every record that isn't Doomed**, whatever its state: the same set `buildRelations` covers. Readers keep
  filtering by state, as they do now. Reasons: the audit compares like with like, InHistory users matter to
  `noticeWeakLost` and `collect`, and a state change (delete, undo) then costs nothing.
- State changes touch the index only where the enumeration changes:
  - into Doomed (`doom`): the block's forward entries leave the reverse table;
  - out of Doomed (`releaseOneDoomed` → InHistory): dirty;
  - `dataState()` crossing Placeholder (`adopt`, `unadopt`, `readopt`, `LibraryFiller::fill` and `setData`):
    dirty;
  - `onHostDestroyed`, `onHostRestored`: dirty (a host provider may report differently while its data is gone;
    one block, cheap);
  - `markDeleted`, `restoreFromHistory`: nothing.
- `setState` (`library.h:412-417`) does this from the old and new state, so no caller can forget; `hostChanged`
  marks dirty explicitly. Records made Doomed directly (`unadopt`'s kept record, `adopt.cc:121-127`) are never
  indexed.

### 4.3 Reporting changes: the API

Every reference change is reported with its owner, by one of:

- **`Status writeRef(BlockHandle owner, RefCell &cell, BlockId target)`**: for a cell that `owner` reports now.
  Applies a delta: one fewer of (old target, kind), one more of (new target, kind). O(1).
- **`Status initRef(RefCell &cell, BlockId target)`**: sets a cell that no block reports yet (a local about to be
  appended). Canonicalizes and caches like `writeRef`; changes nothing in the index and doesn't move the epoch.
  The `noteRefAdded` that follows the append moves it.
- **`void noteRefAdded(BlockHandle owner, const RefCell &cell)`** after a cell joined `owner`'s enumeration, and
  **`void noteRefRemoved(BlockHandle owner, const RefCell &cell)`** with the value it had when it left. O(1).
  For containers that append and remove cells (Scene, DriverList, a graph node's `refs_`).
- **`void noteRefsChanged(BlockHandle owner)`** and **`noteRefsChanged(std::span<const BlockHandle>)`**: the
  block's refs changed in ways the caller won't itemize. Marks it dirty; the next read enumerates it (§4.5).
  O(1) now, O(refs of the block) later.
- **`void noteRefsChanged()`** (kept): anything may have changed. Sets `full_`. For hosts, for
  `SnapshotUndo::restore`, and for bulk changes. Its documentation says what it costs.
- **Every report form moves the epoch** — `writeRef(owner, ...)`, `noteRefAdded`, `noteRefRemoved` and both
  `noteRefsChanged` forms — as the writes they replace do today. The epoch has other readers (§3.1):
  `Scene::objects` rebuilds its member list only when the epoch moved (`scene.cc:90-113`), and
  `test_scene_mixed.cc:666` adds 20000 members relying on each `add` moving it. The bump of the `noteRefsChanged`
  forms stays deferred through `runOrDefer`.
- **The two-argument `writeRef(RefCell &, BlockId)` stays for now, as a slow path**: it writes and sets
  `full_`. Every in-repo caller moves to the owner form (§4.10). forgedcc and UberTopo move in their own sessions.
  Removing it is OQ1.
- **Delta rules:**
  - A delta for an owner that is dirty, or while `full_` is set, is dropped: the rescan sees the final state.
  - A delta for an owner that isn't indexed (Doomed, gone, a null handle) is dropped.
  - A delta checks the client generation first. If an alias was registered since the tables were keyed, the delta's
    canonical key may differ from the one in the forward table, which would look like an underflow. On a mismatch
    the delta sets `full_` and is dropped.
  - While `settling_` is set, deltas and marks are queued and applied when the settle ends (§4.5).
  - A delta that would take a count below zero means the forward table was already wrong: the owner becomes
    dirty, and with the audit on the Library remembers "a reference of 'name' changed without a report" for the
    next audit. This localizes missing reports to the block that had one. A full rebuild clears remembered
    underflows: the tables they were measured against are gone.
- Library-internal changes (§3.4 A, B) use deltas where the Library knows the cell: `setSlot` (old kind and
  target out, new in), `removeSlot`, `relinkRef`. `attach`, `detach`, `attachOpaque`, `detachOpaque`,
  `adoptData` and `addRecord` mark the block dirty (OQ9 asks whether attachments should be deltas).
- `LibraryFiller` marks every handle it touches dirty (`addRecord`, `addSlot`, `addOpaque`, `addAttachment`,
  `setData`, `read`, `fill`, and `fillAttachments` for `readAttachment`'s block). A load of n blocks then costs one rescan each at the next read,
  the same as one full build.

### 4.4 Granularity: deltas and rescans, both

- **Rescanning a block when it is noted** is simple and always right: it asks the provider, which is the source
  of truth. But a Scene holds every member in one block: `cells_` (OptStrong), the active cell and the selection
  (Weak), and unread fields (`scene.h:191-204`). A rescan of the scene is O(n).
- **How membership is edited today:**
  - `Scene::add`, `addMany` and `putBack` set local cells with `writeRef`, then append or splice them into
    `cells_` (`scene.cc:115-137, 209-292, 294-319`). Single-cell writes, but not of cells in the block.
  - `removeMany` and `prune` remove cells with no write at all, then call `noteRefsChanged()` (`scene.cc:205,
    337`).
  - `setSelection` replaces the whole selection, then `noteRefsChanged()` (`scene.cc:367-380`).
  - The active cell is written in place with `writeRef` (`membership_commands.cc:506, 774`, `scene.cc:616-624`).
- So per-block rescans alone would make adding n objects, or "select one, delete it" n times, O(n²) again, through
  the scene. **Recommendation:** deltas for the cells a caller can name (Scene, DriverList, GraphDef's single
  cells, Library storage), and rescans for everything else. Rescans are the safety net and the default for
  hosts; deltas are the fast path where a block holds many cells.
- Costs after the change: `Scene::add` O(1); `removeMany` O(k) deltas (its own loop is still O(n), as today);
  `prune` deltas for what it drops (O(n) loop, as today); `setSelection` O(old + new selection); active writes
  O(1); an object rescan O(its few cells).

### 4.5 Flushing: when rescans run

- Rescans are lazy. **`settle()`** runs before a reader reads: if `full_` or the client generation moved, rebuild
  everything; otherwise, for each dirty handle that still names an indexed record, enumerate it with
  `forEachRef`, diff the new counts against the forward table, add or remove the user in the reverse table
  for each target that appeared or vanished, and replace the forward table.
- **Not while busy.** A public reader during a sweep, load, save or duplication (`busy()`) reads the index as last
  settled and doesn't call providers. Today it rebuilds through providers on half-made data (§3.5).
- **Internal settle points:** before `collect()` sets `collecting_` (for the audit), and at the start of
  `destroyBlocks` and `doom`, before `sweeping_` is set, so that `noticeWeakLost` reads current references.
- **Removal at destroy** uses the forward table, not an enumeration: phase 1b has severed the cells by then. It
  needs no settle to be consistent: the reverse table is derived from the forward table, so removing a block by its
  forward table removes exactly the reverse entries it has, even if that table is stale.
- **Re-entry during a settle.** A settle calls providers' `forEachRef`, and a provider may call back in: read
  the relations, write or note a ref, or drop a pin. Dropping the last Host pin runs `unpin` → `releaseDoomed` →
  `releaseOneDoomed` → `strongUserOf` (`lifetime.cc:33-51, 210-231`), a reader. Tests hook `forEachRef`
  (`tests/lib/thing_fixture.h:57-60`). So the settle sets `settling_`, and while it is set:
  - reports (deltas, dirty marks, `full_`) go to a queue, applied in order when the settle ends;
  - readers answer from the index as last settled, without settling again;
  - `releaseDoomed` is deferred until the settle ends, as it already is while busy (`lifetime.cc:212`).
- **A rescan that fails** (a provider raised a sticky error) leaves the block's old forward table and keeps it
  dirty. The sticky error stands, as today. Readers get the old answer for that block; today they get a partly
  built table.
- **Why `noteRefsChanged` defers, and what that means here.** It has used `runOrDefer` since the lib module's
  first commit (`7c6fbcf`); `runOrDefer` defers while `sweeping_` or `loading_` (`library.cc:89-96`). No comment
  gives a specific reason; it follows the rule that void mutations are deferred during a sweep, load, save or
  duplication (`library.h:35-38`). For the index, a dirty mark calls no provider, so it is safe at any time and is
  made at once. A mark for a block that the same sweep destroys is dropped by the generation check. Only the
  epoch bump stays deferred, to keep the epoch's behavior.
- `~Library` turns the index off before its `destroyBlocks`.

### 4.6 Canonical ids and client aliases

- The canonical mapping can change: `ClientRegistry::add` with aliases (`registry.cc:42-48`), for a plugin
  registered after a file that used its old name was loaded. Keys made before then are stale.
- The index stores the generation it built under. `settle()` compares it with `clients_.generation()`; on a
  change it runs `renormalizeIds()` and then a full rebuild. Aliases are registered rarely (at plugin load), so
  this is cheap overall. This also fixes the first gap of §3.5.
- Deltas compute the canonical key when applied and check the generation first (§4.3): a delta made after an
  alias appeared, against tables keyed before it, sets `full_` instead of applying.
- Readers look up `keyOf(canonical(target id))`, not `keyOf(t->id_)`.

### 4.7 Readers

- **`usersOf(target)`** keeps its signature. Users come sorted by handle index, which is today's pool order
  (`handle_pool.h:148-156`), so callers see the same order.
- **New: `Vector<RefUse> usesOf(BlockHandle target) const`**, `RefUse { BlockHandle user; RefCounts counts; }`,
  in the same order. Public, because `deletePreview` and the scene commands are outside lib.
- **`deletePreview`:** for each user from `usesOf`, `counts.strong > 0` replaces the per-user enumeration
  (`block_commands.cc:61-73`). O(users of the deleted blocks).
- **`strongUserOf(id)`:** the first user of `id` with `strong > 0` that isn't InHistory.
- **`strongUsersOf(blocks)`:** the same per block, first in handle order, so the error names the same user.
- **`noticeWeakLost(lost)`:** the users with `weak > 0` of any dying id, minus the dying, in handle order. For each,
  the existing per-user code runs unchanged (the provider hook, then each attachment's hook), because the hooks
  are called once per hit cell and data hits and attachment hits go to different hooks. Cost: O(weak users that
  have a hook × their refs), not O(library).
- **A Transformable's parent is not always a reference** (C7 broke in review 1). `test.Host`
  (`tests/scene/scene_doc.h:61`) keeps its parent as a plain id and reports no refs, and `Library::setOverride`
  or a provider's `queryInterface` can make any block Transformable with any parent
  (`test_scene_transforms.cc:582-600`: a `Parented` override on `h` names `mid` as parent, and deleting `mid` must
  fail with "'h': no"). Today's walks find these because they ask every Live block. forgedcc and UberTopo implement
  no Transformable.
- **So the two scene readers use the index plus a fallback set**, which they always scan as well:
  - **Declared types:** a block type whose Transformable keeps its parent in a reported reference says so when
    it registers (a flag beside its Transformable registration; Object and ForeignObject set it). Its blocks are
    found through the index.
  - **The fallback set:** Live blocks that may be Transformable but aren't covered by a declaration: blocks with a
    Transformable override, blocks of a type with a Transformable implementation that isn't declared, and blocks of
    a type whose provider has `queryInterface`.
  - To keep the fallback cheap the Library keeps two small generic indexes, maintained where records are made,
    filled, unadopted, doomed and destroyed: blocks by type, and the blocks that have overrides (`setOverride`,
    `clearOverride`). The scene code forms the fallback from them: O(fallback), which is O(1) for a library of
    coredcc Objects and O(n) only for undeclared types, as today.
  - The alternative is to require every Transformable to report its parent, and rewrite `test.Host` and
    `Parented`; that is OQ11.
- **`DeleteObjects::children`:** the candidates are the users of each deleted block plus the fallback set, kept
  if Live, not deleted, and Transformable with `setParentId`, sorted by handle index (today's order before the
  depth sort). The existing loop then runs over them, so `parentOf`, `Ancestry` and the depth sort decide exactly as
  before.
- **`KeptWorlds::remember`:** a breadth-first walk down from `changing` along "user whose `parentOf` is this
  block", plus every fallback block; Live Transformables only; sorted by handle index; then the existing
  `Ancestry::place` filter. Every object with an ancestor in the set is reachable through the index or is in the
  fallback, and the filter still decides, so the result is the same.
- **Reading objects must not change refs unreported.** Both readers call `readObject` → `Object::read`, which can
  run `Object::resolve` and rewrite `unread` (§3.5). `Object::read` is const and doesn't know its block. The
  resolve moves to `readObject` (which has the Library and the handle): it resolves a pending object and marks the
  block dirty. A dirty mark is O(1) and safe at any time outside a settle (and queued inside one), so a reader can
  make it; the parent cell isn't affected, so the reader's candidates stay right.
- **`listsNaming(graph)`:** the Live DriverList users of the graph, in handle order, then `placesOf` as now.
- **`collect()`** keeps its mark phase.

### 4.8 The audit

- **`Status auditRelations() const`** (public): settles, builds a fresh index from scratch with the same
  enumeration over every non-Doomed record, and compares forward tables (per block, per target, per kind) and
  reverse sets. It also checks that the incremental index's reverse table matches its own forward tables. A
  difference is Internal, naming the block and a target: "a reference of 'X' to 'Y' changed without writeRef(owner,
  ...) or noteRefsChanged(owner)". A remembered delta underflow (§4.3) is returned first.
- **`collect()`** runs it whenever `audit_` is on, not only when the cache happens to be current.
- **Test fixtures** run it after each command, undo and redo (`CommandDoc::ok`, `undo`, `redo` in
  `tests/scene/command_doc.h`, and the graph edit fixture). A missing report then fails the test of the command
  that skipped it, not a later `collect()`.
  - In every build, not only debug: the pre-commit gate builds `native-clang-release`, with `NDEBUG`, where
    `audit_` is off by default (`library.cc:62-66`). The fixtures turn it on explicitly, as
    `tests/graph/edit_fixture.h:108` and `tests/lib/io_fixture.h:247` already do.
  - They audit only while `auditsRelations()` is true: `test_scene_growth.cc:51`, `test_command_many.cc:249` and
    the benches turn it off, and must stay unaudited.
- The fresh build and the incremental rescans share the enumeration; what the audit checks is the reporting
  (deltas, notes, state hooks), which is what can go wrong.

### 4.9 Threading

- Main thread only, as the Library already is ("Not thread-safe", `library.h:31-34`; pins "Main thread only",
  `library.h:163-165`). `usersOf`'s only caller is `deletePreview` (commands); `strongUserOf(s)` and
  `noticeWeakLost` are private and run in lifetime code. The BVH's parallel build (`bvh/parallel.h`) and graph
  payloads don't call the Library's relations. Readers settle a `mutable` index from `const` methods, as
  `usersOf` does today.

### 4.10 Converting the call sites

- D1, D2 (`resolve.cc`): `noteRefsChanged(find(owner.block))` for a Block owner; nothing for a Runtime owner.
  D1 stays as a safety net even when the setter used the owner form; for a scene owner it costs a rescan of the
  scene (OQ2).
- D3 (`block_snapshot.cc`): `noteRefsChanged(h)` for every block that `assignAll` touched, unconditionally. Drops
  the `refsOf` comparison, and with it the attachment gap of §3.5.
- D4 (`snapshot_undo.cc`): stays `noteRefsChanged()` (OQ3).
- D5, D6 and E `driver_list.cc:115`: `DriverList::insert`, `insertCell` and `remove` take the list's handle;
  `initRef` + `noteRefAdded`, and `noteRefRemoved` for each removed cell.
- D7-D10 and E `def_edit.cc`: GraphDef names its owner as `lib->find(self_)`, checked to be a record whose data is
  this def (`clientData() == this`); otherwise (no block, or the def lives in a Doomed record) no report is needed,
  because no indexed block reports these cells. `group_` is reported only for group and foreach nodes
  (`def.cc:648`), but `restoreRef` with an empty param writes it for any node (`def_edit.cc:957-961`): its report
  is made only when the node is of one of those types, or the delta would count a cell that is never enumerated.
  Single cells use `writeRef(owner, ...)`; the local at
  `def_edit.cc:392` uses `initRef` + `noteRefAdded`; node restore and removal and `setExtras` use
  `noteRefsChanged(owner)` (a graph's refs are few).
- D11 (`duplicate.cc`): `noteRefsChanged(made_)`.
- D12-D14 (objects): `noteRefsChanged(object)`. Also in `writeTransform` when `writeChannels` drops a pending
  `unread` (§3.5), and in `readObject` after a resolve (§4.7).
- `fillAttachments` (`fill.cc:326-349`): marks its handle dirty.
- D15-D17 and E `scene.cc`: every Scene method that changes cells takes the scene's handle (`add`, `addMany`,
  `putBack`, `remove`, `removeMany`, `prune`, `pruneRemoved`, `setSelection`). Locals use `initRef` +
  `noteRefAdded`; removed cells `noteRefRemoved`; the active cell `writeRef(scene, ...)`. Callers pass
  `SceneOf::handle` or `p.owner.block`. Many tests call these methods and change with them.
- E others: `writeRef(owner, ...)` with the owner from the table in §3.4 E.
- Docs: `docs/embedding.md` (lines 204-206, 418) says to pass the owner, when `noteRefsChanged(owner)` is enough,
  and how a block type declares that its Transformable's parent is a reported reference (§4.7).

## 5. Edge cases

- **A local cell that never gets installed** (an error between `initRef` and the append): no `noteRefAdded` is
  made, so the index is right. Callers report only after the append.
- **Repeats:** one block referencing a target through several cells (Scene's doubles, `indexDoubles_`, a
  placeholder's repeated rows) is counted per cell; the user leaves the reverse set only at zero.
- **A slot's kind changes** (`setSlot` on an existing slot): out with the old kind, in with the new.
- **Non-canonical targets in cells** (`Object::setParentId` stores the id as given, `object.cc:86`): keys are
  always canonicalized.
- **Targets with no record** (a dangling Weak ref; a Strong one gets a MissingBlock placeholder on load): keyed by
  id like any other, as today.
- **A Doomed record's id taken by another record:** Doomed records aren't indexed; `usersOf` on a Doomed handle
  looks up its id and finds the other record's users, as today.
- **Writes into a Doomed record's data** (pinned data a host still edits): the owner resolves to nothing indexed,
  or, for a GraphDef, to the placeholder that now has the id; the `clientData() == this` check drops the report.
- **Handle reuse** (`setQuarantine(false)`): forward entries carry the generation; a dirty mark or delta for an old
  generation is dropped.
- **A note during a sweep** for a block the sweep destroys: dropped at settle (generation). For a survivor: the
  block is rescanned at the next read.
- **Readers during busy** see the index as last settled (OQ8).
- **An alias registered mid-session:** full rebuild at the next read. A delta made between the registration and
  that read sets `full_` instead of applying (no false underflow).
- **A provider that calls back in during a settle** (reads, writes, unpins): queued and answered from the last
  settled index (§4.5).
- **`group_` written on a node that isn't a group or foreach** (`restoreRef("")`): not reported (§4.10).
- **A Transformable whose parent is a plain id or an override:** found through the fallback set (§4.7).
- **A provider whose `forEachRef` fails during a rescan:** old entries kept, block stays dirty, sticky error stands.
- **`collect()` with dirty blocks:** settled before the audit and the mark.
- **A load into a large library** (append): only the loaded and refilled blocks are dirty, not the whole library.
- **A host that never reports with an owner:** the two-argument `writeRef` and `noteRefsChanged()` stay correct,
  at the cost of full rebuilds; the stats show it.

## 6. Stages

Each stage builds, passes `node tools/gate.mjs pre-commit`, and is committed alone.

| Stage | Content | Tests |
|---|---|---|
| S0 | Measure. A bench case in `bench_scene_commands.cc`: one `core.object.delete` at 400, 1600, 6400 blocks, with `steady_clock` around `deletePreview`, `children`, `KeptWorlds`, the delete sub-command and the rest. A second case: a delete loop that evaluates the scene after each delete and runs under a history budget, to size the follow-ups of C13. | Numbers recorded in this plan: confirm that the walks of §3.3 and the scene enumeration in `deletePreview` are what grows, and find any other O(n) step (OQ5). |
| S1 | `RelationsIndex` (§4.1-4.6, 4.8) behind the existing API: `usersOf` from it; library-internal changes as deltas and dirty marks; the settle guard; `noteRefsChanged()` and two-argument `writeRef` set `full_`; generation check; `auditRelations()`; stats. Also converts the lib-internal writers that already know the owner (`setSlot`, `removeSlot`, `relinkRef`, attachments, state hooks, `LibraryFiller`, duplicate's `remapAll`), so deltas and marks are exercised. Readers unchanged otherwise. | New `tests/lib/test_relations_index.cc`, driving the Library directly (slots, relink, attach kinds, adopt/unadopt/readopt, doom/release, destroy, load, append, duplicate, host destroy/restore): after each op the audit passes and the stats show deltas or rescans and no full build. Re-entry: a `forEachRef` hook that reads, writes and unpins during a settle. An alias registered after a weak ref (§3.5's first gap) is seen by `usersOf`; an alias between a delta and a read gives no false underflow. A delta underflow is reported by the audit. **What S1 doesn't prove:** every write outside lib still goes through the two-argument `writeRef` or `noteRefsChanged()` and sets `full_`, so for scenes, graphs and drivers the audit compares a full rebuild with a full rebuild until S2a and S2b. |
| S2a | Owner API (§4.3): `writeRef(owner, ...)`, `initRef`, `noteRefAdded/Removed`, `noteRefsChanged(owner)` and the span form. Convert graph, drive, objects, `readObject`'s resolve, `resolve.cc`, `block_snapshot.cc`, `set_property.cc`, testapp (D1-D3, D5-D14, E except scene). The graph `group_` guard. | Per site, a test that the operation (and its undo and redo) applies deltas or a rescan and passes the audit, without a full build — measured around the operation alone, for graphs, drivers and Library-level object writes (`writeParent`, `writeTransformType` on a block in no scene). Object commands run under `CommandDoc` also write the scene, which still sets `full_` until S2b, so for them S2a checks only the audit. `CommandDoc` and the graph edit fixture audit after each command, with the audit switched on explicitly. The two `Object` suspects of §3.5, as tests; fix what fails. |
| S2b | Scene: handle parameters and deltas for `add`, `addMany`, `putBack`, `remove`, `removeMany`, `prune`, `setSelection`, the active cell (D15-D17, E scene). | Membership, selection, active: undo, redo, prune after a budget drop, each with the audit and no full build. Object commands under `CommandDoc` now also show no full build. Growth: "as many objects added as there are" still passes; `test_scene_mixed.cc:666` (the epoch moves with each `add`) still passes. |
| S3 | Library readers: `usesOf`; `deletePreview`, `strongUserOf`, `strongUsersOf`, `noticeWeakLost` from the index. | A differential test: random edits (`tests/graph/random_edits.h` style) on a mixed library; after each, the old walks (kept in the test as reference functions) and the index give the same users in the same order, and the same `deletePreview`, `destroyFromHistory` error and weak-lost hook calls. |
| S4 | Scene readers: `DeleteObjects::children`, `KeptWorlds::remember`, `listsNaming`; the per-type and override indexes and the Transformable declaration and fallback (§4.7). | The differential test extended to these three (parent chains, cycles, deleted parents, children in no scene, `test.Host` children, override parents). `test_scene_transforms.cc:582-600` (a `Parented` override names a deleted parent; the delete fails "'h': no") passes. The existing transform, delete and driver tests pass. **Expected differences on error paths:** today the walks read every Live Transformable, so a host read that throws anywhere fails the command; after S4 only candidates are read. The differential test compares error paths only where the throwing block is a candidate, and existing tests that depend on an unrelated block's failure are listed and changed on purpose. |
| S5 | Growth and docs. | Deterministic: one delete at 400 and at 6400 blocks does no full build and enumerates the same number of cells (stats), whatever the size. Timing (`grows()`): "delete every object, one at a time" at 400/6400; "a budget that drops as many deletions" moved to 400/6400 (the cache problem of `docs/debugging.md`). Bench numbers next to S0's. `docs/embedding.md` (owner forms; the Transformable declaration), `docs/debugging.md` (how to read an audit failure), `docs/modules.md` if it lists lib's files. |

- After S2a, forgedcc's five and UberTopo's two `writeRef` calls should move to the owner form, in those repos'
  own sessions. Nothing breaks if they don't; they pay full rebuilds.

## 7. Claims this design depends on

- **C1** `forEachRef` is the single source of truth for a block's references (`provider.h:43`), and
  `buildRelations` covers exactly the non-Doomed records through it (`gc.cc:16-34`).
- **C2** Every reference change is followed today by some report: `writeRef`, `noteRefsChanged`, or a library
  operation on that block that moves the epoch. The audit asserts this only when the cache was current; §3.5 lists
  the suspected exceptions.
- **C3** Each `noteRefsChanged()` site in `source/` can name the changed blocks, except `SnapshotUndo::restore`
  (table D).
- **C4** The Library and its relations are used on the main thread only.
- **C5** `HandlePool::forEach` visits records by ascending handle index, so sorting users by handle index
  reproduces today's order.
- **C6** A Scene's cells change only through `Scene`'s methods, its active cell's writes, and `readFrom`,
  `assign` and `duplicate` (covered by load, snapshot and duplicate reports). A contract, not enforced: public
  accessors hand out mutable cells (§3.4 F). The audit checks it.
- **C7 (v2)** For a block type that declares it (§4.7), the Transformable's parent is a reference its block's
  `forEachRef` reports (Object `object.h:146`, ForeignObject `foreign_object.cc:177`). Every other possible
  Transformable is in the fallback set. (v1 claimed this for every Transformable; review 1 broke it.)
- **C8** Doomed records are in no reader's answer today (all use `forEach`, which skips them).
- **C9** `ClientRegistry::canonical` changes only when `generation()` moves.
- **C10** `deletePreview`, `strongUserOf(s)` and `collect` need only per (user, target) counts by kind, not which
  cell; `noticeWeakLost` needs the cells only for users that have a hook.
- **C11** A GraphDef that is a block's data has `self_` equal to that block's id, also after duplicate and load
  (`def.cc:131`, `def_io.cc:408`). Holds today, but fragile: a future `GraphProvider::duplicate` that copies a
  GraphDef would copy `self_`, and the `clientData() == this` check would then silently drop every report for the
  copy (the audit would catch it in tests). Such a hook must set the copy's `self_`.
- **C12** No reader needs reports made during a sweep or load before the sweep or load ends (checked in-repo).
- **C13 (v2)** After S3 and S4, **the delete command itself, without evaluation**, does no other O(n) work.
  Follow-ups, out of scope here and sized by S0's second case:
  - `evaluateScene` rebuilds `Scene::objects` (O(n)) on every epoch change (`scene/evaluator.cc:204, 395`), and
    `DriverList::graphs` likewise;
  - `SceneDrivers::State::scanLists` walks the library whenever `removedCount()` moved (`drive/sync.cc:104-120`);
    with a history budget every delete evicts and destroys, so this is O(n) per driver update;
  - `Scene::pruneRemoved` is O(n) on the next add, link or unlink after any destroy
    (`membership_commands.cc:349, 379, 421, 746, 803`);
  - `DuplicateObjects` with children walks the scene (§3.3);
  - OQ2's rescan of a scene after a Pointer `set` through `setValue`.

## 8. Open questions

- **OQ1** (settled 2026-12-08: as recommended) Remove the two-argument `writeRef` once forgedcc and UberTopo have moved, or keep it as the slow path
  for hosts? Recommendation: keep it through S5, then remove it, so a slow full rebuild can't hide.
- **OQ2** `resolve.cc:820`'s safety net rescans the owner after every Pointer member `set`; for
  `scene.activeObject` through `setValue` that is O(n). Accept it, or let a member with a `cell` accessor promise
  that its setter reports with the owner, and skip the net? (The `SetActive` command doesn't go through
  `setValue`.)
- **OQ3** Should `SnapshotProvider` be able to name the blocks a restore touched, so `SnapshotUndo::restore` needn't
  rebuild everything? No host calls it today as far as the grep shows.
- **OQ4** Can an entry in an object's channel section carry refs (§3.5)? The code paths are confirmed; the plan
  reports them in any case (§4.10), so the answer decides only whether a test can reach them.
- **OQ5** What else grows per delete (C13)? S0 answers it; the follow-ups listed in C13 are separate work.
- **OQ6** Should `collect()`'s mark use the forward table instead of calling providers? Not needed for this
  problem; it would also make the audit the only check on providers.
- **OQ7** Does any caller depend on `usersOf`'s order beyond `deletePreview`'s output and messages? The design
  keeps the order anyway.
- **OQ8** Readers during busy get the last settled index. Today they rebuild through providers. Is any reader
  run from inside a provider during a sweep or load and relying on that?
- **OQ9** Attach and detach mark the block dirty, so attaching to a scene rescans the scene (forgedcc's
  `SceneView`). Deltas over the one attachment's refs are possible. Worth it?
- **OQ10** (settled) `docs/index.md` lists this plan.
- **OQ11** (settled 2026-12-08: the fallback set) Transformables whose parent isn't a reported reference: keep the fallback set of §4.7 (recommended:
  no host or test has to change, and a host that declares nothing behaves as today), or require every
  Transformable to report its parent through `forEachRef` and rewrite `test.Host` and the `Parented` override
  test? The second removes the per-type and override indexes, but turns a host's undeclared Transformable into
  wrong answers rather than slow ones.

## 9. Pressure test record

### Review 1 (2026-12-08, of v1; fresh-context agent; read the code; the coordinator re-checked C7)

**Claims that survived:** C1, C3, C4, C5, C6 (as a contract, not enforced), C8, C9, C10, C11 (fragile), C12
(in-repo). §3.3 is complete for library walks. §4.4's costs hold: `Scene::add`'s `ensureIndex` is amortized, and
`usersOf`'s sort is O(u log u).

**What broke, and how v2 changed:**
- **C7 broke.** `test.Host` (`scene_doc.h:61`) keeps its parent as a plain id and reports no refs; overrides and
  `queryInterface` can make any block Transformable with any parent. `test_scene_transforms.cc:582-600` would fail
  under v1's S4, and `KeptWorlds::remember` (which today reads every Live Transformable, `kept_worlds.cc:39-61`)
  would miss such children. → §4.7: declared types through the index, everything else through a fallback set
  built from new per-type and override indexes; C7 restated; OQ11 for the alternative; S4 runs the 582-600 case
  and no longer claims the tests pass unchanged.
- **The audit never ran in the gate.** The pre-commit gate is `native-clang-release` (`NDEBUG`), where `audit_`
  is off (`library.cc:62-66`). → §4.8: fixtures turn the audit on explicitly and honour `auditsRelations()` (the
  growth test, `test_command_many` and the benches turn it off).
- **Re-entry during a settle** (a provider reads, writes, notes or unpins; `unpin` → `releaseDoomed` →
  `strongUserOf`). → `settling_` guard: reports queued, readers answer from the last settled index,
  `releaseDoomed` deferred (§4.5).
- **An alias between a delta and the next settle** gave a false underflow. → deltas check the generation and set
  `full_` on a mismatch; a full rebuild clears remembered underflows (§4.3, §4.6).
- **Readers that change refs while reading:** `children()` and `KeptWorlds` call `readObject` → `Object::read` →
  `resolve()`, which rewrites `unread` unreported. → the resolve moves to `readObject`, which marks the block dirty
  (§4.7).
- **`GraphDef::restoreRef("")` writes `group_` on any node**, but `group_` is enumerated only for group and
  foreach nodes. → guard in §4.10.
- **`initRef` and the epoch:** v1's "changes nothing in the index" could be read as "no epoch bump", but
  `Scene::objects` and `test_scene_mixed.cc:666` need the epoch to move with each `add`. → §4.3: every report form
  moves the epoch; `initRef` doesn't, the `noteRefAdded` after the append does.
- **§4.5's reason for settling before removal was wrong**: the reverse table derives from the forward table, so
  removal by a stale forward table is still consistent. The settle at the start of `destroyBlocks` and `doom` is
  only so `noticeWeakLost` reads current refs. → text fixed.
- **S1's audit proved nothing** outside lib, since every other write still sets `full_`. → S1 converts the
  lib-internal writers and says what it doesn't prove.
- **S2a's "no full build" tests couldn't touch the scene**, which still sets `full_` until S2b. → S2a measures
  graphs, drivers and Library-level object writes; object commands get only the audit until S2b.
- **Inventory gaps:** `SetProperty`'s restore path (latent), `fillAttachments` rewriting `opaque_`, the public
  mutable accessors, `DuplicateObjects`' scene walk. → added to §3.3, §3.4 and §4.10.
- **§3.5 results** recorded in a table at the top of §3.5.
- **C13 was too broad.** → narrowed to the delete command without evaluation; the evaluation, driver and prune
  costs listed as follow-ups; S0 also times a delete loop that evaluates under a budget.
- **C11 is fragile** for a future duplicate hook. → noted in C11.
- **Differential tests must expect error-path differences** after S4 (only candidates are read). → S4.

**Disagreements:** none.

## 10. What building found

### S0 (2026-12-08): where one delete's time goes

- **The bench:** `node tools/bench.mjs scene_commands -- --only deleteone`. Objects in chains of four; 50 deletes
  of one object that has a parent and a child, at each size; the mean per delete, in ms, clang RelWithDebInfo.
  The second line of each size evaluates the scene after each delete and runs under a history budget of one
  byte, so each delete evicts the one before and destroys its blocks.

  | Objects | One delete | Evaluated, budget of one |
  |---|---|---|
  | 400 | 0.26 | 0.33 |
  | 1600 | 0.69 | 1.12 |
  | 6400 | 2.66 | 5.11 |

- **The phases**, measured once with temporary timers in `DeleteObjects::exec` (not committed). Mean ms per
  delete; "rest" is the executor, the history and the timers' own printing.

  | Objects | `deletePreview` | `children` | `KeptWorlds` | reparent | delete sub-command | rest | evaluate |
  |---|---|---|---|---|---|---|---|
  | 400 | 0.031 | 0.043 | 0.049 | 0.003 | 0.036 | 0.09 | 0.076 |
  | 1600 | 0.127 | 0.164 | 0.180 | 0.003 | 0.120 | 0.10 | 0.303 |
  | 6400 | 0.530 | 0.691 | 0.752 | 0.005 | 0.505 | 0.17 (0.55 with the budget) | 1.720 |

- **What grows, as §3.3 said:** `deletePreview` (its `usersOf` rebuild), `children` and `KeptWorlds`, each
  about 0.1 us per object. The delete sub-command grows too: reparenting the child writes a ref, which moves the
  epoch, so the sub-command's own `deletePreview` rebuilds the relations a second time. With no child to
  reparent (a first run of the bench), the sub-command stayed at 0.007-0.020 ms, because the cache from the
  first preview was still current.
- **Nothing else in the command grows:** the selection read and the reparent are flat; the rest moves from 0.09
  to 0.17 ms.
- **Under a budget the rest grows** (0.55 ms at 6400): each eviction destroys blocks, and `strongUsersOf`
  and `noticeWeakLost` walk the library. S3 covers both.
- **Evaluation is the largest O(n) cost of the realistic loop** (1.72 ms at 6400, more than any phase of the
  command). It is C13's follow-up, not this plan's; it should be the next thing measured once S4 is in.
- **Expected after S4:** the command's four growing phases near flat, so about 0.25 ms per delete at any size
  without evaluation.

### S1 (2026-12-09, `3e7890f`): the index behind the existing API

- **Built:** `detail::RelationsIndex` (`lib/relations.h`, `relations.cc`): forward counts by kind, reverse sets,
  dirty list, `full_`, client generation, settle guard and queue, remembered underflows, stats. `usersOf` reads it;
  `auditRelations()` and `relationsStats()` are public; `collect()` audits whenever `audit_` is on. Library-internal
  writers report: `setSlot`, `removeSlot` and `relinkRef` by delta; attach kinds, `adoptData`, `addRecord`,
  `hostChanged`, `readopt`, `LibraryFiller` and duplicate's remap by dirty mark; `setState` handles Doomed and
  Placeholder crossings. Outside lib, every write still sets `full_` until S2a and S2b.
- **Tests:** `tests/lib/test_relations_index.cc` drives the Library directly; after each op the audit passes, no full
  build ran, and the delta and rescan counts are as expected. 17 deliberate faults in the index were each caught.
- **Gates:** pre-commit 209; wasm-st-debug 205; clang debug 211. native-msvc-debug 207 of 208: only
  `test_layout_validate`'s 20 s limit failed (43-49 s), in 4 of 5 runs; master's build failed it 3 times in 5 under
  the same load, and the layout code doesn't touch references.
- **Where building corrected the design:**
  - **§4.5, reports during a settle:** queued as dirty marks, not deltas. A queued delta double-counts when the settle
    enumerates the owner after the change; the re-entry test hit it.
  - **§4.5, internal settle points:** `collect()`, `destroyBlocks` and `doom` settle after `collecting_` or
    `sweeping_` is set, not before: `test_lib_library` B11 and `test_graph_lifetime` require providers to see Busy
    during `collect()`. These settles are skipped while loading; public `usersOf` doesn't settle while busy.
  - **`collect()`** returns a sticky error raised by its settle before auditing; otherwise a set sticky error hides
    later provider failures and the mark phase sweeps what it shouldn't (two existing tests caught it).
  - **A full rebuild** builds new tables and swaps them in at the end, so a reader called back during it gets the
    last settled index. A settle runs at most four rounds to apply what was queued during it. A failed rescan is not
    retried within the same settle.
  - **The index starts empty with `full_` false:** every record goes through `addRecord`, which marks it dirty.
  - **§4.3, the generation check** is defence in depth: a false underflow is always followed by the full rebuild the
    generation change forces, which clears it. A test asserts that no delta is applied after an alias appears.
  - **§4.3, `adopt` and `unadopt`** need no explicit mark: they always cross Placeholder in `setState`. Only `readopt`
    does. Duplicate's remap mark is redundant in practice (the made blocks are still dirty) but kept, per D11.
  - **`auditRelations()`** returns a remembered underflow once; the block is already dirty, so the index repairs
    itself. Its message keeps the word "stale" (`test_relations_audit` checks it).
- **New cost:** `destroyBlocks` and `doom` settle at their start, so a pending full rebuild is paid there rather than
  at the next `usersOf`.

### S2a (2026-12-09, `8f311aa`): the owner API, everything but the scene

- **Built:** `writeRef(owner, cell, target)` (a delta), `initRef` (writes, reports nothing), `noteRefAdded` and
  `noteRefRemoved` (deltas; their epoch bump goes through `runOrDefer`), `noteRefsChanged(owner)` and a span form
  (dirty marks). The two-argument `writeRef` and `noteRefsChanged()` stay and set `full_`. Converted: `resolve.cc`
  (D1, D2), block snapshot restore (D3, every restored block, unconditionally), `set_property.cc`, DriverList
  (`insert`, `insertCell` and `remove` take the list's handle), GraphDef (new `refOwner(lib)`: the record of `self_`
  when its `clientData()` is this def; all of D7-D10 and E's graph rows), objects (D12-D14, `setCell`), testapp.
  The `group_` guard in `restoreRef("")`. `docs/embedding.md` has a section "References between blocks".
- **Tests:** `tests/support/relations_watch.h` (settle, audit, no full build, minimum deltas and rescans);
  `test_graph_relations.cc`; `test_drive_relations.cc` (driver commands, and object writes on a block in no scene);
  `test_command_block_snapshot`'s `test_relations`; the two Object suspects in `test_scene_formats.cc`.
  `CommandDoc` and the graph edit fixture audit after each command, undo and redo while `auditsRelations()`.
  16 deliberate faults were each caught.
- **Gates:** pre-commit 211; wasm-st-debug 207; native-msvc-debug 209 of 210, the one failure
  `test_layout_validate`'s time limit, which passed alone; testapp typecheck passes. Hosts unaffected (they use
  only the two-argument `writeRef`).
- **§3.5's Object suspects were both real, and are fixed:**
  - `writeChannels` dropped references kept in `unread` without a report; `writeTransform` now compares the count
    of `unread` references before and after and reports. `test_scene_io.cc:402` already puts a Strong reference in
    `unread`, which answers OQ4: yes.
  - `resolve` could rewrite `unread`'s references, through a host's `upgrade` only (`takeChannel` refuses entries
    with references). `resolve()` now says whether they changed.
- **Where building corrected the design:**
  - **§4.7 and review finding 5:** `Object::read` can't stop resolving: the evaluator (`evaluator.cc:169, 621`,
    `evaluator_batch.cc:119`), sync, render geometry, pick filter, state cache and tool code read Transformables
    directly and would see empty channels for a late-typed object. It now resolves unless that would change
    `unread`'s references; `readObject` always resolves and reports (`noteRefsChanged(h)` through a `const_cast`, as
    the Library does elsewhere), and so does the datapath `transform` getter.
  - **§4.3, a null owner** writes the cell and moves the epoch but leaves the index alone: standalone graph defs,
    runtime owners, and the `group_` guard's non-group nodes.
  - **D7:** `matchParamRefs` also changes the kind of existing param cells (`def.cc:583`), not only adds cells.
  - **Node restore** applies deltas for its ref and `group_` cells, and rescans only when the extras hold references.
  - **Epoch:** it now moves on every block snapshot restore (before, only when references differed); Pointer writes
    on a runtime owner no longer move it.
  - **E** missed the test and bench callers of DriverList (`drive_doc.h:78`, `test_drive_list.cc`,
    `test_drive_basic.cc:141`, `bench_drive.cc:240`).
- **Bench** (`deleteone`, ms per delete; against S0's numbers, not a fresh master run): 0.117, 0.381 and 1.642 at
  400, 1600 and 6400 objects; 0.189, 0.763 and 3.691 evaluated under a budget. Still growing: the scene sets
  `full_` until S2b.

### S2b (2026-12-10, `523e2a9`): the scene

- **Built:** `Scene::add`, `addMany`, `putBack`, `remove`, `removeMany`, `prune`, `pruneRemoved` and `setSelection`
  take the scene's `BlockHandle` after `Library &`. They write cells with `initRef` and report each cell with
  `noteRefAdded` or `noteRefRemoved`. The active cell is written with `writeRef(scene, ...)` (SetActive,
  `AddObject::chosen`, the datapath `activeObject` setter). No two-argument `writeRef` or no-argument
  `noteRefsChanged()` is left in `scene/`; the only one left in `source/` is D4 (`snapshot_undo.cc`), by design.
- **Tests:** new `test_scene_relations.cc`: each Scene method directly (deltas only, no rescan, `usersOf` current,
  the epoch moves); a Scene in no block; the datapath setter; link, unlink (putBack through undo), setActive,
  select and new object, each with undo and redo; a prune after `setMemoryBudget(1)` destroyed a deleted member.
  `CommandDoc` now also fails on a full build after any command, undo or redo (`fullBuildsAllowed` opts out; no
  test needed it). 13 deliberate faults were each caught.
- **Gates:** pre-commit 212; native-msvc-debug 211; wasm-st-debug 208. After rebasing onto C2 and C3, pre-commit
  ran again on the merged commit.
- **Where building corrected the design:**
  - **§4.10, no dirty marks:** every scene change names its cells, so none needed a rescan.
  - **Owner guard:** the Scene methods are public and a Scene can be in no block, so the Scene checks that the
    handle's `clientData()` is itself (`ownerOf`, like GraphDef's `refOwner`). A wrong handle is a null owner,
    which the audit catches, instead of corrupting another block's entry.
  - **Epoch:** `removeMany`, `prune` and `setSelection` now move it once per cell, not once per call. Replacing an
    empty selection with an empty one no longer moves it. Nothing depends on either.
  - **OQ2 still applies** to the datapath `activeObject` setter: `setValue`'s safety net rescans the scene after the
    setter's delta. Commands don't go through it.
  - **E** missed `bench_tool_drag.cc`, `test_scene_documents.cc` and local `Scene &` aliases in `test_scene_eval`
    and `test_scene_mixed`. Benchmarks are `EXCLUDE_FROM_ALL`, so only the wasm gate (which builds them) caught
    the first.
  - **Prune** runs only from link, unlink and new object (`pruneRemoved`), so a prune after a budget drop is
    reached through the next link.
- **Breaking for hosts:** callers of these methods must pass the scene handle; old calls fail to compile. Known
  outside coredcc: UberTopo's tests (`tests/dcc/pick_fixtures.h:96`, `test_dcc_spatial.cc:653`); none in forgedcc.
- **Bench** (`deleteone`, ms per delete, at 6400): about 9% faster than S2a on the plain delete, the evaluated
  case within noise. Measured under 100% CPU load from other processes (S2a and S2b alternated, three runs each),
  so the absolute numbers aren't comparable with S0 and S2a. Growth is still about quadratic: the readers walk
  the library until S3 and S4.

### S3 (2026-12-11, `943255b`): the Library readers

- **Built:** `Library::usesOf(target)` and `struct RefUse` (public, additive; users in handle order, with counts).
  `RelationsIndex::usesOf(key, clean)`, `whole()` (the tables can answer: no rebuild pending, no settle running,
  nothing queued, client generation current) and `dirtyBlocks()`. A private `usesNow(keys, wanted)` serves
  `strongUserOf` and `strongUsersOf`. `deletePreview` takes a user when `counts.strong > 0` (O(users)).
  `noticeWeakLost`'s candidates are the index's Weak users of the dying keys plus the dirty blocks, sorted by
  handle; the per-user hook code is unchanged. The dying keys and `destroyFromHistory`'s lookup are canonical.
- **Tests:** new `tests/drive/test_relations_readers.cc` and `items_doc.h` (test block and attachment types with
  and without weak-lost hooks, counting and failing providers). A differential test, 16 seeds × 400 random edits
  over a mixed library, compares the old walks (kept in the test) with the index after each edit: `usersOf` and
  `usesOf` for every record, `deletePreview`, `destroyFromHistory`'s error, the weak-lost hook log, and what a
  Doomed block's last unpin does. With 40 and 2000 filler blocks a preview, destroy and doom-then-release enumerate
  the same (9 provider enumerations, no index cells, no full build). 24 deliberate faults were each caught.
- **Gates:** pre-commit 214; native-msvc-debug 213; wasm-st-debug 210. Rebased onto a docs-only commit.
- **Where building corrected the design:**
  - **§4.7 and OQ8, a reader that decides can't read a stale index:** reading "the index as last settled" while
    busy or during a settle would let `strongUser(s)Of` destroy a block still held Strong, or `noticeWeakLost` skip
    a hook. So the lifetime readers use the index only for clean blocks, enumerate dirty blocks themselves, and
    walk exactly as before when the index isn't `whole()` (a provider calling back in during a settle; the index
    switched off in the destructor).
  - **A failed rescan leaves its block dirty** with its old counts. The public `usesOf` returns those, as
    `usersOf` does; the lifetime readers enumerate the block fresh.
  - **`noticeWeakLost` needs only candidates,** so when the index can't answer it falls back to every block: the
    same provider calls as before, none new in the destructor or under busy.
  - **`deletePreview` had an alias gap:** it compared a non-canonical target with canonical keys, so just after an
    alias was registered it could miss a Strong user. The index's counts close it.
  - **Error paths:** a failing provider on an unrelated block no longer sets a sticky error during a preview,
    destroy or weak-lost notice, because only the affected blocks' users are enumerated. No test depended on it;
    S4 expects the same for the scene readers.
- **Found, not fixed (from S1):** `forEachRefWith` reports only a new sticky error, so while one is pending a second
  failing enumeration looks like success, and a rescan records the partial enumeration as clean. The audit catches
  it later. In `docs/debugging.md`; to fix before S4.
- **Bench** (`deleteone`, ms per delete at 6400, master `a4a36d4` and S3 alternated, four runs each, about 27% CPU
  load from other processes): one delete 1.76-1.84 vs 1.76-2.16 (median about 1.82), the same within noise;
  evaluated under a budget 4.35-4.46 vs 3.90-4.03, about 10% faster. Growth stays until S4: `children` and
  `KeptWorlds` still walk the library.

### The sticky-error fix (2026-12-11, `e740ba8`)

- **The bug (found in S3, from S1):** `forEachRefWith` reported a failure only when the provider set a *new* sticky
  error, so behind a pending one a failing enumeration looked like success and a rescan recorded its partial
  cells as clean.
- **The fix:** `forEachRefWith` takes the pending sticky error aside, runs the provider, takes what it set, and
  puts the earlier one back (the first error wins, as `Runtime::setStickyError` already does); the call fails when
  the provider set one. Its message now carries the provider's message. A failed rescan keeps the old counts and
  is retried at the next settle.
- **Tests:** new `tests/drive/test_relations_sticky.cc`: a rescan behind a pending error; the enumeration's status
  and which error stays sticky; `destroyFromHistory`, which settles twice. With the fix disabled the first two
  fail and the third can't pass. Gates before rebasing: pre-commit 215, native-msvc-debug 214, wasm-st-debug 211;
  pre-commit 223 on the merged commit, which also carries A5 F1 and L2.
- **Callers that now see a failure they missed behind a pending error:** `duplicate.cc`'s `remapAll`, `io/save.cc`,
  `io/fill.cc`'s `noteMissing`. They take the sticky error, which is then the earlier one, not this provider's;
  reporting the returned Status would be better (follow-up).
- **Unchanged, as before:** `strongUsersOf` and `usesNow` count a user whose provider failed as far as it got, so
  `destroyFromHistory` can miss a Strong ref held by such a user. Direct provider calls outside `forEachRefWith`
  (`block_io.cc`'s `checkRefs`, `fill.cc`'s sever loop) keep their own handling.

### S4 (2026-12-13, `26b36ef`): the scene readers

- **Built:**
  - `detail::BlockKinds` (`lib/block_kinds.*`): records by type and records with overrides, not Doomed; kept in
    `addRecord`, `setState` (which covers adopt, unadopt, readopt and fill), `setOverride`, `clearOverride` and
    `destroyBlocks`; audited by `auditRelations()` and `validate()`. Public `forEachTypeInUse`, `forEachOfType`,
    `forEachOverridden`.
  - `Library::mayReference(targets, out)`: the index's users plus `dirtyBlocks()`, canonical, by handle, each once;
    false with `out` empty when the index isn't `whole()`.
  - `scene/children.*`: `declareParentReported(rt, type)` (a Runtime extension; Object and ForeignObject declare);
    `unreportedParents(lib)`, the fallback set; `mayBeChildren`; `deletedChildren`, the old loop of
    `DeleteObjects::children` unchanged over the candidates.
  - `KeptWorlds::remember` walks down a level at a time, then adds the fallback set; its filter is unchanged.
  - `detail::listsNaming` takes its candidates from `mayReference`.
- **Tests:** new `tests/drive/test_relations_scene_readers.cc`: 12 seeds × 300 random edits (chains, cycles,
  deleted parents, children in no scene, `test.Host`, an undeclared `test.Plain`, a declared type, overrides,
  `queryInterface` answers, aliases, driver lists, throwing reads); after each, the readers equal the old walks in
  set, order, depth, world and error. The only difference allowed is a throw from a block that isn't a candidate
  (489 of 37,734 comparisons), where the reader must equal the old walk with that throw off. One delete with 40 or
  2000 fillers reads 14 objects and enumerates 1 cell. No existing test changed, `test_scene_transforms.cc:582-600`
  included (`test.Host` has `queryInterface`, so it is always in the fallback set). 19 of 21 deliberate faults
  were caught; the two that survived are equivalent (dirty blocks are added anyway; `DriverList::of` is null unless
  Live).
- **Gates on the branch:** pre-commit 255; native-msvc-debug 254; wasm-st-debug 250 (its first run stopped in the
  build with no compiler error; the rerun passed). Rebased onto master's graph kinds and aspects work, with one
  conflict (`drive/commands.cc`: the evaluated-kind check beside `detail::listsNaming`); pre-commit passed again on the rebased commit (259).
- **Where building corrected the design:**
  - **The declaration is a function,** `declareParentReported(rt, type)`, not a flag on the Transformable
    registration: `IfaceFlags` is in `base` and would carry a scene-only meaning.
  - **Readers follow S3's rule** through `mayReference`: when the index isn't whole they walk as before; dirty
    blocks are always candidates.
  - **`KeptWorlds` offers the fallback set at every level of the walk,** not only at the start, or a declared child
    of a fallback parent is missed; and adds it to the result, so a throwing fallback block still fails the command.
  - **Only Transformable overrides** put a block in the fallback set.
- **Host API:** additive. A host Transformable that doesn't declare keeps today's behaviour and cost. A declared
  object whose read throws and isn't a candidate no longer fails delete, setParent or setTransformType.
- **Bench** (`deleteone`, medians in ms, master `8067148` and S4 alternated, 4 runs each, 40-46% CPU load):

  | Objects | master | S4 | master, evaluated | S4, evaluated |
  |---|---|---|---|---|
  | 400 | 0.141 | 0.048 | 0.227 | 0.143 |
  | 1600 | 0.636 | 0.065 | 1.15 | 0.546 |
  | 6400 | 2.23 | 0.208 | 4.81 | 2.66 |
  | 400→6400 | 15.8× | 4.3× | 21× | 18.6× |

  - S4's remaining growth is all in the first delete of a run: the bench's setup writes parents with the
    two-argument `writeRef`, so the first preview does a full build (9.6 ms at 6400). Without it a delete is about
    0.05 ms at every size; later previews enumerate nothing. S5 should settle before timing or write parents
    with an owner.
  - The evaluated case grows with the evaluator's `Scene::objects` (S0's follow-up, outside this plan).
- **Follow-ups:** `drive/commands.cc`'s `libraryIn` → `DriverList::allLists` walks the library on every driver
  command; `forEachOfType` would make it O(lists).

### S5 (2026-12-13, `95f836b`): growth and docs

- **Built:**
  - `test_scene_growth.cc`: `testOneDelete` counts one delete (an object with a parent and a child, in chains of
    four) at 400 and 6400: no full build, and the same cells, rescans and deltas at both sizes (2, 1 and 0).
    `grows()` gains "delete every object, one at a time" at 400/6400, and "a budget that drops as many deletions"
    moves from 100/1600 to 400/6400.
  - `tests/scene/scene_doc.h`: `setParent` and `setData` write with the owner, so tests using them no longer
    set `full_`.
  - Benches: parent and data writes name the owner in `bench_scene_commands`, `bench_scene` (inside its measured
    "structural (a parent)"), `bench_drive` and `bench_aspects`; `deletingOne` settles (`auditRelations()`) before
    timing.
  - Docs: `docs/embedding.md` (the Scene methods take the scene's block; settle after a bulk setup);
    `docs/debugging.md` (a new entry on reading a relations audit failure; the `test_scene_growth` entry brought up
    to date). `docs/modules.md` already listed the new files.
- **Where building corrected the design:**
  - **S4's account of the remaining growth was half right.** With parents written with an owner there was no full
    build, but the first delete still grew: `addRecord` marks every new block dirty, so the first settle after a
    setup rescans all n blocks. Only settling before timing made a delete flat.
  - **One delete applies no delta:** `readObject` always marks the object dirty (S2a), so the child's reparent
    delta is absorbed by its rescan. Constant, so harmless.
  - **`auditRelations()` is how tests and benches settle;** there is no public settle, and it works with
    `setAuditRelations(false)`.
- **Growth tests:** "delete every object" 6.3 → 126 ms (20×) and the budget case 0.90 → 26.4 ms (29.5×) in clang
  release; 14.7× and 15× in msvc debug; the limit is 64×. `test_scene_growth` takes 1.6 s (clang release), 12.9 s
  (msvc debug) and 17.1 s (wasm-st-debug).
- **Gates:** pre-commit 265, native-msvc-debug 264, wasm-st-debug 260 on the branch; pre-commit again after
  rebasing onto master's graph work (270).
- **Bench** (`deleteone`, ms per delete, medians of 4, 10-30% CPU load):

  | Objects | S0 | S0, evaluated | S5 | S5, evaluated |
  |---|---|---|---|---|
  | 400 | 0.26 | 0.33 | 0.024 | 0.118 |
  | 1600 | 0.69 | 1.12 | 0.026 | 0.351 |
  | 6400 | 2.66 | 5.11 | 0.024 | 2.33 |
  | 400→6400 | 10.2× | 15.5× | 1.0× | 19.7× |

  The evaluated case grows with the evaluator's `Scene::objects` (C13).
- **Left:** only D4 (`snapshot_undo.cc:169`) in `source/` uses the forms without an owner. Tests (`test_resolve`,
  `test_block_io`, `random_edits.h`, graph tests) and the setups of `bench_files`, `bench_objects` and
  `bench_values_kept` still do; they must move before the two-argument `writeRef` is removed.
- **Follow-ups outside the plan (C13):** the evaluator's `Scene::objects`; `DriverList::allLists` on each driver
  command, done (`6f1f50a`, 2026-12-13: it reads the index by type); `scanLists` (its placeholder walk is still O(n));
  `pruneRemoved`; OQ2's `setValue` rescan. The evaluator's part has its own plan,
  `2026-12-13-evaluator-structural-changes.md`.
