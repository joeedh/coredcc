# Block snapshot undo: the blocks a command changed, shared between steps (2026-12-02)

- **Status:** draft v2, after one fresh-context review (§9). Open questions in §8.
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
- **Restore deserializes into the live block's existing data.** The record, id, handle *and the data object*
  stay, so pointers into the data survive. Blocks refer to each other by id (`RefCell`, `lib/block.h:96-111`).
- **Blocks the command made aren't snapshotted.** `CreatedBlocks` undoes and redoes those.
- **Memory is shared between steps,** memfile-style: identical bytes are stored once.

## 3. What exists today

- **One block's data serializes:**
  - `writePayload(lib, h)` (`lib/block_io.h:179`) gives a `BlockPayload`: a version, bytes holding ref
    *indices*, and a ref table (`lib/block.h:113-121`).
  - `readPayload` (`lib/block_io.h:196`) fills a Live block that has no data yet. `deserialize` always makes
    new data (`lib/provider.h:57-60`).
  - Nothing deserializes into existing data.
- **Replacing a block's data would break live users** (§9, review 1). These are why restore must work in place:
  - **Graph payloads can be aliases.** `makeAlias` (`graph/payload.h:176-269`) gives views into block data,
    kept alive by Host pins, and `LibraryPin::dataAlive()` checks only that the block is Live
    (`lib/lifetime.cc:88-93`). So a swap would leave them reading freed memory.
  - **A Scene's data owns its evaluator** (`scene/scene.h:237`): its results, its BVH, and the change version
    that hosts read as `changeVersion` (`bind/scene_facades.cc:205`).
  - **An Object keeps file data for types other than its current one** (`scene/object_io.cc:43`), and writes
    only the current type's. A round trip through a payload would drop the rest.
- **Types with serializers:** objects and scenes (`scene/object.cc`, `scene/scene.cc`), graphs
  (`graph/provider.cc`), driver lists (`drive/driver_list.cc`), and the test app's types. Attachments have
  their own `serialize` (`lib/attachment.h:60`).
- **`Library::noteRefsChanged()`** (`lib/library.h:187`) bumps the epoch, which makes every graph instance do a
  full pass. ChangeBus has a per-owner `notify`.
- **`SnapshotUndo` already does:**
  - lz4 compression (`lib/io/pack.h`);
  - History pins on the blocks a blob references;
  - a `sameLibrary` check;
  - folding;
  - a failed restore becomes the sticky error;
  - a rollback that restores again at the discard.
- **The undo order:** sub-commands are undone, newest first, *before* the parent's own undo
  (`record.cc`, `CommandRecord::undo`). The preflight checks them in that order without changing anything
  (`executor.h:123-128`).
- **The history's memory budget** caches each record's `byteSize()` at push (`history.cc:74`). Eviction
  subtracts a dropped record's cached size (`history.cc:96-110`).

## 4. Design

### 4.1 The provider slot: `assign`

- **New, optional:** `BlockProvider::assign(const Datablock &block, BlockReader &in)`. It reads a payload into
  the block's *existing* data. It has three requirements:
  - **in place:** the data object and its address stay;
  - **leave what the payload doesn't hold:** state owned by the data but not serialized stays as it is. For a
    Scene that's its evaluator, which `assign` marks dirty. For an Object it's the file data of its other
    transform types;
  - **atomic:** on an error, nothing has changed. A provider reads into temporaries, then commits.
- **Attachments** get the same slot, `AttachmentProvider::assign`.
- **Only a type with `assign` can be snapshotted.** `touch` on another type fails: Unimplemented, "'<type>'
  can't be snapshotted: give it an assign slot, or give the command its own undo". S1 adds `assign` to Object,
  Scene, graph and driver list, each with a round-trip test.
- **`deserialize`'s contract** is written into `provider.h`: it makes new data and owns nothing by id before
  `setData`. Load needs this; `assign` exists so that undo doesn't use `deserialize`.

### 4.2 `BlockSnapshot`, a member of the command

