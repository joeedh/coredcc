# Evaluator: structural changes without a full lookup (2026-12-13)

- **Status:** draft v2, revised after review 1 (§10); v1 was committed as `9788b28`. The owner settled OQ1, OQ2 and OQ13 as recommended (2026-12-13); a second review of v2 comes before S0. Nothing is built.
- **Verified against:** coredcc master `842fdaa` (v1) and `9788b28` (v2); line numbers are from those commits.
  forgedcc and UberTopo were read (read only) for readers of the evaluated results, as of 2026-12-13.
- **Follows:** the relations index plan (`2026-12-08-relations-index.md`), whose C13 named this as the next
  O(n) cost, and P5c part B (`2026-11-25-p5c-scene-evaluator.md`), whose rule "an epoch move must stay full"
  this plan proposes to narrow (OQ1).

## 1. Problem

- After the relations index, a plain `core.object.delete` is flat: 0.024 ms at 400 and at 6400 objects. Followed
  by `evaluateScene` (the "evaluated, budget of one" case of `deletingOne`,
  `tests/bench/bench_scene_commands.cc:204-240`), it grows from 0.12-0.13 ms to 2-3 ms.
- The growth is in `SceneEvaluator::run`: any move of the Library's epoch makes the next evaluation redo every
  object's lookups and evaluate every object.
- The epoch moves on every state change, reference report, override, attach, detach and GC sweep. So undelete,
  reparenting, setting an object's data, attaching, and even a selection click (a reference report on the scene)
  all pay it. P5c measured a selection click at 21.5 ms against 2.7 ms for an unchanged pass, at 100,000 objects.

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

- Inside `lookUp` at 6400: the `memberFor` loop 0.83 / 0.45 (each object's foreign `Transformable::read`),
  parents and `HandleIndex::same` 0.14, `indexPlaces` 0.14, `sortByParent` 0.02.
- Per delete: 2 bus notifications of blocks, none without an owner; no incremental pass; 1 pass with a new
  index; 1 full BVH build.

## 3. Goals and non-goals

### Goals
- A structural change that names k blocks costs the evaluator O(k) lookups and evaluations, plus the subtrees
  below changed objects. Structural changes: delete and undelete, reparenting, setting an object's data, attach
  and detach, overrides, membership, selection and active.
- The evaluated delete of `deletingOne` does the same counted work at 400 and 6400: no full lookup, the same
  `memberFor` calls and evaluated objects, no full BVH build. Counted flatness is the goal; the time target is
  set from S0's numbers. `d.run(delete)` alone is 0.06-0.09 ms at 6400 and grows 2-3× from 400, so what must be
  flat is the evaluator's share (total minus `d.run`), today 1.9-3.1 ms.
- Bulk changes keep today's full path, chosen by a threshold (§5.10); the full path gets no slower.
- No new trust in hosts without a check: an audit compares patched lookups with fresh ones (§5.11).

### Non-goals
- Bulk events keep the full path: load and append (`LibraryFiller`), `renormalizeIds`, a client alias
  (`ClientRegistry::generation`), a large GC sweep, a host's snapshot undo (`SnapshotUndo::restore` reports
  without an owner), `Scene::assign` (`scene_io.cc:168` calls `invalidate()`), and anything past the threshold.
- A time change stays a full pass (P5c: models and providers may read the time unannounced).
- Transform types with `evaluateMany` keep full passes (`evaluator.cc:516`, OQ9).
- The relations plan's other C13 follow-ups: `SceneDrivers::State::scanLists` (`drive/sync.cc:104-120`),
  `DriverList::graphs`, `Scene::pruneRemoved`, `DuplicateObjects` with children. The bench has no drivers; a
  loop with drivers would still grow.
- `children()` and `recorded()` (`evaluator.cc:302-351`) keep their lazy O(n) rebuilds, paid by whoever asks
  (OQ12).

## 4. What the evaluator does today

### 4.1 The trigger
- `run` (`evaluator.cc:712-812`) compares `keyOf(lib)` (`:117-124`: epoch, interface table count, client
  generation) with the last key. If it differs: `forgetBoxes()`, `full_ = true`, `stillValid`, and `lookUp` if
  that fails (`:740-754`).
