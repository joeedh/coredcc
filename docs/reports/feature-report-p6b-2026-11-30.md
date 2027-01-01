# Feature report: P6b's API for script hosts, 2026-11-30

- **Reviewed:** P6b steps 1 to 5 on branch `p6b-spikes` at `8067e7c`: the last-used change (`command/last_used`),
  history ids (`historyState`, `command/executor`), object types of a script host (`bind/foreign_object`,
  `bind/ts/object.ts`), and how faberforge's spike uses them.
- **Reviewer:** a fresh agent reviewed the code. The agent never saw the author's reasoning. Every finding was
  checked against the code before it was fixed. All ten were right.
- **This file:** a rewrite of the review. Each finding ends with its resolution.
- **Fixes:** in three commits after `8067e7c`: `13bd1a7` (finding 1), `58f246b` (finding 5) and `8ab90cb` (the
  rest). The documents are in the commit that adds this report. faberforge's side is on its branch
  `coredcc-spike` (see "faberforge" below).

## Summary
- **What the review didn't question:** one proxy ToolOp per coredcc record, kept in step through `historyState`;
  keys as a host's whole numbers; bounds in the object's own space.
- **What it found:**
  - kept last-used lines lost inputs once their command came back;
  - two caches of an object's bounds, one of which nothing cleared;
  - parts of the API that weren't there for a script: the host-destroyed calls, a way to hear parent and flag
    changes, a document for a host with only scripts;
  - keys and registrations that a mistake could leave in a bad state;
  - the history's transitions, which a host has to know, weren't written down, and `rerunLast` broke the rule
    that a record keeps its id.

## Findings
1. **A kept last-used line lost its inputs once its command was registered.** Lines of an unregistered command
   (an addon that is off) are kept and written back. But once the command was registered, `get` didn't see
   them, and the next run's line replaced the whole kept line, so inputs that run didn't set were lost.
   *Fixed* (`13bd1a7`):
   - A kept line is adopted the first time its command is looked up after it is registered: its inputs become
     the command's last-used values, without moving the epoch.
   - `serialize` and `unknownCommands` adopt every kept line first, so they write only lines of commands that are
     still missing.
   - *Tested:* a kept line of three inputs, a run that sets one, and the save; an alias that saves under the
     current name; `forget` of a kept line.
2. **`ForeignObject` cached bounds on top of the evaluator's cache.** The evaluator already keeps a box per
   member and drops it on a notice of positions or topology. The object's own copy was cleared only by its
   `invalidate`, so `notifyChanged` left it stale. *Fixed* (`8ab90cb`): the object asks the host each time, and
   the evaluator is the one cache.
   - A coredcc change of the object (a command that moves it) also asks again: its notice covers every aspect.
     That is documented in `foreign_object.h` and `script-hosts.md`.
   - *Tested:* natively and from TS, the box is asked once over two evaluations and picks, and again after
     `notifyChanged`, `invalidateData`, a new epoch and a move.
