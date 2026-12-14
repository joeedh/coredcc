# Evaluator: structural changes without a full lookup (2026-12-13)

- **Status:** draft v1. Not yet pressure-tested; §10 is empty. Nothing is built.
- **Verified against:** coredcc master `842fdaa`. Line numbers are from that commit. Hosts were read (read only)
  for readers of the evaluated results: `C:\dev\forgedcc` and `C:\dev\UberTopo` as of 2026-12-13.
- **Follows:** the relations index plan (`2026-12-08-relations-index.md`), whose C13 named this as the next
  O(n) cost, and P5c part B (`2026-11-25-p5c-scene-evaluator.md`), whose rule "an epoch move must stay full"
  this plan proposes to narrow (OQ1).

## 1. Problem

- After the relations index, a plain `core.object.delete` is flat: 0.024 ms per delete at 400 and at 6400
  objects. The same delete followed by `evaluateScene` (the "evaluated, budget of one" case of `deletingOne` in
  `tests/bench/bench_scene_commands.cc:204-240`) grows from 0.12-0.13 ms at 400 objects to 2-3 ms at 6400.
- The growth is in `SceneEvaluator::run`, not in the command. Any change that moves the Library's epoch makes
  the next evaluation redo the lookups of every object and evaluate every object again.
- The epoch moves on every block state change, every reference report, every override, attach and detach, and
  every GC sweep. So the cost is not specific to delete: undelete, reparenting, setting an object's data,
  attaching, and even a selection click (a reference report on the scene) all pay it. P5c measured the
  selection click at 21.5 ms against 2.7 ms for an unchanged pass, at 100,000 objects.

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

- Inside `lookUp` at 6400: the `memberFor` loop 0.83 / 0.45 (it calls each object's foreign
  `Transformable::read`), parents and `HandleIndex::same` 0.14, `indexPlaces` 0.14, `sortByParent` 0.02.
- Counters per delete: 2 bus notifications of blocks, none without an owner; 0 incremental passes; 1 pass with a
  new index; 1 full BVH build.

## 3. Goals and non-goals

### Goals
- A structural change that names k blocks costs the evaluator O(k) lookups and evaluations, plus the subtrees
  below changed objects, not O(n). Structural changes are delete and undelete, reparenting, setting an object's
  data, attach and detach, overrides, membership changes, and selection or active changes.
- The evaluated delete of `deletingOne` does the same counted work at 400 and at 6400 objects: no full lookup,
  the same number of `memberFor` calls and evaluated objects, and no full BVH build. Timing target: under
  0.15 ms per evaluated delete at 6400 (today 1.9-3.2 ms).
- Bulk changes keep today's full path, chosen by a threshold (§5.10), and the full path gets no slower.
- No new trust in hosts without a check: an audit mode compares every patched lookup with a fresh one (§5.11).

### Non-goals
- Bulk events keep the full path: load and append (`LibraryFiller`), `renormalizeIds`, a client alias
  (`ClientRegistry::generation`), a GC sweep of many blocks, a host's snapshot undo (`SnapshotUndo::restore`
  reports without an owner), `Scene::assign` (`scene_io.cc:168` calls `invalidate()`), and any change that names
  more blocks than the threshold.
- A change of the scene's time stays a full pass (P5c: models and providers may read the time unannounced).
- Transform types with `evaluateMany` keep full passes (`evaluator.cc:516`); batching only the dirty objects of
  each level is separate work (OQ9).
- The other O(n) follow-ups of the relations plan's C13 are separate: `SceneDrivers::State::scanLists`
  (`drive/sync.cc:104-120`), `DriverList::graphs`, `Scene::pruneRemoved`, and `DuplicateObjects` with children.
  The bench has no drivers, so it doesn't measure them; a realistic loop with drivers would still grow.
- `children()` and `recorded()` (`evaluator.cc:302-351`) keep their lazy O(n) rebuilds, paid by whoever asks
  (OQ12).

## 4. What the evaluator does today

### 4.1 The trigger
- `run` (`evaluator.cc:712-812`) compares `keyOf(lib)` (`:117-124`: epoch, interface table count, client
  generation) with the last key. If it differs, it calls `forgetBoxes()`, sets `full_ = true`, and calls
  `stillValid`, then `lookUp` if that fails (`:740-754`).
