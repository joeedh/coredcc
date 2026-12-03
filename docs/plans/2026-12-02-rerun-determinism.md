# Re-run commands: blocks stay under redo slots, and a locked context (2026-12-02)

- **Status:** draft v6, revised after review 4, with the owner's answers to OQ-R2 and OQ-R6. v1–v5 also made a re-run's ids repeat, with a seeded id
  stream per record. Three reviews broke each version of that (§9), and the owner chose to drop it (option b,
  2026-12-02). What is left: block-making stays under `redo` slots at every level, and a re-run's reads of
  the context are locked or checked. Open questions in §8.
- **Origin:** OQ-D10 of UberTopo's `docs/plans/2026-11-30-datapath-undo.md`, handed to coredcc on 2026-11-30.
  That plan's D0–D5b are merged (coredcc master `82c9899`).
- **Verified against:** coredcc master `82c9899`, re-checked at `bd1b3f4`. Line numbers are from those
  commits.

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

- **Locked at the first exec.** The record keeps the active scene's `BlockId` and its state then. Around a
  re-run's `exec`, a `SceneScope` sets the Context's scene to it if the Context has another.
- **An exec may change the scene on purpose** (`setScene` in a script). `SceneScope` restores the outer scene
  only if the field still holds what it set; otherwise the exec's choice stands, as on the first run.
- **Switching for the re-run** writes the field without bumping the structural epoch. ChangeBus listeners run
  synchronously and may read the locked scene during the exec (`api/change_bus.h:56-61`). So the restore after
  the exec bumps the epoch whenever `SceneScope` switched, which costs one re-read of the watchers (review 4,
  I4).