- `full_` follows from the rule in `evaluator_dirty.cc:1-4` and `docs/embedding.md` ("Graphs and `evaluateScene`
  don't ask again"): a block's answers change only with a bus notification of it, or an epoch move. An epoch move
  may hide unnotified changes: a new data pointer behind a kept `Spatial`, an override, a reference that now
  resolves elsewhere.
- The epoch moves at 26 sites, all in `lib/`: `library.cc:114` (addRecord), 231 (renormalizeIds), 296
  (setState), 412 and 420 (the two writeRefs), 432-458 (noteRef*), 492 and 522 (slots), 649, 654, 672
  (overrides), 710, 726, 758, 782 (attachments), 810 (adoptData); `gc.cc:344` (sweep); `placeholder.cc:105`
  (relinkRef), 118 (rename); `io/fill.cc:142, 151, 340` (load).

### 4.2 What a lookup depends on
- `memberFor` (`evaluator.cc:149-186`): the type, whether the data is null, the interface modes (`modeFor`,
  `:63-83`: overrides, then the type's table, then `queryInterface`), what `read` gives for parent, data and
  transform type, and the same for the data block.
- `lookUp` (`:188-232`) copies `Scene::objects` (a foreign read may change the scene), adds the Live members, then
  their non-member parents in discovery order, makes a new `HandleIndex`, and runs `sortByParent` (with cycle
  detection), `keepBoxes` and `indexPlaces`; it clears `hints_` and moves `lookups_`.
- `indexPlaces` (`evaluator_dirty.cc:27-56`) rebuilds `placeOf_` and `dataUsers_` (resolved data only, `:37-43`)
  and clears `dirty_`, `moved_`, `spatial_`, `spatialKept_`.
- `Scene::objects` (`scene.cc:97-120`) rebuilds `live_` from every cell on each epoch or generation move.

### 4.3 Places, and who reads them
- A place is a dense index into `members_`, both stores' `objects`, the `HandleIndex`, `dirty_`, `moved_`,
  `placeOf_`, `hints_`, `spatial_`, `cyclic_`, `nextUser_` and the BVH's primitive ids. A removal renumbers
  every later place.
- `EvaluatedStore::index` (`evaluated.h:78-81`, a `shared_ptr<const HandleIndex>`): pointer identity means "same
  objects at the same places". `others = old.index != index_` turns off the incremental pass (`evaluator.cc:496,
  516`); `changes.all = others` (`:768, 777`); `SceneBvh::update` refits only for the same index
  (`scene_bvh.cc:16, 38`).
- Public access: `Scene::evaluated`, `evaluatedObjects`, `results`, `children`, `lastChanges`, `bvh`
  (`scene.cc:408-452`). In-repo users: `tool/scene_overlay.cc:28`, `tool/gizmos/gizmo_common.cc:44`,
  `bind/scene_facades.cc:204-234` (places to JS), `scene/pick_scene.cc:94, 165` and `scene/nearest.cc:144` (the
  BVH's `boxes()` directly; both break ties by place, `pick_scene.cc:104-107`, `nearest.cc:150-153`).
- Documented contracts: `scene.h:145-176` (members first, in order; `children()` in that order; `Changes::all`
  means "others, or another order"; "needs only the places"), `bind/ts/scene.ts:426` (`sceneChildren` "in the
  scene's order"), `scene_bvh.h:53-56` (`objectsInRegion` "in the scene's order").
- Tests that assume the dense, scene-ordered layout: `test_scene_cache.cc:203-205` (a re-added object at the end)
  and `:228` (size 0 after removing the last member); `test_scene_eval.cc:686-745` (scene order, `d.result(h)` on
  every handle); `test_scene_bulk.cc:38-80` (`d.obj(h)` on every place: a null dereference on a vacant one).
- forgedcc: `kits/renderkit/src/blocks.cc:80` and `render/extract/camera.cc:76` scan for a handle;
  `render/extract/extract.cc:165` and `lights.cc:49-61` walk every place, checking `member` first;
  `tests/render/test_extract.cc:91, 154, 226-228` assume places 0 and 1. UberTopo reads none.

### 4.4 Other relevant behavior
- `markDriven` (`evaluator.cc:432-456`) recomputes every `driven` flag when `lookups_` moved, and then the pass
  isn't incremental (`:758-760`).
- `syncBack` copies the whole store when the stores' sizes differ (`evaluator_dirty.cc:62-63`).
- An incremental pass still walks all of `order_` (`evaluator.cc:564-581`): 2.7 ms at 100,000 objects with data
  (P5c), so roughly 0.03-0.17 ms at 6400.
- `Scene::indexOf` rebuilds its index in O(n) on any miss after an epoch move (`scene.cc:61-68`); `removeMany`
  invalidates it too (`:209-215`). The evaluator can't ask the Scene by id.
- An object delete leaves the scene's cell: `core.block.delete` only calls `markDeleted`
  (`block_commands.cc:96`). The object leaves `Scene::objects` because it isn't Live.
- `core.block.delete` doesn't cascade through OptStrong references (`block_commands.cc:47-53`): children and users
  of a deleted parent or mesh keep naming it. When such an id resolves again (undo), `stillValid`'s `sameTarget`
  (`evaluator.cc:401-403`) notices; `evaluateAll` compares only ids (`:629`).

## 5. Design

### 5.1 Overview

The evaluator stops treating an epoch move as "anything may have changed". It asks the Library which blocks
changed since its last run and patches its lookups for those only. Places become stable: a removed object leaves
a vacant place, and a new one reuses a vacant place or is appended. A layout version replaces pointer identity.
The BVH refits a vacated place to empty instead of rebuilding.

| Piece | What it is | Needed for the delete case? |
|---|---|---|
| (a) Change log | The Library records which block each epoch move was about | yes |
| Scene member counts | O(1) "has this id a member cell", kept from the log | yes |
| Refresh | Patch the lookups of changed blocks whose places stay | yes (the reparented child) |
| (c) Stable places | Vacate, reuse, append; compact at a threshold | yes |
| (d) Layout version; index patched at the swap | "same places" without pointer identity | yes |
| (f) BVH | Refit a vacated place to empty; build for appends | refit yes; appends no |
| (e) Local order and cycles; dirty-driven walk | No `sortByParent`, no walk of all places | for strict O(k) (expected, OQ7) |
| (b) Patched `Scene::objects` | `live_` kept current from the log | no |

### 5.2 (a) The Library change log

- `detail::ChangeLog` (`lib/change_log.h`, `.cc`), owned by the Library: a ring of entries
  `{ seq; BlockHandle h; BlockId id; ChangeKinds kinds; RefDelta delta; }`.
  - `kinds`: `State`, `Made`, `Destroyed`, `Refs`, `Data` (data pointer or placeholder data), `Overrides`,
    `Attachments`, `Renamed`.
  - `delta`: the target, kind and direction of one reference report (`writeRef(owner, …)`, `noteRefAdded`,
    `noteRefRemoved`, slots, `relinkRef`). `noteRefsChanged(owner)` is `Refs` with no delta: a rescan.
  - `id` lets a `Destroyed` entry say which id went.
- Every epoch move goes through `Library::changed(h, kinds, delta)`, which moves the epoch and appends. Moves that
  can't name a block call `changedUnnamed()`: two-argument `writeRef`, `noteRefsChanged()`, `renormalizeIds`, and
  the end of a `LibraryFiller::Scope` that read anything.
- A sweep names its garbage (`destroyBlocks` has the list). Deferred moves (`runOrDefer`) append when they run,
  so entries follow the epoch order; a deferred `noteRef*` captures owner, id, target and kind by value, since the
  owner may be destroyed first.
- The log is `mutable`: `renormalizeIds` is const and runs from `find()`, also during `run`.
- `bool changesSince(uint64_t &cursor, Fn fn) const` visits the entries after `cursor` and moves it. False,
  without visiting, if the ring dropped entries after the cursor or one is unnamed: the caller takes its full
  path.
- Capacity 4096 entries (about 200 KB); consumers also apply thresholds (§5.10).
- **Coalescing:** a delta whose owner and kind match a rescan at the ring's head is absorbed into it, and 16
  consecutive deltas of one owner and kind become one such rescan ("this owner's cells of this kind changed,
  targets unknown"). A select-all (`setSelection` reports each Weak cell) then costs one entry, not an overflow.
- Debug invariant: each epoch move has at least one entry, in epoch order. One move may name many blocks
  (`noteRefsChanged(span)`, `library.cc:449-454`; a sweep).
- `detail::` at first (OQ10). Why not the relations index's dirty list: it is consumed at each settle, holds only
  reference changes and drops Doomed records; the evaluator also needs states, overrides and data pointers, and
  its own cursor.

### 5.3 Scene member counts

- For each candidate the evaluator asks "has this id a member cell". `Scene::indexOf` can't answer cheaply (§4.4).
- `Scene` keeps `memberCount_`: canonical id to the number of the scene's OptStrong cells naming it. It is derived
  from the log alone, not maintained by the Scene's methods, so a cell written behind the scene's back with an
  owner counts like any other.
  - `Scene::memberCount(lib, id)` first reads the log since the Scene's own cursor and applies the OptStrong
    deltas on its block.
  - It rebuilds from the cells (O(n)) when `changesSince` is false (an unnamed entry, such as a two-argument
    `writeRef` or a direct write plus `noteRefsChanged()` as in `test_scene_mixed.cc:630-640`; an overflow), on an
    OptStrong rescan of the scene, a client generation move, and after `readFrom`, `assign`, `duplicate`.
  - Active and selection cells are Weak and don't count; unread-field cells change only through
    `readFrom`/`assign`.
- An object delete leaves its cell (§4.4), so the count doesn't change: the object loses its place because it
  isn't Live. A Live object with a cell is a member, as `Scene::objects` says today.

### 5.4 Refresh: patching the lookups of changed blocks

On `run`, when the epoch moved but the table count and client generation didn't:

1. Read the log since the evaluator's cursor (the position at the start of the last run, so changes made during
   a run are seen by the next). On false, or past the threshold, take today's full path.
2. Copy the entries: `memberFor` calls foreign code that may report more. A handle in an entry may be dead
   (`destroyFromHistory` isn't held back by no-collect), so each is checked with `lib.get(h)` and the id.
3. Two kinds of candidates:
   - **Changed blocks:** each entry's own block, unless the entry is only `Renamed`.
   - **Membership candidates:** targets of OptStrong deltas on the scene's block. They get the membership check
     only, never a refresh. Weak deltas (selection, active) name none.
4. For each changed block `b`:
   - **At a place:** `memberFor` again. A new parent id: relink (§5.8). A new data id: move between users lists.
     Clear `spatialKept_`, forget its kept box, mark dirty.
   - **Named as data by places:** redo each user's data part (resolve `dataId`, `dataIsNull`, `dataSpatial`),
     clear `spatialKept_`, forget the box, mark dirty.
   - **Named as a parent by places:** resolve their parents again; mark dirty.
   - The users lists (`dataUsers_` and a new `parentUsers_`) are keyed by the canonical id that `read` gave,
     **resolved or not**. Keyed by resolved blocks (as `dataUsers_` is today), a target that comes back would be
     missed: undo of a `core.block.delete` of a parent or shared mesh, a placeholder filled by `createWithId` or
     `adopt` (C19).
5. For each membership candidate and changed block: it has a place if it is Live and has a member cell
   (`memberCount_`) or is the parent of a place. Add, vacate, or flip `member` (§5.5).
6. Moved parents propagate through `moved_` in the pass, as today.
7. Set `full_` only for `notifyAll`, a time change, the first run. Forget only the changed blocks' and their
   users' boxes.

- A selection click names only the scene, with Weak deltas: no candidate, no box forgotten, nothing dirty.
- **`askOnEpoch` types** (OQ1): every epoch move forgets their objects' kept boxes and marks them dirty, as today.
  Cost: O(objects of such types) per epoch move, what they pay now.
- `lookups_` is split: `layout_` moves when places mean other objects (§5.6), `structure_` on any patch that
  changes parents or places.
  - `children()` keys its cache on the front store's structure version, set at the swap as `frontLookups_` is
    (`evaluator.cc:782`), and leaves vacant places out of the roots (`:331-341` files every parentless place
    there).
  - `markDriven` sets `driven` for new places from a set of the driven ids, rebuilt only when `driven.version`
    moves (only when the driven set changes, `drive/sync.cc:489-496`), and finds places through `placeOf_`. A
    patch must not make the pass full as a lookup does now (`evaluator.cc:440-455, 758-760`).
- `evaluateAll`'s check that `read` still gives the looked-up parent and data (`:629-630`) stays: an unreported
  change on an evaluated object ends the pass as Stale and takes the full path.

### 5.5 (c) Stable places

- **Vacating:** a null handle in the `HandleIndex` (its `places_` slot goes to -1); `member = false`, no parent,
  no data; an `ObjectEval` with empty bounds and status `NoTransform` (OQ3), so status-only readers don't see an
  Ok object at the origin. It leaves `placeOf_`, the users lists and its box's user count, and is listed in
  `changes.places`.
- **Vacant places in walks:** one stays in `order_` until the next sort, and `dirtyList_` may hold a place vacated
  by the same patch; both walks skip vacant places. Notifications can't reach one (it left `placeOf_`).
- **Adding:** a block takes back its last place if still vacant, so undoing a delete restores the layout exactly;
  otherwise a vacant place from a free list (OQ13), or an append. All per-place arrays grow together (`members_`,
  `hints_`, `dirty_`, `moved_`, `spatial_`, `spatialKept_`, `cyclic_`, `nextUser_`, `boxStale_`, both stores).
- **Non-member parents:** a new member brings its non-member parent chain (O(depth)); a non-member place is
  vacated when its last child place goes.
- **Compaction:** above max(64, n/4) vacancies the next run takes the full path, which lays places out in scene
  order and reports `changes.all`; spread over the deletes that made them, O(1) per delete.
- **What readers see** (a contract change, OQ2-OQ4, OQ13):
  - null handles in `evaluatedObjects()`; place order stable between compactions, not the scene's order, members
    not necessarily before non-member parents; `children()` and `sceneChildren` in place order;
  - `changes.all` only after a full lookup that changed the layout; otherwise `changes.places` also lists
    vacated, reused and appended places, and `results().size()` may grow;
  - a listed place may hold another object (reuse), so a reader mirroring places re-reads the handle there too.
    "Needs only the places" stays true; `Scene::Changes`' doc says so;
  - `Scene::evaluated(h)` of a deleted object is false, as after a full lookup today.
- `stillValid` and `inScene_` assume the dense layout; `stillValid` runs only on the full path, and is skipped
  when there are vacancies or appended places.
- **Rejected for now (OQ2's fallback): dense places with a remap.** A removal shifts every later place in
  `members_`, both stores (about 330 bytes per `ObjectEval`, 2 MB at 6400), the per-place arrays, `order_`,
  `placeOf_` and BVH ids. It keeps the contracts but stays O(n), an estimated 0.3-0.5 ms at 6400, and reports
  `changes.all`.

### 5.6 (d) Layout version, and the index patched at the swap

- `EvaluatedStore` gets `uint64_t layout`, moved only when a full lookup produces other handles or another order
  (where `HandleIndex::same` fails today). `others = old.layout != layout_`; `changes.all` and the BVH follow it.
- **The shared `HandleIndex` is patched at the swap, not copied.** Its `places_` is sized by the largest handle
  index in the pool (`evaluated.h:51-53`), so a copy is O(the library).
  - During the pass the front store and the index keep the old layout, so foreign code reading the front
    (`Scene::evaluated` of another object, as drivers do) stays consistent and `find` can't index past the
    front's `objects`. The evaluator finds places through `placeOf_`, never the index.
  - The patch lists its index changes; at the swap they are applied (O(k)) and the stores swap. The new back
    store is stale at those places, which go into `backDiff_`. A Stale pass drops the list and goes full.
  - Fallback: `places_` in chunks shared between copies, so a copy costs O(chunks touched + largest index / chunk).
- **Appended places (crash risk):** the front is shorter than `members_`, and `evaluateAll` reads
  `old.objects[i]` (`evaluator.cc:685, 690, 698-699`; `evaluateLevel`'s parents when batching). So an appended
  place is always dirty, moved and differing, with no read of `old.objects[i]` past the end; and a full pass over
  a shorter front (a time change after an appending patch, `others` false) starts with `differs = true` and the
  back store resized from the front, which `evaluateLevel` then reads.
- `syncBack` resizes the back store and copies only `backDiff_`.

### 5.7 (f) The BVH

- Vacating: a partial refit of the primitive to empty; `Bvh::refitPositions` handles a primitive losing its
  bounds (`bvh/bvh.h:155-170, 210-260`).
- Reusing: a partial refit; if the build left that primitive out, the refit fails (`geometry_bvh.h:84-92`) and
  `SceneBvh::update` builds, as now.
- Appending: a build (0.2-0.3 ms at 6400). Deletes never append; undo reuses the old place. A side list searched
  linearly and folded in at the next build is optional (OQ6); `pick_scene.cc` and `nearest.cc` would then stop
  using `boxes()` directly.
- `object(primitive)` may be a null handle (vacant); queries skip it. Partial refits stay below 1% of n, growth
  measured as now (`scene_bvh.cc:31-61`).

### 5.8 (e) Order, depth and cycles

- **S2-S3:** after a patch that changed a parent or added a place, run `sortByParent` again: O(n) but 0.02 ms at
  6400, with cycles found as now.
- **S5:** a dirty-driven walk replaces `sortByParent` and the walk of all places in incremental passes.
  - Each place keeps an intrusive child list (first child, next and previous sibling) and its depth.
  - A pass takes dirty places by depth and descends into children of places whose state moved. Places whose
    bounds are asked each pass (no Invalidation, `evaluator.cc:574-581`) are kept in their own list.
  - Reparenting `x` under `p` walks up from `p`; reaching `x` is a cycle. Leaving a cycle walks the old one to
    clear `cyclic_`. The moved subtree's depths are updated; it is evaluated anyway.
  - Full passes keep `order_`, sorted lazily.

### 5.9 (b) `Scene::objects`

- After S3 the evaluator calls it only on the full path. Other callers (select-all commands, `targetObjects`)
  still rebuild it per epoch move. It could be patched from the log and `memberCount_` (cell positions for a
  binary search, an O(n) memmove of handles, about 50 KB at 6400). Deferred (OQ8).

### 5.10 Thresholds and the full path

- The patch path needs all of:
  - a valid evaluator (no `invalidate()`), and no move of the table count or client generation;
  - `changesSince` true;
  - entries read, and changed blocks plus membership candidates, each at most max(64, n/8) (n = places). A full
    path costs about 0.5 µs per object at 6400 and a patch about that per candidate plus its subtree, so n/8
    leaves a margin. Counting entries and candidates bounds a report with many delta targets;
  - at most max(64, n/4) vacancies after the patch.
- Otherwise the full path runs, and compacts. `SceneSettings::patchLookups` (default true) turns patches off; the
  differential tests' reference documents use it.

### 5.11 The audit

- `SceneSettings::auditLookups`: after a pass that followed a patch and ended Same or Changed, a fresh lookup
  into scratch structures is compared with the patched one, by handle: the set of Live members and needed
  parents; per place the member flag, parent and data handles, interface modes, null flags, kept box, cycle flag
  and depth; `memberCount_` against the cells; and each kept Spatial (`spatial_` where `spatialKept_`) against a
  fresh `get<Spatial>`, since a stale kept table is a use-after-free in `boundsOnly` (`evaluator.cc:529`).
  ModelFailed places are skipped. A difference is an Internal status naming the block and field.
- It calls foreign `read` again (doubling foreign calls), and alternating hosts would get Internal instead of
  FailedPrecondition. So it is off by default; the native harnesses (`scene_doc.h`, `command_doc.h`) switch it on
  in debug builds; wasm tests, release benches and the alternating-host tests (`test_scene_cache.cc:288-295`,
  `test_scene_bulk.cc:143-147`) leave it off (OQ11).
- Hosts can run their tests with it to find cross-block answers the narrowed rule misses (OQ1).

## 6. Correctness constraints and edge cases

- **Foreign reads during a patch:** they may report changes; the patch works from a copy, and later entries are
  seen next run. No `collect()` runs during `run` (`beginNoCollect`, `evaluator.cc:852`), but
  `destroyFromHistory` can (`lifetime.cc:150` checks only for a sweep): entries' handles are checked (§5.4).
- **Undo and redo of an object delete:** the cell stayed (§4.4), so undo is `restoreFromHistory` (`State`) and the
  child's reparent back (`Refs` plus a notification). The object is Live with a member cell and takes back its old
  place. Redo is the delete. Undo of a scene unlink is `putBack` (`membership_commands.cc:456`): OptStrong deltas.
  A host's snapshot undo is unnamed and goes full.
- **Targets that come back:** `core.block.delete` of an object with children or of a shared mesh, or
  `core.object.delete` with `keepChildrenWorld=false`, leaves children as roots and users without data; on undo
  the target's `State` entry reaches them through the users lists (§5.4). Same for placeholders filled by
  `createWithId` or `adopt`.
- **History eviction:** an InHistory block had no place; its `Destroyed` entry only re-resolves the users lists
  for its id.
- **Unnamed changes of the scene's cells** go full, and `memberCount_` is rebuilt when next asked (§5.3).
- **Appended and vacant places:** §5.5, §5.6; including a time change right after an appending patch.
- **Select-all:** its Weak deltas coalesce into one entry and name no candidates (§5.2). **Renames:** ignored.
- **Handle reuse:** `HandleIndex::find` compares the whole handle (`evaluated.h:59-63`); vacating sets the slot to
  -1.
- **Placeholders:** no place until load or `adopt` makes them Live (`setState`, named).
- **Aliases:** a generation move goes full and rebuilds `memberCount_`.
- **Cycles:** `sortByParent` until S5; S5's tests make and break cycles of length 1, 2 and more.
- **Driven overrides:** per place from a set of ids; `driven.all` as now; a `driven.version` move is a full pass.
- **Shared data blocks:** a change refreshes all users, as a notification does today.
- **Data pointers, attachments, overrides:** named (C7); `modeFor` re-runs for the block and its users; Dynamic
  modes are asked each pass, as now.
- **Readers of the front store:** neither it nor the index changes during a pass (§5.6); `results()`,
  `evaluatedObjects()` and `children()` stay valid until the next evaluation.
- **Threads:** the public API is main-thread only (`docs/embedding.md:413`); BVH workers never run during a patch.
- **Batching:** every pass is full (`evaluator.cc:516`); patches still save the lookups.
- **Several scenes:** each evaluator and Scene has its own cursor; one evaluated rarely overflows once and goes
  full.
- **Cross-block answers:** a host whose `read` or `Spatial` depends on another block, relying on any epoch move,
  is no longer asked unless its type is `askOnEpoch`. In-repo tests and docs promise this for kept bounds (C5).

## 7. Stages

Each stage builds, passes `node tools/gate.mjs pre-commit`, and is committed alone. Mutation checks: a deliberate
bug, applied alone, that a test must catch.

| Stage | Content | Tests |
|---|---|---|
| S0 | Measure. Counters: full lookups, patches, `memberFor` calls, objects evaluated, places visited, `Scene::objects` rebuilds, places copied by `syncBack`, BVH builds and refits. `bench_scene_commands` cases at 400/1600/6400, evaluated after each step: delete, undo of a delete, reparent, set data, selection click, add one object; time `d.run` alone too, and the incremental walk at 6400. | `test_scene_growth.cc`: `oneEvaluatedDelete(n)` prints the counters at 400 and 6400 and asserts only today's behavior; later stages tighten it. Numbers and the time target go into §11. |
| S1 | The change log (§5.2), every site of §4.1 converted, coalescing. No consumer. | New `tests/lib/test_change_log.cc`: the expected entries (handle, id, kinds, delta) for each operation of §4.1, also deferred during a sweep and a load with the owner destroyed first; `renormalizeIds` through a const Library; unnamed reports and overflow make `changesSince` false; select-all coalesces; over a random workload each epoch move has at least one entry, in order. Mutations: no entry in `setState`; `noteRefsChanged()` named; cursor not advanced; a deferred delta captured by reference. |
| S2 | `memberCount_` (§5.3); refresh (§5.4) with users lists keyed by unresolved ids, membership-only scene targets, the `lookups_` split, `markDriven` through `placeOf_`, per-block box forgetting, `askOnEpoch`, `sortByParent` after a parent change; the audit; `patchLookups`, `auditLookups`. A change of the set of places goes full. Tests and docs of C5 updated. | `test_scene_incremental.cc` gains: selection, select-all, active, overrides, attach and detach of a Spatial-changing attachment, rename, host destroy and restore, cycles, two members' non-member parents swapped, a member cell written by a two-argument `writeRef` and by a direct write plus `noteRefsChanged()`. Its reference sets `patchLookups = false` and it compares by handle (a full lookup orders non-member parents by discovery, `evaluator.cc:213-222`); BVH results as sets (ties by place). Counted: a selection click forgets no box and evaluates nothing; a reparent at 400 and 6400 does no full lookup and the same `memberFor` calls. Mutations: users lists by resolved block; scene targets refreshed; no `parentUsers_`; data users not refreshed; `markDriven` resets all; changed block's box kept; unnamed entries ignored by `memberCount_`. |
| S3 | Stable places (§5.5); layout version and index patched at the swap (§5.6); appended places differ, full-pass guard; vacant places skipped by walks and `children()`; `syncBack` resizing; BVH refits (§5.7); compaction. Readers and docs of §4.3 updated (`scene_overlay`, `gizmo_common`, `scene_facades`, `scene.h:145-176`, `scene.ts:426`, `scene_bvh.h:53-56`, `docs/embedding.md`, the four tests). | Differential edits: object delete, undo, redo; `core.block.delete` of a parent with children and of a shared mesh, then undo; `keepChildrenWorld=false`, then undo; placeholder parent and data filled by `createWithId` and by `adopt`; add, remove, re-add; delete of a non-member parent; a time change after an appending patch; a place reused by another object. `changes.places` covers every place whose handle or result differs. A foreign Transformable reading `Scene::evaluated` of another object mid-pass. BVH queries equal a brute-force scan, as sets. Compaction reports `changes.all`. `children(null)` lists no vacant place. Counted growth: one evaluated delete at 400 and 6400 has no full lookup, no BVH build, the same `memberFor` calls and evaluations. Mutations: old place not taken back on undo; index patched before the pass; `old.objects[i]` read for an appended place; vacant place not skipped in `dirtyList_`; no BVH vacate; vacancies not counted. |
| S4 (optional, OQ6) | BVH side list; `pick_scene`, `nearest` move to `SceneBvh` queries. | Add-object bench flat; queries equal a brute-force scan with appended places. |
| S5 (expected, OQ7) | Dirty-driven walk, child lists, depths, local cycle checks (§5.8). | Counted: places visited per evaluated delete equal at 400 and 6400. Long chains and deep cycles. Mutations: no subtree depth update; `cyclic_` kept when a cycle breaks. |
| S6 | Growth and docs. | `grows()`: "evaluated delete, one at a time" and "evaluated reparent" at 400/6400. Bench next to S0. Docs: `embedding.md` (narrowed rule, `askOnEpoch`, vacant places, audit), `script-hosts.md:232`, `debugging.md` (audit failures), `modules.md` (`change_log`). |

- **C5's tests and docs (S2):** `tests/wasm/object.test.ts:226-231` and `tests/bind/test_bind_object.cc:247-273`
  use foreign object types and keep passing if those default to `askOnEpoch` (OQ1); `test_scene_bulk.cc:300-302`,
  `docs/embedding.md:442-456` and `docs/script-hosts.md:232` change.
- **Hosts after S3:** forgedcc's readers of §4.3 must tolerate null handles and its extract tests stop assuming
  places 0 and 1. UberTopo reads no places. Both should run tests with `auditLookups` on once S2 lands.

## 8. Claims this design depends on

- **C1** Every epoch move is at one of §4.1's 26 sites; `epoch_` (`library.h:563`) is written elsewhere only by
  `LibraryFiller` (`io/fill.cc:142, 151, 340`).
- **C2 (v2)** Each site can name its block, except two-argument `writeRef` (`library.cc:420`),
  `noteRefsChanged()` (`:458`), `renormalizeIds` (`:231`). A sweep can name its garbage (`gc.cc:301-344`).
  Deferred `noteRef*` must capture target and kind by value.
- **C3** A lookup depends only on §4.2's inputs (`evaluator.cc:63-83, 149-232, 393-430`).
- **C4** A change of `read`'s parent or data comes with a named report for that object or a notification of it.
  Object reports parent and data as references (`object.h:183-191`); ForeignObject has no data and reports its
  parent (`foreign_object.cc:175-180`). Other Transformables: a notified change is caught as Stale
  (`evaluator.cc:629-630`).
- **C5 (v2; broke in v1)** v1: no in-repo code relies on an epoch move to re-ask a block. False for kept bounds
  (§7, §10). v2 keeps the promise for `askOnEpoch` types and changes it for the others (OQ1).
- **C6 (v2)** Every change of a Scene's member cells is reported, named or unnamed (the relations plan's C6, its
  audit checks it); `memberCount_` derives from the reports, so writes behind the scene's back are covered.
- **C7** A data pointer changes only with `setState` or `adoptData` (`docs/embedding.md`; `library.cc:296, 810`;
  `adopt.cc:80, 148, 201`; `io/fill.cc:100-306`).
- **C8** Only `SceneEvaluator` and `SceneBvh` use the index's pointer identity (`evaluator.cc:496, 768`;
  `scene_bvh.cc:16, 38`).
- **C9 (v2; broke in v1)** §4.3's list of readers that assume the dense, scene-ordered layout is complete. (v1
  named two.)
- **C10** `Bvh::refitPositions` handles a primitive losing and regaining bounds (`bvh.h:155-170, 210-260`) and
  refuses only primitives the build left out (`geometry_bvh.h:84-92`).
- **C11 (v2)** The public API is main-thread only (`docs/embedding.md:413`); no `collect()` runs during `run`
  (`evaluator.cc:852`), but `destroyFromHistory` can (`lifetime.cc:150`).
- **C12** Destroying an InHistory or Doomed block never changes a place (only Live blocks have places,
  `evaluator.cc:28-32`).
- **C13 (v2)** `sortByParent` (0.02 ms at 6400) and the walk of all places (0.03-0.17 ms) are the O(n) left after
  S3; S5 removes them.
- **C14 (v2; broke in v1)** v1: a `HandleIndex` copy is O(places). False (`evaluated.h:51-53`). v2: nothing reads
  the index during a pass except foreign readers of the front store, and `markDriven`, which moves to `placeOf_`.
- **C15** `markDriven` returns true whenever `lookups_` moved, making the pass full (`evaluator.cc:440-455,
  758-760`).
- **C16** `syncBack` copies everything when the sizes differ (`evaluator_dirty.cc:62-63`).
- **C17 (v2)** `Scene::indexOf` can't serve the evaluator: it rebuilds in O(n) on any miss after an epoch move
  (`scene.cc:61-68`). (v1 blamed `removeMany`, which an object delete never calls.)
- **C18 (v2)** A bench delete names a bounded set: the deleted object (`State`), the reparented child (`Refs`),
  under a budget the evicted object (`Destroyed`). The scene is probably not named (its cell stays,
  `block_commands.cc:96`).
- **C19 (v2)** Users lists keyed by `read`'s ids, resolved or not, find every place whose resolved parent or data
  can change with a block's state: today's check, `sameTarget` (`evaluator.cc:401-403`), doesn't run on patches.
- **C20 (v2)** A Scene's OptStrong cells are its member cells, apart from unread-field cells, which change only
  through `readFrom`/`assign` (members OptStrong at `scene.cc:133`; active and selection Weak).

## 9. Open questions

- **OQ1 (v2; settled 2026-12-13: narrowed, with the `askOnEpoch` opt-in, as recommended)** Narrow the notification rule: an epoch move means "the blocks it names changed", only an unnamed
  report means "anything". This reverses P5c's "an epoch move must stay full" and **breaks a documented promise**
  to script hosts (`docs/script-hosts.md:232`: any epoch move re-asks kept bounds; three tests, C5).
  Recommendation: narrow it, with `askOnEpoch` (§5.4): foreign object types (`defineObjectType`) default to it, so
  the script-host promise and two of the tests hold at today's cost; C++ types get the narrowed rule
  (`embedding.md` and `test_scene_bulk.cc:300-302` change); forgedcc and UberTopo look for cross-block answers with
  the audit on. The alternative, the old rule for all types, re-asks every Invalidation box per epoch move: O(n)
  foreign calls per delete.
- **OQ2 (settled 2026-12-13: stable places, as recommended)** Stable places with vacancies (recommended), or a dense remap (§5.5)? The remap keeps every contract but
  stays O(n) (0.3-0.5 ms at 6400) and reports `changes.all`. Review 1 lengthened the list of readers to update
  (§4.3) but found none that can't be.
- **OQ3 (v2)** A vacant place: null handle, `member = false`, status `NoTransform` (recommended, changed), so
  status-only readers (JS `sceneResults`) don't see an Ok object at the origin. A new `EvalStatus::Vacant` is
  clearer but the bindings and tests must learn it.
- **OQ4 (v2)** `objectsInRegion` in place order (recommended), or scene order by sorting hits with the scene's
  index, which is O(n) after an epoch move (C17)? Pick and nearest break ties by place, so ties resolve
  differently after a patch than after a full lookup; tests compare sets.
- **OQ5 (v2)** Thresholds: max(64, n/8) entries and candidates; compaction above max(64, n/4) vacancies; 4096 log
  entries with coalescing. Recommendation: start there, tune with S0.
- **OQ6** Appends build the BVH (recommended for now; deletes never append), or a side list (S4)?
- **OQ7 (v2)** The dirty-driven walk (S5). Recommendation (changed): plan on it; after S3 the walk and the sort
  are as large as the rest of the evaluator's share. Confirm with S3's numbers.
- **OQ8** Patch `Scene::objects` (§5.9)? Recommendation: defer; it is off the delete path after S3.
- **OQ9** `evaluateMany` types keep full passes? Recommendation: yes; batching dirty objects per level is its own
  plan.
- **OQ10** Log in `detail::` or public? Recommendation: `detail::`; its two consumers (evaluator, Scene) are
  in-repo.
- **OQ11 (v2)** `auditLookups` on by default? Recommendation (changed): no. It doubles foreign calls (wasm-st-debug
  is in CI) and turns alternating hosts' FailedPrecondition into Internal; native harnesses switch it on in debug.
- **OQ12** `children()` and `recorded()` keep lazy O(n) rebuilds paid by whoever asks? Recommendation: yes;
  `children()` could later read S5's child lists.
- **OQ13 (new; settled 2026-12-13: yes, another object may reuse a vacant place)** May another object reuse a vacant place? It avoids BVH builds on add, but a listed place can then
  hold another handle (§5.5). Recommendation: allow it and document it in `Scene::Changes`. Otherwise reuse only
  an object's own place and append, a BVH build per added object until S4.

## 10. Pressure test record

### Review 1 (2026-12-13, of v1 at `9788b28`; fresh-context agent; read the code; the coordinator re-checked each finding)

**Claims that survived:** C1 (only `LibraryFiller` among the friends writes `epoch_`), C2 (with deferred deltas by
value), C3, C4 (ForeignObject has no data), C6, C7, C8, C10, C12, C15, C16; C17 for another reason.
`driven.version` moves only when the driven set changes (`drive/sync.cc:489-496`).

**What broke, and how v2 changed:**
- **Targets that come back were missed (wrong results).** v1 keyed the users lists by resolved blocks, so after
  undoing a `core.block.delete` of a parent or shared mesh the child stayed a root and the users had no data
  (likewise `keepChildrenWorld=false`, and placeholders filled later). → users lists keyed by `read`'s ids
  (§5.4); §6 and S3 have the cases; C19.
- **C5 broke:** three tests and two docs promise that any epoch move re-asks kept bounds (listed in §7). → OQ1
  says it breaks a documented promise; `askOnEpoch` keeps it for opted-in types (§5.4).
- **C9 broke:** more tests, docs and forgedcc code assume the dense, scene-ordered layout. → §4.3 lists them all;
  S3 updates them.
- **A selection click wasn't free:** v1 refreshed scene-delta targets, and `m.box` is the data block's box, so a
  click re-asked mesh bounds. → scene targets get the membership check only, and only OptStrong deltas name them.
- **S2's "places are identical" was false:** non-member parents are ordered by discovery
  (`evaluator.cc:213-222`). → by-handle comparison from S2.
- **C14 broke:** `places_` is sized by the largest handle index. → the index is patched at the swap (§5.6).
- **S1's "epoch moves equal entries"** can't hold (`noteRefsChanged(span)`, sweeps). → at least one entry per move,
  in order.
- **Appended places would crash** `evaluateAll` (`old.objects[i]` past the front's end, `evaluator.cc:685, 690,
  698-699`, `evaluateLevel`), also in a full pass with `others` false. → appended places always differ; the
  full-pass guard (§5.6); vacant places skipped in `order_` and `dirtyList_` (§5.5).
- **`memberCount_` went stale after unnamed changes,** and v1 didn't say how the Scene reads the log. → derived
  from the log with its own cursor, rebuilt on unnamed entries (§5.3); C6, C20.
- **`children()`** listed vacant places under the roots, and its cache must follow the front store. → §5.4.
- **A reused place may hold another object,** which "needs only the places" didn't say. → §5.5, OQ13.
- **The audit's side effects and blind spot:** doubled foreign calls, Internal for alternating hosts, kept
  Spatials not compared (a use-after-free risk in `boundsOnly`). → runs after the pass, skips ModelFailed,
  compares kept Spatials, off by default (§5.11, OQ11).
- **The 0.15 ms target was unsupported** (`d.run(delete)` alone is 0.06-0.09 ms and grows). → counted flatness of
  the evaluator's share; S0 times `d.run` alone; OQ7 expects S5.
- **Smaller:** thresholds count entries and candidates, and the log coalesces one owner's deltas, so select-all
  doesn't overflow it; the log appends through a const Library; entries' handles are checked; undo of an object
  delete is `restoreFromHistory`, not `putBack`; renames forget no box; the scene is probably not named by a
  delete (C18).
- **OQs changed:** OQ1, OQ3, OQ4, OQ5, OQ7, OQ11; OQ13 new.

**Disagreements:** none.

## 11. What building found

Nothing built yet.