- `full_` is needed because of the rule in the header of `evaluator_dirty.cc:1-4` and in `docs/embedding.md`
  ("Graphs and `evaluateScene` don't ask again"): what a block answers changes only with a bus notification of
  the block, or with a move of the epoch. An epoch move may hide changes nobody notified: a new data pointer
  behind a kept `Spatial` (`spatial_`), an override, a reference that now resolves to another block.
- The epoch moves at 26 sites, all in `lib/`: `library.cc:114` (addRecord), 231 (renormalizeIds), 296
  (setState), 412 and 420 (the two writeRefs), 432-458 (the noteRef* family), 492 and 522 (slots), 649, 654 and
  672 (overrides), 710, 726, 758 and 782 (attachments), 810 (adoptData); `gc.cc:344` (end of a sweep);
  `placeholder.cc:105` (relinkRef) and 118 (rename); `io/fill.cc:142, 151, 340` (load).

### 4.2 What a lookup depends on
- `memberFor` (`evaluator.cc:149-186`): the block's type, whether its data is null, its interface modes
  (`modeFor`, `:63-83`: overrides first, then the type's table, then the provider's `queryInterface`), what
  `Transformable::read` gives for parent, data and transform type, and then the same for the data block.
- `lookUp` (`:188-232`): copies `Scene::objects` (a foreign read may change the scene), adds every Live member,
  then the parents that aren't members, makes a new `HandleIndex`, calls `sortByParent` (with cycle detection),
  `keepBoxes` and `indexPlaces`, clears `hints_`, and moves `lookups_`.
- `indexPlaces` (`evaluator_dirty.cc:27-56`) rebuilds `placeOf_` (id to place) and `dataUsers_`, and clears
  `dirty_`, `moved_`, `spatial_` and `spatialKept_`.
- `Scene::objects` (`scene.cc:97-120`) rebuilds `live_` from every cell whenever the epoch or the client
  generation moved. Cells of deleted objects stay until `pruneRemoved`.

### 4.3 Places, and who reads them
- A place is a dense index into `members_`, both stores' `objects`, the `HandleIndex`, `dirty_`, `moved_`,
  `placeOf_`, `hints_`, `spatial_`, `cyclic_`, `nextUser_` and the BVH's primitive ids. Today a removal
  renumbers every later place.
- `EvaluatedStore::index` (`evaluated.h:78-81`) is a `shared_ptr<const HandleIndex>`. Its pointer identity
  means "the same objects at the same places":
  - `evaluateAll`: `others = old.index != index_` turns off the incremental pass and rewrites every place
    (`evaluator.cc:496, 516`);
  - `run`: `changes.all = others` (`:768, 777`);
  - `SceneBvh::update`: refit only when the index is the same, otherwise build (`scene_bvh.cc:16, 38`).
