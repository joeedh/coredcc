# Block snapshot undo: the blocks a command changed, shared between steps (2026-12-02)

- **Status:** draft v3, after two fresh-context reviews (§9). The owner renamed `touch` to `willChange`
  (2026-12-02); the review records in §9 keep the old name. The owner answered every open question (§8).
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
