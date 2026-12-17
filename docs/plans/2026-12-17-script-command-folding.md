# Script commands that fold (2026-12-17)

A command defined in TS with `defineCommand` can fold a run into the previous one, as native commands and gesture
sets do: a nudge run ten times by key repeat is one undo step. This is the first item of §12.4 in
[block snapshot undo](2026-12-02-block-snapshot-undo.md).

**Status:** v2 (2026-12-17), not built. v1 was pressure-tested and v2 changes its API (§9). The owner chose the proposals
of §8 on 2026-12-17. v2 is pressure-tested next, before it is built.

## 1. What exists
- **`CommandRecord::tryFold`** (`command/executor/record.cc`) folds `next` into the head when:
  - neither has sub-commands, and both have the `foldKey` and `foldFrom` slots;
  - their keys are equal and not 0, and they ran with the same path prefix and scene;
  - the head's `foldFrom(next)` returns true.
- **After a fold** the head's instance stays, shows `next`'s inputs and outputs, and `next` is discarded.
- **Who calls it:** `LinearHistory::push` and `CommandExecutor::addToGroup`, only when nothing was undone since the head
  was recorded. The Unreal spike's `UnrealHistory::push` has its own copy of the rule.
- **`BlockSnapshot::foldFrom`** is tested natively. No built-in command uses it.
- **A `snapshotUndo` command** runs inside a native wrapper (`bind/snapshot_command.cc`), which always has `redo` and
  has no fold slots.
- **A record already carries a gesture** (`CommandRecord::gesture()`), given by `CommandExecutor::runUndoable`, which
  also makes an instance from the def's factory when it gets none. `cancelGesture` finds records by it. The script
  facade `runAt` doesn't pass one.
- **`registerWith` refuses the slots `foldKey` and `foldFrom`.** `defineCommand` never asks for them, so a `foldKey`
  method in a class is silently ignored today.

## 2. The TS API
```ts
cdcc.defineCommand(ctx, {id: 'my.nudge', snapshotUndo: true, folds: true, inputs: {x: cdcc.float(1)}}, class {
  exec(ctx: Context) {
    const x = cdcc.commandInput(ctx, 'x') as number
    cdcc.willChange(ctx, path)
    cdcc.write(ctx, path, (cdcc.get(ctx, path) as number) + x)
  }
})

const gesture = cdcc.beginGesture(ctx)          // at the first key press
cdcc.run(ctx, 'my.nudge', {x: 1}, {gesture})    // at each repeat
```
- **`folds: true`** in the spec: runs of this command with the same gesture are one undo step, if nothing else was
  recorded between them.
- **`run(..., {gesture})`** takes an id from `beginGesture`, as `set` does, for any command, native ones too.
- **Without a gesture** a run never folds.
- **`cancelGesture(ctx, gesture)`** then takes such runs back (Escape), whether or not they folded.
- **The script writes no key and no fold code.**

## 3. Design

### 3.1 The gesture of a run
- A facade `runInputsGesture(inputs, gesture)` beside `runInputsRecapture`, so `runAt` keeps its signature. An id that
  isn't from `beginGesture` is InvalidArgument, as for `setValueGesture`.
- `runAt` runs through `runUndoable` with it, at the top level and as a sub-command.
- `beginInteractive` refuses a gesture: a drag is one step already. `canRun` ignores it.
- **Not an input,** so it isn't remembered, and isn't in `lastCommand().inputs`.

### 3.2 The native wrapper
- `CommandDef::folds()`, set by a facade `commandDefFolds`.
- In `exec` the wrapper notes the gesture of the innermost record, if its def folds. Both wrapper types bind both slots.
- **`foldKey()`** is that gesture, or 0.
- **`foldFrom(next)`** takes `next` as either wrapper type, and refuses unless the def is the same and the snapshots
  agree (3.3). Then it calls `snap.foldFrom(next.snap)`.
- **Nothing can half fold:** the blocks are all there is to fold, and `BlockSnapshot::foldFrom` decides before it moves
  anything. No script code runs during a fold, so nothing can throw or call back.

### 3.3 A change made outside the history
- **The fold is refused** when a block in both runs isn't, at the start of `next`, as the head left it: a new const
  `BlockSnapshot::continuedBy(next)` compares the head's after image with `next`'s before image.