- Public readers see places through `Scene::evaluated`, `evaluatedObjects`, `results`, `children`,
  `lastChanges` and `bvh` (`scene.cc:408-452`). In-repo users: `tool/scene_overlay.cc:28`,
  `tool/gizmos/gizmo_common.cc:44`, `bind/scene_facades.cc:204-234` (places to JS, with `changedAll` and
  `placeTotal`), `scene/pick_scene.cc:94, 165` and `scene/nearest.cc:144` (the BVH's `boxes()` directly).
  Hosts: forgedcc `kits/renderkit/src/blocks.cc:80` scans `evaluatedObjects()`; UberTopo reads none.
- Order: `objectsInRegion` promises "the scene's order" (`scene_bvh.h:53-56`), and `test_scene_cache.cc:203-205`
  asserts that an object removed and added again moves to the end of `evaluatedObjects`.

### 4.4 Other things that turn a pass full or O(n)
- `markDriven` (`evaluator.cc:432-456`) recomputes every member's `driven` flag when `lookups_` moved, and its
  result makes the pass non-incremental (`:758-760`).
- `syncBack` copies the whole store when the two stores differ in size (`evaluator_dirty.cc:62-63`).
- The incremental pass still walks all of `order_` and skips clean places (`evaluator.cc:564-581`). P5c measured
  an unchanged pass at 2.7 ms at 100,000 objects with data blocks, so roughly 0.03-0.17 ms at 6400.
- `Scene::removeMany` invalidates the Scene's own id index unless the last cell was removed
  (`scene.cc:209-215`), so the next `Scene::indexOf` after a delete rebuilds it in O(n).

## 5. Design

### 5.1 Overview

The evaluator stops treating an epoch move as "anything may have changed". It asks the Library which blocks
changed since its last run, and patches its lookups for those blocks only. Places become stable: a removed
object leaves a vacant place, and a new one reuses a vacant place or is appended. A layout version replaces
pointer identity as the meaning of "same places". The BVH refits a vacated place to empty instead of rebuilding.

| Piece | What it is | Needed for the delete case? |
|---|---|---|
| (a) Change log | The Library records which block each epoch move was about | yes |
| Scene member counts | O(1) "is this id a member" without `Scene::indexOf` | yes |
| Refresh | Patch the lookups of named blocks whose places stay | yes (the reparented child) |
| (c) Stable places | Vacate, reuse, append; compact at a threshold | yes |
| (d) Layout version, copy-on-write index | "same places" without pointer identity | yes |
| (f) BVH | Refit a vacated place to empty; build for appends | refit yes; appends no |
| (e) Local order and cycles; dirty-driven walk | No `sortByParent`, no walk of all places | for strict O(k) only |
| (b) Patched `Scene::objects` | `live_` kept current from the log | no, once the evaluator stops calling it |

### 5.2 (a) The Library change log

- A new `detail::ChangeLog` in `lib/change_log.h` and `.cc`, owned by the Library: a ring of entries, each
  `{ uint64_t seq; BlockHandle h; BlockId id; ChangeKinds kinds; RefDelta delta; }`.
  - `kinds` is a bit set: `State`, `Made`, `Destroyed`, `Refs`, `Data` (the data pointer or placeholder data),
    `Overrides`, `Attachments`, `Renamed`.
  - `delta` is the target and direction of one reference report (`writeRef(owner, …)`, `noteRefAdded`,
    `noteRefRemoved`, slots, `relinkRef`), when there is one. A report without a target
    (`noteRefsChanged(owner)`) is `Refs` with no delta: a rescan.
  - `id` is kept so that a `Destroyed` entry still says which id went.
- Every epoch move goes through one private helper, `Library::changed(h, kinds, delta)`, which moves the epoch
  and appends. The moves that can't name a block call `changedUnnamed()`: two-argument `writeRef`,
  `noteRefsChanged()`, `renormalizeIds`, and the end of a `LibraryFiller::Scope` that read anything.
- A sweep names its garbage (`destroyBlocks` has the list), so a small eviction stays named. Deferred moves
  (`runOrDefer`) append when they run, so the order of entries matches the order of epoch moves.
- Reading: `bool changesSince(uint64_t &cursor, Fn fn) const` visits the entries after `cursor` and moves the
  cursor. It returns false, without visiting, if the ring has dropped entries after the cursor or one of them is
  unnamed. The caller then takes its full path.
- Capacity: 4096 entries (about 200 KB). Each consumer also applies its own threshold (§5.10).
- Invariant, checked in debug builds: the epoch never moves without an entry. A test counts epoch moves and
  entries over a mixed workload.
- Kept in `detail::` at first. Graphs, `DriverList::graphs` and `recorded()` could use it later (OQ10).
- Why not reuse the relations index's dirty list: it is consumed at each settle, holds only reference changes,
  and drops Doomed records. The evaluator needs states, overrides and data pointers too, and its own cursor.

### 5.3 Scene member counts

- The evaluator must decide "is this id a member of the scene now" for each candidate. `Scene::indexOf` can't
  answer that cheaply after a delete (§4.4).
- `Scene` keeps `memberCount_`, a map from canonical id to the number of member cells that name it. Its own
  methods keep it current in O(1) per cell: `add`, `addMany`, `remove`, `removeMany`, `putBack`, `prune`.
- It is rebuilt (O(n)) when the scene's cells may have changed behind its back: `readFrom`, `assign`,
  `duplicate`, a client generation move, and any log entry that is a rescan of the scene's block. Those paths are
  bulk already.
- This rests on the relations plan's C6: a Scene's cells change only through its methods and the bulk paths. The
  relations audit checks that contract for references; the audit of §5.11 checks it for membership.

### 5.4 Refresh: patching the lookups of named blocks

On `run`, when the key's epoch moved but the interface table count and client generation did not:

1. Read the log since the evaluator's cursor (the epoch at the start of the last run, so changes made during a
   run are seen by the next one). On false, or past the threshold, take today's full path.
