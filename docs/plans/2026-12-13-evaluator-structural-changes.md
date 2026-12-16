# Evaluator: structural changes without a full lookup (2026-12-13)

- **Status:** finished 2026-12-16 (v3, revised after review 2, §10); v1 `9788b28`, v2 `a26b34e`. The owner settled OQ1, OQ2 and
  OQ13, then OQ3, OQ14 and OQ15 (2026-12-13), all as recommended. S0 (`a71e164`), S1 (`ed86dbb`), S2 (`f89289b`), S3 (`fdd16c8`), S5 (`eb443be`) and S6 (`42e8fae`) are done; S4 was skipped by the owner (§11).
- **Verified against:** master `842fdaa` (v1), `9788b28` (v2), `708f634` (v3); line numbers are from those.
  forgedcc and UberTopo were read (read only) for readers of evaluated results, 2026-12-13.
- **Follows:** the relations index plan (`2026-12-08-relations-index.md`), whose C13 named this cost, and P5c
  part B (`2026-11-25-p5c-scene-evaluator.md`), whose "an epoch move must stay full" this plan narrows (OQ1).

## 1. Problem

- After the relations index, `core.object.delete` is flat: 0.024 ms at 400 and 6400 objects. Followed by
  `evaluateScene` (`deletingOne`'s "evaluated, budget of one", `tests/bench/bench_scene_commands.cc:204-240`), it
  grows from 0.12-0.13 ms to 2-3 ms.
- The growth is in `SceneEvaluator::run`: any epoch move makes the next evaluation redo every lookup and evaluate
  every object. The epoch moves on every state change, reference report, override, attach, detach and sweep, so
  undelete, reparenting, setting data, attaching and even a selection click pay it (P5c: a click 21.5 ms against
  2.7 ms unchanged, at 100,000 objects).

## 2. Measurements

A profiling agent at `842fdaa`, ms per evaluated delete, clang RelWithDebInfo, two runs at 6400:

| Stage | 400 | 6400 |
|---|---|---|
| Total | 0.13 | 3.16 / 1.93 |
| `d.run(delete)` | 0.03 | 0.09 / 0.06 |
| `stillValid` (all of it the `Scene::objects` rebuild) | 0.006 | 0.17 / 0.09 |
| `lookUp` | 0.035 | 1.20 / 0.68 |
| `evaluateAll` (a full pass) | 0.057 | 1.39 / 0.90 |
| `bvh.update` (a full build) | 0.005 | 0.30 / 0.20 |

- In `lookUp` at 6400: `memberFor` loop 0.83 / 0.45 (foreign `read` per object), parents and `HandleIndex::same`
  0.14, `indexPlaces` 0.14, `sortByParent` 0.02. Per delete: 2 bus notifications of blocks, none ownerless; no
  incremental pass; 1 pass with a new index; 1 full BVH build.

## 3. Goals and non-goals

### Goals
- A structural change naming k blocks costs O(k) lookups and evaluations plus the changed subtrees. Structural:
  delete, undelete, reparent, set data, attach, detach, overrides, membership, selection, active.
- The evaluated delete does the same counted work at 400 and 6400: no full lookup, the same `memberFor` calls and
  evaluations, no full BVH build. The time target comes from S0. `d.run(delete)` alone is 0.06-0.09 ms at 6400 and
  grows 2-3×, so what must be flat is the evaluator's share (total minus `d.run`), today 1.9-3.1 ms.
- Bulk changes keep today's full path (§5.10), no slower. An audit checks patched lookups (§5.11).

### Non-goals
- Bulk events keep the full path: load, append, `renormalizeIds`, a client alias, a large sweep, a host's snapshot
  undo (unnamed), `Scene::assign` (`scene_io.cc:168` calls `invalidate()`), anything past the threshold.
- A time change stays full (models may read the time unannounced). `evaluateMany` types stay full
  (`evaluator.cc:516`, OQ9).
- The relations plan's other C13 follow-ups (`scanLists`, `DriverList::graphs`, `pruneRemoved`,
  `DuplicateObjects` with children). The bench has no drivers.
- `children()` and `recorded()` (`evaluator.cc:302-351`) keep lazy O(n) rebuilds paid by whoever asks (OQ12).

## 4. What the evaluator does today

### 4.1 The trigger
- `run` (`evaluator.cc:712-812`) compares `keyOf(lib)` (`:117-124`: epoch, table count, client generation) with
  the last key; if it differs: `forgetBoxes()`, `full_ = true`, `stillValid`, `lookUp` if that fails (`:740-754`).
- The rule behind it (`evaluator_dirty.cc:1-4`; `docs/embedding.md`, "Graphs and `evaluateScene` don't ask
  again"): a block's answers change only with a notification of it, or an epoch move, which may hide a new data
  pointer behind a kept `Spatial`, an override, or a reference resolving elsewhere.
- The epoch moves at 26 sites in `lib/`: `library.cc` addRecord, renormalizeIds, setState, the two writeRefs,
  noteRef*, slots, overrides, attachments, adoptData; `gc.cc` (sweep); `placeholder.cc` (relinkRef, rename);
  `io/fill.cc` (load). (Line numbers at `842fdaa`: `library.cc:114, 231, 296, 412, 420, 432-458, 492, 522, 649,
  654, 672, 710, 726, 758, 782, 810`; `gc.cc:344`; `placeholder.cc:105, 118`; `io/fill.cc:142, 151, 340`.)

### 4.2 What a lookup depends on
- `memberFor` (`evaluator.cc:149-186`): type, null data, interface modes (`modeFor`, `:63-83`: overrides, table,
  `queryInterface`), `read`'s parent, data and transform type, and the same for the data block.
- `lookUp` (`:188-232`) copies `Scene::objects`, adds Live members then their non-member parents in discovery
  order, makes a new `HandleIndex`, runs `sortByParent` (cycles), `keepBoxes` (`:236-257`) and `indexPlaces`,
  clears `hints_`, moves `lookups_`.
- `indexPlaces` (`evaluator_dirty.cc:27-56`) rebuilds `placeOf_` and `dataUsers_` (resolved data only, `:37-43`),
  and clears `dirty_`, `moved_`, `spatial_`, `spatialKept_`.
- `Scene::objects` (`scene.cc:97-120`) rebuilds `live_` from every cell on each epoch or generation move.

### 4.3 Places, and who reads them
- A place indexes `members_`, both stores' `objects`, the `HandleIndex`, `dirty_`, `moved_`, `placeOf_`,
  `hints_`, `spatial_`, `cyclic_`, `nextUser_`, BVH primitives. A removal renumbers every later place.
- `EvaluatedStore::index` (`evaluated.h:78-81`) pointer identity means "same objects, same places": `others`
  turns off the incremental pass (`evaluator.cc:496, 516`), sets `changes.all` (`:768, 777`), and decides
  refit or build (`scene_bvh.cc:16, 38`).
- Public access: `Scene::evaluated`, `evaluatedObjects`, `results`, `children`, `lastChanges`, `bvh`
  (`scene.cc:408-452`). Users: `tool/scene_overlay.cc:28`, `tool/gizmos/gizmo_common.cc:44`,
  `bind/scene_facades.cc:204-234`, `scene/pick_scene.cc:94, 165`, `scene/nearest.cc:144` (both use `boxes()`
  directly and break ties by place, `pick_scene.cc:104-107`, `nearest.cc:150-153`).
- Contracts: `scene.h:145-176` (members first, in order; `children()` in that order; `Changes::all` = "others, or
  another order"; "needs only the places"), `bind/ts/scene.ts:426` and `scene_bvh.h:53-56` ("the scene's order").
- Tests on the dense, scene-ordered layout or exact counts: `test_scene_cache.cc:203-205` (re-added object last),
  `:210` (`rebuilds == 3` after `setParent`), `:228` (size 0 after the last member goes);
  `test_scene_eval.cc:686-745` (scene order; `d.result(h)` on every handle); `test_scene_bulk.cc:38-80` (`d.obj(h)`
  on every place); `test_scene_bvh.cc:~207-243` (exact builds and refits over remove and re-add,
  `bvh().size() == 299`; `fits()` calls `d.result(h)` on every handle, `scene_doc.h:384-389`);
  `tests/wasm/object.test.ts:344` (`placeCount == 0` after `markHostDestroyed`).
- forgedcc: `kits/renderkit/src/blocks.cc:80`, `render/extract/camera.cc:76` scan for a handle;
  `render/extract/extract.cc:165`, `lights.cc:49-61` walk every place, checking `member` first;
  `tests/render/test_extract.cc:91, 154, 226-228` assume places 0 and 1. UberTopo reads none.

### 4.4 Other relevant behavior
- `markDriven` (`evaluator.cc:432-456`) recomputes every flag when `lookups_` moved, and the pass is then not
  incremental (`:758-760`).
- `syncBack` copies the whole store when sizes differ (`evaluator_dirty.cc:62-63`).
- An incremental pass walks all of `order_` (`evaluator.cc:564-581`; about 0.03-0.17 ms at 6400 from P5c's 2.7 ms
  at 100,000) and rebuilds `boxStale_` over all kept boxes (`:520-523`).
- `SceneBvh` refits all boxes once more than 1% changed (`scene_bvh.cc:38`), and its counters don't tell partial
  from full refits.
- `Scene::indexOf` rebuilds in O(n) on any miss after an epoch move (`scene.cc:61-68`).
- An object delete leaves the scene's cell: `core.block.delete` only calls `markDeleted` (`block_commands.cc:96`).
- `core.block.delete` doesn't cascade through OptStrong references (`block_commands.cc:47-53`): children and
  users keep naming a deleted parent or mesh. When it resolves again, `stillValid`'s `sameTarget`
  (`evaluator.cc:401-403`) notices; `evaluateAll` compares only ids (`:629`).
- A Scene block has OptStrong cells besides its members: custom properties (an attachment, `scene/custom/
  internal.h:218`, written with `writeRef(sceneBlock, …)`, `custom/api.cc:244-245`) and slots (`setSlot`).
- Ownerless and kindless reports on a scene: `Scene::ownerOf` is null for a wrong handle (`scene.cc:34-38`);
  `noteRefsChanged(lib->find(…))` passes null when the find fails, and is a kindless rescan after every Pointer
  `setValue`, `activeObject` included (`resolve_write.cc:25, 91`); also `custom/api.cc:177`,
  `block_snapshot.cc:339`.

## 5. Design

### 5.1 Overview

The evaluator stops treating an epoch move as "anything changed". It reads which blocks changed from a Library
log and patches its lookups for those. Places become stable: a removed object leaves a vacant place, a new one
reuses a vacant place or is appended. A layout version replaces pointer identity. The BVH refits vacated places.

| Piece | What it is | For the delete? |
|---|---|---|
| (a) Change log | Which block each epoch move was about | yes |
| Scene member counts | O(1) "has this id a member cell", from the Scene's own reports | yes |
| Refresh | Patch lookups of changed blocks | yes (the reparented child) |
| (c) Stable places | Vacate, reuse, append, compact | yes |
| (d) Layout version; index patched at the swap | "same places" without pointer identity | yes |
| (f) BVH | Refit vacated places; build on append | refit only |
| (e) Dirty-driven walk; incremental `boxStale_` | No O(n) walk, sort or box scan | strict O(k) (expected, OQ7) |
| (b) Patched `Scene::objects` | `live_` from the log | no (OQ8) |

### 5.2 (a) The Library change log

- `detail::ChangeLog` (`lib/change_log.h`, `.cc`): a ring of `{ seq; BlockHandle h; BlockId id; ChangeKinds
  kinds; RefDelta delta; }`.
  - `kinds`: `State`, `Made`, `Destroyed`, `Refs`, `Data`, `Overrides`, `Attachments`, `Renamed`.
  - `delta`: kind, `from` and `to` targets of one report. `writeRef(owner, …)` and `relinkRef` carry both;
    `noteRefAdded` only `to`, `noteRefRemoved` only `from`. No targets: a rescan (`noteRefsChanged(owner)`, or
    coalesced). `delta.members` marks a Scene member-cell report (§5.3).
  - `id` lets a `Destroyed` entry name its id.
- Every epoch move goes through `Library::changed(h, kinds, delta)`. Unnamed (`changedUnnamed()`): two-argument
  `writeRef`, `noteRefsChanged()`, `renormalizeIds`, **any report with a null owner**, and the end of a
  `LibraryFiller::Scope` that read a file. A Scope that only duplicated names the blocks it made (`Made`, `Refs`),
  so duplicating one object is a patch (`duplicate.cc:213`).
- A sweep names its garbage. Deferred moves append when they run, in epoch order; a deferred `noteRef*` captures
  owner, id, targets and kind by value.
- The log is `mutable` (`renormalizeIds` is const and runs from `find()`). A `changesSince` visitor must not call
  `find()` or report anything: callers copy entries and work after the visit.
- `bool changesSince(uint64_t &cursor, Fn fn) const`: false, without visiting, if entries after `cursor` were
  dropped or one is unnamed.
- Capacity 1024 entries, 128 KB (the owner, 2026-12-14; v3 said 4096); consumers add thresholds (§5.10).
- **Coalescing:** a delta matching the owner, kind and `members` flag of a rescan at the head is absorbed, and
  the head entry takes a **new seq**, so a cursor that already passed it sees it again. 16 consecutive such deltas
  become one rescan. A select-all is then one entry.
- Debug invariant: each epoch move has at least one entry, in epoch order (one move may name many blocks:
  `noteRefsChanged(span)`, sweeps).
- Not the relations index's dirty list: that is consumed per settle, holds only references, drops Doomed records.

### 5.3 Scene member counts

- The evaluator asks "has this id a member cell" per candidate; `Scene::indexOf` can't answer cheaply (§4.4).
- A Scene's OptStrong cells include custom-property and slot cells (§4.4), so v2's count of all OptStrong deltas
  was wrong (C20). v3 counts only the Scene's **own member-cell reports**:
  - `add`, `addMany`, `remove`, `removeMany`, `putBack` and `prune` report through a detail overload that sets
    `delta.members`; nothing else can set it. Their reports never coalesce with others.
  - `memberCount_` (canonical id → member cells) is kept by reading the log since the Scene's cursor and applying
    `members` deltas only.
  - **Rebuilt** from the cells (O(n)) on: `changesSince` false; a `members` rescan (coalesced); any OptStrong or
    kindless report on the scene's block without `members` (custom pointers, slots, `writeRef(scene, …)` on a
    member cell, the `setValue` safety net); a generation move; `readFrom`, `assign`, `duplicate`. Each rebuild
    moves `membersRebuilt_`, which the evaluator compares (§5.4).
  - A rebuild waits while the Library is busy (deferred reports pending), or it would count them twice.
- An object delete leaves its cell, so its count is unchanged; it loses its place by not being Live.

### 5.4 Refresh: patching the lookups of changed blocks

When the epoch moved but not the table count or generation:

1. Read the log since the evaluator's cursor (its position at the last run's start). Take the full path if
   `changesSince` is false, past the threshold (§5.10), if `membersRebuilt_` moved, or on **any OptStrong or
   kindless rescan of the scene's block** (coalesced `addMany` of 16+, `putBack`, `prune`; `setValue`'s safety
   net, OQ14; `custom/api.cc:177`; `block_snapshot.cc:339`): a rescan has no targets to patch from.