3. **`onHostDestroyed` and `onHostRestored` weren't bound.** A script host that deletes an object with its own
   undo (faberforge's delete) had no way to tell coredcc. *Fixed* (`8ab90cb`): the facades `blockHostDestroyed`
   and `blockHostRestored`, and `markHostDestroyed` / `markHostRestored` in TS. They push no undo, are Busy
   inside a slot, and work for any block a host owns.
4. **A second object with the same key was accepted.** The slots get only the key, so two blocks with one key
   would read and write the same host object. *Fixed* (`8ab90cb`): `newForeignObject` refuses a key in use in
   that Runtime (AlreadyExists), and the key is free again after the object's `release`.
5. **The history's transitions weren't written down, and `rerunLast` broke the id rule.** A host that follows the
   history needs to know what every transition does to `undoId` and `redoId`. `rerunLast` gave the new run a new
   id, so a host's entry for the old run no longer matched. And a host had no way to see eviction. *Fixed*
   (`58f246b`):
   - `rerunLast` keeps the record's id.
   - `historyState` has `oldestId`, the oldest record an undo can still reach (0 at a barrier).
   - `script-hosts.md` has a table of every transition, what `historyState` shows after it, and what the host
     does.
   - *Tested:* rerun, `oldestId` at a barrier and after `clearHistory`, eviction alone (`undoId` unchanged), and a
     failed undo, natively and from TS.
6. **coredcc lacked three features that a script host needs.**
   - **(a) The host didn't hear of parent, flag and lock changes.** These are coredcc's, kept by the block's
     record, so a host that draws with its own matrices drifted from coredcc after `core.object.setParent`.
     *Fixed* (`8ab90cb`): optional slots `setParent(key, parent, parentKey)`, `setFlags` and `setLocks`, called
     before each change, its undo and its redo. A throw refuses the change. faberforge's mirror uses the first
     two.
   - **(b) A host with only scripts couldn't make a document.** `coredcc.node` bound no Runtime, Library or
     history, so faberforge borrowed the test app's addon. *Fixed* (`8ab90cb`): `ScriptDocument`
     (`bind/document.h`) and `openDocument()` in TS. faberforge's addon now loads `coredcc.node` and uses it.
   - **(c) `ChannelSpec.subtype` and `unit` were plain strings.** *Fixed* (`8ab90cb`): they are the bound enums'
     unions, and `tests/wasm/enums.types.ts` checks them.
   - The keepWorld failure the step 10 Outcome left open is under "faberforge" below.
7. **Names and messages.** `newObject` didn't say what it made, and errors didn't say which facade they came
   from. *Fixed* (`8ab90cb`): `newForeignObject`, and errors that start with the facade's name
   (`registerForeignObjectType: object type 'x': ...`), in `foreign_transform.cc` too.
8. **A refused registration could leave part of itself behind.** The object type registered its model and
   provider interfaces one by one, so a refusal of the second left the first. *Fixed* (`8ab90cb`): every name is
   checked before anything is registered, and a registration after a refusal works (tested).
   - The interface client's name may stay registered after a refusal. It names nothing, and is documented as
     harmless.
9. **When `release` runs wasn't documented or tested in a session.** *Fixed* (`8ab90cb`): `script-hosts.md` lists
   when (the document closing, or the deleting command's record leaving the history by `clearHistory` or
   eviction), and that coredcc is Busy inside it. Tested natively (eviction by a smaller budget) and from TS
   (`clearHistory`, with a Busy call inside `release`).
10. **The review found several smaller problems.** *Fixed* (`8ab90cb`):
    - The gizmo's throwing-slot test now checks that the failed drag left no record: `undoId` is the earlier
      command's, and one undo goes back to before it.
    - `notifyChanged`'s doc says its notice covers every aspect, so the evaluator asks for the bounds again.
    - The interface suffixes are `constexpr`.
    - A release that fails is written to stderr once per type, not once per object; the teardown test checks it.
    - A duplicate's message now names the type: "duplicating 'o1': writePayload: the type of 'o1' (host.object)
      has no serialize and deserialize" (Unsupported). `script-hosts.md` quotes it.
    - `embedding.md` was split: the four sections for TS hosts are now `script-hosts.md`, and `embedding.md` is
      31 KB.

## faberforge
On faberforge's branch `coredcc-spike`: `aa7354b8` (the review's changes) and `e88f0523` (step 11).
- **The addon follows the fixes:** it loads `coredcc.node` and opens its document with `openDocument()`, makes
  objects with `newForeignObject`, and keeps faberforge's datagraph parent and HIDE flag in step through the
  `setParent` and `setFlags` slots. A proxy whose record was evicted says so (`oldestId`).
- **The keepWorld failure (step 10's Outcome) was shear, not a bug.** `faber.euler`'s `setWorld` solves
  local = inverse(parent) * world. With a nonuniform scale on the parent or the child, and the two rotated against
  each other, that matrix has shear, which location, Euler rotation and scale can't hold. coredcc refuses it, and
  the message says "the translation differs": faberforge's row-vector world = parent * local sends the parent's
  translation through the child's matrix, so a wrong rotation or scale shows there first. Step 10's random objects
  all have nonuniform scale.
  - *Tested:* uniform scales reparent exactly (1e-16). A reparent is refused when the parent (or the child) is
    nonuniform, and faberforge's parent edge then stays unchanged.
  - faberforge's inverse and decompose are right.
- **The gizmo missing from step 10's screenshot:** the ToolMode copied faberforge's selection to coredcc only on a
  press, so before one there was nothing to draw the gizmo on. It now does that when the mode becomes active, and
  a test checks that the gizmo draws before any press. No new screenshot was taken.

## Checks run
- `node tools/gate.mjs pre-commit --jobs 2`: passed before `13bd1a7` (native-clang-release, 176 tests).
- `node tools/gate.mjs ci --only native-clang-debug --jobs 2`: passed at `8ab90cb` (178 tests).
- `node tools/gate.mjs ci --only wasm-st-debug --jobs 2`: passed at `8ab90cb` (172 tests).
- `pnpm run typecheck` in `apps/testapp`: passed.
- faberforge: `tsgo` on the addon's program, and its four NW.js suites (`load`, `objects`, `gizmo`, `sheet`):
  9 of 9 passed at `e88f0523`.