2. Copy the entries first, since `memberFor` calls foreign code that may report more changes.
3. Collect candidates: each named block, and for each delta on the scene's own block, the delta's target.
4. For each candidate block `b`:
   - **At a place:** run `memberFor` again. If the parent id changed, relink (§5.8). If the data id changed,
     move the place between `dataUsers_` lists. Clear `spatialKept_`, forget its kept box, mark it dirty.
   - **A data block of places** (`dataUsers_`): redo the data part of each user (`dataIsNull`, `dataSpatial`),
     clear their `spatialKept_`, forget the box, mark them dirty.
   - **Named as a parent by places** (a new `parentUsers_`, id to places, kept like `dataUsers_`): when `b`
     changed state, re-resolve those places' parents.
   - **Membership:** `b` should have a place if it is Live and either has a member cell (`memberCount_`) or is
     the parent of a place. Add, vacate, or flip the `member` flag (§5.5).
5. Mark changed places dirty. Moved parents propagate through `moved_` in the pass, as today.
6. Set `full_` only for what still needs it (`notifyAll`, a time change, the first run). Forget only the boxes
   of named blocks, not all of them.

- A selection click names only the scene; its deltas' targets are members before and after, so nothing changes
  and the pass is incremental.
- `lookups_` today means both "places changed" and "parents changed". Split it: `layout_` moves when places
  mean other objects (§5.6), and `structure_` moves on any patch that changes parents or places.
  - `children()` keys its cache on `structure_` (a reader-side O(n) rebuild, as now).
  - `markDriven` stops recomputing everything on a patch. It sets `driven` for new places from a set of the
    driven ids, which is rebuilt only when `driven.version` moves. Today a lookup move turns the pass full
    (`evaluator.cc:440-455, 758-760`); a patch must not.
- `evaluateAll`'s check that `read` still gives the parent and data that the lookups found (`:629-630`) stays.
  An unreported change on an evaluated object still ends the pass as Stale and takes the full path.

### 5.5 (c) Stable places

- **Vacating:** the place gets a null handle in the `HandleIndex` (its handle's slot in `places_` goes to -1),
  `member = false`, no parent, no data, and an `ObjectEval` with empty bounds. It leaves `placeOf_`,
  `dataUsers_`, `parentUsers_` and its box's user count. It is listed in `changes.places`.
- **Adding:** a block takes back the place it last had if that place is still vacant, so undoing a delete
  restores the layout exactly. Otherwise it takes a vacant place from a free list, or appends. Every per-place
  array grows together: `members_`, `hints_`, `dirty_`, `moved_`, `spatial_`, `spatialKept_`, `cyclic_`,
  `nextUser_`, `boxStale_`, and both stores' `objects`.
- **Parents that aren't members:** a place added for a member brings its non-member parent chain with it
  (O(depth)). A non-member place is vacated when its last child place goes and it isn't a member.
- **Compaction:** when vacant places exceed max(64, n/4), the next run takes the full path, which lays the
  places out in scene order again and reports `changes.all`. Spread over the n/4 deletes that made the
  vacancies, that is O(1) per delete.
- **What readers see** (a contract change, OQ2-OQ4):
  - `evaluatedObjects()` may contain null handles (vacant places);
  - place order is stable between compactions and is no longer the scene's order, and members are no longer
    all before the non-member parents;
  - `changes.all` is true only after a full lookup that changed the layout; otherwise `changes.places` lists
    vacated, reused and appended places too, and `results().size()` may grow;
  - `Scene::evaluated(h)` for a deleted object is false, as after a full lookup today.
- `stillValid` and `inScene_` assume the dense layout. `stillValid` is only used on the full path, and is
  skipped when the layout has vacancies or appended places.

**Rejected for now (the fallback of OQ2): dense places with a remap.** A removal shifts every later place in
`members_`, both stores (about 330 bytes per `ObjectEval`, 2 MB at 6400), the per-place arrays, `order_`,
`placeOf_` and the BVH's primitive ids. It keeps the reader contracts but stays O(n) (an estimated 0.3-0.5 ms at
6400) and still reports `changes.all`.

### 5.6 (d) Layout version and a copy-on-write index

- `EvaluatedStore` gets `uint64_t layout`. It moves only when a full lookup produces other handles or another
  order (where `HandleIndex::same` fails today). `others` becomes `old.layout != layout_`; `changes.all` follows
  it; the BVH compares layouts.