- **`touch(ctx, h)`:** called in `exec` before the command first changes block `h`. It serializes `h`'s data and
  its persistent attachments' data as the block's *before* image. Touching the same block again does nothing.
  - **Touch before the first sub-command.** A `touch` after the record has run a sub-command fails
    (FailedPrecondition), unless the block was made during this record's exec. Otherwise the before image could
    hold a sub-command's change, which undo would then put back after the sub-command had undone it (§9,
    review 1, scenario 2).
  - **"Made during this record's exec"** is known from a creation serial the Library stamps on each record at
    `create` and `reviveAs` (8 bytes per block). The executor notes the serial at the record's exec start.
    Blocks made during the exec, by the command or its sub-commands, are skipped by `touch`, since their
    makers' undo removes them. (OQ-B5.)
  - **Transient attachments** aren't persistent and aren't in the image. Their own provider is told about a
    restore through the owner notice.
- **`end(ctx)`:** called last in `exec`. It serializes each touched block again as its *after* image. A block
  whose images are identical is dropped. Images compare their version, bytes *and* ref table, since the bytes
  hold ref indices.
- **The command forwards its slots to it:** `undo`, `redo`, `byteSize`, `discard`, `foldFrom`, `checkUndo`,
  `checkRedo`.
- **`exec` fails after a `touch`:** it calls `rollback`, which restores the before images now, and again at the
  discard after the sub-commands that ran have been undone, as `SnapshotUndo::rollback` does.

### 4.3 Restoring

- **In place, through `assign`,** into blocks that have their data: Live, and InHistory from Live.
- **Restoring into an InHistory block is needed.** Take a parent that touches B, edits it, then runs a
  sub-command that deletes B.
  - On undo, the sub-command is undone first, so B is Live again when the parent restores it.
  - On redo, the sub-command's redo deletes B first, so the parent's redo restores its after image into an
    InHistory B (§9, review 1, scenario 3).
- **Order:** undo restores the before images, newest touch first. Redo restores the after images, oldest first.
- **Atomic across blocks** (D5 requires that a failing undo or redo leave state as it was):
  - each `assign` is atomic;
  - if block `k` fails, the blocks already restored in this call get their other image back;
  - if that fails too, the command's undo is Partial (D5), and the error names both failures.
- **Afterwards, even after a failure:**
  - `ChangeBus::notify` for each block the call touched;
  - `Library::noteRefsChanged()` only if a restored image's ref table differs from what the block held, so an
    ordinary restore doesn't make every graph do a full pass.
- **Pins:** each image's ref table pins its targets (History pins), as `SnapshotUndo` does.

### 4.4 Sharing bytes between steps

- **A Runtime extension, `SnapshotStore`, holds chunks:**
  - content-addressed by a 128-bit keyed hash;
  - its secret key from `Runtime::secretKey()`, which `2026-12-02-rerun-determinism.md`'s R1 adds; S1 depends
    on R1, or adds the key itself;
  - reference-counted by *holder*, so an image set that holds one chunk twice counts once;
  - lz4-compressed each.
- **An image** is a list of chunk keys, plus its version and ref table.
- **Chunking:** S1 stores each image as one chunk. That already shares step N's after image with step N+1's
  before image of the same block. S3 adds content-defined chunking (a rolling hash, about 8 KB on average), so
  a large block with one changed array stores only that part again.
- **The store outlives every history that uses it:** it is a Runtime extension, and several histories (several
  documents) may share it. A chunk is freed when its last holder releases it.
- **Folding moves keys.** `foldFrom` moves `next`'s after-image keys into this snapshot, and `next`'s discard
  releases only the keys it still holds (§9, review 1, scenario 8).

### 4.5 The memory budget with shared chunks

- **A record's `byteSize`** counts each chunk it holds once, divided by the chunk's number of holders.
- **Shares change when any record acquires or releases a chunk,** so the store keeps a generation that moves on
  both. `LinearHistory::enforceBudget` re-measures every record whose cached size is from an older generation,
  inside its loop, before deciding to drop one. v1 re-measured only on release, and only the new record, so
  `used_` under-counted (§9, review 1, scenario 7).
- **A cheaper alternative** is to budget the store's total instead of per-record sizes, and evict oldest-first
  until it fits. (OQ-B2.)

### 4.6 Preflight (D3)

- **`checkUndo`/`checkRedo`** answer:
  - **HistoryLost** when a touched block is destroyed, belongs to another Library (`sameLibrary`), or has a type
    that no longer has `assign`, or a registered payload version older than the image's;
  - **a refusal** when a touched block has no data now (Detached, or a Placeholder), which may pass later;
  - **ok** for a Live block, and for an InHistory block from Live (§4.3).