- Otherwise one undo would skip over the host's own change. `core.object.applyDelta` has the same rule
  (`ObjectChanges::foldFrom`).
- The check is the wrapper's. `BlockSnapshot::foldFrom` stays as it is: a test fixes its behaviour for this case.

### 3.4 What is refused
| Case | Answer |
|---|---|
| `folds` without `snapshotUndo`, or with `NoUndo`, `UndoBarrier` or `Interactive` | registration fails: InvalidArgument |
| `folds` and a class with `undo`, `redo`, `checkUndo` or `checkRedo` | `defineCommand` throws a TypeError (§4). The types refuse `undo` and `redo` too |
| The same as a field, or assigned in `exec` | the Adapter looks again after `exec`: the run fails, and its blocks are put back |
| A run that had sub-commands (`set`, `invoke`) | it runs and doesn't fold, as for native commands. The docs say so |
| The slots `foldKey` and `foldFrom` given to `registerForeignCommand` | Unsupported, as now; the message names `folds` |

### 3.5 What holds after a fold
- **Undo and redo:** the first before image and the last after image. `exec` doesn't run again, since the wrapper has
  a `redo` slot.
- **History ids:** the head's id stays and the serial moves (`docs/script-hosts.md`).
- **Undo groups:** a run doesn't fold across the start of a group level. It may across its end, and a group of one may
  fold into the history's head. All of this is as for native commands.
- **After an undo and a redo** the next run starts a new step.
- **The memory budget:** `push` measures the head again, and the middle images are released. The pressure test measured
  the same 6676 bytes after 10 runs and after 1010.
- **Other blocks:** a run of the same gesture on another block folds, and the step covers both. If one of them is later
  detached, undo is refused for the whole step until it is back.

### 3.6 `rerunLast` after a fold (OQ-2)
- `rerunHead` undoes the whole step and runs the last inputs once. Ten nudges by 1, then `rerunLast`, move by 1.
  Confirmed by running it with `core.object.applyDelta`, which has this fault today. For a command that sets an
  absolute value it is right.
- **Decided:**
  - `adoptBags` marks the record as folded. Both histories call it; only one calls `tryFold`;
  - `rerunHead` refuses a folded record with FailedPrecondition, for native commands too;
  - `lastCommand()` still gives it, with `folded: true`, so that "repeat last" works and a redo panel can hide.
- **A re-run has no gesture.** The next key repeat after one starts a new step.

### 3.7 WASM and N-API
Two facades with plain arguments, and no new foreign slot: nothing that only one backend does. `snapshot.test.ts` runs
on both.

## 4. Left out (OQ-3)
- **A class with its own `undo` or `redo`.** The head's JS instance has the first run's state, so its `redo` would
  repeat the first run. If a host needs it:
  - **Reaching `next`'s instance:** the wrapper holds both foreign handles. A second method of `ForeignFactory`,
    `fold(head, next)`, gets both, and the TS factory maps them to its instances and calls `head.foldFrom(next)`.
  - **All or nothing:** split `BlockSnapshot::foldFrom` into a check and a move that can't fail. Check the blocks, then
    call the script, then move the blocks.
  - **A script's `foldFrom` that returns false or throws** leaves two steps. It must not change anything before it
    throws, which coredcc can't check.