- The `HandleIndex` stays shared by the two stores while nothing changed. A patch that vacates or adds a place
  copies it first and changes the copy, which becomes the back store's index. The front store keeps the old
  one.
  - Why copy: foreign code called during a pass may read the front store (`Scene::evaluated` of another
    object, as drivers do). If the shared index learned an appended place early, `EvaluatedStore::find` would
    index past the end of the front's `objects`.
  - The copy is two flat vectors: about 12 bytes per handle index, about 80 KB at 6400, or roughly 10 µs. S0
    measures it. If it shows up, the alternative is to patch the shared index at the swap, after the pass.
- `syncBack` resizes the back store to the new size and copies only `backDiff_`, instead of copying everything
  when the sizes differ.
- A pass that ends Stale after a patch takes the full path and retries, as today.

### 5.7 (f) The BVH

- Vacating: a partial refit of that primitive to empty. `Bvh::refitPositions` already handles a primitive
  that loses its bounds (`bvh/bvh.h:155-170, 210-260`).
- Reusing a vacant place: a partial refit with the new bounds. If the build had left that primitive out, the
  refit fails with FailedPrecondition (`geometry_bvh.h:84-92`) and `SceneBvh::update` builds, as it does now.
- Appending: a primitive id past the BVH's size means a build (0.2-0.3 ms at 6400). Deletes never append; undo
  reuses the old place. A side list of appended places, searched linearly by the queries and folded in at the
  next build, is optional (OQ6). It would also need `pick_scene.cc` and `nearest.cc` to stop using `boxes()`
  directly.
- `SceneBvh::index_` follows the store's index pointer; `object(primitive)` may return a null handle for a
  vacant place, which the queries skip.
- Partial refits stay below 1% of n, and growth is measured as now (`scene_bvh.cc:31-61`).

### 5.8 (e) Order, depth and cycles

- **First (S2-S3):** after a patch that changed a parent or added a place, run `sortByParent` again. It is
  O(n), but costs 0.02 ms at 6400, and it finds cycles exactly as now.
- **Later (S5):** a dirty-driven walk replaces both `sortByParent` and the walk of all places in incremental
  passes.
  - Each place keeps an intrusive child list (first child, next and previous sibling) and its depth.
  - A pass takes the dirty places, sorted by depth, and descends through the children of places whose state
    moved. Places whose bounds are asked for in each pass (no Invalidation, `evaluator.cc:574-581`) are kept in
    their own list, since the contract says they are asked each time.
  - A reparent of `x` under `p` walks up from `p`; reaching `x` means a cycle. Leaving a cycle walks the old
    cycle once to clear `cyclic_`. Depths of the moved subtree are updated; its objects are evaluated anyway.
  - Full passes keep `order_` and sort it lazily when they need it.
- S5 is only needed if, after S3, the walk over all places is a large share of the evaluated delete at 6400
  (OQ7).

### 5.9 (b) `Scene::objects`

- After S3 the evaluator calls `Scene::objects` only on the full path, so the delete doesn't rebuild it.
- Other callers (commands that select all, `targetObjects`) still rebuild it once per epoch move. Patching
  `live_` from the log and `memberCount_` is possible: keep each handle's cell position for a binary search,
  and accept an O(n) memmove of handles (about 50 KB at 6400). Deferred (OQ8).

### 5.10 Thresholds and the full path

- The patch path is taken when all of these hold:
  - the evaluator is valid (no `invalidate()`), and the interface table count and client generation didn't
    move;
  - `changesSince` returns true;
  - the named blocks number at most max(64, n/8), where n is the number of places. A full path costs about
    0.5 µs per object at 6400, and a patch about the same per named block plus its subtree, so n/8 leaves a
    margin;
  - vacant places are at most max(64, n/4) after the patch.
- Otherwise the full path runs as today, and compacts.
- `SceneSettings::patchLookups` (default true) turns the patch path off. The differential tests use it for their
  reference document.

### 5.11 The audit

- `SceneSettings::auditLookups`: after each patch, run a fresh lookup into scratch structures and compare it
  with the patched one, by handle: the set of Live members and needed parents, each place's member flag,
  parent handle, data handle, interface modes, null flags, kept box, cycle flag and depth. A difference is an
  Internal status from `evaluateScene`, naming the block and the field.
- On by default in debug builds, like the relations audit; tests and growth tests set it explicitly. It is
  O(n), so release benches turn it off.
