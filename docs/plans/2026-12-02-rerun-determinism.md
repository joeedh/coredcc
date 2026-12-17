# Re-run commands: blocks stay under redo slots, and a locked context (2026-12-02)

- **Status:** v7, revised after review 5 (2026-12-10, of v6 against master `b63fb92`, before building C2).
  C1 is built (`3ba5424`), and C2 and C3 (§10): the plan is done. The nine RerunSafe candidates that C3 left are
  decided (§11), and G2, the problem §11 left open, is fixed (§12). v6 was revised after review 4, with the owner's answers to OQ-R2 and OQ-R6. v1–v5 also made a re-run's ids repeat, with a seeded id
  stream per record. Three reviews broke each version of that (§9), and the owner chose to drop it (option b,
  2026-12-02). What is left: block-making stays under `redo` slots at every level, and a re-run's reads of
  the context are locked or checked. Open questions in §8.
- **Origin:** OQ-D10 of UberTopo's `docs/plans/2026-11-30-datapath-undo.md`, handed to coredcc on 2026-11-30.
  That plan's D0–D5b are merged (coredcc master `82c9899`).
- **Verified against:** coredcc master `82c9899`, re-checked at `bd1b3f4`. §4.2–§4.4 were re-checked at
  `b63fb92` (review 5), and their line numbers are from that commit; the rest are from the earlier ones.

## 1. Problem

A **re-run command** is one without a `redo` slot. It is redone by discarding its sub-commands and running
`exec` again (`CommandRecord::redo`, `command/executor/record.cc:246-257`). That happens on an ordinary redo,
and during D5's roll-forward of a re-run sub-command (OQ-D9).

The second run of `exec` sees two things the first run didn't control:
- **New ids.** Every block it makes, directly or through sub-commands, gets a new `BlockId`
  (`Runtime::newLocalId()` is OS randomness). A later record that stored the first run's id no longer
  resolves.
- **Whatever context exists now.** The active scene, and host-held state the exec reads through the root (an
  `.active` item, a selection, the document's `lastUsed` and `toolSettings`), may have changed since the first
  run. Undo doesn't restore them.

## 2. Decisions (owner, 2026-12-02)

- **OQ-R3: a command that makes blocks needs undo and redo handlers.** Block-making work lives under a `redo`
  slot at every level, so it is redone from saved state (`CreatedBlocks`), never by running `exec` again.
  Blocks a command changes but didn't make are undone by its own undo, or by the block snapshot of
  `2026-12-02-block-snapshot-undo.md`.
- **Option b: re-runs don't make ids repeat.** A re-run command can't make blocks, directly or through
  sub-commands, so it has no ids to keep. v1–v5's id streams, strict draws and "block-making commands become
  `RerunSafe`" are dropped (§9).
- **What remains for re-run commands is the context:** their redo should act on what the first run acted on.
- **OQ-R2: the scene is switched** to the recorded one around a re-run (§4.2), rather than refusing the redo.
- **OQ-R6: a drifted context warns, and the redo proceeds** (§4.3). The drift check reports and logs; it
  doesn't fail the redo.

## 3. What exists today

- **Block-making sub-commands are already refused under a re-run parent.** `checkRerun`
  (`command/executor/executor.cc:112-133`) refuses a sub-command that has a `redo` slot and isn't `RerunSafe`,
  when any ancestor has no `redo` slot. Its message says to give the ancestor a `redo` slot. No block-making
  built-in is `RerunSafe` (`library_commands.cc:221-227`, among others).
  - Exempt: no history, or a top-level record that is `NoUndo` or `UndoBarrier` (`executor.cc:117-121`),
    since nothing of such a run is ever redone.
- **Every native built-in that makes blocks has a `redo` slot** (review 3): duplicate, append, graph new, the
  driver list, scene new, object new, and the composite duplicates (`scene/duplicate_commands.cc:104-126`).
  `core.block.purge` has no `redo` and makes no blocks.
- **Scripts make blocks through coredcc's facades as sub-commands** (`bind/scene_facades.cc:60-80`,
  `bind/graph_facades.cc:469-478`). `newForeignObject` is refused in `exec` (`bind/foreign_object.cc:353`). But
  a host's own binding can call `Library::create` from a script's exec: the test app's `addBox` does
  (`testapp/host.cc:296`, `testapp/boxes.cc:151`).
- **A script can't use `CreatedBlocks`,** which isn't bound. A TS command that only runs sub-commands can still
  have a no-op `redo` slot, as `core.group` does (`command/executor/groups.cc:23-37`). Its redo then redoes the
  sub-commands through their own `redo` slots.
- **Every new block record passes through `Library::addRecord`** (`lib/library.cc:101`).
- **What a Context carries** (`api/context.h`): the Runtime, the Library, the root struct, the executor, the
  tools, the active scene, the path prefix and the command bags.
  - **The prefix is already locked:** canonicalized at `start` (`executor.cc:157-170`), and re-applied around
    every slot by `BagScope` (`executor/internal.h:15`).
  - **Pointer inputs from an invocation are already canonical** (`inputsFromInvocation`,
    `command/executor.h:738-741`). Path *strings* are resolved inside exec instead: SetProperty's path
    (`command/set_property.cc:77`), graph paths.
  - **The active scene is not locked,** and a script's exec may change it: `setScene` is allowed in `exec`
    (`bind/scene_facades.cc:83-98`). `Context::setScene` bumps the ChangeBus's structural epoch.
  - **Host state is not locked.** A collection's `.active` step calls the host's accessor
    (`api/resolve.cc:274-294`). Inputs filled from `LastUsedStore` (`bind/run_facades.cc:115-118`) aren't undone.

## 4. Design

### 4.1 Block-making stays under `redo` slots

- **`checkRerun`'s refusal stays.** No block-making built-in becomes `RerunSafe`. v1–v5's stage that made
  `core.block.duplicate` `RerunSafe` is dropped.
- **The running record.** The Runtime gets a pointer to the record whose slot is running. `BagScope`, which
  already wraps every slot call with its record (`executor/internal.h:15`), sets it and restores it. So it is
  right for exec, for undo and redo slots, and for an undo called inside an exec (`rollBackSubs`). It works for
  any number of executors and documents.