- **Plain script commands:** the same method would serve them.
- **A gesture in a text invocation** (`invoke`, a layout's command): no host has asked.

## 5. Stages
- **F1:** the gesture of `run`.
- **F2:** `folds`, with the wrapper's slots and `continuedBy`.
- **F3:** `rerunLast` and `lastCommand`.

Each with its tests and docs (`script-hosts.md`, `facades.h`, `foreign_command.h`, `embedding.md`). One branch and one
merge.

## 6. Tests
- **`test_bind_snapshot_command.cc`:**
  - ten runs of one gesture: one step, undone to the first value, redone to the last, `exec` not run again;
  - another gesture, none, another command with the same gesture, and the same command without `folds`: separate steps;
  - two blocks, the second only in the later run; a run that changed nothing;
  - refused, leaving two whole steps: a change outside the history, an attachment between the runs, a sub-command;
  - after undo and redo; in a group, at the start and the end of a level;
  - `cancelGesture` after a fold;
  - the memory after many folds, an eviction that a fold causes, `validate()`, every handle released once;
  - each refused registration.
- **`test_bind_foreign.cc`:** the refusal of the two slots stays, with its new message.
- **`test_bind_run.cc`:** a gesture that isn't from `beginGesture`; one with `beginInteractive`; a native command
  (`core.object.applyDelta` has an input of its own for this, which stays).
- **`snapshot.test.ts`** (WASM and N-API): the example of §2; `run(id, lastCommand().inputs)` after it is a new step;
  the TypeErrors, also for an `undo` that is inherited, a field, or assigned in `exec`; the types.
- **`tests/command`:** F3 for a native command, a failed `rerunHead` that puts the folded step back, and the next run.
- **Planted faults,** each of which a test must catch: the def left out of the comparison; the gesture noted without
  `folds`; `continuedBy` left out, and always false; `snap.foldFrom` not called; its refusal ignored; one wrapper type
  without the slots; the look after `exec` left out; the folded mark left out.

## 7. Claims v2 depends on
Held in v1's test, and still needed:
1. Fold slots that answer 0 change nothing, also in `UnrealHistory`.
2. A failure after the class's `exec` returned puts its blocks back (run with the fake host, not with the TS Adapter).
3. The innermost record in the wrapper's `exec` is the command's own, also as a sub-command.
4. `as<>` tells the two wrapper types apart.
5. `BlockSnapshot::foldFrom` decides before it moves anything.
6. Refusing in `rerunHead` breaks none of 15 native test programs. TS tests weren't run.

New in v2, read by the author but not tested:
7. `runUndoable` with an empty instance behaves as `run` does, so `rerunHead` and `lastCommand` accept the record.
8. A gesture on any command's record has no other effect than `cancelGesture`.
9. Equal bytes give equal chunk keys, so `continuedBy` has no false refusals when nothing changed.

## 8. Questions, answered
The owner chose the proposal of each on 2026-12-17.
- **OQ-1: who gives the key?** The host, as a gesture of `run` (proposed). Or the script, with a `foldKey(ctx)` method
  as in v1. The method lets a script choose its own key and works in text invocations. It needs an input for the
  gesture, a way to keep that input from being remembered, and rules for key types.
- **OQ-2: `rerunLast` after a fold.** Refuse for every command and flag it in `lastCommand()` (proposed, and a change for
  `core.object.applyDelta`), refuse for scripts only, or only document it.
- **OQ-3: classes with their own `undo` or `redo`, and plain script commands.** Leave out until a host asks (proposed), or
  build §4 now.

## 9. Pressure test of v1 (2026-12-17)
By a fresh-context agent, which read the code and built the native half of v1 in the worktree with throwaway tests
(clang RelWithDebInfo). Nothing in TS, WASM or N-API was run.

**v1 in short:** a `foldKey(ctx)` method, called at the end of `exec`, returned a string or a number, taken from an input
`gesture` of the command. The wrapper compared the text and returned a hash of it from its slot.

**Broke, and the answers:**
1. **Only `tryFold` uses the fold slots.** `UnrealHistory` has a copy. → The folded mark is set in `adoptBags`.
2. **Refusing to re-run breaks no documented use.** `lastCommand()` would have become undefined, and `script-hosts.md`
   says to repeat a command with its inputs. → It stays, with a flag (3.6).
3. **"Repeat last" made no step of its own:** the repeated inputs held the gesture, so the run folded. → The gesture
   isn't an input.
4. **Keys are compared exactly.** Lone surrogates became equal on the way to C++, and `0n` wasn't 0. → There are no
   script keys.
5. **A change outside the history** between two runs was folded over. → 3.3.
6. **The JS instance has no undo code.** An `undo` assigned in `exec` passed both checks. → 3.4.
7. **A command that can never fold is told so.** Not a `NoUndo` or `UndoBarrier` one. → 3.4.
8. **The planted faults are catchable.** The hash hid two of them, and one couldn't be built. → No hash; §6.

**Held by running it:** the blocks put back after a late failure; the gate and the innermost record; both wrapper types;
flat memory; handles released once; a new step after undo and redo; `rerunHead` and its fallback after a fold; that an
Optional Int input is remembered.

**The simpler design** (a gesture on `run`) came from this test. It wasn't built there.