- Hosts can run their tests with it on to find cross-block answers that the narrowed rule no longer covers
  (OQ1).

## 6. Correctness constraints and edge cases

- **Foreign reads during a patch:** `memberFor` calls `Transformable::read`, which may report changes. The patch
  works from a copy of the entries; new entries have a later sequence number and are seen next run. No sweep
  runs during `run` (`evaluateScene` holds `beginNoCollect`, `evaluator.cc:852`), so handles stay valid.
- **Undo and redo:** undo of a delete is `restoreFromHistory` (named `State`), `putBack` (named deltas on the
  scene) and the child's reparent (named `Refs` and a bus notification). The deleted object takes back its old
  place. Redo is the delete again. A host's snapshot undo reports without an owner and takes the full path.
- **History eviction:** destroying an InHistory block never changes a place, because it wasn't Live. The entry
  is still read; it is a no-op apart from `parentUsers_` and `dataUsers_` lookups by id.
- **Handle reuse:** the pool may hand a destroyed record's index to a new block. `HandleIndex::find` compares the
  whole handle (`evaluated.h:59-63`), and vacating sets the slot to -1.
- **Placeholders:** a member that is a Placeholder has no place. When load or `adopt` fills it, `setState` names
  it, and it gets a place.
- **Aliases:** `ClientRegistry::generation` is in the key; a move takes the full path and rebuilds
  `memberCount_`.
- **Cycles:** S2-S3 use `sortByParent`, so cycles are found as now. S5's local check walks up from the new
  parent; the differential test includes making and breaking cycles of length 1, 2 and more.
- **Driven overrides:** `driven` is set per place from a set of ids; `driven.all` stays as now; a move of
  `driven.version` still makes a full pass.
- **Shared data blocks:** a change of a data block used by many objects refreshes all of its users. That is
  inherent, and it is what a notification of the block does today.
- **Data pointers, attachments and overrides:** all named (C7); `modeFor` is re-run for the named block and
  its users. A Dynamic mode is asked each pass, as now.
- **Readers holding the front store:** the front store and its index are never written during a pass (§5.6).
  `results()`, `evaluatedObjects()` and `children()` stay valid until the next evaluation, as documented.
- **Threads:** the public API is main-thread only (`docs/embedding.md:413`). The BVH may build on workers, but
  not during a patch.
- **Batching (`evaluateMany`):** every pass is full (`evaluator.cc:516`). Patches still save the lookups.
- **Several scenes:** each evaluator has its own cursor. A scene that isn't evaluated for a long time overflows
  the ring and takes the full path once.
- **Cross-block answers:** a host whose `read` or `Spatial` depends on another block, and which relied on any
  epoch move to be asked again, is no longer asked. See OQ1; the audit finds these.

## 7. Stages

Each stage builds, passes `node tools/gate.mjs pre-commit`, and is committed alone. Each lists mutation checks:
a deliberate bug applied alone, built and run, that a test must catch.

