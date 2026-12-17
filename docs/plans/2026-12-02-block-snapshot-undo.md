# Block snapshot undo: the blocks a command changed, shared between steps (2026-12-02)

- **Status:** draft v3, after two fresh-context reviews (§9). The owner renamed `touch` to `willChange`
  (2026-12-02); the review records in §9 keep the old name. The owner answered every open question (§8).
- **v4 (2026-12-16):** S1 is built (§10). S2 to S4 were checked against master `f291ede`; **§11 says what changes,
  and wins over §4 to §6 where they differ.** Line numbers above §10 are from `3068993`.
- **Built (2026-12-16):** S2 to S4 too. §12 says what differs from §11, and wins over it.
- **Origin:** the owner's decision on OQ-R3 of `2026-12-02-rerun-determinism.md`: a command that makes blocks
  needs undo and redo handlers. `CreatedBlocks` covers the blocks it makes. This plan covers the blocks it
  changes but didn't make.
- **Verified against:** coredcc master `3068993`. Line numbers are from that commit.

## 1. Problem

A command that changes existing blocks needs to undo those changes. Today it has three choices:
- **its own undo,** which is exact but has to be written for each command;
- **`SetProperty` sub-commands,** one old and new value per member; this doesn't suit bulk edits;
- **`SnapshotUndo`** (`command/snapshot_undo.h`), which captures a host-registered `SnapshotProvider`'s opaque
  blob before and after. No built-in provider serializes the Library's blocks, the blob is all-or-nothing, and
  a restore notifies every ChangeBus watcher.

What's missing is a generic, block-aware snapshot. The command names the blocks it is about to change, and
coredcc serializes those, and only those. Undo and redo deserialize them back into the live blocks.
Unchanged bytes are shared between undo steps, which is the useful part of Blender's memfile undo.

## 2. Decisions taken (owner, 2026-12-02)

- **The command lists the blocks it changes,** through an explicit call. There is no per-block change bus:
  that would be too big a change for this. Blender serializes the whole file each step for the same reason:
  it can't tell what changed.
- **Restore deserializes into the live block's existing data.** The record, id, handle and top-level data
  object stay. Blocks refer to each other by id (`RefCell`, `lib/block.h:96-111`).
- **Blocks the command made aren't snapshotted.** `CreatedBlocks` undoes and redoes those.
- **Memory is shared between steps,** memfile-style: identical bytes are stored once.

## 3. What exists today

- **One block's data serializes:**
  - `writePayload(lib, h)` (`lib/block_io.h:179`) gives a `BlockPayload`: a version, bytes holding ref
    *indices*, and a ref table with one row per cell (`lib/block_io.cc:88-93`). It accepts Live and InHistory
    blocks.
  - `readPayload` fills a Live block that has no data yet, and `deserialize` always makes new data
    (`lib/provider.h:57-60`). Nothing deserializes into existing data.
- **Replacing a block's data object would break live users** (§9, review 1):
  - graph payloads that alias block data (`graph/payload.h:176-269`) check only that the block is Live
    (`lib/lifetime.cc:88-93`);
  - a Scene's data owns its evaluator and the change version that hosts read (`scene/scene.h:237`,
    `bind/scene_facades.cc:205`).
- **Caches that a restore must invalidate, by type** (§9, review 2):
  - **graph:** a def's topology, index, flags, diagnostics and reach cache are cached by `structureVersion_`
    (`graph/def.cc:664-698`). The evaluator tracks its def by serial, not through followed blocks
    (`graph/incremental.cc:57-66`), and real edits bump the versions with `stamp` and `announce`
    (`graph/def.cc:493-517`). `GraphTopology` holds `GraphNode*` (`graph/incremental.cc:92-95`);
  - **scene:** the evaluator marks dirty by block id; `Scene::objects()`'s live list is keyed on the Library's
    epoch (`scene/scene.cc:93`);
  - **driver lists:** `SceneDrivers` keys on the epoch (`drive/state.h:59`).
- **`Library::data()` returns null for InHistory blocks** (`lib/library.cc:340-346`), and so do `Scene::of` and
  `DriverList::of`. Their data is still there, through the record's `clientData`.
- **The undo order:** sub-commands are undone newest first, *then* the parent's own undo
  (`command/executor/record.cc:191-213`). With a `redo` slot they are redone first, then the parent
  (`record.cc:263-275`). D5's roll-forward and roll-back keep that order.
- **The existing guidance on sub-commands** (`command/executor.h:73-75`): work that depends on a
  sub-command's result belongs in a sub-command too.
- **`Command::undo(ctx)` isn't told whether it is a best-effort undo** (RollForward::Off, for cancel and the
  executor's destructor) or one that must be all-or-nothing (`command/command.h:74`).
- **`SnapshotUndo` already does:**
  - lz4 compression;
  - History pins on the blocks a blob references;
  - a `sameLibrary` check;
  - folding;
  - a failed restore becomes the sticky error;
  - a rollback that restores again at the discard.