- **Blocks made directly are latched on the running record.** That happens at `Library::addRecord`, and at
  `adopt`, which makes a MissingBlock placeholder Live without `addRecord` (`lib/library.cc:152-157`,
  `lib/adopt.cc:58-82`; review 4, I2). The executor keeps the latched handles.
  - A `CreatedBlocks` redo uses `restoreFromHistory` and `readopt`, not `addRecord`, so it latches nothing.
- **After `exec`, the run fails (FailedPrecondition) if a record latched a block** and either:
  - has no `redo` slot; or
  - is a script (foreign) command, whatever its slots, since a script can't undo a block it made directly:
    `CreatedBlocks` isn't bound (review 4, I1).

  The failure happens even if `exec` ignored an error. The messages:
  - to C++: "'X' makes blocks in its own exec: give it a redo slot (CreatedBlocks)";
  - to a script: "'X' makes blocks directly: make them through sub-commands, and give it a redo slot that
    does nothing".
- **The same exemptions as `checkRerun`,** sharing its test (`executor.cc:117-121`): no history, or a top-level
  record that is `NoUndo` or `UndoBarrier`. Headless hosts and import commands aren't refused.
- **Blocks made by a sub-command that has a `redo` slot** are latched on that sub-command, which is allowed.
- **Cleanup when the run fails this way** (review 4, B2):
  1. the sub-commands are rolled back, as for any failed run;
  2. the command's own `undo` runs, with RollForward::Off. Its `exec` returned ok, so its direct edits are
     applied, and `execRecord` doesn't undo them today (`executor.cc:223-235`);
  3. the latched blocks are marked deleted and destroyed.
- **The no-op `redo` slot for scripts** is documented in `docs/script-hosts.md`, with an example: a TS command
  that duplicates a block and sets it up through sub-commands, then undoes and redoes with the same id. It
  applies to commands that only run sub-commands; an exec's own `setScene` isn't replayed by a no-op `redo`.
- **Hooks must not make blocks.** A provider's `duplicate` or an attachment's `copy` that makes a companion
  block isn't recorded by any `CreatedBlocks`. That becomes a written rule in `docs/embedding.md`.

### 4.2 The scene

- **Locked at `start`.** Every record keeps the Context's scene then: its library (`LibraryRef`), its
  `BlockId` and its state, or "none". `rerunHead` and folding read it too, so it is kept for every record,
  not only for re-run ones (review 5, I4).
- **`SceneScope`** wraps the whole re-run branch of `CommandRecord::redo` (`record.cc:273-286`): the exec,
  and the roll-back of its sub-commands after a failed exec, which must undo in the same scene (review 5,
  I5). It wraps it with or without an executor, since without one the branch calls `exec` directly.
  - If the Context's scene isn't the locked one, it calls `setScene` with it, and calls `setScene` again
    to restore the outer one after.
  - Both calls bump the structural epoch (`Context::setScene`). v6 wanted the switch without a bump; that
    buys nothing, since a bump only makes the next flush re-read every watcher (review 5, I6).
  - **An exec may change the scene on purpose** (`setScene` in a script). The Context counts its scene
    changes, and `SceneScope` restores the outer scene only if the count hasn't moved since it set the
    locked one. Comparing the field's value would take an exec's A→B→A for no change (review 5, M11).
  - A locked "none" runs the re-run without a scene.
- **The recorded scene's checks are in `checkRedoPass`** (`record.cc:136-149`), for a record without a
  `redo` slot, before its `checkRedo` slot. They run whether or not the command has a `checkRedo` slot, and a
  refusal changes nothing (review 5, I3):
  - The Context's library isn't the recorded one, or there is none. This is FailedPrecondition, never
    HistoryLost, because HistoryLost drops the redo side for good (review 5, I4).
  - The library is the recorded one but the id is gone, or its block is Doomed. This is HistoryLost.
  - The scene is in another state than at the first run (Live then, InHistory now, or the reverse). This
    is FailedPrecondition. A first run in an InHistory scene is possible (`Context::setScene` doesn't
    check), so the check compares states rather than requiring the scene to be Live.
- **`SceneScope` repeats the checks when it runs,** for the paths that don't preflight: D5's roll-forward
  (`record.cc:246-247`) and `rerunHead`'s fallback (`executor.cc:694`). A failure there fails the redo, as
  any failed redo does.
- **`rerunHead`** checks the head's scene before its undo, as it already does with `missingInput`. It then
  runs the new record in the old record's scene, through the same scope as its prefix
  (`executor.cc:680-686`).
- **Folding requires equal scene locks,** as it already requires equal prefixes (`record.cc:357`). Scripts
  can't fold yet (`bind/foreign_command.cc:444-448`), so no built-in or script reaches this today (review 5,
  M14).

### 4.3 Bound inputs and a drift check

- **Context-bound inputs** are path.ux's locked context, done as inputs. `PropertyDef::fromContext(path)`
  can be given on an input of any kind:
  - when a run doesn't give that input, `start` resolves `path` in the run's context, stores the value, and
    marks the input as captured;
  - `exec` then reads the input, not the context.
  - **`2026-12-02-script-inputs.md` owns `fromContext`** (its O6, `521e020`): the capture
    (`command/executor/capture.cc`), `PropertyBag::captured`, required versus Optional inputs, and the
    script form. This plan only hashes the captures.
  - **A top-level record's captures are locked** in its inputs: a redo never runs `start` again.
  - **A sub-command's `start` runs again on every re-run of its parent,** in the redo-time context, so
    the parent's hash covers the captures (below).