| Stage | Content | Tests |
|---|---|---|
| S0 | Measure. Evaluator counters: full lookups, patches, `memberFor` calls, objects evaluated, places visited by a pass, `Scene::objects` rebuilds, places copied by `syncBack`, plus the BVH's builds and refits. Bench cases in `bench_scene_commands`, each at 400/1600/6400, evaluated after each step: the existing delete, undo of a delete, reparent one object, set one object's data, a selection click, add one object. Time the `HandleIndex` copy and the incremental pass's walk at 6400. | `test_scene_growth.cc`: `oneEvaluatedDelete(n)` returns the counters for one evaluated delete at 400 and 6400 and prints them. It asserts only what holds today; later stages tighten it. Numbers go into §11. |
| S1 | The change log (§5.2): `ChangeLog`, `Library::changed`, `changedUnnamed`, `changesSince`; every site of §4.1 converted. No consumer yet. | New `tests/lib/test_change_log.cc`: each operation of §4.1 gives the expected entries (handle, id, kinds, delta), including deferred ones during a sweep and a load; unnamed reports make `changesSince` false; overflow makes it false; epoch moves equal entries over a random workload. Mutation checks: drop the entry in `setState`; give `noteRefsChanged()` a name; don't advance the cursor. |
| S2 | `memberCount_` (§5.3); refresh for named blocks whose places stay (§5.4), with `parentUsers_`, the `lookups_` split, `markDriven` per place, boxes forgotten per block, `sortByParent` after a parent change; the audit (§5.11); `SceneSettings::patchLookups` and `auditLookups`. Any membership change still takes the full path. | `test_scene_incremental.cc` gains edits: selection, active, overrides set and cleared, attach and detach of a Spatial-changing attachment, rename, host destroy and restore, cycles made and broken. Its reference document sets `patchLookups = false`; places are identical in S2, so it still compares by place. Counted: a selection click and a reparent at 400 and 6400 do no full lookup and the same `memberFor` calls. Mutation checks: skip `parentUsers_`; don't refresh data users; keep `markDriven` resetting all; don't forget the named block's box. |
| S3 | Stable places (§5.5), layout version and copy-on-write index (§5.6), `syncBack` resizing, BVH refit for vacated and reused places (§5.7), compaction. Readers updated: `scene_overlay`, `gizmo_common`, `scene_facades` (null refs for vacant places), `test_scene_cache.cc:203-205`, `test_scene_eval.cc:702`; `docs/embedding.md` and the `objectsInRegion` comment. | The differential test compares by handle (each document maps its handles to creation order) and checks that `changes.places` covers every place that differs. New edits: delete, undo, redo, `core.block.delete` without reparenting, add, remove and re-add, delete of a non-member parent. A foreign Transformable that reads `Scene::evaluated` of another object during the pass. BVH queries equal a brute-force scan after each step. Compaction at the threshold reports `changes.all`. Growth, counted: one evaluated delete at 400 and 6400 has no full lookup, no BVH build, and the same `memberFor` calls and evaluated objects. Mutation checks: don't take back the old place on undo; share the index without copying; don't vacate in the BVH; don't count vacancies for compaction. |
| S4 (optional, OQ6) | A BVH side list for appended places; `pick_scene` and `nearest` move to `SceneBvh` queries. | Add-object bench flat; queries equal a brute-force scan with appended places. |
| S5 (if OQ7 says so) | Dirty-driven walk with child lists, depths and local cycle checks (§5.8). | Counted: places visited per evaluated delete are the same at 400 and 6400. The differential test with long chains and deep cycles. Mutation checks: skip the subtree depth update; don't clear `cyclic_` when a cycle breaks. |
| S6 | Growth and docs. | `grows()`: "evaluated delete, one at a time" and "evaluated reparent" at 400/6400. Bench numbers next to S0's. `docs/embedding.md` (the narrowed rule, vacant places, the audit), `docs/debugging.md` (reading an audit failure), `docs/modules.md` (`change_log`). |

- Hosts: forgedcc's `blocks.cc:80` loop must tolerate null handles after S3; UberTopo reads no places. Their own
  sessions should run their tests with `auditLookups` on once S2 lands.

## 8. Claims this design depends on

- **C1** Every epoch move happens at the 26 sites of §4.1, and `epoch_` is written nowhere else
  (`library.h:563`; `LibraryFiller` is the only other writer, `io/fill.cc:142, 151, 340`).
- **C2** Each site can name its block, except two-argument `writeRef` (`library.cc:420`), `noteRefsChanged()`
  (`:458`) and `renormalizeIds` (`:231`). A sweep can name its garbage (`gc.cc:301-344`).
- **C3** A lookup depends only on what §4.2 lists: the scene's cells, each block's state, data pointer,
  overrides and type tables, what `read` gives, and the client generation (`evaluator.cc:63-83, 149-232,
  393-430`).
- **C4** A change of what `read` gives for parent or data comes with a named reference report for that object
  or a bus notification of it. Object and ForeignObject report their parent and data as references
  (`object.h:183-191`, `foreign_object.cc:175-180`). For other Transformables, a notified change is caught by the
  Stale check (`evaluator.cc:629-630`).
- **C5** No in-repo code depends on an epoch move to re-ask a block about something that changed in another
  block. OQ1 depends on whether hosts do.
- **C6** A Scene's member cells change only through its methods and the bulk paths of §5.3 (the relations
  plan's C6; scene.h's comment on `index_` names remapping, sweeps and host undo as writers behind its back).
- **C7** A data pointer changes only with `setState` or `adoptData` (`docs/embedding.md`, "Graphs and
  `evaluateScene` don't ask again"; `library.cc:296, 810`; `adopt.cc:80, 148, 201`; `io/fill.cc:100-306`).
- **C8** Only `SceneEvaluator` and `SceneBvh` use the index's pointer identity (`evaluator.cc:496, 768`;
  `scene_bvh.cc:16, 38`). Public readers go through `scene.cc:408-452`.