- **The history's memory budget** caches each record's `byteSize()` at push and returns early while under the
  budget (`command/executor/history.cc:74`, `:91-110`).

## 4. Design

### 4.1 The provider slot: `assign`

- **New, optional:** `BlockProvider::assign(const Datablock &block, BlockReader &in)` reads a payload into the
  block's existing data. Its contract:
  - **keep the top-level object.** Its address stays. What's under it (nodes, channel arrays, cells) may be
    rebuilt, and the slot's doc comment lists, per type, which inner pointers survive;
  - **leave what the payload doesn't hold,** such as a Scene's evaluator or an Object's file data;
  - **atomic:** read into temporaries, then move them in. On an error nothing has changed. Today's `readFrom`
    functions write members directly (`scene/scene_io.cc:141`), so each `assign` stages first;
  - **invalidate as a real edit does.** This is each type's duty:
    - a graph def calls `stamp(true, …)` and `announce(true)`, and drops its topology, index, flags,
      diagnostics and reach cache;
    - a Scene marks its evaluator dirty;
    - the others rely on the owner notice and the epoch (§4.3).
  - **read the data through `block.clientData()`,** not `Library::data()`, which is null for InHistory
    blocks.
- **Attachments** get the same slot, `AttachmentProvider::assign`.
- **Only a type with `assign` can be snapshotted.** S1 adds it to Object, Scene, graph and driver list, each
  with a round-trip test and an invalidation test.
- **`deserialize`'s contract** is written into `provider.h`: it makes new data and owns nothing by id before
  `setData`.

### 4.2 `BlockSnapshot`, a member of the command

- **`willChange(ctx, h)`:** serializes `h`'s data and its persistent attachments' data as the block's *before*
  image, and holds a `HistoryBlock` on `h` itself, so a purge can't collect it while the step needs it.
  Calling it again for the same block does nothing.
- **Every `willChange` comes before the record's first sub-command.** A `willChange` after one fails
  (FailedPrecondition, "call willChange for every block before running sub-commands").
  - Otherwise the before image could hold a sub-command's change, and undo would put it back after the
    sub-command had undone it (§9, review 1, scenario 2).
  - **Blocks a sub-command makes, or changes, are edited in a later sub-command,** as
    `executor.h:73-75` already advises. For example: a duplicate sub-command, then a `BlockSnapshot`
    sub-command or a `SetProperty` that edits the copy. This replaces v2's creation serial, which most creation
    paths didn't stamp (§9, review 2).
  - **Interactive commands** call `willChange` in `exec` for every block they will change, before any
    sub-command. They can't call it lazily during the drag if their exec ran a sub-command.
- **`end(ctx)`:** called last in `exec`. It serializes each listed block again as its *after* image. A block
  whose images are identical (the same version, bytes and ref table) is dropped from undo and redo, but keeps
  its before image while an interactive command is still open (§4.8).
- **The command forwards its slots to it:** `undo`, `redo`, `byteSize`, `discard`, `foldFrom`, `checkUndo`,
  `checkRedo`.
- **`exec` fails after a `willChange`:** it calls `rollback`, which restores the before images now, and again at the
  discard after the sub-commands that ran have been undone, as `SnapshotUndo::rollback` does.
- **Transient attachments** aren't in an image. Their own provider sees the owner notice after a restore.

### 4.3 Restoring

- **In place, through `assign`,** into blocks that have their data: Live, and InHistory from Live.
  - Restoring into an InHistory block is needed. A parent that lists B with `willChange`, edits it, and then runs a
    sub-command that deletes B is redone in this order: the sub-command's redo deletes B first, then the
    parent's redo restores its after image into the InHistory B.