- Restores can still fail while acting. D5's roll-forward is the backstop.

### 4.7 Debug audit

- **Debug builds check** that a record using a `BlockSnapshot` changed only blocks it touched or made.
  - They hash the payloads of the serializable blocks before the record's exec, and at each of its
    sub-commands' boundaries.
  - A change inside a sub-command's window belongs to that sub-command, and isn't charged to the parent.
  - Commands that have their own undo, and no `BlockSnapshot`, aren't audited.
- **Reads that rewrite a payload:** an Object that was waiting for its transform type resolves when it is read
  (`scene/object.cc:64-66`). The audit runs that resolve on every block before its first hash, so a read
  doesn't look like a change.
- **The attachment set** of a touched block must not change under a `BlockSnapshot`. The audit checks it.
- **Interactive commands:** the audit covers `exec` and `commit`, and the window between them.

### 4.8 Folding and interactive commands

- **`foldFrom(next)`:** for each block, keep this snapshot's before image if it has one, else take `next`'s,
  and take `next`'s after image. Keys move (§4.4).
- **Interactive commands** call `touch` when they first change a block during the drag. They may call `end`
  more than once. A block that `end` dropped because it was back at its start isn't forgotten: `touch` again
  after a drop takes a new before image. The touched set keeps the block, with its before image, until the
  final `end` before `commit` (§9, review 1, scenario 10).

### 4.9 Scripts

- TS commands get `cdcc.touchBlock(ctx, path)`, with a `BlockSnapshot` behind the facade. (OQ-B3.)

## 5. Edge cases

1. **A block changed by a `NoUndo` command or by the host between steps:** an undo restores the before image,
   which loses that change. This is the same as `SnapshotUndo`, and documented.
2. **A block whose payload is larger than `kMaxRaw`:** `touch` fails with OutOfRange, as `SnapshotUndo` does.
3. **Record-level state** (name, slots, overrides, the attachment set) isn't in an image. Changes to it need
   their own undo. Today only commands with their own undo change it.
4. **The cost:** each `touch` and each `end` serializes the block. For large blocks that is the price of
   generic undo; a command that edits a small part of a large block should have its own undo.

## 6. Stages

| Stage | What | Tests |
|---|---|---|
| S1 | `assign` (provider and attachment) for Object, Scene, graph and driver list; the creation serial; `BlockSnapshot` (`touch`, `end`, `undo`, `redo`, `rollback`, `discard`, `byteSize`) with whole-image chunks in `SnapshotStore` | Round trips through `assign` keep the data address, a Scene's evaluator and change version, an Object's other types' file data; touch, change, undo and redo restore bytes and references; a block left unchanged is dropped; an image shared with the next step's is stored once; a restore that fails part-way puts the others back; `touch` after a sub-command is refused, but not for a block a sub-command made; a restore into an InHistory block; an aliasing graph payload stays valid across an undo; notices on failure |
| S2 | Preflight slots; folding with moved keys; interactive use; the debug audit | HistoryLost for a destroyed block, another Library, or a newer payload version; refusal for a Detached block; a fold keeps the first before image and frees nothing it still uses; a drop and a re-touch during a drag; the audit flags an untouched change, not a sub-command's, and not an Object's resolve on read |
| S3 | Content-defined chunking; the budget with shared chunks | A large block with one changed range stores only the changed chunks; the history's total equals the store's size after pushes, folds and evictions |
| S4 | The TS facade (per OQ-B3) | A script command touches a block, edits it with `cdcc.set`, and undoes |

## 7. Claims this design depends on

1. A block's data and persistent attachments, serialized, are all of the state that a `BlockSnapshot` command
   changes. Record-level state changes only through commands with their own undo.
2. `assign` can be written for each built-in serializable type in place and atomically, leaving unserialized
   state alone.
3. With restore in place, nothing that points into a block's data is left dangling. Aliasing payloads,
   evaluators and caches see changed contents and the owner notice, not freed memory.
4. The owner notice, plus `noteRefsChanged` when refs changed, is enough for every cache.
5. Identical version, bytes and ref table mean identical state.
6. Sub-commands are undone before the parent's own undo and redone before its own redo, so a before image taken
   before any sub-command, and an after image taken after all of them, restore correctly.

## 8. Open questions

- **OQ-B1:** should `end` drop blocks whose images are equal? (Proposed: yes; undo and redo then skip restores
  that would change nothing.)