- **C9** Nothing outside two tests depends on `evaluatedObjects` being in scene order or listing members first.
  Known dependents: `test_scene_cache.cc:203-205`, `scene_bvh.h:53-56`'s comment, and possibly
  `test_scene_eval.cc:691-725`.
- **C10** `Bvh::refitPositions` handles a primitive that loses its bounds and gets them back
  (`bvh.h:155-170, 210-260`), and refuses only primitives the build left out (`geometry_bvh.h:84-92`).
- **C11** The public API is main-thread only (`docs/embedding.md:413`), and no sweep runs during `run`
  (`evaluator.cc:852`).
- **C12** Destroying a block that is InHistory or Doomed never changes a place (`evaluator.cc:28-32`: only Live
  blocks get places).
- **C13** `sortByParent` costs about 0.02 ms at 6400 (profile), so re-sorting after a patch keeps the delete near
  flat until S5.
- **C14** Copying a `HandleIndex` at 6400 costs about 10 µs (S0 measures it).
- **C15** `markDriven` returns true whenever `lookups_` moved, which makes the pass full (`evaluator.cc:440-455,
  758-760`). The split of §5.4 is needed, not optional.
- **C16** `syncBack` copies everything when the stores' sizes differ (`evaluator_dirty.cc:62-63`). Appending
  must change it.
- **C17** `Scene::removeMany` leaves the Scene's index invalid after a delete of any cell but the last
  (`scene.cc:209-215`), so `Scene::indexOf` can't serve the evaluator. Hence `memberCount_`.
- **C18** A delete in the bench names a bounded set of blocks: the deleted object, the scene, the reparented
  child, and under a budget the evicted object. The profile's "2 bus notifications, 0 without an owner" agrees.

## 9. Open questions

- **OQ1** Narrow the notification rule: an epoch move then means "the blocks it names changed", and only an
  unnamed report means "anything may have changed". This reverses P5c's "an epoch move must stay full".
  Recommendation: yes. Every in-repo site can name its block (C2), and the audit lets hosts find what they relied
  on. forgedcc and UberTopo should check for `read` or `Spatial` answers that depend on another block.
- **OQ2** Stable places with vacancies (recommended), or dense places with a remap (§5.5)? The remap keeps every
  reader contract but stays O(n), at an estimated 0.3-0.5 ms at 6400, and still reports `changes.all`.
- **OQ3** How a vacant place looks to readers. Recommendation: a null handle in `evaluatedObjects`, and a default
  `ObjectEval` with `member = false`. The alternative is a new `EvalStatus::Vacant`, which the JS bindings and
  tests would have to learn.
- **OQ4** `objectsInRegion`'s order: place order (recommended, stable between compactions), or scene order by
  sorting the hits by `Scene::indexOf`, which costs O(n) after a delete (C17)?
- **OQ5** Thresholds: patch at most max(64, n/8) named blocks; compact above max(64, n/4) vacancies; 4096 log
  entries. Recommendation: start there and tune with S0's benches.
- **OQ6** Appending a place builds the BVH (recommended for now; deletes never append), or a side list (S4)?
- **OQ7** The dirty-driven walk (S5): do it only if, after S3, the walk over all places is more than about 20% of
  the evaluated delete at 6400, or the growth test needs it. Recommendation: decide on S3's numbers.
- **OQ8** Patch `Scene::objects` too (§5.9)? Recommendation: defer; it's off the delete path after S3.
- **OQ9** Transform types with `evaluateMany` keep full passes. Accept for now? Recommendation: yes; batching the
  dirty objects of each level is its own plan.
- **OQ10** Keep the change log in `detail::`, or make `changesSince` public for hosts and graphs?
  Recommendation: `detail::` until a second consumer exists.
- **OQ11** `auditLookups` on by default in debug builds, like the relations audit? Recommendation: yes. Debug
  evaluation is then O(n), as it is today.
- **OQ12** `children()` and `recorded()` keep their lazy O(n) rebuilds, paid by whoever asks. Accept?
  Recommendation: yes; `children()` could later read S5's child lists.

## 10. Pressure test record

Not yet run.

## 11. What building found

Nothing built yet.