- **Order:** undo restores the before images, newest `willChange` first. Redo restores the after images, oldest first.
- **A failure part-way:**
  - **All or nothing** for an ordinary undo, redo or rollback. Just before each `assign`, the block's current
    state is serialized. If block `k` fails, the blocks already restored in this call get *that* state back,
    not their other image. A sub-command, or an `end` during a drag, may have made the other image stale (§9,
    review 2, scenarios 2 and 3). If that fails too, the undo is Partial (D5), and the error names both.
  - **Best effort** under RollForward::Off (cancel and the executor's destructor). Each block is restored on
    its own, and the errors are gathered. `Context` gets a read-only `undoMode()` that `CommandRecord::undo`
    sets around the slot call, so the command can tell.
- **Afterwards, even after a failure:**
  - `ChangeBus::notify` for each block the call restored;
  - `Library::noteRefsChanged()` if a restored block's refs (read with `forEachDataRef` before the restore)
    differ from the image's. Comparing with the *live* refs, not with the other image, also catches a change
    made by a `NoUndo` command or the host.
- **Pins:** each image's ref table pins its targets (History pins), as `SnapshotUndo` does.
- **The attachment set.** An image records which persistent attachments the block had. If the live set
  differs at restore time, the restore fails. The preflight answers HistoryLost first (§4.6): attachments
  change only through commands with their own undo, so a difference means something outside the history
  changed them.

### 4.4 Sharing bytes between steps

- **A `SnapshotStore` holds chunks:**
  - content-addressed by a 128-bit keyed hash;
  - its key from `Runtime::secretKey()`, which S1 adds (the re-run plan's R1 would have added it, but that
    stage went away with its id streams);
  - reference-counted by holder;
  - lz4-compressed each.
- **An image** is a list of chunk keys, plus its version, ref table and attachment set.
- **Chunking:** S1 stores each image as one chunk, which already shares step N's after image with step N+1's
  before image of the same block. S3 adds content-defined chunking (a rolling hash, about 8 KB on average).
- **Who owns the store:**
  - `UndoHistory` gets a virtual `snapshotStore()`. `LinearHistory` owns one, so each history's sharing and
    budget are its own.
  - A custom history that doesn't override it gets a Runtime-level store, and its records count their chunks
    at full size. That over-counts, which is safe: eviction comes earlier.
  - A `BlockSnapshot` finds its store through `ctx.executor()->history()` at its first `willChange`.
- **Folding moves keys, and decides first.** `foldFrom` checks every condition before moving anything. A
  `false` after a partial move would leave `next`, which is then pushed alone, without its keys
  (`record.cc:325-337`). Then it moves `next`'s after-image keys, and `next`'s discard releases only the keys
  it still holds.

### 4.5 The memory budget: the store's total

- **`LinearHistory`'s memory used is two parts:** the cached `byteSize` of each record, where a
  `BlockSnapshot` counts only its own small overhead, plus its store's total, which the store keeps exactly as
  chunks come and go.
- **`enforceBudget`** drops the oldest records until the sum fits. It reads the store's total again after each
  drop. That is O(1), since the total is kept up to date.
- **What v2 got wrong:** per-record shares change whenever any holder acquires or releases a chunk.
  Re-measuring them costs O(N·C) per push, misses another history's releases, and can't work in a custom
  `UndoHistory` (§9, review 2).
- **The total includes holders outside the history:** an open group, an open interactive command. That is
  memory in use, so counting it is right.

### 4.6 Preflight (D3)

- **`checkUndo`/`checkRedo`** answer:
  - **HistoryLost** when a listed block:
    - is destroyed, or belongs to another Library (`sameLibrary`);
    - has a type that no longer has `assign`, or a registered payload version older than the image's;
    - has a persistent attachment set that differs from the image's.
  - **a refusal** when a listed block has no data now (Detached, or a Placeholder), which may pass later;
  - **ok** for a Live block, and for an InHistory block from Live.
- Restores can still fail while acting. D5's roll-forward, and the all-or-nothing restore above, are the
  backstop.

### 4.7 Debug audit (opt-in)

- **Off by default,** even in debug builds: it serializes the whole Library at every sub-command boundary. Tests
  turn it on with `Runtime::setSnapshotAudit(true)`.
- **What it checks:** a record using a `BlockSnapshot` changes, in its own windows (outside its sub-commands'),
  only blocks it listed or made.
  - Commands with their own undo aren't audited.
  - The attachment-set check skips sub-command windows too, since attach and detach run as sub-commands.
- **Blocks it can't judge:**
  - **Objects waiting for their transform type** resolve when read (`scene/object.cc:64-66`). The audit skips
    them rather than resolving them, which would make debug and release builds behave differently.
  - **The drag window of an interactive command** isn't audited, since the host may edit then. It audits
    `exec` and `commit`.

### 4.8 Folding and interactive commands

- **`foldFrom(next)`:** for each block, keep this snapshot's before image if it has one, else take `next`'s,
  and take `next`'s after image (keys move, §4.4).
- **Interactive commands** may call `end` more than once during the drag. A block back at its start is left
  out of undo and redo for now, but keeps its before image, so a later move is still undone. The final `end`
  before `commit` decides.

### 4.9 Scripts

- TS commands get `cdcc.willChange(ctx, path)`, with a `BlockSnapshot` behind the facade. The rule about
  calling it before sub-commands applies. It lands in S4 (OQ-B3, decided 2026-12-02).

## 5. Edge cases

1. **A block changed by a `NoUndo` command or by the host between steps:** an undo restores the before image,
   which loses that change. This is the same as `SnapshotUndo`, and documented. Refs are compared with the live
   block, so the epoch still moves when they differ.
2. **A block whose payload is larger than `kMaxRaw`:** `willChange` fails with OutOfRange.
3. **Record-level state** (name, slots, overrides, the attachment set) isn't in an image. Changes to it need
   their own undo. Today only commands with their own undo change it.
4. **The cost:** each `willChange` and `end` serializes the block, and an all-or-nothing restore serializes it once
   more. A command that edits a small part of a large block should have its own undo.
5. **A `BlockSnapshot` command under a parent without a `redo` slot** must be `RerunSafe`, as any command with
   a `redo` slot must (`2026-12-02-rerun-determinism.md`).

## 6. Stages

| Stage | What | Tests |
|---|---|---|
| S1 | `assign` (provider and attachment) for Object, Scene, graph and driver list, with each type's invalidation; `BlockSnapshot` (`willChange`, `end`, `undo`, `redo`, `rollback`, `discard`, `byteSize`); `Context::undoMode()`; `SnapshotStore` owned by `LinearHistory`, whole-image chunks | Round trips through `assign` keep the top-level address, a Scene's evaluator and change version, and an Object's file data; a graph restore is seen by the evaluator (the value and the topology), with no stale `GraphNode*`; `willChange`, change, undo and redo restore bytes and refs; an unchanged block is dropped; an image shared with the next step's is stored once; a restore that fails part-way puts back the state from before the call, including after a sub-command changed a listed block; a best-effort cancel restores what it can; `willChange` after a sub-command is refused; a restore into an InHistory block; a listed block survives a purge; notices on failure; `noteRefsChanged` after a `NoUndo` change of refs |
| S2 | Preflight slots; folding that decides before moving keys; interactive use; the opt-in audit | HistoryLost for a destroyed block, another Library, a newer payload version, or another attachment set; refusal for a Detached block; a fold keeps the first before image, and a refused fold leaves `next` whole; `end` mid-drag, a return to start, and a later move are undone; the audit flags a change to an unlisted block, not a sub-command's, and skips a pending Object |
| S3 | Content-defined chunking; the budget on the store's total | A large block with one changed range stores only the changed chunks; eviction brings the total under the budget; a custom history's records count chunks at full size |
| S4 | The TS facade, `cdcc.willChange` | A script command calls `willChange` for a block, edits it with `cdcc.set`, and undoes |

## 7. Claims this design depends on

1. A block's data and persistent attachments, serialized, are all of the state that a `BlockSnapshot` command
   changes. Record-level state changes only through commands with their own undo.
2. `assign` can be written for each built-in serializable type in place, atomically, leaving unserialized
   state alone, and invalidating as a real edit does.
3. Pointers to the top-level data object survive a restore, and every cache below it is invalidated by the
   type's `assign` or by the owner notice and the epoch.
4. Identical version, bytes, ref table and attachment set mean identical state.
5. Sub-commands are undone before the parent's own undo and redone before its own redo in every path. So a
   before image taken before any sub-command, and an after image taken after all of them, restore correctly.
6. Serializing a block's current state just before its `assign` is a faithful way to put it back if a later
   block's restore fails.

## 8. Decisions (owner, 2026-12-02)

All of the plan's questions are answered.
- **OQ-B1:** `end` drops blocks whose before and after images are equal.
- **OQ-B2:** the budget counts the store's total (§4.5), not re-measured per-record shares.
- **OQ-B3:** `willChange` is exposed to TS in S4.
- **OQ-B4 (tentative):** `SnapshotUndo`, the host-provider blob, is later built on `SnapshotStore` too, unless
  doing so turns up unexpected costs. It isn't one of this plan's stages.
- **OQ-B5:** no creation serial. Blocks a sub-command makes are edited in a later sub-command (§4.2).

## 9. Pressure test record

### Review 1 (2026-12-02, of v1; fresh-context agent; read the code, no experiments)

The author checked the main findings against the code before applying them. All findings were accepted.

**The root cause of the blocking findings:** v1 restored by deserializing *new* data and swapping it in, where
the owner had asked for deserializing into the live block. v2 restores in place through `assign`.

**Claims that held:** History pins keep referenced blocks; per-owner notices keep the scene evaluator, graph
evaluator and `SceneDrivers` correct; `tryFold` refuses records with sub-commands; identical bytes mean
identical state if the version and ref table are compared too.

**Claims that broke, and the answers in v2:**
- Data and attachments aren't all the state: slots, overrides and Transient attachments. → §4.2, §5.3.
- New data isn't a faithful restore: an Object's other file data, a Scene's evaluator. → `assign`.
- Raw pointers into data exist: aliasing graph payloads, cached `Scene*`. → `assign`.
- A swap isn't atomic, and `destroy` takes no data pointer. → `assign` is atomic by contract.
- Even shares drifted, and eviction never re-measured. → v2 re-measured; v3 budgets the store's total.
- Preflight checked the parent before its sub-commands' undo, and missed the payload version. → InHistory
  accepted; version checked.
- Copying keys in a fold freed chunks still in use. → Keys move.
- The audit raised false alarms, and missed drags. → §4.7.
- `Runtime::secretKey()` didn't exist; the second rollback at the discard was missing. → §4.4, §4.2.

**Scenarios:** use-after-free through an aliasing payload (blocking); touch after a sub-command (blocking,
silent); touch then a sub-command delete, refused forever (blocking); a block made by a sub-command, then
touched; an Object's file data lost; a host's change version reset; budget drift; a chunk freed after a fold;
an audit false alarm; a drag's later move lost. Each is answered in v2 or v3.

### Review 2 (2026-12-02, of v2; fresh-context agent; read the code, no experiments)

The author checked the main findings against the code before applying them: `Library::data()` is null for
InHistory blocks (`lib/library.cc:340-346`), a graph def caches by `structureVersion_` and its evaluator
tracks it by serial (`graph/def.cc:493-517`, `graph/incremental.cc:57-66`), and `executor.h:73-75` advises
editing a sub-command's result in a sub-command. All findings were accepted.

**Claims that held:**
- The undo and redo order of parent and sub-commands, in every path: undo, redo, roll-forward, the roll-back of
  a failed redo, and groups.
- Restoring into InHistory blocks: `writePayload` accepts them, GC treats them as roots, and `measure()` runs
  after every undo and redo.
- `CreatedBlocks` keeps the data object across undo and redo.
- Ref tables have one row per cell, so membership and order changes always show in them.
- An Object's file data holds one type, so `assign` can leave it alone.
- `assign` is feasible for Object, Scene and driver list as "stage, then move".

**Claims that broke, and the answers in v3:**
- **The owner notice isn't enough for graphs (blocking):** nobody follows the def, and its topology holds
  `GraphNode*`. → Each type's `assign` invalidates as a real edit does; graphs stamp and announce (§4.1).
- **"Atomic by putting the other image back" is wrong** after a sub-command changed a touched block, in a
  rollback during exec, and on an interactive cancel; and cancel wants best effort. → Serialize the current
  state before each `assign`; `Context::undoMode()` (§4.3).
- **The creation serial missed most creation paths:** `createWithId`, the filler's refill, `adopt`. → Dropped;
  edit a sub-command's result in a sub-command (§4.2, OQ-B5).
- **The budget:** the early return skipped the re-measure, per-push re-measuring is O(N·C), a shared store
  misses other histories, a custom history can't follow, and the S3 test was false. → Budget the store's total,
  with a store per history (§4.4, §4.5).
- **InHistory data** is null through `Library::data()`. → `assign` reads `clientData()`.
- **`noteRefsChanged`** must compare with the live refs, not the other image. → §4.3.
- **"In place" keeps only the top-level object.** → The contract says so and lists inner pointers per type.

**Scenarios, and the answers in v3:**
1. A graph restore that isn't seen, or a use-after-free through cached topology (blocking). → §4.1.
2. A roll-forward that becomes Partial because a scene got its after image back. → §4.3.
3. A cancel that leaves the drag applied with no record. → Best effort under RollForward::Off.
4. Duplicate, then edit, refused. → Edit the copy in a later sub-command.
5. An interactive command that ran a sub-command can't touch lazily. → Stated as a rule (§4.2).
6. A touched block purged. → `touch` holds a `HistoryBlock` on the block.

**Gaps, and the answers in v3:**
- `foldFrom` moving keys before deciding. → Decide first.
- The attachment set on restore. → HistoryLost.
- The audit's costs and false alarms. → Opt-in, skips pending objects and the drag window.
- §4.8's contradictory wording. → Rewritten.

## 10. S1 as built (2026-12-03)

What S1 did that the plan didn't say, or said otherwise:
- **`executor.h` was split** to stay under 35 KB: `command/record.h` (`CommandRecord`) and `command/history.h`
  (`UndoHistory`, `LinearHistory`). `executor.h` includes both.
- **`UndoHistory::snapshotStore(Runtime &)`** returns a `std::shared_ptr<SnapshotStore>`. Each `BlockSnapshot` keeps
  the pointer, so a snapshot that outlives its history still has its chunks. The fallback store is a Runtime
  extension, `detail::SharedSnapshotStore`.
- **The hash is SipHash-2-4-128** (`base/sip_hash.h`), keyed with `Runtime::secretKey()`. The key comes from the OS's
  randomness, never from the GuidSource, so a test's deterministic ids don't make it guessable.
- **Partial from a slot:** a command's `undo` can't return an outcome, so `Context::setLeftPartial(true)` tells
  `CommandRecord::undo` and `redo` that the slot failed and couldn't put its state back. The record is then Partial
  instead of rolled forward or back. `BlockSnapshot` sets it when putting back fails too.
- **`BlockReader::finished()`** is what an `assign` checks before it moves what it read in. `assignPayload` reports
  Internal for an `assign` that returned ok without reading to the end.
- **Each type's `assign` reads into a fresh temporary** with its existing `readFrom` (`readGraphDef` for a graph), and
  then moves the payload's members in. A graph's nodes and links are swapped in from the temporary def, their `def_`
  repointed, and the old ones freed with it.
- **Scene and driver list caches keyed on the epoch** are reset by `assign`: a restore can reorder the members
  without changing the set of references, so the epoch wouldn't move. A restore also moves the epoch whenever the
  block's references, *in order*, differ from before.
- **An unchanged block keeps its before image** after `end`, for S2's later `end` calls. Its after image is
  released.
- **`byteSize` counts chunks at full size** for now; S3 moves the budget to the store's total (§4.5).
- **Opaque attachments** aren't in an image or in the attachment set: they change only through commands with their
  own undo.
- **Tests:** `tests/command/test_command_block_snapshot.cc` and `tests/drive/test_drive_assign.cc`. Each of 15
  mutations of the new code (a dropped invalidation, put-back, notice, pin, check) made one of them fail.

## 11. S2 to S4 checked against master `f291ede` (2026-12-16)

### 11.1 Claims of §4 that no longer hold, or never did
- **§4.6, "HistoryLost when the attachment set differs": wrong inside a record with more than one command.**
  - All the checks of a record run before any of its commands is undone (`CommandRecord::checkUndoPass`).
  - Take a group: edit A with a `BlockSnapshot`, then detach an attachment from A. At the preflight A lacks the
    attachment, so the check would answer HistoryLost, and the history would drop the group and everything older.
    The undo would in fact have worked, since the detach is undone first.
  - The same holds for "destroyed": a redo can make a block again under its id.
  - `command.h` already states the rule: a check must not read state that an earlier step changes.
- **§4.8, "a block back at its start is left out of undo for now": a cancel then loses the drag.** `end` marks the
  block unchanged, a later move isn't followed by an `end`, and the cancel's undo skips it (`restore`, the
  `unchanged` test).
- **§4.5 fits the current `enforceBudget` badly.** It now counts the records to drop from their cached sizes before
  dropping any, to shift the list once (`1d186c5`). What a record frees in the store isn't known before it is
  dropped.
- **§4.9 and S4's test: `cdcc.set` doesn't need `willChange`.** From a script's `exec` it runs a sub-command with
  its own undo. What has no undo is `cdcc.write`, the raw write.
- **S4 has no design for the slots.** A script command is a handle in JS with a table of slots per registration. Nothing
  says who holds the `BlockSnapshot`, who calls `end`, or what happens to a command without a `redo` method, whose
  redo runs `exec` again.

### 11.2 S2: preflight
- **`UndoPreflight::stepsBefore()`:** how many commands of the pass act before the one asked now. `checkUndoPass` and
  `checkRedoPass` count each command once its own check is done, whether or not it has a check slot.
- **`BlockSnapshot::checkUndo(ctx)` and `checkRedo(ctx)`** look at each block that undo or redo would restore:

| What | Answer |
|---|---|
| The Library is gone | HistoryLost |
| The Context is of another Library | refusal (that can pass) |
| `checkRedo` before `end` | refusal |
| The snapshot lists nothing | ok |
| The block's data isn't there (Detached or a Placeholder, also InHistory from those), with no step before this one | refusal |
| The block's type or an attachment's type has no `assign`, or a version older than the image's | HistoryLost |
| The block is gone, with no step before this one | HistoryLost |
| Either of those two after other steps | ok: the restore itself finds out, all or nothing |
| The attachment set differs | ok, the same. This replaces §4.6's HistoryLost: another history on the Library, or the host, may put the attachment back |

- A command that forwards `checkUndo` gets the history's second chance: a failed undo is rolled forward and may be tried
  once more before it becomes a barrier (`LinearHistory::afterFailedUndo`).

### 11.3 S2: folding
- **`bool foldFrom(BlockSnapshot &next)`** refuses, with neither changed, unless all of these hold:
  - both have had `end`, and neither has had `rollback`;
  - they have the same Library and the same store;
  - a block in both has the same attachment set in this one's before image and in `next`'s after image.
- **Then, per block of `next`:**
  - its after image is `next`'s after image, or `next`'s before image if `next` found it unchanged;
  - a block that this one lists too keeps this one's before image, and `unchanged` is worked out again;
  - a block that only `next` lists moves over whole, or is dropped if `next` found it unchanged.
- **Keys move,** so no chunk is freed and stored again.

### 11.4 S2: interactive commands
- **`end` sets `live_`** when it runs in the exec of a top-level Interactive command. A redo, an Exact undo and a fold
  clear it. While it is set, a BestEffort undo (the cancel) and `rollback` restore every listed block, those found
  unchanged included.
- Only interactive commands get it. Restoring an unchanged block elsewhere could overwrite a change that a failed
  parent command has already taken back.
- **`end` is called again in `finishInteractive`.** `willChange` may be called during the drag if `exec` ran no
  sub-command. It checks the open record for that (`CommandExecutor::openRecord`), since no exec runs then.
- **`end` marks a block unchanged only when the record has no sub-commands,** interactive or not. With them, equal
  images don't mean there is nothing to undo: after `write(x, 2)` and then `set(x, 1)` from 1, the sub-command's undo
  puts 2 back. **S1 has this bug.**

### 11.4b Sticky errors (S1 has these too)
- `writePayload` and `assignPayload` refuse while a sticky error is pending. So `rollback` and `discard` set a pending
  one aside for their restore and put it back after, with their own error added.

### 11.5 S2: the audit
- **`SnapshotAudit`, a Runtime extension in `command/`,** holds the setting, so `base/` learns nothing of snapshots:
  `rt.ext<SnapshotAudit>().setEnabled(true)`. The state of a running audit is the executor's.
- **What it does:** at the start of every exec it hashes each block's payloads (data and persistent attachments) and
  ref tables. It compares and starts again around each sub-command, and compares at the end of an exec that returned ok.
  It does the same around `finishInteractive`.
- **What it reports,** for a command that called `willChange` or that declares `snapshotUndo` (11.8):
  - blocks that changed and weren't listed, those a sub-command made included. Blocks the exec made itself are fine (the
    record's latch knows them);
  - blocks that had changed already when `willChange` listed them.
- **The rule it holds commands to:** a command with a `BlockSnapshot` lists every existing block it changes itself. Its
  own undo code is for state outside blocks.
- **What it misses:** blocks the command deletes directly, and record-level changes (a name, the attachment set).
- **How it reports:** `Runtime::warn`, naming the command and the blocks, and a count (`findings()`) for tests. The run
  isn't failed: rolling it back can't undo the change either.
- **Skipped:** blocks that a registered predicate names. `scene/` registers one for objects that wait for their
  transform type: reading one resolves it, which changes its payload. Also blocks that don't serialize. A block skipped
  at the start of an exec isn't judged in that exec.

### 11.6 S3: chunks
- **`SnapshotStore::putChunks(raw, keys)`** splits at content-defined boundaries with a gear hash: at least 2 KB, about
  8 KB on average, at most 32 KB. `readChunks(keys, out)` joins them. A payload below 2 KB is one chunk, as now.
- `putChunks` that fails part-way releases what it stored.
- A `Part` holds a list of keys. Equal bytes split the same way, so `same` compares the lists.
- The size limit of a payload (§5.2) stays.

### 11.7 S3: the budget
- **`BlockSnapshot::byteSize`** leaves the chunks out when its store came from `UndoHistory::snapshotStore`, and counts
  them at full size when it is the Runtime's. So a custom history that gives a store must add that store's
  `total()` itself; its doc comment says so.
- **`LinearHistory::memoryUsed()`** is the records' cached sizes plus the store's total, and `enforceBudget` compares that.
- **`enforceBudget` drops one record at a time,** reads the total again, and shifts the list once at the end. Until
  then the dropped places are null and `floor_` is past them, so `state()`, `canUndo()` and `head()` still answer from a
  `discard` slot. `serial_` moves with each drop. With one record or none it returns at once: the store can be over the
  budget while the history is empty (an open group).
- **`rerunHead` holds the budget** (`UndoHistory::holdBudget`) until it has discarded the old run. Both runs' chunks are in
  the store until then, which could evict steps that fit.
- Snapshot chunks of an open group or an open interactive command count against the budget from the start;
  `beginGroup`'s doc comment says a group doesn't, so it gets the exception.

### 11.8 S4: scripts
- **The command declares it:** `defineCommand(ctx, {id, snapshotUndo: true, ...}, Cls)`. `undo` and `redo` are then
  optional methods, and `cdcc.willChange(ctx, path)` works in `exec`. Elsewhere, and in a command that didn't declare
  it, `willChange` throws.
  - Why not for every script command: one without `redo` is redone by running `exec` again, which a snapshot doesn't fit
    (its second restore comes at a discard that a re-run never gets to). Adding the slots to every command would change
    how its failures are handled (`checkUndo` decides between a retry and a barrier).
- **In C++:** `CommandDef::snapshotUndo()`. `registerForeignCommand` wraps each instance in a native command that has the
  foreign one and a `BlockSnapshot`:
  - **exec:** the script's, then `end`. If the script's fails, or leaves a sticky error, `rollback`;
  - **undo and redo:** the images are restored first, then the script's method runs, if it has one. If that fails, the
    images are put back, as when a block's restore fails. A cancel (BestEffort) runs the method even if a block failed.
    With nothing listed, only the method runs;
  - **checkUndo and checkRedo:** the snapshot's, then the script's;
  - **finishInteractive:** the script's, then `end`;
  - **byteSize and discard:** both;
  - **writeInteractive** only if the class has it: without the slot, a write goes to the path directly. Slots are per
    implementation type, so there are two wrapper types, registered once each.
- **`BlockSnapshot::undo` and `redo` take an optional `then`,** which runs inside the all-or-nothing scope, for the
  point above. It returns a Status with any sticky error already taken. The restored blocks' references and notices are
  reported before it runs, and again after a put-back.
- **`path`** names a block or anything inside one; the block that owns it is listed. A path whose owner isn't a block
  throws.
- `cdcc.write` inside the same `exec` then edits the block, and `cdcc.set` still runs as a sub-command, so every
  `willChange` comes before the first `cdcc.set`.

### 11.9 Tests this adds to §6
- **S2:** the group of 11.1 (edit, then detach) undoes and redoes; HistoryLost for a destroyed block with the command
  alone; a cancel after an unchanged `end` and a later move; a fold where `next` found a block unchanged; a fold refused for
  each condition of 11.3, with `next` whole; the audit's window around a sub-command and `finishInteractive`.
- **S3:** an insertion in the middle of a large block stores few new chunks; a `discard` slot that reads `state()` during
  an eviction.
- **S4:** undo and redo of `cdcc.write` without `undo` or `redo` methods; a throw in `exec` after a write; a throw in the
  script's `undo`; an interactive one, committed and cancelled; `willChange` refused outside `exec`, after a `cdcc.set`, in
  an undeclared command, and for a path that isn't in a block.

- **From the pressure test:** a raw write, then a `set` back to the first value, undone; a `willChange` during a drag
  after a sub-command; a rollback with a sticky error pending; a budget set on an empty history with an open group; a
  `rerunHead` at the budget; a redo of a group whose first step fills a missing block; a command that lists nothing.

### 11.10 Pressure test of v4 (2026-12-16; fresh-context agent; read the code, no experiments)
The author checked the findings against the code. All were accepted, and §11.2 to 11.9 include the answers.

**Claims that broke, and the answers:**
1. **A block whose images are equal needs no restore (blocking, silent; also in S1).** False with sub-commands. → 11.4.
2. **The images can be put back after a script's `undo` throws.** The sticky error made every restore refuse. → `then`
   takes it first; 11.4b.
3. **`willChange` after a sub-command is always refused.** Not during a drag. → `openRecord`, 11.4.
4. **`used_ > budget_` means the history has a record.** Not with the store's total. → 11.7.
5. **The budget sees one run at a time.** `rerunHead` has two. → `holdBudget`, 11.7.
6. **Only the host makes a block a Placeholder.** Undoing an append that filled a missing block does too. → 11.2.
7. **A snapshot always lists something.** It may not: its checks would have answered HistoryLost. → 11.2, 11.8.
8. **The audit's "wasn't there at the start" rule.** Wrong for a block it skipped. → 11.5.
9. **A listed block is covered.** Not if it was changed before `willChange`. → 11.5.

**Also decided from its list of gaps:** the attachment set is no longer a preflight answer; `then` under BestEffort; when
references are reported; the two wrapper types; `putChunks` cleaning up.

**Claims that held:** all checks run before any undo; `stepsBefore` fixes the group of 11.1 in both directions; `live_`
fixes the cancel, also when `finishInteractive` or the output check fails; keys aren't freed early or twice in a fold;
`state()`, `canUndo()` and `head()` with null places below `floor_`; the wrapper keeps the count of live script instances
right.

## 12. S2 to S4 as built (2026-12-16)

Built as §11 says, with the differences below. Commits `34e9cfe` (S2), `111870a` (S3), `97bc0b4` (S4) and `daf8c16` (the review's fixes).

### 12.1 What differs from §11
- **`Command::putBack(ctx, applied)`, a new optional slot.** §11 said a failed undo leaves the blocks as they were. That
  was false for a command with sub-commands that writes to the same blocks itself:
  - the record redoes the sub-commands after the failure, and each puts back what it saw, so the command's own writes
    were lost. A failed redo had the same fault the other way round;
  - it also happened when a sub-command's undo failed, where the command's own undo is never called. So the record has
    to ask: it calls `putBack` once the sub-commands are back. `BlockSnapshot::putBack` restores the after images, or
    the before images after a failed redo;
  - changes made to a listed block outside the history since the step are lost in that case.
- **`end` checks `assign` again** for each listed block: a sub-command may have attached data that a redo couldn't
  restore. It answers Unsupported.
- **`rollback` reports no failure while sub-commands are pending.** It may fail for what they did, and the discard
  restores again once they are undone. That second failure is reported.
- **Chunks average about 10 KB,** not 8: the 2 KB minimum comes before the boundary search.
- **A pointer path outside blocks** (`willChange(ctx, 'scene')`) throws, with a hint to name a member of the target.
- **A script class without `undo`** is accepted only with `snapshotUndo`. TS checks it by type; at run time, the undo of
  another command without one fails, as before.

### 12.2 Found on the way
- **In S1:** the equal-images skip (§11.4) and the sticky errors (§11.4b), both fixed in S2.
- **Older than S1:** `LinearHistory::state()` from a `discard` slot read a freed record when an undo found the history
  lost. Eviction and this path now share `dropAt` and `shiftOut`.

### 12.3 How it was checked
- **Tests:** `tests/command/test_command_block_snapshot_steps.cc`, `test_command_snapshot_store.cc`,
  `test_command_snapshot_audit.cc`, `tests/scene/test_scene_snapshot_audit.cc`,
  `tests/bind/test_bind_snapshot_command.cc` and `tests/wasm/snapshot.test.ts` (WASM and N-API).
- **53 planted faults;** the tests catch 52. The last: an exact undo that doesn't clear `live_`. It would show only in a
  best-effort undo of the same step after that, and no test has one.
- **Review** (fresh-context agent, read the code, no experiments): seven findings and the older bug, all confirmed and
  fixed. Findings 1 and 2 were wrong results (the `putBack` above); the rest were a silent undo for a class without
  one, a redo that could never work, two false reports, and docs.

### 12.4 Left
- Scripts can't fold commands (`foldKey`, `foldFrom`), as before. Planned in
  [script commands that fold](2026-12-17-script-command-folding.md).
- The audit misses blocks that a command deletes directly and record-level changes (§11.5).
- No built-in command uses `BlockSnapshot` yet.