- **A drift hash per record** (review 4, B1). The Runtime gets a `ContextReads` pointer (`base/runtime.h`,
  beside C1's `BlockLatch`). `BagScope` points it at the record's hash for `exec`, and at nothing for the
  other slots: `canRun`, the checks, `undo` and `redo`. So a record's hash covers the reads made while its
  exec runs and no deeper slot does.
  - A sub-command's `start` runs inside its parent's exec, so the captures it makes are charged to the
    parent. At top level they are charged to nothing (review 5, I1).
  - `Runtime::noteRead` does nothing when there is no pointer, or while hashing is suspended.
- **What is hashed.** Each entry is a kind tag and a value. A failure or a miss is hashed as its status
  code (review 5, M15). Pointers are hashed by their canonical `StableRef` (`targetHash`), never by
  address.
  - **Each `.active` step** (`api/resolve.cc:292-312`): the item it reaches, or "none".
  - **Each read of a member whose owner is a runtime owner,** at `getValue`: the canonical path and the
    value (`PropValue::computeHash`). That is host or UI state that undo doesn't restore, such as the
    document's `lastUsed` and `toolSettings`, or a host root's mode and focus.
  - **Each hop out of a runtime owner** through a pointer or a collection item: the target it reaches.
  - **Each def that a dynamic hook gave** (`effectiveDef`, `api/resolve.cc:164-171`): a fingerprint of
    what can change what an exec does. That is the kind, the access, the default, the numeric hard range
    and step, the pointer target, and the enum items' keys and values, hashed in an order-independent way
    since items can follow Library iteration. UI text isn't hashed. A `PropertyDef::resolved` called
    elsewhere, without a Context, isn't hashed (review 5, M10).
  - **Each `fromContext` capture:** the input's name and the value captured, or nothing.
  - **Each sub-command started** (`subRun`):
    - when it starts: its position (the exec's count of `runSub` calls, failed ones included), its def name,
      and a hash of the inputs it was given;
    - when it ends: its own hash, or the status code it failed with.
  - **No separate kind for LastUsedStore.** Its fills happen before `start` (`bind/run_facades.cc:128-129`,
    `command/executor/invoke.cc:17`). At top level they are locked in the inputs, and a sub-command's are
    part of the inputs its parent gave (review 5, M8).
- **What a re-run compares:** the record's own hash after its exec returns ok, against the hash of its first
  run. The compare is in `CommandRecord::exec`, so it works however the record is reached:
  - redone from the history;
  - by a parent's `redo` slot;
  - by D5's roll-forward;
  - by `rerunHead`'s fallback;
  - with no executor.
- **A difference warns, and the redo proceeds** (OQ-R6). The redo keeps what `exec` did in the current
  context, and returns ok.
  - **The warning** is "redo of 'X' ran in a changed context: what it read from the context differs from
    its first run".
  - **Debug builds** also keep each step's kind and hash, up to 256 steps a record, and name the first
    step that differs. The list isn't counted in `byteSize`, so debug and release histories hold the same
    records (review 5, M16).
  - **Logging:** the warning goes to `Runtime::warn` when it happens. That is a new warning sink with a
    settable handler, whose default writes to stderr. coredcc had no logger (review 5, I7).
  - **The record keeps the warning until the caller collects it** (review 5, I2):
    - `LinearHistory`'s undo and redo collect the record's warnings and its sub-commands' after the call,
      before `afterFailedUndo` can free the record. They join them into `lastNotice()` with any other
      notice, using "; ".
    - `rerunHead`, `revertHead` and `rewindGroup` call `undo` and `redo` themselves. They add the warnings
      to the error they return. A roll-forward or a fallback only happens on a path that returns an error.
    - Each of these clears what it collects, so a warning never surfaces on a later, unrelated call.
  - **The first-run hash stays as it was,** so the next redo of the same record compares with the first
    run again.
  - **What the user may see:** the redo acted on something other than what the first run acted on, for
    example on the object that is active now. A later redo of a record that stored the first run's result
    can then fail or act differently. The warning says why.
- **Hashing is suspended during the ChangeBus's listener dispatch** (`notify`, `notifyAll`) and during
  `flush`. So a listener's or a watcher's reads during the exec, which depend on which panels are open,
  don't raise false warnings (review 4, I3).
- **Cost:** one hash per step, so it stays on in release.
- **Blind spots.** Such commands should have a `redo` slot:
  - a C++ command that reads host state directly, or reads `ctx.tools()`;
  - a script's own JS state, and reads that `PathReader` answers from its watcher cache;
  - a command an exec runs on another executor, whose reads go to that executor's record;
  - script reads of history state (`historyNotice`);
  - an instance sub-command (`runSub(ctx, Owned<Command>, def)`), which hashes only its position and
    name, since its inputs are the defaults (review 5, M9).
  - Reads of block members, such as `scene.activeObject`, aren't hashed: undo restores them.
- **Noisy without being false** (review 5, M13):
  - the `evaluated` runtime owner gives the last evaluation's results, so it warns when evaluation lags;
  - an exec that reads its own `commandDefaults[...]` warns on every redo, since `finish` remembered its
    inputs.
- **Rejected: a recording resolver that replays the first run's answers.** It depends on call order, reaches
  into host accessors, and when the document has changed its replayed answer can name something gone.

### 4.4 A run that fails after its exec returned

- **Only a latched block fails a run after `exec` returned** (§4.1). A drift doesn't (§4.3).
- **The undo is built,** by C1 (`checkExec`, `executor.cc:345-356`). The run's effects are applied, so it
  undoes them:
  - the sub-commands, as `rollBackSubs` does;
  - the command's own `undo`, with RollForward::Off;
  - the latched blocks, marked deleted and destroyed.
- **On a redo,** the outcome is RolledBack, or Partial if that undo fails (D5). RolledBack keeps the record and
  the redo side (`history.cc:253-258`). A latched block on redo would mean `exec` took a branch its first run
  didn't, since the first run would have been refused.
- **Inside D5's roll-forward** a failure makes the roll-forward Partial, which is loud: the history drops the
  record.
- **Folding:** `adoptBags` (`record.cc:343-347`) also carries the drift hash. The scene locks are equal, since
  folding requires it (§4.2). So a folded head re-runs against the run its inputs came from.
- **`rerunHead`'s fallback,** which redoes the old run when the new one fails (`executor.cc:687-705`), is
  drift-checked like any redo: it warns, adds the warning to its error, and proceeds.

### 4.5 `RerunSafe`'s contract

- **Rewritten in its doc comment** (`command/command.h:158-177`): a `RerunSafe` command's exec reads only its
  inputs, the document and the drift-checked context. It makes no blocks, and its discard of an undone run
  destroys nothing.
- **Scripts can mark their own commands `RerunSafe`** (`bind/foreign_command.cc:283-289`). The contract applies
  to them too; the drift check catches context reads, but not their own JS state.

## 5. Edge cases

1. **Nested re-run commands:** at most one level warns per redo (review 5, M12).
   - A re-run parent's redo makes new sub-command records, which have no first run to compare with.
   - Their hashes fold into the parent's, which does compare.
   - A sub under a parent with a `redo` slot is redone through its own `redo`, which compares; the
     parent's exec doesn't run.
2. **Roll-forward of a re-run sub** (D5): `CommandRecord::undo` redoes it through `redo`, which re-runs `exec`
   under the scene lock and the drift check.
3. **Groups and interactive commands** have `redo` slots and are never re-run.
4. **`rerunHead`** runs a new record from new inputs. Its drift hash is the new run's own; there is nothing to
   compare.
5. **Iteration order.** A re-run makes its subs in the same order only if exec walks things in the same order.
   `HandlePool` reuses freed slots last-in first-out, so `Library::forEach` can visit blocks in another order.
   The sub-command entries in the drift hash catch the result.

## 6. Stages

| Stage | What | Tests |
|---|---|---|
| C1 | §4.1: the running record set by `BagScope`; the latch at `Library::addRecord` and `adopt`; the refusal after exec, for records without `redo` and for script records, with `checkRerun`'s exemptions and the two messages; the cleanup (own `undo`, destroy the latched blocks); the no-op `redo` pattern in `docs/script-hosts.md`; the hook rule in `docs/embedding.md` | A C++ command without `redo` that calls `Library::create` and edits another block fails with the message and leaves the document as before, also when its exec ignores the error; filling a MissingBlock is latched; a script command with a host binding that makes a block fails, with or without a `redo` slot; with a no-op `redo` slot, a script command that duplicates through sub-commands undoes and redoes with the same id; no refusal without a history or under `UndoBarrier`; a block made by a sub-command with `redo` isn't charged to the parent; a `CreatedBlocks` redo latches nothing |
| C2 | §4.2–4.4: the scene lock and `SceneScope` (with the Context's scene-change count); the scene checks in `checkRedoPass` and at run time; `rerunHead`'s scene; folding's equal scenes and the hash in `adoptBags`; `ContextReads` on the Runtime, set by `BagScope` for exec; the drift entries (`.active`, runtime-owner reads and hops, dynamic defs, captures, sub-commands); the compare in `CommandRecord::exec`; `Runtime::warn`; collecting warnings in the history, `rerunHead`, `revertHead` and `rewindGroup`; suspension in listener dispatch and `flush` | A redo in another scene runs in the recorded one and restores the outer one, also without an executor; an exec's own `setScene` stands, also A→B→A; a watcher flushed by a listener during the exec sees the locked scene; a scene gone from its library answers HistoryLost, another library or none is refused without dropping the redo side, and another state is refused; the run-time check fails a roll-forward and `rerunHead`'s fallback cleanly; `rerunHead` runs in the head's scene. A change to a runtime-owner collection's `.active`, a host root's mode, a sub's `fromContext` capture, a LastUsed value given to a sub, a dynamic def's range, and a script branch that runs another sub-command each redo in the new context, with a warning in `lastNotice()` and through `Runtime::warn`, in a release build too; an unchanged context doesn't warn; a second redo of the same record compares with the first run; a re-run sub under a no-op `redo` parent is checked against its own first run, and its warning reaches the history; warnings from D5's roll-forward and from `rerunHead`'s fallback reach the caller and don't linger; a listener added between the run and the redo, reading during the exec, doesn't warn; a folded head compares with the folded run. (C1 already tests the undo after a latched block on redo, and O6 the capture's flag.) |
| C3 | §4.5: `RerunSafe`'s doc comment; the decision recorded for each built-in in D0's table | Each built-in's existing `RerunSafe` test still passes |

## 7. Claims this design depends on

1. Every new block record passes through `Library::addRecord` or `adopt`, so §4.1 sees every block a command
   makes, by any path: `create`, `createWithId`, duplicate, append, `reviveAs`, placeholders.
2. `checkRerun` keeps every block-making command from running under a re-run parent, while no block-making
   built-in is `RerunSafe`.
3. Every context read that can change between a run and its redo, and that coredcc resolves, goes through one of
   the kinds the drift check hashes, outside listener dispatch and `flush`, except the blind spots §4.3 names.
4. What observes the scene field while `SceneScope` holds it: the exec itself (whose own `setScene` is
   respected), listeners that run synchronously during it, and watchers that a listener flushes. Each
   `setScene` bumps the epoch, so watchers flushed later read the scene again (review 5, I6).
5. Undoing a run whose `exec` returned puts the document back as it was before the run. That undo covers the
   sub-commands, the command's own `undo`, and destroying the latched blocks.

## 8. Open questions

- **OQ-R1 and OQ-R4:** moot. Both were about id streams.
- **OQ-R2 (decided 2026-12-02):** switch the scene around the re-run (§4.2).
- **OQ-R3:** decided (§2).
- **OQ-R5 (decided 2026-12-02):** scripts get `fromContext`, in `2026-12-02-script-inputs.md` (O6).
- **OQ-R6 (decided 2026-12-02):** a drift warns and the redo proceeds in the new context (§4.3). A command that
  must act on what it first acted on takes that as a `fromContext` input.

## 9. Pressure test record

### Reviews 1–3 of the id-stream design (2026-12-02; fresh-context agents; read the code, no experiments)

v1–v5 had a seeded id stream per record (sub-command seeds derived by position), a `secretKey()` for the
Library's hasher keys, strict draws, and a plan to make `core.block.duplicate` `RerunSafe`. Each review broke
the version it read. The author checked the main findings against the code each time.

- **Review 1 (of v1)** found:
  - one extra direct draw shifted every later sub-command's seed;
  - an exec's own `setScene` fought the scene lock;
  - fixed ids turned a loud redo failure into a silent edit of the wrong block when the context drifted;
  - a top-level command on another executor got a repeating seed;
  - folding mixed one run's seed with another run's inputs;
  - a seed drawn in `start` cost a GUID call on every `canRun`.
  
  v2 fixed these. The scene-lock and drift-check answers are still in v6 (§4.2, §4.3).
- **Review 2 (of v3's reclaiming, OQ-R3 option 5)** found that destroying a re-run command's own undone blocks
  before the re-run:
  - fired weak-lost notices that changed other blocks' data;
  - lost a parent's edits during a roll-forward;
  - wedged the redo side;
  - let a changed draw count move a later block onto a sibling's freed id.
  
  The owner then chose undo and redo handlers for OQ-R3 instead (v5).
- **Review 3 (of v5)** found:
  - **Strict draws couldn't catch a shifted re-run.** The re-run path frees every old sub-command's ids
    before `exec` (`record.cc:252-257`), so a script branch that runs another sub-command at the same position
    gets the same seed and silently takes another block's id.
  - **v5's claims that weak-lost notices and roll-forward no longer applied were wrong** for re-run parents
    that re-make block-making sub-commands.
  - **The first-run refusal had gaps:** it missed blocks made through `createWithId`, and refused commands
    that are never redone.
  - **Its stop-before-exec came after the old subs were gone,** so a block whose destroy was refused
    leaked, and every later redo failed.
  - **R2b's duplicate test** couldn't pass before R4.
  - **Its other claims held:** every block-making built-in has a `redo` slot; scripts make blocks through
    sub-commands, except through host bindings; groups, interactive commands and folding never meet
    block-making re-runs.
- **What all of these had in common:** a re-run parent re-making block-making sub-commands. v6 removes that
  (option b), so they no longer apply.
- **What v6 keeps from the reviews:**
  - the latch where blocks are made, with `checkRerun`'s exemptions (§4.1);
  - the script message, and the hook rule;
  - the sub-command entries in the drift hash (§4.3), which catch a script branch;
  - undoing the parent's own effects after a re-run that fails late (§4.4).

### Review 4 (2026-12-02, of v6; fresh-context agent; read the code, no experiments)

The author checked the main findings against the code before applying them. All findings were accepted, and
v6's direction stood. The answers are folded into v6's text (§4.1–§4.4, §7, §6).

**Claims that held:**
- `checkRerun` keeps block-making commands out from under re-run parents: no `RerunSafe` built-in makes
  records.
- The no-op `redo` pattern works for TS commands that only run sub-commands. TS binds `redo` through its slot
  list (`bind/foreign_command.cc:436-437`), redo replays the subs and then the slot, folding refuses records
  with subs, and D5 goes through the subs' own `redo` slots.
- A drift failure doesn't wedge the redo side: it is RolledBack, and nothing is destroyed.
- A Runtime pointer set around slots can find the running record across executors and documents.
- A `CreatedBlocks` redo doesn't pass through `addRecord`, so it latches nothing.

**Findings, and the answers:**
- **B1 (blocking):** the hash lived on the outermost record. A re-run sub redone by its parent's `redo` slot,
  or by D5's roll-forward, runs with an empty stack and had no first-run hash of its own. → A hash per record,
  with the sub-commands' hashes folded into their parent's (§4.3).
- **B2 (blocking):** on a refusal, `execRecord` rolls back only the subs, so the exec's direct edits and the
  latched block stayed, and each redo leaked another block. → The command's own `undo`, then destroy the
  latched blocks (§4.1, §4.4).
- **I1:** the no-op `redo` advice let a script's host binding make blocks that nothing undoes. → Script records
  are refused for direct blocks whatever their slots.
- **I2:** filling a MissingBlock through `adopt` skips `addRecord`. → Latch in `adopt` too.
- **I3:** listeners and host accessors read during the exec, so the hash could raise false alarms, and a false
  alarm in a roll-forward truncates the redo side. → Hashing is suspended during listener dispatch.
- **I4:** listeners can read the locked scene, and the restore didn't bump the epoch. → Bump on restore after a
  switch.
- **Claim 3 was only partly true:** runtime-owner members and dynamic accessors weren't hashed, and subs run
  from an instance hash only defaults. → Both are hashed now, and sub entries hash the inputs given.
- **Minor:** a first run in an InHistory scene; `rerunHead`'s fallback; folding without a `redo` slot; undo
  slots inside an exec charged to the wrong record. → §4.2 compares the scene's state in `checkRedo`; §4.4
  covers the fallback and folding; `BagScope` sets the running record for every slot.

**After review 4,** the owner decided OQ-R6: a drift warns, and the redo proceeds. That lowers the stakes of
B1 and I3. A wrong or noisy hash now gives a wrong warning, not a failed redo or a Partial roll-forward. Only a
latched block (§4.1) still fails a run.

v6 after review 4 hasn't been reviewed again.

### Review 5 (2026-12-10, of v6's C2 part, against master `b63fb92`; fresh-context agent; read the code, no experiments)

The review was asked for before building C2. Since review 4, O1–O6, A2 and relations-index S0–S2a had landed.
The author checked the findings against the code, accepted all of them, and folded the answers into v7's
§4.2–§4.4, §5, §6 and §7. Nothing broke the design.

**Claims that held:**
- Every re-run goes through the branch of `CommandRecord::redo` for records without a `redo` slot: a history
  redo, a parent's `redo` slot, D5's roll-forward and `rerunHead`'s fallback. So one place hosts the scene
  scope, and `CommandRecord::exec` hosts the compare.
- A re-run sub keeps its record, and so its first-run hash.
- `BagScope` wraps every slot that reads, and C1's armed flag tells exec apart.
- `.active` steps resolve in one place. Runtime-owner reads are known where they happen (`Walk::owner`).
- Listeners are dispatched synchronously, from `notify` and `notifyAll` only.
- The redo preflight runs before any change.
- `adoptBags` can carry more. `rerunHead`'s fallback is as described.
- Claim 5 holds: C1 built the undo after a refused exec.

**Findings, and the answers:**
- **I1:** a record's captures are made in `start`, before the record exists, and a redo never runs `start`
  again. Charged to the record, they would warn on every redo. → They are charged to the exec running then:
  the parent's, or nothing at top level.
- **I2:** `rerunHead`, `revertHead` and `rewindGroup` call `undo` and `redo` themselves, and the fallback's
  `push` clears the notice. Their warnings were lost, or surfaced later. → Every caller collects and clears;
  the executor's paths add the warnings to the error they return.
- **I3:** the scene checks ran only in the preflight, which roll-forward and the fallback skip, and only for
  commands with a `checkRedo` slot. → They are in `checkRedoPass` itself, and `SceneScope` repeats them at run
  time.
- **I4:** the scene was locked as a bare `BlockHandle`. A Context of another library, or none, read as "gone",
  and HistoryLost drops the redo side. → The lock keeps the `LibraryRef`; a mismatch is FailedPrecondition.
- **I5:** a scope around the exec alone would roll back a failed exec's sub-commands in the outer scene. → It
  wraps the whole re-run branch.
- **I6:** the epoch bump doesn't call listeners. It makes the next flush re-read watchers, so a switch without
  a bump bought nothing. → `setScene` both ways; claim 4 reworded.
- **I7:** coredcc has no logger. → `Runtime::warn`, with a settable handler.
- **Minor:**
  - M8: LastUsed fills happen before `start`, so a separate kind for them is redundant.
  - M9: instance subs hash only their position and name.
  - M10: of the two dynamic hooks, only `effectiveDef`'s result can be hashed. Its enum items can follow
    Library order.
  - M11: comparing the scene field misses A→B→A; a count of scene changes replaces it.
  - M12: §5's "warns at both levels" can't happen.
  - M13: two reads are noisy without being false.
  - M14: folding should compare scenes.
  - M15: misses and failed reads need hashing, pointer hops by canonical ref, and sub positions by call count.
  - M16: debug step lists mustn't count in `byteSize`, and need a cap.
  - Claim 3 had more blind spots, now listed in §4.3.
- **Tests:**
  - Two C2 tests passed already, from C1 and O6.
  - Some others would have passed without the feature: the watcher test, the listener test, and an `.active`
    change on a block that undo restores.
  - Tests were missing for roll-forward, the fallback, `rerunHead`'s scene, and folding.

  §6's C2 row is rewritten.
- **Stale references:** §4.2–§4.4 now cite `b63fb92`.

## 10. What building found

- **C2** (`58321d2`, 2026-12-10), built from v7 by the session that ran review 5.
  - **Where it lives:**
    - The Runtime has `ContextReads`, `noteRead`, the read suspension and `warn` (`base/runtime.h`).
    - The record has `DriftHash` and `SceneLock` (`command/record.h`).
    - `SceneScope` is in `command/executor/internal.h`; the scene lock and the sub-command entries are in
      `command/executor/drift.cc`.
    - The re-run branch of `CommandRecord::redo` is `CommandRecord::rerun` (`command/executor/record.cc`).
    - The read hooks are in `api/resolve.cc` and `command/executor/capture.cc`.
    - `executor.cc` is 32 KB.
  - **Folding departs from §4.4:**
    - `adoptBags` doesn't carry the folded run's hash. It clears the baseline, and the head's next re-run sets
      the reads that later redos compare with.
    - The reason: a folded head re-runs the last run's inputs from the state before the first run, so neither
      run's reads are what its redo reads. A command whose input picks what it reads warned on every redo, with
      either run's hash.
    - The cost: a drift between the fold and the first redo isn't caught.
  - **A scene handle that doesn't resolve** in the Context's library when a record starts locks nothing (the
    `Off` kind), rather than locking "none".
  - **`rerunHead` with names in `recapture` runs in the Context's scene,** not the head's, and doesn't check
    the head's scene. The gate's `spike_napi` found it: O6's script test switches scenes and then recaptures
    `scene.objects.active`, expecting the new scene's object. A recapture asks for the context as it is now,
    and the scene is part of that. Without `recapture`, `rerunHead` locks the head's scene as §4.2 says.
  - **`rerunHead` refuses a head whose scene is gone with FailedPrecondition,** not HistoryLost. It has
    dropped nothing, and the head stays applied.
  - **The ChangeBus now keeps its Runtime,** to suspend reads around listener dispatch and `flush`. It clears
    it when the bus goes, since a callback may outlive the bus.
  - **Only status codes are hashed,** never messages, which can hold addresses or ids that change.
  - **The watcher test of §6 is a listener test:** a listener called during the re-run's exec sees the locked
    scene, and the epoch moves at both switches. In the test fixture no path goes through `ctx.scene()`, so a
    watcher test wouldn't show the switch.
  - **Tests:** `tests/command/test_command_rerun_context.cc`:
    - the scene switch, with and without an executor, and with no scene;
    - an exec's own `setScene`, also A→B→A;
    - the three scene refusals and HistoryLost;
    - ten kinds of drift, each also without a change;
    - the second redo;
    - a sub under a no-op `redo` parent;
    - D5's roll-forward, its warning and its scene check;
    - `rerunHead`'s scene, its fallback warning and its refusal;
    - listener reads;
    - folding.
  - **Thirteen deliberate faults, all caught,** each against a clean run that passed. They removed or broke:
    - the listener suspension;
    - the count of scene changes (made a value compare instead);
    - the restore;
    - the history's collecting;
    - the fold baseline;
    - the `SubEnd`, capture, `.active`, dynamic-def and runtime-member entries;
    - `rerunHead`'s scene;
    - the fallback's warnings;
    - the preflight's scene check.

    A first run missed three of them (fold baseline, `SubEnd`, capture): the tests had no case that only they
    could see. Cases were added for each.
  - **Results:** the pre-commit gate passed: 212 tests on `native-clang-release`. `native-msvc-release`
    passed with 211 tests and no warnings. `native-clang-debug` passed with 214.
- **C3** (2026-12-10; the commit that adds this entry).
  - **The contract** is in RerunSafe's doc comment (`command/command.h`). It names what a re-run locks or checks,
    and it says that making blocks or ids rules a command out for good.
  - **The decision table** (`tests/scene/test_scene_rerun.cc`) states the same contract in its header.
    - Its "not yet decided" reasons now read "a candidate, untested".
    - No decision changed, and no flag.
  - **The architecture doc** no longer says that block-making commands wait for deterministic ids.
  - **`docs/script-hosts.md`** states what a script promises when it flags its own command RerunSafe.
  - **Left open: nine candidates.** Each would need a test under a re-run parent before it is flagged:
    - `core.block.unlinkRef` and `core.block.detach`;
    - `core.driver.remove`;
    - `core.graph.node.remove`, `core.graph.link.remove`, `core.graph.interface.remove`,
      `core.graph.interface.move` and `core.graph.interface.setType`;
    - `core.element.applyDelta`.
  - **Results:** `test_scene_rerun` passes unchanged.

## 11. The nine candidates (2026-12-15)

C3 left nine built-ins that look like they meet §4.5's contract, with no test under a re-run parent (§10). The
owner asked for them to be decided. The plan: flag each one RerunSafe, unless a claim below breaks for it.

- **Why it matters.** A command without a `redo` slot, such as most script commands, can't run any of the nine
  today: `runSub` refuses.
- **What a re-run does with them.** The history undoes the parent, whose sub-commands undo themselves. The redo
  discards those records and runs the parent's exec again, which makes new records from the same inputs.

### Claims
Each is about a run that was undone, discarded, then made again.

1. **They make no ids and no blocks.**
   - The graph commands remove, move or retype what exists. Undo puts nodes, links and sockets back under their
     old ids (`GraphOp::apply`).
   - `core.driver.remove` removes cells, and undo inserts them at their old places.
2. **Undo restores all that exec reads,** so the second exec finds what the first found. Where undo leaves
   another order (attachments, a node's list of links), the order doesn't change what the second exec does.
3. **Discarding an undone run destroys nothing:**
   - `core.block.detach` has given its data back by then, so `held` is empty;
   - the others only release pins, on blocks that the restored document references again.
4. **They read only their inputs, the document and the checked context.** Registries (socket types, attachment
   types) count as fixed.
   - `core.element.applyDelta` also reads what the host's TransformableElements and Symmetry answer. `gather`
     gives weights, which a host may compute from a falloff radius that isn't in the block. `gather` has no
     Context parameter, so the rule for hosts has to be written down: read state that undo restores, or the
     context through a datapath, which the drift check sees.
5. **A purge between the steps changes nothing.** While the parent is done, the new records pin what the old
   ones pinned.

### Tests
- Each of the nine gets its case in `tests/scene/test_scene_rerun.cc`: run under a re-run parent, undone and
  redone twice, and compared with the document before and after.
- For every RerunSafe command, not only the nine, the test also checks that:
  - a redo in an unchanged context gives no warning;
  - a `collect` after each step destroys nothing.
- One parent runs several of them in one exec, on one graph and one block.
- A `gather` that reads a radius through a datapath warns when the radius changed.

### Pressure test (2026-12-15; fresh-context agent; read the code, no experiments)
- **Eight survived:** all but `core.element.applyDelta`. The agent gave a stronger reason than claim 2: for these
  eight, `exec` and the `redo` slot make the same call with the same arguments.
- **`core.element.applyDelta` broke in two ways,** both fixed before it was flagged:
  - **A failed write left points moved.** It wrote block by block and stopped at the first error. A re-run
    gathers the positions again, so each retry moved the first block once more. Now a failed run, redo or drag
    update puts back every block it wrote.
  - **Claim 4's rule for hosts was too narrow.** It said "read the block", but a host may change the element
    selection in the block without undo. The rule now says "state that undo restores"; it is in
    TransformableElements' doc comment.
- **Problems of the re-run itself,** which commands flagged earlier share:

| | Problem | Outcome |
|---|---|---|
| G1 | A script's sub-command has the inputs it isn't given filled with last-used values, which can change between the undo and the redo. The drift check warns. | Documented in `docs/script-hosts.md`: give the inputs, or pass `lastUsed: false`. |
| G2 | A re-run discards the old sub-records, and their pins, before its exec makes new ones. If that exec runs `core.block.purge` first, the purge can destroy a block that only those pins held, such as the target of a weak reference. Undoing again then brings back a reference to nothing. | Fixed (§12): the old sub-records are discarded after the exec. |
| G3 | A command that ran without a scene wasn't checked against the library it ran in, so a redo through another document's Context could edit that document if the ids matched. | Fixed: `SceneLock` keeps the library for every kind, and `checkScene` compares it first. |

- **Known, and left as they are:**
  - **The scene's time.** The delta commands read the world matrix at `scene->time()`, and the drift check doesn't
    see that. A frame changed without undo gives another result with no warning. `core.object.applyDelta` does the
    same.
  - **No pin on the data block.** `ElementsDelta` keeps a handle to each data block without pinning it, with or
    without a re-run. *Fixed 2026-12-17: §13.*
  - **The order of attachments.** Undoing a detach puts the attachment last on its block.

### Results (2026-12-15)
- **All nine are RerunSafe.** 17 built-ins with a `redo` slot aren't: those that make blocks or ids, take the
  caller's data or edits, or are interactive.
- **Tests:**
  - `tests/scene/test_scene_rerun.cc` has the cases planned above. Its comparison now also covers graphs, driver
    lists, ref tables, unread attachments and point positions.
  - It runs all nine in one exec, in both orders, and a redo that fails once in the host's write.
  - `tests/tool/test_tool_elements.cc` has the failed write in a run, a redo and a drag.
  - `tests/command/test_command_rerun_context.cc` has the redo through another document without a scene.
- **15 deliberate faults, all caught,** against a clean run that passed: pins, restored places and defaults, the
  put-back of a failed write, the library check, and the note of a member read.

## 12. G2: a re-run keeps its old pins through its exec (2026-12-16)
§11's pressure test left G2 open. A test confirmed it on master `8a0a3a8`.
- **The case:**
  - A mesh is garbage, and only a weak row of a placeholder points at it.
  - It was deleted, and the delete was undone, so that undone delete holds the mesh.
  - A parent without `redo` runs `core.block.purge`, then `core.block.unlinkRef` on the row.
  - In the first run the purge spares the mesh, because the undone delete still pins it. The history pushes the
    parent after its exec, and only then truncates the redo side; from then on the parent's unlinkRef holds the
    mesh.
  - Undo, then redo: the re-run discarded the old unlinkRef first, so the purge freed the mesh. The redo returned
    ok with no warning, and the next undo put back a row to nothing.
- **Where it can happen.** In the state the undo leaves, the pins the re-run drops are only its own old
  sub-records'. A block that only those hold is garbage there. Had nothing else held it in the first run, that
  run's purge would have freed it too, and no sub-record would have pinned it. So something that is gone since
  held it in the first run. The pressure test (below) found more such holders than the first draft named:
  - a redo-side record that the first run's push truncated;
  - the old record that `rerunHead` keeps while it runs the new one;
  - an older record that the budget or a lost undo dropped since;
  - a Host pin released since, or FakeUser, Root or a strong reference removed outside the history.
- **The change:** `CommandRecord::rerun` discards the old sub-records after the exec, as `rerunHead` already
  discards its old record. When the exec fails, its sub-records are rolled back and the old ones are put back.
  The record is then as it was before the redo.
- **Claims:**
  1. **Every old sub-record is undone when `rerun` runs.** `redo` runs only on an undone record. A roll-forward
     redoes only the sub-records that its undo pass had undone.
  2. **Discarding an undone sub-record doesn't change the document.**
     - RerunSafe's contract says so for those commands.
     - `DeleteBlock` only unpins when it is undone (`applied` is false).
     - `CreatedBlocks` can't be under a re-run (§4.1's latch).
     - `BlockSnapshot` and `SnapshotUndo` restore at discard only after a `rollback`. No built-in under a re-run
       calls `rollback` and then returns ok, but `BlockSnapshot`'s doc allows it, so the contract now rules such a
       command out.
  3. **The old pins change only `collect()` during the exec.** They are History pins. Only Host pins change
     anything else (`lib/lifetime.cc`, `lib/adopt.cc`).
  4. **Hosts see no new order of calls.** `rerunHead` already discards an undone run after a new run of the same
     command. Every redo of a command without `redo` now does it too, so `docs/script-hosts.md` warns that a
     `discard` keyed like the new run's state deletes that state.
  5. **A failed re-run leaves the record as it was:** undone, with its old sub-records.
- **Left as it is:** a purge in a re-run can still free a block that one of the holders above held in the first
  run, if no sub-record pins it.
  - The purge's `count` then differs from the first run's. This stays, as documented behaviour (§13).
  - Only weak rows outside the record can be left without a target, as a purge run by hand at that point would
    leave them. This assumes every record pins what its undo restores. Two don't, with or without this change:
    `ElementsDelta` (§11) and `ObjectChanges`, which keeps the parent as a plain `BlockId`. *Both do since
    2026-12-17: §13.*
- **Tests:**
  - `test_rerun_keeps_old_pins` in `tests/command/test_command_rerun.cc` is the case above. Before the change it
    failed: the purge counted 1, the mesh was gone, and the undo put back a row to nothing.
  - `test_checked_on_redo` checks that a failed redo keeps the record's sub-record.
  - `test_discard_error_warns`: a discard that fails after the redo took effect gives a warning, and the redo is
    ok. With the warning code disabled, the test fails.
  - `test_command_history` and `test_command_review` expected the old order of calls in their logs (the discards
    first). They now expect the execs first.

### Pressure test (2026-12-16; fresh-context agent; read the code, no experiments)
- **All five claims survived,** with two caveats that changed the plan:
  - **Claim 2 rested on a convention.** `BlockSnapshot`'s doc allows an exec that calls `rollback` and returns ok.
    Such a snapshot restores at discard, which now comes after the new run's edits, so the redo would silently
    undo them. No built-in does this. RerunSafe's contract now rules it out.
  - **Claim 4 holds in kind, not in frequency.** See the claim.
- **A discard's sticky error came after a redo that took effect.** Before the change, it failed the new exec,
  which was rolled back. Now it made the history's redo fail after the cursor had moved. Under a parent with a
  `redo` slot, the next sub-record's redo would have been blamed for it. **Fixed:** `rerun` takes the error and
  makes it a warning of the redo.
- **"Where it can happen" named too few holders.** It now lists them all. The fix covers each one whenever an old
  sub-record pins the block.
- **Records that don't pin what their undo restores:** `ObjectChanges` joins `ElementsDelta` (both predate this
  change).
- **No leak or double free:** on every path, the old sub-records are either put back or deleted.

## 13. The two records without pins, and a purge's count (2026-12-17)

- **Both missing pins lost data,** without a re-run. Tests confirmed it on master `6c0dcb6`:
  - **`ElementsDelta`:** points of a mesh are moved, the mesh becomes garbage outside the history, and a purge frees
    it. The undo of the move then had a handle to nothing.
  - **`ObjectChanges`:** an object is unparented, its old parent is unlinked from the scene, and the purge frees the
    parent. The undo of `setParent` then put back a parent that doesn't exist. This needs nothing outside the
    history: when the memory budget drops the older step that pinned the parent, a purge is enough.
- **The change:** both keep a `HistoryBlock` (a History pin, and the id).
  - `ElementsDelta` has one per data block. It asks for the block's `TransformableElements` and `ElementAccess` again
    each time it writes, instead of keeping the pointers. A block that isn't Live then, or has none, fails the undo
    with FailedPrecondition.
  - `ObjectChanges` has one per parent that its changes name, before and after, and `byteSize` counts them. A
    command's `discard` lets go of them.
- **Tests:** `testPurgeKeepsData` in `tests/tool/test_tool_elements.cc` and `testPurgeKeepsParent` in
  `tests/scene/test_scene_objects.cc`. Both failed before the change.
- **A purge in a re-run can still return another count,** and that stays as documented behaviour:
  - A purge frees what nothing holds at that moment. What held a block in the first run (a Host pin, a record the
    budget dropped) can be gone by the redo, and the re-run can't bring it back.
  - To repeat the count, the record would have to pin every garbage block that its purge spared, which would keep
    those blocks from any later purge for as long as the step is in the history.
  - No record loses a block it needs, since every record pins what its undo restores.