- **The recorded scene's checks are in `checkRedo`** (D3), so a refusal changes nothing:
  - a destroyed scene answers HistoryLost;
  - a scene in another state than at the first run (Live then, InHistory now, or the reverse) is a refusal.
    A first run in an InHistory scene is possible (`Context::setScene` doesn't check), so the check compares
    the scene's state, rather than requiring it Live.
- **`rerunHead`** runs the new record with the old record's scene, as it already does with its prefix
  (`executor.cc:521-527`).

### 4.3 Bound inputs and a drift check

- **Context-bound inputs** (path.ux's locked context, done as inputs): `PropertyDef::fromContext(path)` on a
  Pointer input. When a run doesn't give that input, `start` resolves `path` in the run's context, stores the
  `StableRef`, and marks the input as set, so `conformInputs` and `rerunLast` keep it (`executor.cc:32`,
  `bind/run_facades.cc:338-345`). `exec` reads the input, not the context.
  - **`2026-12-02-optional-props.md` owns `fromContext`** (its O6, the owner's OQ-O8): the capture, its
    `captured` flag, required versus Optional inputs, and the script form (OQ-R5). This plan only hashes the
    captures.
  - For a sub-command, `start` runs again on every re-run, in the redo-time context. The drift check covers
    that.
- **A drift hash per record** (review 4, B1). Each record's hash covers:
  - the reads made while it is the running record (§4.1):
    - the canonical result (`StableRef`) of each `.active` step;
    - each `fromContext` resolution;
    - each input filled from `LastUsedStore`;
    - every read of a member whose owner is a runtime owner, which is host or UI state that undo doesn't
      restore, such as the document's `lastUsed` and `toolSettings`, or a host root's mode and focus;
    - every result of a dynamic accessor;
  - for each sub-command it starts: its position, its def name, and a hash of the inputs it was given (not
    their defaults);
  - each of those sub-commands' own hashes, folded in when the sub-command finishes.
- **What a re-run compares:** the redone record's own hash, against the one from its first run, when its `exec`
  returns.
  - This works however the record is reached: redone from the history, by a parent's `redo` slot (where the
    executor's stack is empty, `executor.cc:212-221`), or by D5's roll-forward.
  - **A difference warns, and the redo proceeds** (OQ-R6). The redo keeps what `exec` did in the current
    context, and returns ok.
    - The warning is "redo of 'X' ran in a changed context: what it read from the context differs from its first
      run". Debug builds also keep the list of steps, and add the first that differs.
    - It goes into the history's `lastNotice()` (`command/executor.h:282-287`), joined with any other notice
      of the same undo or redo, and is logged as a warning. The record keeps it until the history reads it
      after the slot returns, so it also reaches the history from a sub-command redone by its parent's `redo`
      slot, and from D5's roll-forward.
    - The first-run hash stays as it was, so the next redo of the same record compares with the first run
      again.
    - **What the user may see:** the redo acted on something else than the first run did, for example on the
      object that is active now. A later redo of a record that stored the first run's result can then fail or
      act differently. The warning says why.
- **Hashing is suspended while ChangeBus listeners are dispatched,** so a listener's or a host accessor's own
  reads during the exec, which depend on which panels are open, don't raise false warnings (review 4, I3).
- **Cost:** one hash per step, so it stays on in release, and debug and release histories don't differ.
- **Blind spots:** a C++ command that reads host state directly, `ctx.tools()`, or a script's own JS state can
  still drift. Such commands should have a `redo` slot.
- **Rejected: a recording resolver that replays the first run's answers.** It depends on call order, reaches
  into host accessors, and when the document has changed its replayed answer can name something gone.

### 4.4 A run that fails after its exec returned

- **Only a latched block fails a run after `exec` returned** (§4.1). A drift doesn't (§4.3).
- **The undo.** The run's effects are applied, so it undoes them:
  - the sub-commands, as `rollBackSubs` does;
  - the command's own `undo`, with RollForward::Off;
  - the latched blocks, marked deleted and destroyed.
- **On a redo,** the outcome is RolledBack, or Partial if that undo fails (D5). RolledBack keeps the record and
  the redo side (`history.cc:228-234`). A latched block on redo would mean `exec` took a branch its first run
  didn't, since the first run would have been refused.
- **Inside D5's roll-forward** a failure makes the roll-forward Partial, which is loud: the history drops the
  record.
- **Folding:** `adoptBags` (`record.cc:316-320`) also carries the scene lock and the drift hash, so a folded
  head re-runs against the run its inputs came from. No built-in folds without a `redo` slot today.
- **`rerunHead`'s fallback,** which redoes the old run when the new one fails (`executor.cc:532-546`), is
  drift-checked like any redo: it warns, and proceeds.

### 4.5 `RerunSafe`'s contract

- **Rewritten in its doc comment** (`command/command.h:158-177`): a `RerunSafe` command's exec reads only its
  inputs, the document and the drift-checked context. It makes no blocks, and its discard of an undone run
  destroys nothing.
- **Scripts can mark their own commands `RerunSafe`** (`bind/foreign_command.cc:283-289`). The contract applies
  to them too; the drift check catches context reads, but not their own JS state.

## 5. Edge cases

1. **Nested re-run commands:** each one's exec runs again inside its parent's. Each record has its own hash,
   and a sub-command's is folded into its parent's, so a nested branch change warns at both levels. The
   history reports each warning once.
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
| C2 | §4.2–4.4: `SceneScope` with the epoch bump; the scene checks in `checkRedo`; the drift hash's entries for `fromContext` captures (made by the optional-props plan's O6); the per-record drift hash with sub-command entries, runtime-owner reads, and listener suspension; the undo after a failed re-run; folding and `rerunHead`'s fallback | A redo in another scene runs in the recorded one, and a listener's watcher reads again after; an exec's own `setScene` stands; a destroyed scene answers HistoryLost, and one in another state is refused; a `fromContext` input is stored and marked set; an `.active` change, a host root's mode change, a sub's `fromContext`, a LastUsed change, and a script branch that runs another sub-command each redo in the new context with a warning in `lastNotice()` and the log, in a release build too; a second redo of the same record compares with the first run; a re-run sub under a no-op `redo` parent is checked against its own first run, and its warning reaches the history; a listener reading during the exec doesn't warn; a latched block on redo rolls back and keeps the redo side |
| C3 | §4.5: `RerunSafe`'s doc comment; the decision recorded for each built-in in D0's table | Each built-in's existing `RerunSafe` test still passes |

## 7. Claims this design depends on

1. Every new block record passes through `Library::addRecord` or `adopt`, so §4.1 sees every block a command
   makes, by any path: `create`, `createWithId`, duplicate, append, `reviveAs`, placeholders.
2. `checkRerun` keeps every block-making command from running under a re-run parent, while no block-making
   built-in is `RerunSafe`.
3. Every context read that can change between a run and its redo, and that coredcc resolves, goes through one of
   the kinds the drift check hashes, outside listener dispatch.
4. What observes the scene field while `SceneScope` holds it: the exec itself (whose own `setScene` is
   respected), and listeners that run synchronously during it. The epoch bump at the restore makes the
   listeners read again.
5. Undoing a run whose `exec` returned puts the document back as it was before the run. That undo covers the
   sub-commands, the command's own `undo`, and destroying the latched blocks.

## 8. Open questions

- **OQ-R1 and OQ-R4:** moot. Both were about id streams.
- **OQ-R2 (decided 2026-12-02):** switch the scene around the re-run (§4.2).
- **OQ-R3:** decided (§2).
- **OQ-R5 (decided 2026-12-02):** scripts get `fromContext`, in `2026-12-02-optional-props.md` (O6).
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