2. Copy the entries. Their handles may be dead (`destroyFromHistory` isn't held back by no-collect): check
   `lib.get(h)` and the id.
3. Candidates:
   - **Changed blocks:** each entry's block, unless only `Renamed`.
   - **Membership candidates:** `from` and `to` targets of `members` deltas. Membership check only, never a
     refresh. Weak deltas (selection, active) name none.
4. For each changed block `b`, **re-checked (Live record, same id) right before `memberFor`**, since foreign code
   in an earlier `memberFor` may have deleted and destroyed it:
   - **At a place:** `memberFor` again. New parent id: relink (§5.8). New data id: move between users lists.
     **Re-derive the kept box** as `keepBoxes` would (its block, `boxOf_`, user counts; a box with no users
     left is dropped), since `memberFor` returns `box = -1` and a kept old box would get the new data's bounds
     (`evaluator.cc:283-285`). Clear `spatialKept_`, forget the box, mark dirty.
   - **Named as data:** redo each user's data part (resolve, `dataIsNull`, `dataSpatial`, box), mark dirty.
   - **Named as parent:** resolve those places' parents again, mark dirty.
   - Users lists (`dataUsers_`, new `parentUsers_`) are keyed by the **canonical** id `read` gave, resolved or
     not, so a target that comes back (undo of `core.block.delete` of a parent or mesh, a placeholder filled by
     `createWithId` or `adopt`) reaches its users (C19).
5. For each candidate and changed block: it needs a place if Live and it has a member cell or is a needed parent
   (§5.5). Add, vacate, or flip `member`.
6. Moved parents propagate through `moved_`. `full_` only for `notifyAll`, a time change, the first run. Only
   changed blocks' and their users' boxes are forgotten.

- A selection click: Weak deltas on the scene, no candidates, nothing forgotten or dirty.
- **`askOnEpoch` types** (OQ1, OQ15): every epoch move forgets their objects' kept boxes, so bounds are asked
  again, as `script-hosts.md:232` promises. Cost: O(boxes of such types) per epoch move, as today.
- `lookups_` is split: `layout_` (places mean other objects, §5.6) and `structure_` (any patch of parents or
  places).
  - `children()` keys its cache on the front store's structure version, set at the swap (`evaluator.cc:782`),
    and leaves vacant places out of the roots (`:331-341`).
  - `markDriven` sets `driven` for new places from a set of driven ids, rebuilt when `driven.version` moves
    (only when the driven set changes, `drive/sync.cc:489-496`), via `placeOf_`. A patch doesn't make the pass
    full (`evaluator.cc:440-455, 758-760`).
- `evaluateAll`'s parent and data check (`:629-630`) stays: an unreported change ends Stale and goes full.
- A data pointer changed with only a notification (a host's swap, `test_scene_cache.cc:76-102`) is handled as
  today: `markDirty`, then the pass re-reads it or ends Stale.

### 5.5 (c) Stable places

- **Vacating:** null handle in the index; `member = false`, no parent, no data; a vacant `ObjectEval` (status:
  OQ3). It leaves `placeOf_`, the users lists and its box's users. **The patch writes the vacant result into the
  back store and adds the place to `differing_`** (the walks skip vacant places, and `evaluator.cc:698-699` would
  otherwise copy the deleted object's last result into `results()`, `sceneResults` and a full BVH refit).
- **Vacant places in walks:** they stay in `order_` until the next sort and may be in `dirtyList_`; both walks skip
  them; notifications can't reach them.
- **Adding:** a block takes back its last place if still vacant (undo restores the layout), else a free vacant
  place (OQ13), else appends. All per-place arrays and both stores grow together.
- **Needed parents:** a new member brings its non-member parent chain (O(depth)). A non-member place is needed
  while a member reaches it through parents. When a member leaves or reparents, walk up its old chain: each
  non-member ancestor whose `parentUsers_` holds no member and no needed place outside the chain is vacated. A
  cycle of non-members (X→P→Q→P, then X leaves) has users only on the cycle, so it is vacated whole.
- **Compaction:** above max(64, n/4) vacancies the next run goes full, re-lays out in scene order and reports
  `changes.all`; O(1) per delete amortized.
- **What readers see** (OQ2 and OQ13 settled; OQ3, OQ4 open): null handles in `evaluatedObjects()`; place order
  stable between compactions, not the scene's, members not necessarily first; `children()`/`sceneChildren` in
  place order; `changes.all` only after a layout change, otherwise `changes.places` lists vacated, reused and
  appended places and `results().size()` may grow; a listed place may hold another object, so mirrors re-read
  the handle (`Scene::Changes`' doc says so); `Scene::evaluated(h)` of a deleted object is false.
- `stillValid` and `inScene_` assume the dense layout: `stillValid` runs only on the full path, skipped with
  vacancies or appends.
- **Rejected (OQ2):** dense places with a remap: O(n) per removal (2 MB of `ObjectEval` at 6400, about 0.3-0.5 ms)
  and `changes.all`.

### 5.6 (d) Layout version, and the index patched at the swap

- `EvaluatedStore::layout` moves only when a full lookup produces other handles or order. `others`,
  `changes.all` and the BVH compare layouts.
- **The shared `HandleIndex` is patched at the swap**, not copied (its `places_` is sized by the largest handle
  index, `evaluated.h:51-53`).
  - During the pass the front store and index keep the old layout, so foreign readers of the front stay
    consistent; the evaluator finds places through `placeOf_`.
  - The patch lists index changes. At the swap, **vacates are applied before adds**, and a vacate clears
    `places_[h.index]` only if it still points at the vacated place: a destroyed A and a new B may share a handle
    index within one patch.
  - **A pending index change forces a Changed pass**, so the swap happens: a vacant result can be bitwise equal to
    a non-transformable non-member parent's, and a Same pass would never apply the list.
  - The new back store is stale at the patched places; they go into `backDiff_`.
  - A Stale pass drops the list and goes full. Its `lookUp` then reads the unpatched index against the patched
    `members_` (`evaluator.cc:193-196, 214-216`); harmless, since those reads are hints checked by id.
  - Fallback: `places_` in shared chunks, so a copy costs O(chunks touched + largest index / chunk).
- **Appended places (crash risk):** the front is shorter than `members_`, and `evaluateAll` reads
  `old.objects[i]` (`evaluator.cc:685, 690, 698-699`; `evaluateLevel` when batching). So: `syncBack` resizes the
  back store to `members_.size()` before the pass writes `out.objects[i]` (`:703`); an appended place is dirty,
  moved and differing, never read from the front; a full pass over a shorter front starts with `differs = true`
  from a resized back store. Debug builds assert every `old.objects[i]` in bounds (`CDCC_ASSERT`; litestl's
  `Vector::operator[]` doesn't check, `extern/litestl/util/vector.h:789-797`).
- `syncBack` otherwise copies only `backDiff_`.

### 5.7 (f) The BVH

- Vacating: partial refit to empty (`bvh/bvh.h:155-170, 210-260`). Reusing: partial refit; a primitive the build
  left out fails (`geometry_bvh.h:84-92`) and `SceneBvh::update` builds, as now.
- Appending: a build (0.2-0.3 ms at 6400); deletes never append. A side list is optional (OQ6; `pick_scene.cc`
  and `nearest.cc` would stop using `boxes()`).
- `object(primitive)` may be null (vacant); queries skip it. Above 1% changed it refits all (`scene_bvh.cc:38`):
  at 400 places, a patch touching 5 places is a full refit, O(n) but cheap. Counters split partial and full
  refits (S0).

### 5.8 (e) Order, depth, cycles, and the remaining scans

- **S2-S3:** after a patch that changed a parent or added a place, `sortByParent` again (0.02 ms at 6400).
- **S5:** a dirty-driven walk replaces the sort and the walk of all places.
  - Intrusive child lists (first child, next and previous sibling) and depths per place.
  - Dirty places by depth, descending into children of places whose state moved; places whose bounds are asked
    each pass (no Invalidation) in their own list.
  - Reparenting `x` under `p` walks up from `p`; reaching `x` is a cycle. Leaving one walks it to clear
    `cyclic_`. Moved subtrees update depths.
  - `boxStale_` becomes a list of boxes invalidated since the last pass, not a scan of all boxes (`:520-523`).
  - Full passes keep `order_`, sorted lazily.

### 5.9 (b) `Scene::objects`

- After S3 the evaluator calls it only on the full path. Other callers (select-all, `targetObjects`) still rebuild
  it per epoch move; patching it from the log is deferred (OQ8).

### 5.10 Thresholds and the full path

- Patches need: a valid evaluator; no table-count or generation move; `changesSince` true; no scene rescan and
  no `membersRebuilt_` move (§5.4); at most max(64, n/8) entries and max(64, n/8) candidates (a full path costs
  about 0.5 µs per object at 6400, a patch about that per candidate plus subtree); at most max(64, n/4) vacancies.
- Otherwise the full path runs, and compacts. `SceneSettings::patchLookups` (default true) turns patches off for
  differential tests' reference documents.

### 5.11 The audit

- `SceneSettings::auditLookups`: after a pass that followed a patch and ended Same or Changed, a fresh lookup into
  scratch structures is compared by handle: Live members and needed parents; per place member flag, parent and
  data handles, modes, null flags, kept box and its user counts, cycle flag, depth; `memberCount_` against the
  cells; each kept Spatial against a fresh `get<Spatial>` (a stale one is a use-after-free in `boundsOnly`,
  `evaluator.cc:529`). ModelFailed places are skipped. A difference is Internal, naming block and field.
- **Its calls are not counted:** `memberFor` calls and evaluations made by the audit stay out of the counters, so
  counted tests hold with it on.
- It doubles foreign `read` calls, and alternating hosts would get Internal, not FailedPrecondition. Off by
  default; the native harnesses (`scene_doc.h`, `command_doc.h`) switch it on in debug builds; wasm tests,
  benches and the alternating-host tests (`test_scene_cache.cc:288-295`, `test_scene_bulk.cc:143-147`) don't.
  Mutation checks that only the audit catches run in a debug build or with it on explicitly, since the pre-commit
  gate is release.

## 6. Correctness constraints and edge cases

- **Foreign reads during a patch:** later entries are seen next run; candidates are re-checked before `memberFor`
  (a read may `markDeleted` and `destroyFromHistory` one, `lifetime.cc:150`); `collect()` can't run
  (`evaluator.cc:852`).
- **Undo and redo of an object delete:** undo is `restoreFromHistory` (`State`) and the child's reparent back; the
  object takes back its old place. Undo of a scene unlink is `putBack`: `members` deltas, or a rescan (full) past
  16.
- **Targets that come back:** `core.block.delete` of a parent or shared mesh, `keepChildrenWorld=false`, and
  placeholders filled later reach their users through the users lists (§5.4).
- **Scene cells that aren't members:** a custom pointer or slot on the scene naming a loose object rebuilds
  `memberCount_` and goes full; it never gives the object a place, and clearing it never drops a member.
- **Ownerless reports** (a wrong scene handle, a failed `find`) are unnamed: full path.
- **Linking or unlinking many objects** (16+ deltas coalesce): full path (§5.4). Link 20, evaluate, link 1: the
  absorbing head takes a new seq, so the last link isn't lost.
- **Kept boxes on refresh:** changing an object's data from shared mesh A to B re-derives its box; A's box keeps
  A's bounds (§5.4).
- **Handle reuse in one patch:** A evicted and destroyed, B made with A's handle index: vacates first, slot cleared
  only if still A's (§5.6).
- **Vacant results:** written by the patch; the pass is Changed whenever the index changes (§5.5, §5.6).
- **Appends:** back store resized before writes; a time change right after an append (§5.6).
- **Non-member parents:** a reparent onto a loose object with no place adds it; a reparent away vacates an unneeded
  parent; a non-member cycle left by its last member is vacated whole (§5.5).
- **History eviction:** an InHistory block had no place; its `Destroyed` entry only re-resolves users of its id.
- **Duplicate** of one object is named (§5.2). **Renames** are ignored. **Select-all** is one entry, no candidates.
- **Handle reuse in general:** `HandleIndex::find` compares the whole handle (`evaluated.h:59-63`).
- **Placeholders, aliases:** Live only via a named `setState`; a generation move goes full and rebuilds counts.
- **Cycles:** `sortByParent` until S5; S5 tests cycles of length 1, 2, more.
- **Driven overrides:** per place from a set; `driven.all` as now; a `driven.version` move is a full pass.
- **Shared data blocks:** a change refreshes all users, as a notification does now.
- **Data pointers, attachments, overrides:** named, or notified (C7); `modeFor` re-runs; Dynamic modes asked each
  pass.
- **Readers of the front store:** unchanged during a pass (§5.6).
- **Threads:** main thread only (`docs/embedding.md:413`); BVH workers never run during a patch.
- **Several scenes:** own cursors; one evaluated rarely overflows once and goes full.
- **Cross-block answers:** only `askOnEpoch` types keep today's re-asking (C5); the audit finds the rest.

## 7. Stages

Each stage builds, passes `node tools/gate.mjs pre-commit`, and is committed alone. Mutation checks: a deliberate
bug that a test must catch. **Readiness (review 2):** S0 and S1 ship alone; S2 needs §5.3's own-report counts,
§5.4's rescan rule and box re-derivation; S3 needs handle-reuse order, vacant results, back-store resizing and
needed-parent vacating; S4 and S5 are optional for correctness.

| Stage | Content | Tests |
|---|---|---|
| S0 | Counters: full lookups, patches, `memberFor` calls, evaluations, places visited, `Scene::objects` rebuilds, `syncBack` copies, BVH builds, partial and full refits. `bench_scene_commands` at 400/1600/6400, evaluated: delete, undo, reparent, set data, selection click, add; `d.run` timed alone; the incremental walk at 6400; a case with shared Invalidation data blocks. | `test_scene_growth.cc`: `oneEvaluatedDelete(n)` prints the counters at 400 and 6400, asserting today's behavior. Numbers and time target into §11. |
| S1 | The change log (§5.2): every site, both targets, null owners unnamed, coalescing with re-sequencing, named duplicate. No consumer. | `tests/lib/test_change_log.cc`: entries per §4.1 operation, also deferred during a sweep and load with the owner destroyed first; `writeRef` and `relinkRef` carry both targets; a null owner is unnamed; `renormalizeIds` through a const Library; unnamed and overflow make `changesSince` false; select-all coalesces; link 20, read, link 1, read: the last is seen; duplicating one object is named; each epoch move has at least one entry, in order. Mutations: no entry in `setState`; `noteRefsChanged()` named; cursor not advanced; deferred delta by reference; absorbed delta keeps its old seq; only `to` logged for `writeRef`. |
| S2 | `memberCount_` from own reports (§5.3); refresh (§5.4): canonical unresolved users lists, membership-only candidates, scene rescans full, candidate re-check, box re-derivation, `lookups_` split, `markDriven` via `placeOf_`, per-block box forgetting, `askOnEpoch`; `sortByParent` after a parent change; the audit with uncounted calls; `patchLookups`, `auditLookups`. A change of the set of places goes full. C5's tests and docs, `test_scene_cache.cc:210`. | `test_scene_incremental.cc` adds: selection, select-all, active (command and `setValue`), overrides, a Spatial-changing attach and detach, rename, host destroy and restore, a host data swap with a notification, cycles, two members' non-member parents swapped, a member cell via two-argument `writeRef` and via direct write plus `noteRefsChanged()`, a scene custom pointer set to a loose object and cleared, a scene slot, `addMany` of 20, data moved from shared mesh A to B. Reference `patchLookups = false`; compared by handle (discovery order, `evaluator.cc:213-222`); BVH results as sets. Counted (audit on): a click forgets no box and evaluates nothing; a reparent at 400 and 6400: no full lookup, same `memberFor` calls and evaluations. Mutations: users lists by resolved block; scene targets refreshed; all OptStrong deltas counted as members; a rescan patched; data users not refreshed; old box kept on a data change; `markDriven` resets all; changed block's box kept; candidate not re-checked. |
| S3 | Stable places (§5.5); layout and the index patched at the swap (§5.6); vacant results written; forced Changed on index change; appends differ, back store resized, bounds asserts; walks and `children()` skip vacant places; needed-parent vacating; BVH refits; compaction. §4.3's readers, docs and tests updated. | Differential edits: object delete, undo, redo; `core.block.delete` of a parent with children and of a shared mesh, then undo; `keepChildrenWorld=false`, undo; placeholder parent and data filled by `createWithId` and `adopt`; add, remove, re-add; delete of a non-member parent; reparent onto a loose object; reparent away from a non-member parent; a non-member cycle left by its member; evict A and make B with its handle index in one patch; a time change after an append; a place reused by another object; host destroy (`placeCount` per OQ3). `changes.places` covers each place whose handle or result differs; a vacated place's result is vacant. A foreign read of `Scene::evaluated` mid-pass. BVH equals brute force, as sets. Compaction reports `changes.all`. `children(null)` has no vacant place. Counted growth (audit on): one evaluated delete at 400 and 6400 has no full lookup, no BVH build, same `memberFor` calls and evaluations. Mutations (debug): with two or more vacancies, undo doesn't retake the old place (assert the place); no `parentUsers_`; index patched before the pass; vacate clears B's slot; vacant result not written; Same pass allowed with a pending index change; `old.objects[i]` read for an append (caught by the bounds assert); back store not resized; vacant place not skipped in `dirtyList_`; no BVH vacate; cycle not vacated; vacancies not counted. |
| S4 (optional, OQ6) | BVH side list; `pick_scene`, `nearest` move to `SceneBvh` queries. | Add-object bench flat; queries equal brute force with appends. |
| S5 (expected, OQ7) | Dirty-driven walk, child lists, depths, local cycle checks, incremental `boxStale_` (§5.8). | Counted: places visited and boxes scanned per evaluated delete equal at 400 and 6400, also with shared data blocks. Long chains, deep cycles. Mutations: no subtree depth update; `cyclic_` kept when a cycle breaks; a stale box not listed. |
| S6 | Growth and docs. | `grows()`: evaluated delete one at a time, evaluated reparent, 400/6400. Bench beside S0. Docs: `embedding.md`, `script-hosts.md:232`, `debugging.md`, `modules.md`. |

- **C5's tests and docs (S2):** `tests/wasm/object.test.ts:226-231` and `tests/bind/test_bind_object.cc:247-273`
  use foreign types, which default to `askOnEpoch`, and keep passing; `test_scene_bulk.cc:300-302`,
  `docs/embedding.md:442-456` and `docs/script-hosts.md:232` change.
- **Hosts after S3:** forgedcc's readers of §4.3 tolerate null handles, and its extract tests stop assuming places
  0 and 1. Both hosts run their tests with `auditLookups` on once S2 lands.

## 8. Claims this design depends on

- **C1** Every epoch move is at one of §4.1's 26 sites; `epoch_` (`library.h:563`) is written elsewhere only by
  `LibraryFiller`.
- **C2 (v3)** Each site can name its block, except two-argument `writeRef`, `noteRefsChanged()`, `renormalizeIds`,
  and reports with a null owner (`scene.cc:34-38`, `resolve_write.cc:25`), which are unnamed. `writeRef(owner, …)`
  and `relinkRef` change two targets (`library.cc:409-411`, `placeholder.cc:102-104`). Sweeps name their garbage;
  deferred reports capture by value.
- **C3** A lookup depends only on §4.2's inputs (`evaluator.cc:63-83, 149-232, 393-430`).
- **C4** A change of `read`'s parent or data comes with a named report for the object or a notification of it.
  Object reports parent and data (`object.h:183-191`); ForeignObject has no data and reports its parent
  (`foreign_object.cc:175-180`). Other Transformables: a notified change is caught as Stale (`:629-630`).
- **C5 (v2)** In-repo tests and docs rely on epoch moves re-asking kept bounds (§7); `askOnEpoch` keeps that for
  opted-in types (OQ1, settled).
- **C6** Every change of a Scene's member cells is reported, named or unnamed (the relations plan's C6).
- **C7 (v3)** A data pointer changes with a named `setState` or `adoptData`, or with a bus notification of the
  block (a host's swap, `test_scene_cache.cc:76-102`), which is handled as today by `markDirty` and the Stale
  check.
- **C8** Only `SceneEvaluator` and `SceneBvh` use the index's pointer identity (`evaluator.cc:496, 768`;
  `scene_bvh.cc:16, 38`).
- **C9 (v3)** §4.3's list of readers and tests that assume the dense layout or exact counts is complete. (v1 and v2
  lists were short.)
- **C10** `Bvh::refitPositions` handles a primitive losing and regaining bounds, and refuses only primitives the
  build left out (`bvh.h:155-170, 210-260`; `geometry_bvh.h:84-92`).
- **C11** The API is main-thread only; no `collect()` runs during `run` (`evaluator.cc:852`), but
  `destroyFromHistory` can (`lifetime.cc:150`).
- **C12** Destroying an InHistory or Doomed block never changes a place (`evaluator.cc:28-32`).
- **C13 (v3)** After S3 the O(n) left is `sortByParent` (0.02 ms at 6400), the walk of all places (0.03-0.17 ms),
  the `boxStale_` scan (O(kept boxes), `:520-523`) and, at small n, full BVH refits past 1%. S5 removes the first
  three.
- **C14 (v3)** During a pass nothing reads the index but foreign readers of the front store; `markDriven` moves to
  `placeOf_`; a Stale retry's `lookUp` reads it only for hints checked by id (`evaluator.cc:193-196, 214-216`).
- **C15** `markDriven` returns true whenever `lookups_` moved, making the pass full (`:440-455, 758-760`).
- **C16** `syncBack` copies everything when sizes differ (`evaluator_dirty.cc:62-63`).
- **C17** `Scene::indexOf` rebuilds in O(n) on any miss after an epoch move (`scene.cc:61-68`).
- **C18** A bench delete names the deleted object, the reparented child and, under a budget, the evicted object;
  probably not the scene (its cell stays, `block_commands.cc:96`).
- **C19 (v3)** Users lists keyed by `read`'s **canonical** ids, resolved or not, reach every place whose resolved
  parent or data can change with a block's state (today: `sameTarget`, `:401-403`).
- **C20 (v3; broke in v2)** v2: a Scene's OptStrong cells are its member cells. False: custom properties and
  slots (§4.4). v3: member cells change only through `add`, `addMany`, `remove`, `removeMany`, `putBack`,
  `prune`, `readFrom`, `assign`, `duplicate`; any other OptStrong or kindless report on the scene rebuilds the
  counts and goes full.
- **C21 (v3)** The Scene's member methods call no foreign code, so the reports they tag are exactly their own.

## 9. Open questions

- **OQ1 (settled 2026-12-13: narrowed, with the `askOnEpoch` opt-in, as recommended)** An epoch move means "the
  blocks it names changed"; only an unnamed report means "anything". Foreign object types (`defineObjectType`)
  default to `askOnEpoch`, so `script-hosts.md:232` and two tests hold; C++ types get the narrowed rule
  (`embedding.md`, `test_scene_bulk.cc:300-302` change); forgedcc and UberTopo check for cross-block answers with
  the audit on. Its scope is OQ15.
- **OQ2 (settled 2026-12-13: stable places, as recommended)** Rather than a dense remap (O(n), `changes.all`).
- **OQ3 (v3; settled 2026-12-13: a new `EvalStatus::Vacant`, as recommended)** How a vacant place reads. Recommendation (changed): a new `EvalStatus::Vacant`, with a null handle
  and `member = false`. `NoTransform` (v2) can't be told from a non-transformable non-member parent; the bindings,
  JS `sceneResults` and tests learn the new value, and `object.test.ts:344`'s `placeCount` becomes "no member
  place".
- **OQ4** `objectsInRegion` in place order (recommended), or scene order by sorting hits (O(n) index after an epoch
  move, C17)? Ties resolve by place, so tests compare sets.
- **OQ5 (v3)** Thresholds: max(64, n/8) entries and candidates; compaction above max(64, n/4) vacancies; 1024 log
  entries; 16 deltas before coalescing; any coalesced or kindless rescan of the scene goes full.
  Recommendation: start there, tune with S0.
- **OQ6** Appends build the BVH (recommended; deletes never append), or a side list (S4)?
- **OQ7** S5, the dirty-driven walk: plan on it (recommended); confirm with S3's numbers.
- **OQ8** Patch `Scene::objects`? Recommendation: defer.
- **OQ9** `evaluateMany` types stay full? Recommendation: yes.
- **OQ10** Log in `detail::` (recommended; its consumers are in-repo) or public?
- **OQ11 (v3)** The audit: on in the native debug harnesses, its calls excluded from counters, off elsewhere
  (recommended); never on by default in the library.
- **OQ12** `children()` and `recorded()` keep lazy O(n) rebuilds? Recommendation: yes.
- **OQ13 (settled 2026-12-13: another object may reuse a vacant place)** Documented in `Scene::Changes`.
- **OQ14 (new; settled 2026-12-13: accept the full path for now, as recommended)** `setValue`'s safety net (`resolve_write.cc:91`) reports a kindless rescan of the owner after every
  Pointer set, so setting `activeObject` through a path takes the full path (the `SetActive` command doesn't).
  Recommendation: skip the net for members whose `cell` setter reports with an owner (the relations plan's OQ2),
  in a separate change; until then accept the full path.
- **OQ15 (new; settled 2026-12-13: forget kept boxes only, as recommended)** `askOnEpoch`'s scope: forget kept boxes only (recommended; that is what `script-hosts.md:232`
  promises, and `read` answers already need a notification), or also mark the objects dirty so `read` is asked
  again (O(objects of such types) foreign reads per epoch move)?

## 10. Pressure test record

### Review 1 (2026-12-13, of v1 at `9788b28`; fresh-context agent; read the code; the coordinator re-checked each finding)

**Survived:** C1, C2 (deferred deltas by value), C3, C4, C6, C7, C8, C10, C12, C15, C16; C17 for another reason.

**What broke, and how v2 changed:**
- **Targets that come back were missed (wrong results):** users lists keyed by resolved blocks. → keyed by
  `read`'s ids (§5.4); C19.
- **C5 broke:** tests and docs promise epoch moves re-ask kept bounds. → OQ1, `askOnEpoch`.
- **C9 broke:** more readers assume the dense layout. → §4.3.
- **A selection click re-asked mesh bounds** (targets refreshed; `m.box` is the data's box). → membership check
  only.
- **S2's "places identical" was false** (discovery order). → by-handle comparison.
- **C14 broke:** `places_` is sized by the largest handle index. → index patched at the swap.
- **"Epoch moves equal entries"** can't hold. → at least one entry per move.
- **Appended places would crash** `evaluateAll`. → appends differ; full-pass guard; vacant places skipped.
- **`memberCount_` stale after unnamed changes.** → log-derived, rebuilt (§5.3).
- **`children()`**, **reused places**, **the audit's side effects**, **the 0.15 ms target**, and smaller items
  (thresholds, coalescing, const append, dead handles, undo without `putBack`, renames, C18). → §5, OQ7, OQ11,
  OQ13.

### Review 2 (2026-12-13, of v2 at `708f634`; fresh-context agent; read the code; the coordinator re-checked each finding)

**Survived:** C1, C3, C4, C6, C8, C10, C11, C12, C15, C16, C17, C18; C19 if keys are canonical.

**What broke, and how v3 changed:**
- **C20 broke:** custom properties (`scene/custom/internal.h:218`, `custom/api.cc:244-245`) and slots put
  OptStrong cells on a scene, so a custom pointer to a loose object would give it a place, and clearing one could
  drop a member. → counts only from the Scene's tagged own reports; anything else rebuilds and goes full (§5.3);
  C20, C21.
- **C2:** `writeRef(owner, …)` and `relinkRef` change two targets; owners can be null. → `from` and `to`; null
  owner unnamed.
- **C7:** a data pointer can change with only a notification (`test_scene_cache.cc:76-102`). → reworded; handled
  as today.
- **C9:** still missing `test_scene_bvh.cc:~207-243`, `test_scene_cache.cc:210`, `object.test.ts:344`. → §4.3.
- **C13:** `boxStale_` scans all boxes per pass; BVH full refits past 1% at small n; refit counters mixed. → S5,
  S0 counters, C13.
- **C14:** a Stale retry's `lookUp` reads the unpatched index; harmless hints. → stated.
- **Scene rescans carry no targets** (coalesced `addMany`/`putBack`/`removeMany`/`prune`; kindless rescans from
  `resolve_write.cc:25, 91`, `custom/api.cc:177`, `block_snapshot.cc:339`), so linking 20 objects patched nothing.
  → any OptStrong or kindless scene rescan goes full (§5.4); OQ5, OQ14.
- **An absorbed delta was lost** after a cursor passed the head. → the head takes a new seq.
- **Kept boxes on refresh:** `memberFor` returns `box = -1`; a kept old box would get the new data's bounds. →
  re-derived per refreshed place.
- **Handle reuse in one patch** could hide B. → vacates first; clear only if still A's.
- **Nothing wrote the vacant result,** and a pass could end Same with an index change pending. → the patch writes
  it; a pending index change forces Changed. OQ3 now recommends `EvalStatus::Vacant`.
- **The back store must be resized** before writes after an append. → §5.6.
- **Non-member parent cycles never vacated.** → needed-parent rule (§5.5).
- **Foreign code could destroy a later candidate** before its `memberFor`. → re-check each candidate.
- **The audit's own calls broke counted tests** in debug presets. → excluded from counters.
- **Mutation checks tests couldn't catch:** unchecked `Vector::operator[]` (→ `CDCC_ASSERT` bounds checks, debug);
  "no `parentUsers_`" belongs in S3; "`markDriven` resets all" needs counted evaluations; "old place not taken
  back" needs two vacancies; audit-only checks need debug or the audit on. → §7.
- **Smaller:** duplicating one object went full (→ named Scope); `askOnEpoch` could only forget boxes (→ OQ15);
  `changesSince` visitors mustn't `find()`; rebuilding counts with deferred reports pending double-counts (→ waits
  while busy); tests for a reparent onto a loose object and a non-member parent vacated by a reparent (→ S3).
- **Readiness:** S0, S1 alone; S2 after §5.3, §5.4's rescan rule and box re-derivation; S3 after the §5.5-§5.6
  fixes. → §7.

**Disagreements:** none.

## 11. What building found

### S0 (2026-12-13): counters, and what each step costs today

- **Built:**
  - `Scene::Counters` (`scene.h`), each documented: `rebuilds` (full lookups, now counted inside `lookUp`),
    `patches` (always 0), `memberForCalls`, `objectsEvaluated`, `placesVisited`, `boxesScanned` (the
    `boxStale_` scan, for S5), `objectsRebuilds` (`Scene::objects`), `placesCopied` (`syncBack`).
  - `SceneBvh::Counters` (`scene_bvh.h`): `partialRefits` and `fullRefits`; `refits` stays, as their sum.
  - `bench_scene_commands`, part `evaluated` (`node tools/bench.mjs scene_commands -- --only evaluated`): at
    400/1600/6400 objects in chains of four, 50 steps per case, each followed by `evaluateScene`; the mean ms
    per step, and below it the counters per step. A `bench.Shape` data type (Spatial, Invalidation) for the
    data cases. Each case settles (`auditRelations()`) before timing.
  - `test_scene_growth.cc`: `oneEvaluatedDelete`, `oneEvaluatedReparent`, `oneSelectionClick` and
    `oneNotified` count one step after a warm-up step, under a budget of one, at 400 and 6400, print the
    counters, and assert today's numbers.
- **Counters per step** (the test's, at 400 / 6400; exact):

  | Step | Full lookups | `memberFor` | Evaluated | Visited | `objects()` | Copied | BVH |
  |---|---|---|---|---|---|---|---|
  | Delete, evaluated | 1 / 1 | 398 / 6398 | 398 / 6398 | 398 / 6398 | 1 / 1 | 0 / 0 | build |
  | Reparent, evaluated | 1 / 1 | 400 / 6400 | 794 / 12794 | 794 / 12794 | 1 / 1 | 0 / 0 | full refit |
  | Selection click | 0 / 0 | 0 / 0 | 400 / 6400 | 400 / 6400 | 1 / 1 | 0 / 0 | none |
  | One object notified | 0 / 0 | 0 / 0 | 3 / 3 | 400 / 6400 | 0 / 0 | 3 / 3 | partial refit |

  The bench's means over 50 steps, at 400 / 6400 (patches 0 everywhere; boxes scanned 0 but where shown):

  | Case | Full lookups | `memberFor` | Evaluated | Visited | Copied | BVH per step | `localBounds` |
  |---|---|---|---|---|---|---|---|
  | Delete, budget of one | 1 | 374.5 / 6374.5 | 374.5 / 6374.5 | same | 0 | 1 build | 0 |
  | Undo of a delete | 1 | 400 / 6400 | 400 / 6400 | same | 0 | 1 build | 0 |
  | Reparent one | 1 | 400 / 6400 | 602 / 9662 | same | 0 | 1 full refit | 0 |
  | Set one object's data | 1 | 400 / 6400 | 602 / 9662 | same | 0 | 1 build | 1 |
  | Selection click | 0 | 0 | 400 / 6400 | same | 0 | none | 0 |
  | Add one | 1 | 425.5 / 6425.5 | 425.5 / 6425.5 | same | 0 | 1 build | 0 |
  | One notified (incremental) | 0 | 0 | 3 | 400 / 6400 | 10.9 / 130.9 | 1 partial refit | 0 |
  | One notified, shared data | 0 | 0 | 3 | 400 / 6400; 100 / 1600 boxes | 10.9 / 130.9 | 1 partial refit | 0 |
  | Delete, shared data | 1 | 374.5 / 6374.5 | 374.5 / 6374.5 | same | 0 | 1 build | 100 / 1600 |

  `objects()` rebuilds once per structural step (the evaluator asks first after the command's last epoch move),
  and not in incremental steps.
- **Bench** (ms per step, medians of 4 runs, clang RelWithDebInfo, `eb95533` with S0's changes):

  | Case | 400 | 1600 | 6400 | 400→6400 |
  |---|---|---|---|---|
  | Delete, budget of one | 0.090 | 0.342 | 1.391 | 15× |
  | of which `d.run(delete)` | 0.019 | 0.023 | 0.034 | 1.8× |
  | the evaluator's share (total minus `d.run`) | 0.071 | 0.319 | 1.357 | 19× |
  | Undo of a delete | 0.075 | 0.292 | 1.305 | 17× |
  | Reparent one | 0.113 | 0.410 | 1.850 | 16× |
  | Set one object's data | 0.104 | 0.426 | 2.051 | 20× |
  | Selection click | 0.055 | 0.204 | 0.860 | 16× |
  | Add one | 0.097 | 0.317 | 1.448 | 15× |
  | One notified (the incremental walk) | 0.0023 | 0.0073 | 0.028 | 12× |
  | One notified, shared data | 0.0043 | 0.0076 | 0.031 | 7× |
  | Delete, shared data, budget of one | 0.126 | 0.484 | 2.306 | 18× |

  `deleteone`'s evaluated line in the same session: 0.087, 0.404, 1.631. §2's 1.93-3.16 ms at 6400 and the
  relations plan's 2.33 were under other load; compare within one run.
- **Where building corrected the design:**
  - **A reparent or a data change passes `stillValid`:** the old parent or data is still Live, so `sameTarget`
    holds (§4.1 implied a failed `stillValid`). The full pass runs until it reaches the object, ends Stale at
    `evaluateAll`'s id check, looks up, and runs a second full pass: about 1.5n evaluations (602 at 400, 9662
    at 6400), which makes them the costliest steps (1.85 and 2.05 ms at 6400). §2 profiled only the delete.
    S2's named entries patch the object before the pass, so the design holds.
  - **A selection click does no lookup today;** its cost (0.86 ms at 6400) is the full pass that any epoch
    move forces (`full_`, `forgetBoxes`). S2's gain there comes from §5.4 step 6 (no `full_` on a patched
    epoch move), not from avoiding a lookup.
  - **`syncBack` copies every place** in the first incremental pass after a step that changed the index
    (`backAll_`): 130.9 copies per notified step at 6400 is 6400 once, then 3 per step. The evaluated delete
    loop doesn't show it, since all its passes are full. After S3 the index is patched, not replaced, so this
    should go; S3's counted test should end with a notified step and assert `placesCopied`.
  - **Setting data builds the BVH:** the object had no bounds when the tree was built, so the refit fails
    (C10). After S3 an object that first gains bounds still builds, as a reused place does (§5.7).
  - **Kept boxes:** a delete with shared Invalidation data asks every kept box again (n/4 `localBounds`
    calls), and costs 2.31 against 1.39 ms at 6400, with a `localBounds` that only returns a box. The
    `boxStale_` scan of 1600 boxes adds about 3 µs to an incremental pass at 6400 (0.031 against 0.028 ms):
    S5's incremental `boxStale_` matters less than its walk.
  - **Counters not in §7's list:** `boxesScanned` (S5's counted test needs it). `rebuilds` already counted
    full lookups and keeps its name; its increments moved into `lookUp`. `SceneBvh::Counters::refits` stays as
    the sum, so existing tests keep their meaning.
- **The time target** (§3's "comes from S0"):
  - **After S3:** the evaluator's share of an evaluated delete at 6400 is at most 0.1 ms (today 1.36), and at
    most 4× the same run's incremental walk at 6400 (0.028 ms today). What is left then is the walk, about
    0.03 ms, `sortByParent`, about 0.02 ms (§2), and a patch of a few `memberFor` calls. Counted: no full
    lookup, and `memberFor` calls and evaluations equal at 400 and 6400.
  - **After S5:** flat, the share at 6400 within 1.5× of the share at 400 in the same run.
  - **The other steps:** after S2 a selection click costs about the incremental walk (at most 0.05 ms at
    6400; today 0.86). Undo, reparent and set data meet the delete's target after S3. Add one appends, so it
    keeps a BVH build (0.2-0.3 ms at 6400, §5.7) unless S4 is built.
- **Mutation checks:** without `memberForCalls++` in `memberFor`, `test_scene_growth` fails
  (`s.memberForCalls == live`); without `fullRefits++` in `SceneBvh::update`, it fails
  (`parent.bvh.fullRefits == 1`).
- **Gates:** pre-commit 270; native-msvc-debug 269; wasm-st-debug 265 (it builds the benchmarks).
  `test_scene_growth` takes 13.2 s in msvc debug and 10.7 s in wasm-st-debug.

### S1 (2026-12-14): the change log, no consumer

- **Built:**
  - `detail::ChangeLog` (`lib/change_log.h`, `.cc`), owned by the Library: a ring of 1024 `ChangeEntry`
    (`seq`, `firstEpoch` and `epoch`, handle, id, `ChangeKinds`, `RefDelta`, `unnamed`). Read access is
    `Library::changeLog()`, as `relationsStats()` is; `changesSince(cursor, fn)` is the log's.
  - Every epoch move goes through `Library::changed(h, kinds, delta)` or `changedUnnamed()`, or their parts,
    `moveEpoch()` then `name(h, id, …)`, for a move that names several blocks or ids captured earlier. A null
    handle or id is unnamed. `epoch_` is now written only in `moveEpoch()`; `LibraryFiller` no longer writes it
    (C1).
  - `runOrDefer` is a template: the immediate path builds no `std::function`, so the bigger captures of
    deferred reports don't allocate when nothing is deferred.
  - `RefDelta::members` is set only through `noteRefAdded` and `noteRefRemoved` overloads taking a
    `detail::MemberCell` tag, which only `Scene` can construct (C21). `add`, `addMany`, `remove`,
    `removeMany`, `putBack` and `prune` use them; `pruneRemoved` goes through `prune`.
  - `LibraryFiller::Scope` takes `Reading::File` in `fillFile` (load and append) and `resolvePlaceholders`;
    at its end, if the epoch moved inside it, the log gets an unnamed entry. It doesn't move the epoch itself.
  - `tests/lib/test_change_log.cc` (needs `coredcc_scene`, for the member tests): §7's S1 row. A `Reader`
    checks after every read that each epoch move since the last read is covered by an entry's
    `[firstEpoch, epoch]`, that entries are in seq and epoch order, and that the log's last epoch is the
    Library's.
- **The 26 sites** (§4.1) and what they log:

  | Site | Entry |
  |---|---|
  | `addRecord` | `Made` |
  | `renormalizeIds` (const, through `find()`) | unnamed |
  | `setState` (delete, restore, host destroy and restore, adopt, doom) | `State` |
  | `writeRef(owner, …)` | `Refs`, `from` and `to`; unnamed with a null or dead owner |
  | two-argument `writeRef` | unnamed |
  | `noteRefAdded`, `noteRefRemoved` | `Refs`, `to` or `from`; deferred with owner, id and delta by value |
  | `noteRefsChanged(owner)` | `Refs` rescan of any kind; deferred by value |
  | `noteRefsChanged(span)` | one move, a `Refs` rescan per owner (an empty span: unnamed) |
  | `noteRefsChanged()` | unnamed |
  | `setSlot`, `removeSlot` | `Refs` delta; a slot that changes kind is a rescan |
  | `setOverride` (two sites), `clearOverride` (deferred) | `Overrides` |
  | `attach`, `detach`, `detachOpaque`, `attachOpaque` | `Attachments` |
  | `adoptData` | `Data` |
  | sweep (`destroyBlocks`, `gc.cc`) | one move, `Destroyed` per block, with the id it had |
  | `relinkRef` | `Refs`, `from` and `to` |
  | `rename` | `Renamed` |
  | filler `addAttachment`, `readAttachment` | `Attachments` |
  | filler `refsChanged` (a duplicate's remap) | now `noteRefsChanged(span)`: named rescans |
  | end of a file-reading `Scope` | an extra unnamed entry |

- **Where building corrected the design:**
  - **At 4096 entries the ring was 512 KB, not about 200 KB:** an entry is 128 bytes on 64-bit native builds (three
    24-byte `BlockId`s: the block's and two targets). And it is allocated whole when the Library is made: grown
    lazily, it failed two memory tests (`test_lib_block_io`'s worst allocation per read under 64 KB, and
    `test_scene_custom`'s bytes per block), because the log's growth was charged to whatever ran then.
  - **So the owner cut it to 1024 entries, 128 KB** (2026-12-14). That is above the patch threshold at 6400 objects
    (n/8 = 800); an overflow only means one full lookup.
  - **A run of deltas reaches back past a cursor.** Scene `add` and `remove` of one object, read, then
    `addMany` of 20: the earlier two were the run's first, so the 16th delta folds 15 entries, two of them
    already read, into a rescan with a new seq. Correct (a reader sees the rescan again), but the rescan's
    `firstEpoch` can be older than the reader's cursor.
  - **Coalescing compares `RefDelta::kind` and treats kindless rescans as their own kind:** a
    `noteRefsChanged(owner)` rescan absorbs only another such rescan of the same owner, never a delta. So a
    select-all (Weak) stays Weak, and an OptStrong scene slot doesn't fold into a members rescan.
  - **`changesSince` moves the cursor when it returns false** as well, since the caller then goes over
    everything; the plan didn't say.
  - **The log isn't declared `mutable`:** `renormalizeIds` already writes through a `const_cast` `self`. Only the
    debug `visiting_` flag is mutable.
  - **Debug checks:** `moveEpoch` asserts that the previous move has an entry (so a direct `epoch_++` aborts at
    the next report), the log asserts entries come in epoch order, and `find()` and any report assert they
    aren't called from a `changesSince` visitor. All existing tests pass under them in clang debug.
- **Mutation checks**, each applied alone in RelWithDebInfo:
  - No entry in `setState` (a bare `epoch_++`): `test_operations` (the delete's `State` entry, and the
    coverage check); in debug builds `moveEpoch`'s assert too.
  - `noteRefsChanged()` named (an entry with a null handle, not unnamed): `test_operations` and `test_cursor`
    (`r.unnamed()`).
  - Cursor not advanced: `test_operations` (the second read sees the first's entries again), and every test.
  - Deferred delta by reference: `test_deferred_sweep` and `test_deferred_load` (`to` is the target
    reported, not the cell's later null).
  - An absorbed delta keeps its old seq: `test_scene_members` (link 20, read, link 1, read: the last read is
    empty, and its epoch move has no entry).
  - Only `to` logged for `writeRef`: `test_operations` (`from` of the second and last `writeRef`).
- **Cost:** none measurable. `node tools/bench.mjs scene_commands -- --only evaluated`, medians of 4 runs
  with 0.5-2 cores busy otherwise, ms per step at 400 / 1600 / 6400 (S0's 6400 in brackets): delete 0.123 /
  0.323 / 1.425 (1.391), of which the command 0.025 / 0.021 / 0.038 (0.034); undo 0.074 / 0.307 / 1.475
  (1.305); reparent 0.131 / 0.434 / 1.893 (1.850); set data 0.113 / 0.431 / 1.946 (2.051); click 0.074 /
  0.239 / 0.893 (0.860); add 0.097 / 0.320 / 1.435 (1.448); one notified 0.0025 / 0.0069 / 0.0267 (0.028);
  shared data 0.0060 / 0.0086 / 0.0291 (0.031); delete with shared data 0.129 / 0.582 / 2.241 (2.306). From
  -5% to +13% against S0's run, in both directions; a run just before had undo at 1.227. Counters are
  unchanged.
- **Gates:** pre-commit 271; native-msvc-debug 270; wasm-st-debug 266 (S0: 270, 269, 265; one new test). The
  full clang debug suite (273) also passed, under the debug checks above.
- **For later stages:**
  - A consumer reads `changeLog().newest()` as its starting cursor, and must check `lib.get(h)` and the id:
    deferred entries name owners the sweep destroyed first (`test_deferred_sweep`).
  - A file-reading scope's unnamed entry comes after named ones for the same load (records `Made` before the
    scope, `State`, `Data` and `Attachments` inside it); only the unnamed one matters to a consumer.
  - `noteRefsChanged(span)` with an empty span still moves the epoch, so it is unnamed; no caller in the repo
    passes one.

### S2 (2026-12-14): lookups patched for the blocks a change names

- **Built:**
  - `scene/evaluator_patch.cc`: `SceneEvaluator::patch`, which reads the change log from the evaluator's cursor
    and returns `Patched`, `Full` or `Rebuild`. Each step either completes or goes full before anything is
    changed, except the last check, which runs after the apply:
    1. Read the entries up to the limit, max(64, n/8). If the log answers false, an entry is over the limit, or
       the scene rebuilt its member counts since the last run, go full.
    2. Collect the candidates: the blocks the entries name, other than renames, and the targets of the scene's
       member deltas. A member target is checked for membership only. It goes full if it has a place, or if it
       is Live and a member cell names it.
    3. Classify each named block. One with a place that is gone, or whose id changed, goes full. One with no
       place that is a member or the parent of a place goes full. One with a place is refreshed.
    4. Look the refreshed places up again with `memberFor`, after checking the handle and id once more. Then
       compute the new data part (`lookUpData`) of each place whose data names a refreshed id, and the new
       parent of each place whose parent does. A parent that resolves to a block with no place goes full.
    5. Check every handle again, since foreign code in a `read` may have deleted any of them.
    6. Apply:
       - relist the users;
       - keep `driven` and `parentDepth`;
       - re-derive the kept boxes (`releaseBox`, then `deriveBox`);
       - forget the named blocks' own boxes;
       - mark the places dirty.
    7. If a place left a non-member parent that no member reaches any more, return `Rebuild`. Otherwise, after
       a parent change, run `sortByParent` and mark every place whose cycle flag changed.
  - `scene/evaluator_audit.cc`: `audit` runs after a patched pass when `SceneSettings::auditLookups` is on. It
    saves the counters and restores them, so its calls aren't counted.
    - The Scene's member counts are compared with its cells.
    - A fresh lookup from `scene.cells()` is compared place by place, by handle: the place, member, parent, ids,
      data, types, null flags, interface modes, the cycle flag, the kept box with its users, and the kept
      Spatial.
    - The users lists are checked for consistency.
    - A difference is Internal: "auditLookups: block 'o0' at place 0: the data block differs from a fresh
      lookup".
  - `scene/evaluator_util.h`: the helpers that `evaluator.cc` kept in an anonymous namespace, so the patch and
    the audit can share them; plus `keyOf`, the canonical id.
  - `Scene` (§5.3):
    - `memberCount_` is kept from the scene's own member deltas. The visitor only copies; the counting happens
      afterwards.
    - It is rebuilt from the cells after any of: a rescan, an OptStrong delta, a kindless delta, a generation
      move, an invalid log, an underflow, or `assign`. A rebuild moves `membersRebuilt_`, and the evaluator
      goes full when it sees that.
  - Users lists (`PlaceLists`, doubly linked so a refresh can move one place) are keyed by the canonical id that
    `read` gave, whether it resolved or not. `markDirty` uses `placeOf_`, and so does `markDriven`.
  - `lookups_` is split into `layout_` and `structure_`:
    - `layout_` moves only with a full lookup, and `markDriven` compares it.
    - `structure_` also moves with a patched parent change, and `children()` compares it.
  - Kept boxes carry a user count and their block (`boxBlock_`, `boxUsers_`, `freeBoxes_`), so that refreshing
    one place re-derives its box without forgetting the others.
  - `BlockTypeInfo::askOnEpoch`: foreign object types set it in `registerWith`. Their kept boxes are forgotten
    at every epoch move that is patched; the full path forgets every box, as before.
  - `SceneSettings::patchLookups` (default true) and `auditLookups` (default false). The tests' `Doc` turns the
    audit on in debug builds.
  - Tests:
    - `test_scene_incremental.cc`:
      - `testPatchedChanges` runs §7's list, plus a data swap by a host, a Spatial attachment, a named shape
        whose bounds changed, `core.block.delete` and its undo, and a raw `markDeleted` and
        `restoreFromHistory`. It runs them on a `Pair`: one document with the audit on, and one with
        `patchLookups` off. Results, `children`, roots and BVH sets are compared by handle, and each step
        asserts Patch, Full or Either.
      - `testDriven`, `testForeignDestroy`, `testClickKeepsBoxes`, and `testAuditFindsUnnamed`, which shows
        the audit failing on a parent that changed with no report.
      - The fuzz's `Twin` now sets `patchLookups` and `auditLookups` from `incremental`.
    - `test_scene_growth.cc`: the reparent and the click are tightened (counts below).
    - `test_scene_cache.cc`: `testKeeps` now expects a patch where it expected a lookup.
    - `test_scene_bulk.cc:300-302`: an unrelated epoch move asks no bounds; a report naming the shape asks
      again.
    - `test_scene_paths.cc`: the reparent back is patched, not a full lookup.
    - `test_bind_object.cc` and `object.test.ts`: only the comments changed, because foreign types are
      `askOnEpoch`.
- **Counters per step** (the growth test's, at 400 / 6400; exact):

  | Step | Full lookups | Patches | `memberFor` | Evaluated | Visited | `objects()` | Copied | BVH |
  |---|---|---|---|---|---|---|---|---|
  | Delete, evaluated | 1 / 1 | 0 | 398 / 6398 | 398 / 6398 | 398 / 6398 | 1 / 1 | 0 / 0 | build |
  | Reparent, evaluated | 0 / 0 | 1 | 1 / 1 | 1 / 1 | 400 / 6400 | 0 / 0 | 1 / 1 | partial refit |
  | Selection click | 0 / 0 | 1 | 0 / 0 | 0 / 0 | 400 / 6400 | 0 / 0 | 0 / 0 | none |
  | One object notified | 0 / 0 | 0 | 0 / 0 | 3 / 3 | 400 / 6400 | 0 / 0 | 3 / 3 | partial refit |

  In the bench, reparent and set data now do the same: no full lookup, 1 `memberFor` call, 1 evaluation. Set
  data still builds the BVH (C10), as S0 found. Delete, undo and add are unchanged (S3).
- **Bench** (ms per step at 400 / 1600 / 6400; medians of 4 runs; clang RelWithDebInfo; 13-19% of 16 logical
  cores busy with other work; S0's and S1's figures at 6400 in brackets):
  - **Selection click:** 0.0113 / 0.0118 / 0.0324 (0.860, 0.893).
  - **Reparent one:** 0.0153 / 0.0200 / 0.0568 (1.850, 1.893).
  - **Set one object's data:** 0.0102 / 0.0241 / 0.0998 (2.051, 1.946). Most of the 6400 figure is the BVH
    build.
  - **One notified (the incremental walk):** 0.0023 / 0.0069 / 0.0268 (0.028, 0.0267). The click is now within
    1.2× of it, under §11's target of 0.05 ms.
  - **Unchanged (full path):**
    - delete 0.094 / 0.335 / 1.49 (1.39, 1.43), of which the command 0.036 at 6400;
    - undo 0.094 / 0.340 / 1.48 (1.31, 1.48);
    - add 0.128 / 0.388 / 1.56 (1.45, 1.44);
    - shared data 0.0054 / 0.0075 / 0.0292;
    - delete with shared data 0.148 / 0.481 / 2.34 (2.31, 2.24).
  - **The first run was slower** under more load: delete 1.92 and undo 2.51 at 6400. Its click (0.034) and
    reparent (0.066) matched the others.
- **Where building corrected the design:**
  - **A parent change can close or open a cycle,** which changes the cycle flag of places that weren't
    refreshed. The fuzz caught it (seed 1, step 4: a place still evaluated as on a cycle). After
    `sortByParent`, the patch now marks every place whose flag changed. The scan is O(n), like
    `sortByParent`; S5 makes both local.
  - **A reparent evaluates one object, not three.** The command keeps the world transform, so nothing below the
    object moves. S0's 794 evaluations were two full passes.
  - **Member deltas are handled more cautiously than §5.4 says.** Any member delta naming a block that has a
    place goes full, since the scene's order may change. One naming a Live block that no member cell names
    goes full too. So a remove, an add and a re-add all take the full path, as §7 says they should until S3.
  - **`Rebuild`, a third result:** state already changed, then found that a non-member parent would lose its
    place. The full path then calls `lookUp` without asking `stillValid`. §5.4 had only patched or full. S3
    vacates such a parent instead.
  - **Foreign code can delete blocks during the patch.** A `read` can delete and destroy any block, including
    one refreshed earlier, not only the one being read. So every data part is computed, and every handle
    checked again, before anything is applied (`testForeignDestroy`). §5.4 re-checked only the candidate.
  - **The full path doesn't always look up again.** `stillValid` passes after an unnamed report that changed
    no lookup, so the users lists are rebuilt only by `lookUp`. The resolved-key mutation needed a step that
    really re-indexes (a member removed while A is deleted) before it failed.
  - **Data users aren't relisted** when only their data part is recomputed, since their `dataId` is the same.
    The canonical-id key is what makes this correct.
  - **The audit looks up from `scene.cells()`, not `objects()`,** because `objects()` would count a rebuild
    against the step being measured.
    - It doesn't compare `parentDepth`: a patch keeps the old depth, and S5 owns depths.
    - It doubles foreign `read` calls. A host whose `read` answers differently each time gets Internal instead
      of FailedPrecondition, so `testUnstable` (`test_scene_cache.cc`) and the bulk `testResult` turn it off.
  - **`revalidations` now counts patched runs too.** A patched step doesn't rebuild `objects()`, because the
    evaluator no longer asks for it there. In S0, the click rebuilt it once.
  - **`askOnEpoch` has no script-side opt-out.** Every foreign type has it, so a script type keeps today's
    behaviour (OQ15). A setting on `defineObjectType` can come later.
- **Mutation checks**, each applied alone and built in clang debug, where the audit is on (`Doc`):

  | Mutation | Caught by |
  |---|---|
  | Users lists keyed by the resolved block | `test_scene_incremental` (audit: "and restored: the data block differs") |
  | The targets of the scene's deltas refreshed, Weak included | `test_scene_incremental` (the click evaluates objects) and `test_scene_growth` (`click.scene.memberForCalls == 0`) |
  | Every OptStrong delta counted as a member | `test_scene_incremental`, audit only ("a scene's OptStrong slot: the scene counts member cells of an id that no cell names") |
  | A rescan patched (the members rescan not rebuilt) | `test_scene_incremental`, audit only (`addMany` of 19: "counts 0 member cells of …, its cells 1") |
  | Data users not refreshed | `test_scene_incremental`, audit (the shared shape's Spatial override: "an interface mode differs") |
  | The old box kept on a data change | `test_scene_incremental` (the fuzz, seed 0 step 23), `test_scene_cache` and `test_scene_bulk` (audit: "the kept box differs") |
  | `markDriven` resets everything (compares `structure_`) | `test_scene_incremental`, `testDriven` (one evaluation more) |
  | The changed block's box kept | `test_scene_bulk` (`asked == 6`) |
  | The candidate not checked again | `test_scene_incremental`, `testForeignDestroy` (a read through a null pointer) |
  | Cycle flags not marked (added) | `test_scene_incremental` (the fuzz, seed 1 step 4) |

  - **"The changed block's box kept" escapes `test_scene_incremental`.** Its named shape is used only by
    places that the patch refreshes as data users. Their boxes are released and re-derived, so the old box is
    freed in any case. The bulk test names a shape whose box the patch keeps.
- **Gates:**
  - pre-commit: 271;
  - native-msvc-debug: 270;
  - wasm-st-debug: 266 (it builds the benchmarks);
  - the full clang debug suite (273), with the audit on, also passed.
  - The counts equal S1's, since no test targets were added.
- **For later stages:**
  - S3 replaces `Rebuild` and the "a member delta names a place" rule with vacating and appending.
  - The audit should then also compare vacant places.
  - The cycle-flag scan and `sortByParent` are the O(n) left in a patch (S5).
  - Hosts can run their tests with `auditLookups` on now (§7).

### S3 (2026-12-14): stable places

- **Built:**
  - **Vacant places** (§5.5, OQ3): `EvalStatus::Vacant` (6), `ObjectEval::vacant()`, a null handle in the index.
    The bindings (`Vacant`, `VACANT`) and `sceneResults` carry it.
  - `scene/evaluator_places.cc`:
    - `vacatePlace`: unparents the place's children (found through `parentUsers_` under its key), leaves the
      users lists, its box and `placeOf_`, remembers the place for its block (`leftPlace_`, `leftBy_`), and
      pushes it on the free stack.
    - `vacateUnneeded`: a worklist of suspects (old parents, unparented children, places that stopped being
      members). A suspect that isn't a member and that no member reaches through `parentUsers_` is vacated; a
      cycle of non-members is found unreached and vacated whole.
    - `takePlace`: the block's last place if still vacant, else a free vacant place, else a new place at the end
      (`growPlaces` grows every per-place array and both users lists).
    - `applyIndex`: the index is patched at the swap, all vacates before all puts.
  - `scene/evaluator_patch.cc`: `patch()` now returns `Full` or `Patched`; `Rebuild` is gone. A block that is
    gone vacates its place; a member with no place, or a parent a place now needs, is added and looked up; a
    block whose membership alone changed flips its member flag. Everything is computed and re-checked before
    anything is applied, as in S2.
  - `HandleIndex`: `grow`, `vacate` (clears `places_[h.index]` only if it still names the place) and `put`;
    `find` of a null handle is -1.
  - `evaluateAll`:
    - a place whose handle changes at the swap (`reindex_`) is always evaluated and always differs, so the
      pass ends Changed and the swap applies the index;
    - a vacant place gets `ObjectEval::vacant()` when it was just vacated, and is skipped otherwise;
    - `was(i)` asserts in bounds (debug); an appended place is never read from the front.
  - `syncBack` resizes the back store to the front's size and copies only `backDiff_`. The full copy is only
    after a pass that laid the places out again (`backAll_`).
  - Walks skip vacant places: `children()`, `recorded()`, `evaluateLevel`, the BVH's region and ray queries.
  - The full path calls `lookUp` whenever the layout isn't dense (a place was vacated, taken or appended, or a
    member flag flipped), since `stillValid` assumes the dense layout. That is also compaction.
  - `markDriven` keeps the driven ids (`drivenIds_`), so a place taken later is driven if its block is.
  - The audit (`auditVacant`) checks the index place by place, every vacant place (no member flag, parent,
    data, box, users-list link or kept Spatial; a Vacant result), that no place has a vacant parent, and the
    vacancy count.
- **Tests:**
  - `tests/scene/test_scene_places.cc` (new): §7's differential edits on a `Pair` (one document patched with the
    audit, one with `patchLookups` off), compared by handle. Each step asserts that every place whose handle or
    result differs is in `changes.places` (or `all`), that every vacant place's result is Vacant, that the roots
    have no null handle, that the BVH has no box at a vacant place, and that `objectsNear` equals a brute force
    as a set. The edits:
    - object delete, undo, redo; `core.block.delete` of a parent with children and of a shared mesh, each
      undone; `keepChildrenWorld=false`, undone; two deleted at once; a time change with vacant places;
    - unlink, unlink of a leaf, re-link; a raw `markDeleted`; a new object taking the vacant place (asserted);
      an append; a time change after the append, and in the same step; host destroy and restore of an object
      with children;
    - reparent onto a loose object, whose parent is loose too; reparent away; a loose parent deleted and
      undone; a cycle of loose objects left by its member; the cycle's block linked and unlinked; a member
      parent unlinked, kept until its child goes;
    - a placeholder parent and data filled by `createWithId`, `unadopt` and `readopt`;
    - A evicted and B made with A's handle index in one patch, with a bitwise equal result (asserts
      `B.index == A.index` and B at A's place);
    - a foreign `read` during the pass: the deleted object is still found with its old result, the new ones
      aren't;
    - two vacancies, then a raw `restoreFromHistory` of the first: it takes its own place back;
    - a driven object deleted, its place taken by another, and restored elsewhere: still driven;
    - compaction: 80 objects, 65 deletes patched, the 66th goes full with `changes.all` and 14 places.
    - `testPartialRefit`: 300 objects with bounds, one deleted: a partial refit, and the tree has no box at
      the vacant place.
  - `test_scene_incremental.cc`: the S2 steps that went full because they changed the places now patch (host
    destroy and restore, non-member parents coming and going, a non-member cycle left by its member, a member
    removed). `sameByHandle` counts objects, not places.
  - §4.3's dense-layout tests:
    - `test_scene_cache.cc` `testKeeps`: an unlink and re-link keeps the place; after everything is unlinked the
      places are vacant and `children(null)` is empty;
    - `test_scene_eval.cc` `testRandom`: a place listed with another handle or none; the objects compared as a
      set; `all` is rare now (`every > 5`);
    - `test_scene_bulk.cc` `testHierarchy`: vacant places skipped;
    - `test_scene_bvh.cc`: reordering refits instead of building; a vacated place refits;
    - `test_scene_pick.cc`: the place order decides between twins, and a full lookup (an unnamed report) lays
      the places out in the scene's order again;
    - `test_scene_prepare.cc`: a deleted and restored member that the provider's set names is driven again (the
      old step relied on a new member's lookup);
    - `tests/wasm/object.test.ts`: host destroy counts member places, and reads `EvalStatus.Vacant` (OQ3).
- **The owner's decisions, followed:** OQ4, `objectsInRegion` stays in place order and tests compare sets. OQ5,
  the thresholds as listed (entries, candidates and looks at most max(64, n/8); compaction above max(64, n/4)
  vacancies). OQ6, an append builds the BVH. OQ8, `Scene::objects` isn't patched. OQ12, `children()` and
  `recorded()` keep their lazy O(n) rebuilds. OQ2, OQ3 and OQ13 were settled before.
- **Counters per step** (the growth test's, at 400 / 6400; exact, audit on):

  | Step | Full lookups | Patches | `memberFor` | Evaluated | Visited | `objects()` | Copied | BVH |
  |---|---|---|---|---|---|---|---|---|
  | Delete, evaluated | 0 / 0 | 1 | 1 / 1 | 1 / 1 | 400 / 6400 | 0 / 0 | 2 / 2 | partial refit |
  | then one notified | 0 / 0 | 0 | 0 / 0 | 3 / 3 | 400 / 6400 | 0 / 0 | 2 / 2 | partial refit |
  | Undo of a delete | 0 / 0 | 1 | 2 / 2 | 2 / 2 | 400 / 6400 | 0 / 0 | 2 / 2 | partial refit |
  | Add one | 0 / 0 | 1 | 1 / 1 | 1 / 1 | 402 / 6402 | 0 / 0 | 1 / 1 | build |
  | Reparent, evaluated | 0 / 0 | 1 | 1 / 1 | 1 / 1 | 400 / 6400 | 0 / 0 | 1 / 1 | partial refit |
  | Selection click | 0 / 0 | 1 | 0 / 0 | 0 / 0 | 400 / 6400 | 0 / 0 | 0 / 0 | none |
  | One object notified | 0 / 0 | 0 | 0 / 0 | 3 / 3 | 400 / 6400 | 0 / 0 | 3 / 3 | partial refit |

  - The delete looks up the deleted object's child, which the command moved under the deleted object's
    parent; the deleted place is vacated, not evaluated. S2's delete was 398 / 6398 of each, a full lookup and
    a BVH build.
  - The undo looks up the restored object and its child again.
  - The step after the delete copies back the two places the delete changed: S0's note that the next
    incremental step after a delete copied every place no longer holds.
  - The test asserts no full lookup, no BVH build (but the add's), and equal `memberFor` calls, evaluations
    and copies at both sizes for the delete, the step after it, the undo and the add.
- **Bench** (ms per step at 400 / 1600 / 6400; medians of 4 runs, the base build `effa5d2` and S3 in turns;
  clang RelWithDebInfo; the machine had other work on it):

  | Step | Before (`effa5d2`) | S3 |
  |---|---|---|
  | Delete, budget of one | 0.0868 / 0.3125 / 1.4405 | 0.0246 / 0.0294 / 0.0837 |
  | of which the command | 0.0174 / 0.0199 / 0.0375 | 0.0198 / 0.0160 / 0.0260 |
  | Undo of a delete | 0.0983 / 0.3140 / 1.3971 | 0.0049 / 0.0112 / 0.0415 |
  | Reparent one | 0.0134 / 0.0195 / 0.0575 | 0.0173 / 0.0205 / 0.0624 |
  | Set one object's data | 0.0105 / 0.0251 / 0.1064 | 0.0098 / 0.0251 / 0.1074 |
  | Selection click | 0.0100 / 0.0115 / 0.0318 | 0.0092 / 0.0126 / 0.0370 |
  | Add one | 0.1066 / 0.3388 / 1.4999 | 0.0244 / 0.0402 / 0.1600 |
  | One notified (the incremental walk) | 0.0022 / 0.0067 / 0.0253 | 0.0021 / 0.0069 / 0.0284 |
  | One notified, shared data | 0.0044 / 0.0076 / 0.0290 | 0.0044 / 0.0086 / 0.0301 |
  | Delete, shared data | 0.1265 / 0.4779 / 2.2752 | 0.0273 / 0.0360 / 0.0739 |

  - **§11's target is met.** The evaluator's share of an evaluated delete at 6400 is 0.084 - 0.026 = 0.058 ms
    (at most 0.1 ms; S0 measured 1.36), and about 2× the same run's incremental walk (at most 4×).
  - The delete's counters in the bench: no full lookup, 1 `memberFor` call, 1 evaluation, a partial refit, no
    `objects()` rebuild, at 400 and 6400 alike. Undo: 2 and 2, and it copies 2 places back. Add: 1 and 1, and a
    BVH build, which is most of its 0.16 ms at 6400 (OQ6).
  - What is left grows with n: the walk of every place, the O(n) `sortByParent` and cycle-flag scan after a
    patch that moved places, and the BVH build of an add. S5 and S4 own those.
  - Reparent, set data, the click and the notified steps didn't change beyond the noise of a busy machine.

- **Where building departed from the design:**
  - **No `EvaluatedStore::layout` field.** The shared index's pointer already is the layout version: `lookUp`
    makes a new index, a patch changes the one it has at the swap. `others`, `changes.all`, `backAll_` and the
    BVH's refit-or-build keep comparing pointers.
  - **`Rebuild` is gone,** and so is S2's rule that a member delta naming a place goes full. A membership change
    of a block that keeps its place flips its member flag (`flips`), and may vacate it if no member needs it.
  - **`vacatePlace` also unparents the place's children** and suspects them. The patch already re-resolves the
    children of a gone block (`reparented`), and a vacated non-member has no member below it, so this is a
    safety net: its mutation escapes (below).
  - **A limit on looks:** the parents a patch adds (a new member's chain) count against max(64, n/8) too; past
    it the patch goes full.
  - **The full path always looks up when the layout isn't dense** (any vacate, take, append or flip since the
    last lookup), instead of asking `stillValid`. That is what lays the places out in the scene's order again
    after compaction, and keeps `stillValid`'s dense assumptions (`inScene_`) out of reach.
  - **A patch goes full if the change log moved while it ran.** A `read` can create or restore a block, whose
    place the patch would otherwise miss; S2's re-check only caught deletions. The audit is skipped for a run
    during which the log moved, since the Library it would compare with isn't the one the run read.
  - **`syncBack` resizes and copies `backDiff_`;** the old full copy on a size change is gone. Appended places
    are always in `backDiff_` (they are listed), so they are copied.
  - **`drivenIds_`:** `markDriven` keeps the driven set by canonical id, so a place taken later gets its flag.
    §5.5 didn't say how a new place learns it is driven.
  - **The prepare test changed its premise:** "a new member that the set names is asked" relied on a new member
    being found by a full lookup with the provider's set version unchanged. It now deletes and restores a
    member; the restored place is driven through `drivenIds_`.
  - **One S2 step still goes full:** "and one more" after `addMany` of 19. The change log's run of member deltas
    continues across evaluations and coalesces into a rescan, so the scene rebuilds its member counts.
- **Mutation checks**, each applied alone and built in clang debug, where the audit is on (`Doc`):

  | Mutation | Caught by |
  |---|---|
  | With two or more vacancies, undo doesn't retake its old place (`takePlace` ignores `leftPlace_`) | `test_scene_places` (`placeOf(o[2]) == at2`; `testOwnPlace` asserts it with two vacancies) |
  | No `parentUsers_` in `reachedByMember` | all scene tests with deletes or unlinks (audit: "23 places hold objects, and a fresh lookup finds 24") |
  | No `parentUsers_` in `vacatePlace` (children not unparented) | escapes; see below |
  | The index patched before the pass (`applyIndex` at the end of `patch`) | every scene test (audit: "a vacant place's result isn't Vacant"; the bounds assert `i < oldN`) |
  | `vacate` clears B's slot (no "still names this place" check) | escapes; see below |
  | Vacant result not written | every scene test (audit; the assert "places a pass left unchanged") |
  | Same pass allowed with a pending index change (`placed` not differing) | `test_scene_places`, `test_scene_bvh` (the assert "places a pass left unchanged") |
  | `old.objects[i]` read for an append (`was(i)` before `placed`) | every scene test (the bounds assert `i < oldN`) |
  | Back store not resized | `test_scene_places`, `test_scene_incremental`, `test_scene_eval`, `test_scene_bulk` |
  | A vacant place not skipped when dirty | `test_scene_places`, `test_scene_incremental`, `test_scene_growth`, `test_scene_bvh` |
  | No BVH vacate (a partial refit leaves the vacated box) | `test_scene_places`, `testPartialRefit` (added) |
  | Cycle not vacated (a cycle counts as reached) | `test_scene_places`, `test_scene_incremental` (audit: "14 places hold objects, and a fresh lookup finds 12") |
  | Vacancies not counted | every scene test (audit: "vacant_ isn't the number of vacant places") |

  - **`vacatePlace` without its children loop escapes.** A gone block's children are found by the patch's
    `reparented` step (their parent id no longer resolves to the place) and get parent -1 there. A non-member
    vacated as unneeded has no member below it, and its parent chain is suspected upwards, so its non-member
    children were vacated already or are on its cycle. The loop stays as a safety net; the audit's "a vacant
    parent" would catch a child it missed.
  - **"`vacate` clears B's slot" escapes.** `applyIndex` applies every vacate before any put, so within one swap a
    vacate never finds a put of the same handle index; and the free stack gives a new block the place vacated
    last, which in the reuse case is A's own. The check guards against a reordering of `applyIndex`.
  - **The first form of "`old.objects[i]` read for an append" escaped:** dropping `!placed` from the incremental
    skip changes nothing, since an appended place is also dirty. Reading `was(i)` before `placed` in the
    differing test is what reads past the end, and the bounds assert catches it everywhere.
  - **"No BVH vacate" escaped the first run:** the test scenes were so small that every change refit the whole
    tree. `testPartialRefit` (300 objects with bounds, one delete) catches it.
- **Gates:**
  - pre-commit: 272;
  - native-msvc-debug: 271;
  - wasm-st-debug: 267 (it builds the benchmarks);
  - the full clang debug suite (274), with the audit on, also passed.
  - Each count is S2's plus one, for `test_scene_places`.
- **For later stages:**
  - S5 removes what still grows with n in a patched step: the walk of every place, `sortByParent` and the
    cycle-flag scan. S4 would remove an add's BVH build.
  - The compaction threshold (max(64, n/4)) was not tuned: a delete at 6400 now costs about 0.08 ms, and a
    compaction is a full lookup (about 1.4 ms), once per 1600 deletes.
  - **forgedcc's readers** (read, not changed):
    - `render/extract/extract.cc` and `lights.cc` skip `!e.member`, so they skip vacant places; `lights.cc`
      reads the name of `evaluatedObjects()[i]` only after that check.
    - `renderkit/src/blocks.cc` and `extract/camera.cc` compare each handle with a live object's: a null handle
      never matches.
    - `tests/render/test_extract.cc:154` and `:226` take `evaluatedObjects()[0]` as a given object, and
      `:400-415` runs a command for every place's handle, which is null at a vacant place. They hold while
      those tests delete nothing before them; they should find objects by name and skip null handles.
    - Any per-place cache a renderer keeps must compare the handle at a listed place, since a place may hold
      another object (OQ13).

### S5 (2026-12-15): a dirty-driven walk, child lists and depths

- **Built:**
  - `scene/evaluator_tree.cc`: the hierarchy by place.
    - Intrusive child lists (`childHead_`, `siblingNext_`, `siblingPrev_`). Every place with a parent is in its
      parent's list, on a cycle or not; a vacant place is in none and has none.
    - `SceneMember::parentDepth` is now kept for every place (before, only batching passes set it).
    - `linkTree` makes the lists and depths after `lookUp`.
    - `setParent(i, parent)` is the only way a patch changes a parent. If `i` was on a cycle, it walks the cycle
      through the old links and clears the flags of its places (`touch` remembers each old flag).
    - `settleTree` runs after a patch's last `setParent`:
      - It walks up from each touched place, to a root, a place already settled in this patch, or a cycle that
        nothing broke. Coming back to its own path is a new cycle, which it flags. It sets the depths along
        the path from the top down. Each place is walked once per patch (`walkAt_`, counted stamps).
      - It walks down from each touched place through the child lists, skipping places on a cycle, and sets
        the depths below (`doneAt_`).
      - It marks the places whose cycle flag changed.
    - `sortStale`: `order_` is only for full passes now. A patch that changes parents or places sets
      `orderStale_`, and the next full pass sorts again with `orderByParent`. Debug builds assert that its cycle
      flags equal the kept ones.
  - `scene/evaluator_walk.cc`: the incremental pass (`evaluateDirty`).
    - Places are visited from a min-heap keyed by (depth, place), each once (`queued_`). A non-cyclic parent is
      always less deep than its child, so it is evaluated first; debug builds assert this for each place.
    - The walk starts from:
      - the places notified before the pass;
      - the places taken or vacated (`reindexed_`);
      - `failed_`: places whose last result is ModelFailed;
      - `eachPass_`: places with bounds that no box keeps (`unkeptBounds`);
      - the users of each box on `staleBoxes_`.
    - A place whose state moved queues its children that aren't on a cycle. What each visited place does
      (evaluate, bounds only, or nothing) is decided as the old walk decided it.
    - `staleBoxes_` lists the boxes invalidated since the last pass. `invalidateBox` is used everywhere a box
      becomes invalid: the listener, `askOnEpoch`, the patch, a failed `localBounds`, a new box, `forgetBoxes`.
      Each box has a list of its users (`boxHead_`, `boxNext_`, `boxPrev_`), kept by `deriveBox` and
      `releaseBox`. `boxStale_` stays a flag per box, set only for the boxes the pass took off the list.
    - `failed_` and `eachPass_` are lazy: a place that no longer belongs leaves when the pass reaches it.
      `rebuildWalkLists` makes all three lists from scratch at the end of every full pass.
  - `evaluateAll` is the full pass only: it calls `evaluateDirty` when the pass is incremental, and sorts
    `order_` first if it is stale.
  - The patch no longer copies `cyclic_`, calls `sortByParent` or scans every place's flag.
    - `vacatePlace` unparents the place's children through its child list, then itself.
    - `reachedByMember` goes down the child lists instead of `parentUsers_`.
  - The audit compares each place's depth with a fresh computation. It also checks:
    - the child lists against the parents (`auditTree`), including that a vacant place has no links;
    - the walk's lists (`auditWalkLists`): every invalid box in use is listed, each box's users equal its count,
      and every place with unkept bounds or a failed result is listed.
  - `Scene::Counters`: `placesVisited` and `boxesScanned` count what the incremental pass looked at.
- **Tests:**
  - `tests/scene/pair_doc.h` (new): S3's `Pair`, `sameByHandle` and `step`, moved out of
    `test_scene_places.cc` so that the new test shares them.
  - `tests/scene/test_scene_walk.cc` (new):
    - `testLongChain`: a chain of 400 objects. The top moved evaluates all 400 and the bottom 1. Then:
      - the middle reparented under the top, and a quarter of the chain under the bottom;
      - one in the middle deleted, then the top moved;
      - a delete with `keepChildrenWorld=false`, undone;
      - a cycle of all 400; one object on it moved evaluates 1;
      - the cycle broken in the middle, after which the new top moved evaluates all 400;
      - a cycle of four, one of its objects deleted (the command gives its children no parent) and undone;
      - one of its objects deleted with `markDeleted` and restored; a time change.
    - `testCycles`, each step with its statuses asserted:
      - length 1: its own parent, with a child below it, broken;
      - length 2: deleted by the command (which gives the child no parent), undone, redone, undone; deleted
        with `markDeleted` and restored;
      - length 6 with a tail: broken and closed into a cycle of eight in one patch; one on it deleted and
        undone; joined to the cycle of two;
      - the cycle of two closed onto one of its objects; a member on a cycle unlinked; all made roots again.
    - `testFuzz`: 30 seeds × 40 steps on a `Pair` (6 to 45 objects, half of them start as one chain). Each step
      has 1-3 random edits: channels, parents (including self and none), runs of parents that make chains,
      data, `markDeleted` and `restoreFromHistory`, unlink and link, shape bounds notified, the time, and the
      reparent command.
    - `testForgetDuringPass`: a `notifyAll` from a `read` during a pass forgets every box. The next pass asks
      them again.
  - `test_scene_incremental.cc`'s fuzz gets runs of parents (long chains, and cycles through them). It now
    compares `changes.places` as sets and checks that each list has parents before children. The incremental
    pass lists places by depth, and a full pass in `order_`; `Scene::Changes` promises only parents before
    children.
  - `test_scene_growth.cc`, counted at 400 and 6400:
    - the visited places and scanned boxes of each step must be equal at both sizes;
    - new cases: a delete with shared data (a shape per chain of four), and one shared shape notified.
- **Counters per step** (the growth test's, at 400 / 6400, equal at both; audit on in debug):

  | Step | Full lookups | Patches | `memberFor` | Evaluated | Visited (S3 in brackets) | Boxes scanned | Copied | BVH |
  |---|---|---|---|---|---|---|---|---|
  | Delete, evaluated | 0 | 1 | 1 | 1 | 2 (400 / 6400) | 0 | 2 | partial refit |
  | then one notified | 0 | 0 | 0 | 3 | 3 (400 / 6400) | 0 | 2 | partial refit |
  | Delete, shared data | 0 | 1 | 1 | 1 | 2 | 0 (S0: n / 4) | 2 | partial refit |
  | One shared shape notified | 0 | 0 | 0 | 0 | 4 (its users, bounds only) | 1 | 4 | partial refit |
  | Undo of a delete | 0 | 1 | 2 | 2 | 2 (400 / 6400) | 0 | 2 | partial refit |
  | Add one | 0 | 1 | 1 | 1 | 1 (402 / 6402) | 0 | 1 | build |
  | Reparent, evaluated | 0 | 1 | 1 | 1 | 1 (400 / 6400) | 0 | 1 | partial refit |
  | Selection click | 0 | 1 | 0 | 0 | 0 (400 / 6400) | 0 | 0 | none |
  | One object notified | 0 | 0 | 0 | 3 | 3 (400 / 6400) | 0 | 3 | partial refit |

  The bench counts the same at 400, 1600 and 6400: visited 2 for a delete, 1 for a reparent, set data or add,
  0 for a click, 3 for a notified step; no boxes scanned except set data's 0.02 (the shape it makes).
- **Bench** (`node tools/bench.mjs scene_commands -- --only evaluated`; ms per step at 400 / 1600 / 6400;
  medians of 4 runs, the base build and S5 in turns; clang RelWithDebInfo; the machine had other work on it):
  - **The bench changed:** each case evaluates once more, untimed, before its steps. The first incremental
    pass after the setup's full lookup copies every place into the back store (`syncBack`) once. That copy
    added 6400 / 50 = 128 places to every step's mean ("copied 129.96"), and about 0.01 ms at 6400. Both
    builds below have the change (the base rebuilt from `b468f27` with only the bench changed). The delete
    case also prints the evaluation alone ("of which evaluateScene").

  | Step | Before (`b468f27`) | S5 |
  |---|---|---|
  | Delete, budget of one | 0.0226 / 0.0287 / 0.0764 | 0.0214 / 0.0208 / 0.0309 |
  | of which the command | 0.0185 / 0.0178 / 0.0277 | 0.0196 / 0.0184 / 0.0272 |
  | Undo of a delete | 0.0047 / 0.0123 / 0.0486 | 0.0022 / 0.0023 / 0.0025 |
  | Reparent one | 0.0131 / 0.0202 / 0.0717 | 0.0107 / 0.0117 / 0.0158 |
  | Set one object's data | 0.0100 / 0.0278 / 0.1178 | 0.0081 / 0.0203 / 0.0827 |
  | Selection click | 0.0089 / 0.0109 / 0.0258 | 0.0079 / 0.0060 / 0.0073 |
  | Add one | 0.0306 / 0.0500 / 0.1778 | 0.0213 / 0.0301 / 0.0990 |
  | One notified (the incremental walk) | 0.0016 / 0.0049 / 0.0193 | 0.0007 / 0.0009 / 0.0017 |
  | One notified, shared data | 0.0043 / 0.0054 / 0.0191 | 0.0035 / 0.0013 / 0.0029 |
  | Delete, shared data | 0.0210 / 0.0312 / 0.0644 | 0.0181 / 0.0251 / 0.0262 |

  - **§11's S5 target** (the evaluator's share at 6400 within 1.5× of the share at 400, in the same run):
    - **Met when the evaluation is timed alone.** In seven runs of the S5 build, "of which evaluateScene" had a
      median of 0.0035 ms at 400 and 0.0033 ms at 6400 (0.94×). Single runs ranged from 0.0017 to 0.0037 at
      400 and from 0.0030 to 0.0044 at 6400.
    - **Not met as the plan defined the share** (total minus the command, two separately timed means):
      0.0018 against 0.0037 ms (2×) in the interleaved run. Both are about 2 µs, which is below the noise of
      either mean (the command alone ranged from 0.0178 to 0.0277 between sizes).
    - Every counted quantity is the same at both sizes. The undo, whose places were touched by the untimed
      step before it, is flat (0.0022 / 0.0025). What is left in the delete is most likely cache misses on
      places and hash maps that no earlier step touched, not work that grows.
  - Set data and add still grow: both build the BVH (C10, OQ6; S4 was skipped). That build is most of their
    0.08-0.10 ms at 6400.
- **Where building departed from the design:**
  - **A heap by depth, not buckets.** §5.8 said "dirty places by depth". A min-heap of (depth, place) costs
    O(k log k) for k visited places and needs no array as long as the deepest chain.
  - **Two more starting lists than §5.8 named:**
    - `failed_`: the old walk evaluated every place whose last result was ModelFailed, at every pass.
    - `eachPass_`: places whose bounds no box keeps, which §5.8 named "places whose bounds are asked each
      pass".
  - **`boxStale_` stays a flag per box,** set for the pass from `staleBoxes_`, which is the list of
    boxes invalidated since the last pass. The users of a stale box are found through the per-box user
    lists.
  - **`forgetBoxes` lists every box.** A `notifyAll` during a pass sets `full_`, and the end of the pass
    clears it again. This was already so before S5. The old walk then asked every invalid box at the next
    pass, so S5 keeps that behaviour by listing the boxes (`testForgetDuringPass`).
  - **`order_` is sorted lazily with `orderByParent`, not by depth.** Full passes keep the order and the
    `changes.places` order they had. The incremental pass lists places by depth, which still puts parents
    before children; the incremental fuzz now compares the lists as sets.
  - **Cycle checks are O(depth), and depth updates are O(subtree).**
    - Reparenting a place at depth d walks d places up.
    - A delete in the middle of a long chain moves the depth of everything below it.
    - The plan accepts both ("walks up from p", "moved subtrees update depths"). The bench's chains of four
      cost a few places.
  - **The cycle flags of a broken cycle are cleared through the old links.** `setParent` does this before it
    relinks, and `settleTree` finds what is a cycle afterwards. This covers several parents changed in one
    patch, and a cycle broken and another closed in the same patch.
  - **The bench changed** (above): an untimed pass before the steps, and the evaluation timed alone in the
    delete case.
- **Mutation checks**, each applied alone and built in clang debug, where the audit is on (`Doc`);
  `test_scene_walk`, `_places`, `_incremental`, `_growth`, `_eval`, `_bvh`, `_cache`, `_bulk`, `_mixed`,
  `_pick`, `_prepare`, `_rerun`, `_paths`, `_drag` and `_many` were run:

  | Mutation | Caught by |
  |---|---|
  | No subtree depth update (`settleTree` doesn't walk down) | `test_scene_walk` ("the middle under the top": audit "the depth differs"), `_places`, `_growth` (audit); `_incremental`, `_eval`, `_bulk` (the assert "a place no deeper than its parent") |
  | Depths not set on the walk up | `test_scene_walk`, `_places`, `_growth`, `_eval`, `_cache` (audit "the depth"); `_incremental`, `_bvh`, `_bulk` (the depth assert) |
  | `cyclic_` kept when a cycle breaks (`setParent` doesn't clear it) | `test_scene_walk`, `_eval`, `_bulk` (audit "the cycle flag"), `_incremental` (the fuzz) |
  | A new cycle not found (`settleTree`'s cycle branch off) | every test with a cycle: `_walk`, `_places`, `_incremental`, `_eval`, `_bulk` (the depth assert) |
  | Changed cycle flags not marked | `test_scene_walk`, `_incremental` (the fuzzes), `_eval` |
  | A stale box not listed (the listener sets `valid = false` only) | `test_scene_walk`, `_incremental`, `_growth` (`boxesScanned == 1`), `_eval`, `_cache`, `_bulk`, `_pick`, `_paths` |
  | `forgetBoxes` doesn't list | escaped the first run; `testForgetDuringPass` (added) catches it |
  | The patch's own box invalidation not listed | escapes; see below |
  | A vacated place not unlinked from its parent's child list | `test_scene_walk`, `_places`, `_growth`, `_bulk`, `_paths` (audit "the child lists differ from the parents"); `_incremental`, `_eval` (a wild allocation) |
  | A moved place doesn't queue its children | `test_scene_walk` (`e.now() == n`), `_places`, `_incremental`, `_growth` (`placesVisited == 3`), `_eval`, `_paths` |
  | The heap by place, not by depth | `test_scene_walk`, `_places`, `_incremental` (results differ), `_eval` |
  | `noteEachPass` left out for a refreshed place | `test_scene_incremental`, `_eval`, `_bvh`, `_cache`, `_mixed`, `_pick` (audit "eachPass_ misses the place") |
  | `noteEachPass` left out for a data user | `test_scene_incremental` (audit, "a shared shape's Spatial overridden") |
  | `noteFailed` left out | `test_scene_eval` (audit "failed_ misses the place") |

  - **"The patch's own box invalidation not listed" escapes, and can't be caught.** A box is invalidated by
    the patch because a named block owns it. Every place that uses the box names that block as its own or as
    its data, so the patch refreshes it: it is marked dirty and evaluated in the same pass, and asking the
    bounds makes the box valid again. The listing stays as a safety net, as S2's "the changed block's box
    kept" did for the same reason.
- **Gates:** all passed. S3's counts were 272 / 271 / 267 / 274; S5 adds one test, `test_scene_walk`.
  - pre-commit (`native-clang-release`): 273 tests;
  - `ci --only native-msvc-debug`: 272 tests;
  - `ci --only wasm-st-debug`: 268 tests;
  - the full clang debug suite: 275 tests.
- **For S6:**
  - What still grows with n in a patched step:
    - an add's BVH build (S4 was skipped);
    - O(depth) and O(subtree) work on long chains (above);
    - `children()` and `recorded()`, which stay lazy O(n) for whoever asks (OQ12). `children()` could read
      the child lists if the front store had its own.
  - `grows()` cases for the evaluated delete one at a time and the evaluated reparent (§7's S6 row) should
    time the evaluation alone, as the bench's delete case now can, and settle the back store first. A first
    incremental pass after a full lookup copies every place once.
  - Full passes rebuild the walk's lists from scratch, in O(n + boxes). That is O(1) per object of a pass
    that is O(n) anyway.

### S6 (2026-12-16): growth and docs

- **Built:** two timed cases in `test_scene_growth.cc` (`evaluationsGrow`, `testEvaluatedOneAtATime`), at 400
  and 6400 objects in chains of four (100 and 1600 in debug builds, for time):
  - every object deleted, one command each, with an evaluation after each;
  - the second object of each chain moved under the next chain's first, with an evaluation after each.
  - Only the evaluations are timed, with the audit off, after an untimed pass (S5's notes). The steps are as
    many as the objects (a quarter for the reparent), so an evaluation that grows with the scene makes the sum
    quadratic.
  - The delete also asserts that compactions stay few: at most 16 full lookups while all objects go.
- **Each run steps through 16n objects,** in documents of its size, in turns. The first version used one small
  document. Its ratio was 19 to 29 locally, about what "a budget that drops as many deletions" showed before it
  failed on a CI runner, for the same reason: the small run was in the cache. Now the ratios are 18 and 14.
- **Mutation checks** (clang RelWithDebInfo, each alone):

  | Mutation | Result |
  |---|---|
  | `patchLookups = false` (a full lookup each step) | caught: the count of lookups |
  | `incremental = false` (a full pass each step) | caught: ratio 242 |
  | All places sorted in each patch, as before S5 (`sortStale`) | caught: ratio 132 in the reparent case (57 in the delete case) |
  | Compaction above 8 vacancies | caught: the count of lookups |
  | One bare scan of all places in each patch | **escapes:** ratios 32 and 21 |

  - The bare scan costs about 4 us per step in the delete case, as much as the rest of the evaluation. `placesVisited` doesn't
    count it either, since it counts the walk only.
- **Bench beside S0** (ms per step at 400 / 1600 / 6400; medians of 4 runs each, not interleaved, S0's from its
  own record; clang RelWithDebInfo):

  | Step | S0 | S6 | At 6400 |
  |---|---|---|---|
  | Delete, budget of one | 0.090 / 0.342 / 1.391 | 0.030 / 0.024 / 0.030 | 47x |
  | of which the command | 0.019 / 0.023 / 0.034 | 0.027 / 0.021 / 0.026 | |
  | of which the evaluation | 0.071 / 0.319 / 1.357 | 0.0030 / 0.0026 / 0.0037 | 370x |
  | Undo of a delete | 0.075 / 0.292 / 1.305 | 0.0037 / 0.0030 / 0.0037 | 350x |
  | Reparent one | 0.113 / 0.410 / 1.850 | 0.017 / 0.013 / 0.015 | 130x |
  | Set one object's data | 0.104 / 0.426 / 2.051 | 0.011 / 0.020 / 0.089 | 23x |
  | Selection click | 0.055 / 0.204 / 0.860 | 0.009 / 0.010 / 0.011 | 77x |
  | Add one | 0.097 / 0.317 / 1.448 | 0.026 / 0.040 / 0.111 | 13x |
  | One notified | 0.0023 / 0.0073 / 0.028 | 0.0008 / 0.0009 / 0.0020 | 14x |
  | One notified, shared data | 0.0043 / 0.0076 / 0.031 | 0.0036 / 0.0016 / 0.0032 | 10x |
  | Delete, shared data | 0.126 / 0.484 / 2.306 | 0.023 / 0.023 / 0.032 | 71x |

  - S0's evaluation is the total minus the command; S6's is timed alone. S0's notified rows include the one
    copy of every place that S5 moved out of the timed steps.
- **Docs:** `embedding.md` says what a step costs and what order `lastChanges().places` has; `debugging.md`
  has an entry for the new cases. `script-hosts.md` and `modules.md` were brought up to date by S2-S5.
- **What still grows with the scene:** the BVH build of an add or of a first bounds (S4, skipped), full lookups
  (unnamed reports, rescans such as `setValue` of a scene pointer, OQ14; compaction), long chains, and the lazy
  `children()` and `recorded()` (OQ12).
- **Gates:** pre-commit 273, native-msvc-debug 272, wasm-st-debug 268: S5's counts, since no test target was
  added. The debug size was reduced after them; `test_scene_growth` alone then passed again in all three.