- **OQ-B2:** budget per record with re-measured shares (proposed), or budget the store's total and evict
  oldest-first until it fits?
- **OQ-B3:** expose `touchBlock` to TS in S4, or wait for a script that needs it?
- **OQ-B4:** can `SnapshotUndo` (the host-provider blob) later be built on `SnapshotStore` too?
- **OQ-B5:** the creation serial (8 bytes per block) exists only to allow `touch` on blocks a sub-command made.
  Is that worth it, or should such blocks be set up through sub-commands too?

## 9. Pressure test record

### Review 1 (2026-12-02, of v1; fresh-context agent; read the code, no experiments)

The author checked the main findings against the code before applying them: `dataAlive()` checks only the
state, a Scene's data owns its evaluator, an Object writes only its current type's file data, and
`Runtime::secretKey()` doesn't exist yet. All findings were accepted.

**The root cause of the blocking findings:** v1 restored by deserializing *new* data and swapping it in, where
the owner had asked for deserializing into the live block. v2 restores in place through a new `assign` slot.

**Claims that held:**
- History pins keep referenced blocks, as in `SnapshotUndo`.
- A per-owner notice keeps caches correct: the scene evaluator marks dirty by id, the graph evaluator compares
  def serials, and `SceneDrivers` keys on the epoch.
- `tryFold` refuses records with sub-commands.
- Identical bytes mean identical state, if the version and ref table are compared too.

**Claims that broke, or held only in part:**
- **"Data and attachments are all the state":** the record's slots and overrides, and Transient attachments,
  are outside them. → §4.2 and §5.3.
- **"Deserialize into new data is a faithful restore":** it drops an Object's other types' file data, and
  resets a Scene's evaluator and change version. → `assign`.
- **"Nothing holds a raw pointer into block data":** aliasing graph payloads do, under Host pins, and a
  parent's cached `Scene*` does. → `assign`.
- **"replaceData is atomic":** `destroy` takes no data pointer, and a provider that owns by id would write live
  state during the read. → `assign` is atomic by contract; `deserialize`'s contract is written down.
- **`byteSize` with even shares:** shares change on acquire too, eviction never re-measured the survivors, and
  refcount 1 isn't "only this record". → §4.5.
- **Preflight:** it checked the parent against state from before its sub-commands' undo, and missed the payload
  version. → §4.6 accepts InHistory blocks and checks the version.
- **Folding:** copying keys would let `next.discard()` free chunks still in use. → Keys move.
- **The debug audit:** false alarms from an Object resolving on read, from a sub-command's own changes, and from
  commands with their own undo; it missed interactive updates. → §4.7.
- **Factual slips:** `Runtime::secretKey()` doesn't exist yet; v1 copied `SnapshotUndo`'s rollback but not its
  second restore at the discard. → §4.4 and §4.2.

**Failure scenarios, and how v2 answers them:**
1. **Use-after-free through an aliasing payload (blocking).** → `assign` keeps the data object.
2. **A touch after a sub-command (blocking, silent):** the before image holds the sub-command's change, which
   undo puts back after the sub-command undid it. → `touch` after a sub-command is refused, unless the block
   was made during the exec.
3. **v1's own edge case, touch then a sub-command delete:** refused forever, because preflight saw B InHistory,
   and redo restored into an InHistory block. → Restore and preflight accept InHistory blocks.
4. **A block made by a sub-command, then touched:** not skipped, and its undo restored into an InHistory block.
   → Blocks made during the exec are skipped, by creation serial.
5. **An Object's forward-compatible file data lost.** → `assign` leaves unserialized state.
6. **A host's cache stale after a Scene restore:** the change version restarted. → `assign` keeps the
   evaluator.
7. **The budget drifted:** eviction subtracted a stale share. → Re-measured on acquire and release, inside the
   loop.
8. **A chunk freed while in use** after a fold. → Keys move.
9. **An audit false alarm** from an Object resolving on read. → The audit resolves first.
10. **An interactive drop, then a later move, lost.** → A re-touch after a drop takes a new before image.

**Not covered before, now covered:**
- Host pins: moot with `assign`.
- The attachment set (§4.7) and Transient attachments (§4.2).
- Notices after a failure (§4.3).
- The store's lifetime and sharing between histories (§4.4).
- The cost of a serialize per touch, and full graph passes (§4.3, §5.4).
