# P6b: integration spikes (faberforge, UberTopo, Unreal)

- Status: steps 1 to 11 implemented (2026-11-29 and 30; coredcc branch `p6b-spikes`, faberforge branch
  `coredcc-spike`), and steps 1 to 5 reviewed ([report](../reports/feature-report-p6b-2026-11-30.md)). See "Outcome" at the end. Pressure-tested 2026-11-29 and revised (the summary is under
  "Pressure test", the full record in the appendix). The owner's answers are under "Decisions (user, 2026-11-29)".
- **The owner decided to retire the UberTopo spike on 2026-12-06.** The repository no longer has
  `apps/ubertopo-spike`, `tools/ubertopo-spike.mjs` or `tools/ubertopo.json`. The last commit that has them is
  `9349aa1`. UberTopo's own adapter (`source/ubertopo/dcc/`) replaced it. What this plan says of the spike is history.
- Phase: the rest of P6 (architecture §14, "P6 — Integration"; task list row 11b). P6a, the N-API addon, is done
  (plan, [review](../reports/feature-report-napi-2026-11-28.md)).
- Depends on: P6a's addon and TS layer; the P4 Unreal spike (`apps/unreal-spike/`, passed 11 of 11 checks, P4 plan
  "U-A" and "U-B"); the naming pass's "Deferred to P6" list (naming pass, "After the review").
- Research, the build mechanics of each spike, the risk table and the pressure test's full record are in
  [the appendix](2026-11-29-p6b-integration-spikes-risks.md), cited as "appendix".

## Goals
- **faberforge** (`C:\dev\webgl-app-framework`): show that a real TS app can host coredcc. A property sheet built from a
  coredcc layout, a coredcc gizmo tool in faberforge's viewport, and faberforge's own objects seen by coredcc through
  TS implementations of coredcc's interfaces (foreign vtables).
- **UberTopo** (`C:\dev\UberTopo`): coredcc commands that delegate undo to UberTopo's `Editor<C>` journal, built and
  tested in coredcc against a pinned UberTopo commit, with UberTopo's flags and its litestl copy. Nothing in UberTopo
  changes.
- **`UnrealHistory`** (architecture §6): finish what the P4 spike left untested, so that the history half of an Unreal
  integration is known to be correct, not just feasible.
- **The naming pass's deferrals:** settle each one, here or elsewhere.
- Put into coredcc what the spikes need of it, each piece gated and tested on its own: a foreign object type, a way
  for a script host to follow coredcc's history, an optional `finishInteractive` command slot, and a CMake option for
  hosts that supply litestl.

## Non-goals
- The Unreal plugin proper, `MayaHistory`, and Python (architecture §14, "Deferred").
- UberTopo's own adapter (`source/ubertopo/dcc/`) and its editor changes (ids, generations, `release`). Those are
  UberTopo's plan, `C:\dev\UberTopo\docs\plans\2026-11-29-delegated-undo.md` (draft v3, at UberTopo `0175d8a`),
  owned by its own session. This plan feeds it; it doesn't implement it.
- Shipping anything in faberforge. The spike is a branch in a sibling worktree. It is never merged into faberforge's
  master and never pushed.
- faberforge on the WASM backend, and faberforge with sculptcore loaded (open questions 3 and 2).
- Fixing the N-API nesting depth (about 40 KB of V8 stack per level). See "Tracked, not fixed".
- Putting any spike into the gates or CI. Each runs from its own tool, as the Unreal spike does.

## Key decisions
1. **The faberforge spike lives in a sibling worktree of faberforge,** `C:\dev\webgl-app-framework-coredcc-spike` on
   branch `coredcc-spike`, made with faberforge's own `tools/new-worktree.mjs`. It is a faberforge addon
   (`addons/builtin/coredcc/`) in a new distribution based on `faber-leaf-core`, which loads no sculptcore. Reasons:
   - The spike's code is faberforge code: a ToolMode, an Editor, scene objects, and registration through the addon
     hook (`register(api)`). faberforge's import rules (`@framework/api`, no module-scope registration, the
     dependency-cruiser layer check) only hold for code inside its tree.
   - coredcc importing faberforge would pull in its app state, path.ux, its esbuild aliases and its tsconfig paths,
     and coredcc's test app would become a second faberforge build to keep working.
   - faberforge's NW.js harness (`nwjs/launch.mjs`, `nwjs/cdp.mjs`, `--headless`, `--eval`) is what tests the spike.
   - `faber-leaf-core` is faberforge's CI lane without sculptcore, so the worktree needs no sculptcore build, and the
     question of two native addons in one NW.js process (sculptcore's and coredcc's) is left for later.
   - faberforge's master has untracked work and other sessions' worktrees. A worktree of its own touches none of it.
   - What coredcc itself needs comes back as coredcc commits on master, with coredcc tests (steps 1 to 5).
2. **The UberTopo spike lives in coredcc** (the user's decision), as `apps/ubertopo-spike/` and
   `tools/ubertopo-spike.mjs`, and reads UberTopo only:
   - The tool clones UberTopo at a pinned commit (`tools/ubertopo.json`) into `build/ubertopo-spike/src` with
     `git clone --no-hardlinks`, so UberTopo's uncommitted work and its session's later commits can't change a run.
   - The spike is a top-level CMake project. It adds the clone's root CMakeLists, so UberTopo's FP flags apply to
     UberTopo's directory tree (its litestl included), and its litestl comes from the clone. Then it adds coredcc,
     which takes the host's litestl (`if(NOT TARGET util)`). This is the host layout of architecture §3, with UberTopo
     as the host. The pressure test configured exactly this, with clang-cl and cl (appendix).
   - It builds against UberTopo's API as it is today. Transaction identity uses labels and journal positions, and
     every place where that isn't enough is recorded as a requirement on UberTopo's plan (its S1).
3. **`UnrealHistory` stays in `apps/unreal-spike/`.** P6b adds the missing tests and fixes what they find. Moving
   it into a reusable Unreal plugin is the plugin proper, which stays deferred (open question 9).
4. **Two coredcc features come from UberTopo's plan and land here first**, because both are coredcc changes that its
   plan asks coredcc for: the optional `finishInteractive` command slot (its §3.5, stage S2) and
   `COREDCC_LITESTL_SYSTEM` (its §4, stage S0).
5. **TS can implement a whole object type** (`defineObjectType`): a block type whose data, transform channels and
   bounds belong to a script. Today TS can implement commands, tools, brushes, node types and transform models, but
   not a block type or its `Transformable` or `Spatial`. That is the "TS object implemented through foreign vtables"
   the architecture asks of the faberforge spike.
6. **A script host follows coredcc's history through a record identity and a change serial** (step 4). TS today has
   only `canUndo`, `canRedo` and `lastCommandId`, which can't tell one record from the next, and folding merges runs
   into one record. faberforge's undo needs to know when a record was pushed, folded into or taken off.

## Design

### Foreign object types (step 5)
- **What it is:** `defineObjectType(ctx, spec)` registers a block type `<ns>.<name>` whose objects are a host's
  script objects. Each block's data is a small C++ record holding a key, and the script keeps a map from key to its
  own object. The pattern is `foreign_transform.cc`'s: one script object per type, which gets the key as an argument.
- **Slots of the spec:**
  - `read(key, channels)` and `writeChannels(key, channels)`: `Transformable`'s required pair. The channels are those
    of the type's transform type, which may itself be a TS one (`defineTransformType`).
  - `localBounds(key)`, optional: the bounds of the object's data **in its own space**, untransformed. coredcc applies
    the world matrix itself (`scene/evaluator.cc:680`). With it the object is in `SceneBvh` and can be picked by its
    box; `closestElements` answers nothing in the spike.
  - `setFlags`, `setLocks`, `setParentId`, optional, as in `Transformable`.
  - `release(key)`: when the block is destroyed for good.
- **A C++ shim implements the interfaces,** and forwards to the script. `BlockProvider`, `Transformable`, `Spatial`
  and `Invalidation` are registered for the type by name (`registerImpl<Spatial, BoxShape>(rt, "testapp.Box")` is the
  C++ example, `testapp/boxes.cc:135`). No IfaceRef crosses to the script, so nothing new has to be marshalled.
  `Invalidation` is there so that bounds are kept between evaluations; the host calls `invalidateData` when its
  geometry changes (`embedding.md`, "Objects and geometry of a host").
- **Inside a slot,** everything that takes a Context is Busy, as for transform models (`foreign_transform.h:6-8`). A
  host whose own change listeners call coredcc (faberforge mirrors its own translate) must guard against its
  `writeChannels` re-entering it.
- **Objects are host objects:** `newObject(ctx, type, key)` makes the block. The type has no `serialize` slot and
  says `BlockStorage::Unspecified`, so a save of a library holding one fails and names the type
  (`lib/registry.h:64-72`). The host saves them and calls `onHostDestroyed` / `onHostRestored`.
- **Threads:** foreign slots are thread-affine. The scene evaluator reads each object's bounds on the calling thread
  (`SceneEvaluator::boundsOf`, `scene/evaluator.cc:267`), and `SceneBvh` builds from those boxes, so no slot of the
  shim runs on a worker.

### History identity for script hosts (step 4)
- `historyState(ctx)`: `{serial, undoId, redoId}`. `serial` moves on every push, fold, undo, redo, pop and clear.
  `undoId` and `redoId` are the ids of the records an undo or a redo would act on, or 0. A record's id is given at its
  push and kept through folds, undo and redo.
- `LinearHistory` gives the ids. Another `UndoHistory` may report 0, which a host reads as "can't follow".
- It is what faberforge's proxy ToolOps need: after a command, a new `undoId` means one new proxy; the same id with a
  new serial means a fold, and no new proxy. A proxy's undo checks that `undoId` is its own before calling coredcc's
  undo, and refuses (and reports) otherwise.

### `finishInteractive` (step 2)
- An optional `Command` slot, `finishInteractive(ctx) -> Status`. `CommandExecutor::commit` calls it after taking the
  live phase's sticky error and before it pushes the record, inside the same slot and bag scopes as the other slots.
  If `finishInteractive` fails (or leaves a sticky error), `commit` cancels the command and returns the error.
- The foreign command shim gets it as an optional slot name; `ScriptCommand` gets `finishInteractive?`, and the TS
  adapter adds it to the slot list (`bind/ts/index.ts`), as for `redo`.
- It is the slot UberTopo's plan asks for (its §3.5), so that a drag can commit the editor's open transaction.
  UberTopo's OQ-5 (call it for every command) is answered "no": nothing needs it, and `exec` can finish its own work.

### `COREDCC_LITESTL_SYSTEM` (step 3)
- On by default, which is what happens today. When off, coredcc doesn't set `SYSTEM` on a host's litestl targets.
- It only means something when a host supplied litestl. When coredcc adds its own (`extern/litestl`, added `SYSTEM`
  by `add_subdirectory`), the option is ignored.
- UberTopo's litestl targets export UberTopo's `source/`, so with `SYSTEM` on every UberTopo header is a system header
  in every target that links them, and its warnings disappear (UberTopo's plan §4; confirmed by the pressure test).
- With it off, coredcc's `/W4` sees litestl's header warnings (`-Wreorder-ctor`, `-Wsign-compare` and others, seen in
  `executor.cc`). So a host that supplies litestl and turns the option off must leave `COREDCC_WERROR` off, and
  configuring refuses the combination.

### The UberTopo adapter (steps 6 and 7)
- **Block type `ubertopo.Complex`,** owned by coredcc, so its data never moves. The data holds a `Complex<double>`, its
  `Journal<double>`, an `Editor<double>` over both, and the adapter's own state.
- **`EditCommand`** implements `Command`'s slots directly, as UberTopo's plan §3.3 does. The spike has three:
  `ubertopo.vertex.new`, `ubertopo.vertex.move` (interactive) and `ubertopo.regions.rebuild` (a barrier).
- **Identity without ids.** `Editor::begin(label)` keeps its label through undo and redo
  (`editor_impl_txn.h:368`, `:412`). A command labels its transaction with a unique token and records the position it
  landed at. It compares `undo_count()` before and after: some commits push nothing (an empty commit, a drag that
  didn't move, a `compact` with nothing to do), and then the command has no transaction and does nothing on undo and
  redo. Before an undo, the top transaction must have both the token and the position. Barriers can't carry a token
  (`run_barrier` labels them `"rebuild_regions"` or `"compact"`), so for them only the position is checked, which
  can't tell a barrier from another one at the same position after a `clear()`.
- **A refused undo drops history.** The slot sets a sticky error and changes nothing in the complex, and
  `LinearHistory` then drops that command and everything after it (`command/executor.h:150-151`). The tests expect it.
- **What today's API can't do,** and the spike records rather than works around:
  - Release one transaction. `Journal` has only `clear()`, so a record's `discard` frees nothing, and the journal grows
    past what coredcc's budget believes. `byteSize` is an estimate from the `Txn`'s public fields (`txn(i)`): its log,
    its ops and its snapshot. Eviction then happens, and the journal doesn't shrink; the report shows both sizes.
  - Check a redo before it runs. `undone_` is private, so the redo is checked after it ran, and undone if it isn't
    the command's.
  - Notice a `clear()` followed by new commits that reach the same position (the barrier case above).
- **Interactive commands** follow UberTopo's §3.4: `exec` opens the outer transaction, each update runs a savepoint,
  `finishInteractive` commits both and checks `depth() == 0`, and `cancel` rolls back to depth 0.
- **The oracle** is UberTopo's §5 S3 one: for each complex, the state at the last journal clear and the list of
  commands coredcc considers applied since then. After each step, `content_hash` of the complex equals a replay of
  that list from that state. An outside write or a host commit is applied to the model as the event it is, and the
  clear it causes moves the model's start.

### UnrealHistory (step 8) and faberforge (steps 9 to 12)
The design of both is in the appendix ("Design: UnrealHistory" and "Design: faberforge"). In short:
- **UnrealHistory:** two faults to fix (a failed undo or redo must expire every newer change; with two Libraries, one
  history's `undo` must refuse when UE's top is the other's), four untested cases to test, and architecture §6
  corrected: a gesture's transaction is the ITF adapter's, not the history's.
- **faberforge:** the addon loads a copy of `coredcc.node` from a build of its own, has its own tsconfig program,
  mirrors `SceneObject`s as `faber.object` with a TS transform type `faber.euler`, forwards events from a ToolMode to
  coredcc's tools, draws the DrawList through faberforge's WebGPU overlay, keeps one proxy ToolOp per coredcc record
  through `historyState`, and shows a coredcc layout with path.ux's widgets through a `ModelInterface`.

### The naming pass's deferrals
| Item | Where | Why |
|---|---|---|
| How `coredcc::` facade names map to N-API exports | Done in P6a | The addon exports only the backend surface; the registered name is the key on both backends. `naming.md` says so (finding 24, closed) |
| A last-used line whose command is gone is skipped, and lost at the next save | P6b step 1 | faberforge addons can be turned off, and then their commands are gone. Keep such lines and write them back, unless the command (or what its alias names) has been registered since; report them |
| `SceneResults.status` crosses as `number[]` | P6b step 1 | Type it with the generated `EvalStatus`. The numbers stay: one per place, read per frame |
| `PropKind`, `PropSubtype`, `UnitFamily`, `LayoutSeverity` cross as strings | P6b step 1 | The strings stay (readable in a layout and a log). The four enums are bound, so the generated TS has them, and each string field gets a union that a type-level test checks against its enum. `PathKind` and `LayoutIssue.severity` have unions already; `subtype` and `unit` don't |
| TS string unions `DepthMode`, `ShapeKind`, `ModalResult` share names with generated enums | `naming.md` only | The generated enums are internal to the TS layer, which imports them under an alias (`drawlist.ts:6`, `tool.ts:25`). A host sees only the unions. The rule is written down; nothing is renamed unless the faberforge spike needs a generated one |

## Risks
The appendix has the table (R1 to R16). In short:
- **R1, foreign object types:** every answer is a script call, and the evaluator and picking call them per object.
  `Invalidation` keeps bounds between evaluations; step 5 measures the rest.
- **R3, faberforge's build:** its typecheck and layer check may still refuse the addon's program. The pressure test
  showed the copy fallback doesn't help, since the TS itself is what `es6` refuses.
- **R4, two undo stacks:** solved for commands the addon runs, through `historyState`; a coredcc command run behind
  the addon's back is refused by the proxy and counted.
- **R10, identity by label:** the barrier ABA case after `clear()` is undetectable with today's API.
- **R15, Unreal with two Libraries:** fixed in step 8.

## Steps
Each step is one or more commits. Steps 1 to 5 change coredcc's library and pass the pre-commit gate and CI. Steps 6
to 12 are spikes, run by their own tools, outside the gates; their coredcc commits (tools, `apps/`, documents) still
pass the pre-commit gate, which doesn't build them. faberforge's commits stay on its worktree branch.

1. **The naming leftovers.**
   - `LastUsedStore::load` keeps each line whose command isn't registered, as text, once per command (a later line for
     the same command replaces an earlier one). `serialize` writes the kept lines after its own, leaving out any whose
     command, directly or through an alias, is registered by then: the store's own value is newer. `unknownCommands()`
     lists them. A kept line is read for real at the next `load` after its command is back.
   - Bind `PropKind`, `PropSubtype`, `UnitFamily` and `LayoutSeverity` as enums (the generated surface grows by four
     files); unions for `subtype` and `unit`; `SceneResults.status: EvalStatus[]`; a type-level test in `tests/wasm/`
     that fails to type-check if a union and its enum differ.
   - `naming.md`: the unions-versus-generated-enums rule.
   - Tests, in `tests/command/test_command_values.cc`, where the last-used tests are: unknown lines survive a load and
     a save, in order; a second `load` of the same text doesn't duplicate them; a command registered after the load,
     then run with a new value, saves only the new value (the pressure test's scenario 1); an alias added after the
     load does the same. The type test runs in `spike_ts` and `spike_napi`.
2. **`finishInteractive`.** *Done by UberTopo's session, coredcc PR #2 (`bd28734`).* It matches this step: the slot
   runs in `commit` after the live phase's sticky-error check and before `byteSize` and the push, under the slot and
   bag scopes; a failure cancels. Tests: `test_command_finish.cc`, `test_bind_foreign`, `ui.test.ts`. Left for P6b:
   the TS case on the N-API backend, and one `unreal-spike.mjs` run, both folded into step 8.
   - The slot, the executor call (under the slot and bag scopes, collecting its sticky error), the foreign slot name,
     `ScriptCommand.finishInteractive?` and the adapter's slot list.
   - Tests, in a new `tests/command/test_command_finish_interactive.cc`: called once at commit and never at cancel,
     undo, redo or for a non-interactive command; when it fails (or sets a sticky error), the command is cancelled,
     `commit` returns the error, no record is left, and the command's `undo` has run; a sticky error from the live
     phase still cancels without calling it. In `tests/wasm/spike.test.ts`: a TS command with the slot, on both
     backends.
   - Then `node tools/unreal-spike.mjs` once, to check nothing changed for the ITF adapter.
3. **`COREDCC_LITESTL_SYSTEM`.** *Done by UberTopo's session, coredcc PR #1 (`3726e96`), differently:* the option
   (default ON) has no refusal; with it OFF, litestl's header warnings show in coredcc's translation units, and the
   docs say that is harmless only while `/WX` is off. It also configures the benchmarks only at top level. It was
   tested from UberTopo (`compile_commands.json`, 228 tests on both compilers), not by a ctest here.
   `embedding.md`'s FP sentence is corrected (2026-11-29). The configure-only ctest below moves to step 6, where the
   UberTopo spike exercises the option anyway; whether OFF with `COREDCC_WERROR` should refuse is decided there.
   The original text of this step follows.
   - The option, the refusal, and `embedding.md`'s "Host build flags" (which also gets corrected: coredcc does set one
     FP flag, `-ffp-contract=off` on `bvh/kernels.cc`, `source/coredcc/bvh/CMakeLists.txt:10-18`).
   - Test: a configure-only ctest, `host_litestl_config`, that configures a tiny host project in `tests/host/` (it adds
     litestl itself, then coredcc). With the option off and `COREDCC_WERROR` on, configuring must fail with the
     message; with `COREDCC_WERROR` off it must succeed. It runs CMake only, in a few seconds.
4. **History identity.**
   - Record ids and the serial in `LinearHistory`; `historyState` as a facade and in the TS layer.
   - Tests, native and in `spike.test.ts`: ids are kept through undo and redo; a fold keeps the id and moves the
     serial; `popHead`, `rerunHead`, redo truncation and `clear` each move the serial and give the expected ids; a
     history that doesn't give ids reports 0.
5. **Foreign object types.**
   - `bind/foreign_object.{h,cc}`: the shim and the facades (`registerForeignObjectType`, `newObject`); `defineObjectType`
     and `newObject` in the TS layer.
   - Tests in a new `tests/wasm/object.test.ts`, on both backends:
     - define a type and its TS transform type, make three objects in a scene, `evaluateScene`; their world matrices
       equal the TS model's;
     - `core.object.applyDelta`, undo and redo write the script's object each time;
     - the transform gizmo dragged with `sendToolEvent` moves a script object, and undo puts it back;
     - an object at (10, 0, 0) with a unit box is picked at its center and not at (20, 0, 0) (local bounds);
     - bounds are asked once over two evaluations, and again after `invalidateData`;
     - a coredcc call from inside `writeChannels` is Busy;
     - a save of a library holding one fails and names the type;
     - dropping the objects and the type releases each key once; at Node exit, once in P6a's `sessions` teardown mode
       and zero times, with no crash, in `finalizers` mode;
     - a slot that throws gives a Status, not a crash, and the drag is cancelled.
   - Measure: `evaluateScene` and a pick over 1,000 script objects, against 1,000 C++ boxes. Record both here.
6. **The UberTopo spike builds.**
   - `tools/ubertopo.json` (the pin: UberTopo `0175d8a`, whose litestl gitlink is `c88ed58`, coredcc's own pin),
     `tools/ubertopo-spike.mjs`, `apps/ubertopo-spike/CMakeLists.txt`. The tool's steps:
     1. check free memory (6 GB or wait) and take `--jobs 2` by default;
     2. check that the pin is still reachable in UberTopo; clone or update the clone at the pin; fill its
        `source/litestl` from coredcc's `extern/litestl` when the commits are equal, else refuse unless
        `--fetch-litestl` fetches UberTopo's from GitHub;
     3. configure with clang-cl and Ninja, build named targets only, run the spike's ctests, write
        `build/ubertopo-spike/report.txt`.
   - The project: `enable_testing()`; `BUILD_TESTING` and `UT_LITESTL_TESTS` off before adding the clone
     `EXCLUDE_FROM_ALL`; coredcc `EXCLUDE_FROM_ALL` too, with `COREDCC_BUILD_TESTS` on so its tests can be built by
     name; then the spike's library, linked to `ubertopo_topo` and coredcc.
   - The report:
     - **UberTopo's S0 checks,** by compiling, not by reading flags: a warning probe header in the clone's
       `ubertopo/` tree, included from a spike TU, warns with `COREDCC_LITESTL_SYSTEM` off and is silent with it on.
       (Include flags differ by compiler, `/external:I` or `-imsvc`, and UberTopo's `source/` always also appears as a
       plain `-I` from the ubertopo targets, so a grep of `compile_commands.json` can't answer it.)
     - **coredcc's tests under UberTopo's flags:** `test_command_*`, `test_lib_*` and `test_scene_eval` built and run.
     - **FP:** the flags each group of TUs gets (UberTopo's, its litestl's, coredcc's, the spike's through `attr`),
       and that nothing has `/arch:`, `-mfma` or `-march`.
   - Testable: a ctest that makes a `Complex<double>` with the builder, runs one `Editor` transaction, and makes a
     coredcc Runtime in the same binary.
7. **The UberTopo adapter on today's API.**
   - The block type, the three commands, the oracle (see "Design").
   - Tests, each named for the row of UberTopo's §3.6 table it exercises:
     - object moves (`core.object.applyDelta`) interleaved with complex edits, undone and redone in any order;
     - a drag committed, a drag cancelled and a drag that didn't move, with `depth() == 0` after each, and an undo
       after the last that undoes the command before it;
     - an undo after an outside write (`JournalStale`): the command fails with an error that names it, the history
       drops it and what came after, and the oracle (started again at the clear) agrees with the complex;
     - a host's commit without a command, then undo: the label check refuses, the complex doesn't change, the history
       drops the command;
     - `LinearHistory::clear()`, a `NoUndo` command, a small memory budget that evicts: the journal is not released
       (today's API); the report records its size against what coredcc's budget says;
     - the barrier ABA case: expected to fail, and kept as a failing check marked for UberTopo's generations.
   - The report lists each of UberTopo's §3.2 mechanisms as "needed, shown by test X" or "not needed by the spike".
8. **UnrealHistory, finished.**
   - Fix the two faults (see "Design"). New automation tests in `HistoryTests.cpp`:
     - S12: commands A, B, C; undo C; an undo of B that fails expires B and C, and UE's redo then does nothing of
       coredcc's. The same for a failed redo.
     - S13: two Libraries; A's `undo()` with B's change on top refuses and changes nothing; UE's undo undoes B.
     - S14: the Runtime destroyed before UE's buffer, then undo, redo and `Reset`.
     - S15: UE's own eviction with a small `MaxMemory`, checked after the next transaction ends.
     - S16: `finishInteractive` failing inside the adapter's transaction: no coredcc change is stored, and the empty
       transaction UE closes undoes to nothing.
   - Re-run `node tools/unreal-spike.mjs`; all checks pass. Architecture §6's host-adapter bullet corrected.
9. **faberforge: the worktree and loading.**
   - `node tools/new-worktree.mjs coredcc-spike --no-emsdk --build-jobs 2` in faberforge.
   - The addon `addons/builtin/coredcc/` (faberforge's checklist, `documentation/addons.md`), `sync.mjs`, its tsconfig
     program, a distribution `faber-leaf-coredcc` (`faber-leaf-core` plus the addon), the aliases.
   - Tests (faberforge's NW.js harness, headless): the app boots; the addon's `api.has('coredcc')` holds; an `--eval`
     reads coredcc's `Status` text and a facade's result; the addon's typecheck passes.
10. **faberforge: objects and the gizmo tool.**
    - `faber.object` and `faber.euler`; the selection copy; the ToolMode; the DrawList's drawing; the proxy ToolOps.
    - Tests: for 100 random objects (all six Euler orders, nonuniform scale, parents), coredcc's world matrix equals
      faberforge's within 1e-9. A pick at a moved object finds it. A drag on the X arrow moves the selected object by
      the expected amount, and faberforge's undo puts it back through coredcc's history (its `undoId` moves); redo
      moves it again. Three nudges that fold make one proxy. A faberforge op (its own translate) between two coredcc
      drags undoes in order. A screenshot over CDP shows the gizmo, in a visible window if the headless one doesn't
      draw WebGPU.
11. **faberforge: the property sheet.**
    - The editor, the layout (location, rotation, scale of the active object; one enum; one command button), the
      `ModelInterface` or its fallback.
    - Tests: a widget's edit moves the object and shows coredcc's unit text; it adds exactly one entry to faberforge's
      tool stack, the proxy, and faberforge's undo restores the value through it; a gizmo drag updates the sheet
      through `flushChanges`; the command button runs and undoes.
12. **Documents and the review.**
    - `embedding.md`: "Objects of a script host" (step 5) and following coredcc's history (step 4), the UberTopo
      section (the build and what step 7 found), the Unreal section (step 8); `modules.md` (`bind/foreign_object`);
      `naming.md`; `debugging.md` for whatever took effort; architecture §6 and §14; the task list; `docs/index.md`.
    - A feature review of steps 1 to 5's API (`defineObjectType`, `historyState`, `finishInteractive`, the last-used
      change), as the task list's "Feature reviews" says.
    - A summary for UberTopo's session of what step 7 found, written into this plan's Outcome. The user decides
      whether to pass it on. Nothing is written into UberTopo.

## Tests
- **Native (C++):** `test_command_values` (last-used lines), `test_command_finish_interactive` (new), history ids in
  `test_command_history`, the foreign object shim's C++ half in `tests/bind/test_bind_foreign.cc`, and the
  configure-only `host_litestl_config`.
- **TS on both backends** (`spike_ts`, `spike_napi`): `object.test.ts`, the `finishInteractive` and `historyState`
  tests, the type test.
- **UberTopo spike:** its ctests and a subset of coredcc's, built and run by `tools/ubertopo-spike.mjs`; not in the
  gates.
- **Unreal:** `tools/unreal-spike.mjs` runs steps S1 to S16. The gates do not run them.
- **faberforge:** its NW.js harness in the worktree; not in either repo's gates.
- **Not tested:** faberforge with sculptcore, faberforge in a browser (WASM), UberTopo's own adapter, the Unreal plugin.

## Gates and CI
- Steps 1 to 5 add native tests and TS tests to suites the gates already run, and one configure-only ctest. Nothing
  new is needed in `gate.mjs` or the workflow. CI time grows by the new tests only (about 10 to 20 seconds per job).
- The spike tools are local. Each checks free memory first and defaults to 2 jobs.

## Tracked, not fixed
- **N-API nesting uses about 40 KB of V8 stack per level** (P6a, step 4), so 22 levels fit in a Debug build, short of
  `kMaxNesting` (32). Debug and RelWithDebInfo differ little (22 against 25), which points at large frames rather
  than unoptimized code. A cheap first look: compile coredcc with clang's `-Wframe-larger-than=4096` and list the
  frames on the path `runAt` → executor → foreign dispatch. That is a task of its own after P6b, unless the faberforge
  spike nests script commands (it isn't planned to).

## Documentation
See step 12.

## Exit criteria
- Steps 1 to 5 are on master with their tests, through the pre-commit gate and CI.
- The UberTopo report says, for each of UberTopo's mechanisms, whether the spike needed it, with the test, and gives
  UberTopo's S0 results.
- Unreal S1 to S16 pass.
- In faberforge's worktree: a gizmo drag, its undo and redo, and a property sheet edit, each tested headless.
- The feature review is done, and the documents are updated.

## Open questions for the owner
1. **Where the faberforge spike lives: a sibling worktree of faberforge** (`C:\dev\webgl-app-framework-coredcc-spike`,
   never merged, never pushed). Recommended, for the reasons in key decision 1. The alternative, coredcc's test app
   importing faberforge, means bundling faberforge's app state and path.ux into coredcc, outside faberforge's import
   rules.
2. **faberforge without sculptcore (`faber-leaf-core` plus the addon).** Recommended: no sculptcore build in the
   worktree, and one native addon in the process. A spike with sculptcore loaded beside coredcc is a later check.
3. **Should the spike run on the native (N-API) backend only?** I recommend yes, because faberforge's desktop shell is
   NW.js and P6a made the addon for NW.js. The WASM backend is the same TS layer, so a browser run is a small
   follow-up.
4. **faberforge's undo: a proxy ToolOp per coredcc record, kept in step through `historyState`.** Recommended: a small
   coredcc API (step 4) that any script host can use. The alternative, an `UndoHistory` that a script implements,
   makes faberforge's stack the only one, but needs a C++ adapter for a class that isn't an interface, and re-entrant
   calls from faberforge's undo into coredcc's executor.
5. **The property sheet through a path.ux `ModelInterface` composed into faberforge's `DataAPI`, with a callback
   fallback.** Recommended: it shows whether path.ux's widgets can be coredcc's TS frontend. The alternative, the test
   app's DOM panel inside a faberforge editor, is quicker but tests nothing new.
6. **UberTopo from a clone at a pinned commit.** Recommended: UberTopo's working tree has uncommitted work and its
   own session. Building from the live tree would change under the spike.
7. **Should the adapter use today's UberTopo API, with label tokens and positions?** I recommend yes. An adapter on
   that API needs nothing from UberTopo, and the things the adapter can't do give UberTopo the evidence that its S1
   needs. Waiting for S1 would block on another session's work.
8. **`finishInteractive` and `COREDCC_LITESTL_SYSTEM` in coredcc now.** Recommended: both are asked for by UberTopo's
   plan, both are small, and the spike needs the first.
9. **UnrealHistory stays in the spike project.** Recommended: the plugin proper is deferred, and a plugin with only the
   history would be a layout decision without a user. The files are already self-contained.
10. **The naming deferrals as in the table,** including binding the four enums. Recommended. The alternative to
    binding them is a runtime check of the strings, which catches drift only when the test runs, not when it compiles.
11. **Should all three spikes share one plan and one task-list row?** I recommend yes, because the three spikes share
    steps 1 to 5. The architecture's names P6c and P6d are dropped.

## Decisions (user, 2026-11-29)
"Go with the plan's recommendation" on all eleven open questions above.
- The faberforge spike lives in a sibling worktree of faberforge, never merged or pushed.
- faberforge runs without sculptcore (`faber-leaf-core` plus the addon).
- Native (N-API) only.
- faberforge's undo keeps a proxy ToolOp per coredcc record, in step through `historyState`.
- The property sheet goes through a path.ux `ModelInterface`, with a callback fallback.
- UberTopo is built from a clone at a pinned commit.
- The adapter uses today's UberTopo API, with label tokens and positions.
- `finishInteractive` and `COREDCC_LITESTL_SYSTEM` land in coredcc now (done, PRs #2 and #1).
- UnrealHistory stays in the spike project.
- The naming deferrals go as in the table, including binding the four enums.
- One plan and one task-list row for all three spikes; the names P6c and P6d are dropped.

## Pressure test
A fresh agent did the pressure test on 2026-11-29. The agent saw the plan and the three repositories, but did not see
the author's reasoning. It read the code and built one experiment: UberTopo cloned at `0175d8a` with coredcc's
litestl, in a top-level project laid out as step 6 says, configured with clang-cl and cl, a few TUs compiled, and a
warning probe in the clone. The full record, claim by claim, with its failing scenarios, is in the appendix ("Pressure
test record").
- **Survived:** the UberTopo build layout (one litestl, the host path, `SYSTEM` hiding and showing UberTopo's warnings,
  coredcc compiling with exceptions and RTTI on); no FMA anywhere on Windows; UberTopo's labels through undo and redo;
  bounds read on the calling thread; `finishInteractive`'s place in `commit`; faberforge's worktree tool,
  `faber-leaf-core` and matrix order; open questions 1, 2, 3, 6, 7, 8, 9 and 11.
- **Broke, most important first, each with the change made:**
  - faberforge's undo proxies had no coredcc API to follow records by: new step 4, `historyState`.
  - `localBounds` as faberforge's world box would be transformed twice: local bounds, and a pick test.
  - faberforge's `es6` TS program refuses coredcc's TS, and `@litestl/typescript-runtime` resolved to sculptcore's older
    litestl: an own tsconfig program and an explicit alias.
  - Loading the gates' `coredcc.node` would lock it against the pre-commit gate: `sync.mjs` and a build of the spike's own.
  - Kept last-used lines could overwrite newer values: one per command, dropped at save once the command is back.
  - The four enums aren't bound, so the type test had nothing to check against: step 1 binds them.
  - The report's include and FP checks were wrong (`-imsvc`, a plain `-I` always present, `bvh/kernels.cc`'s
    `-ffp-contract=off`): a compiled warning probe decides, and `embedding.md` is corrected.
  - The spike would have built all of coredcc, and UberTopo's S0 wants coredcc's tests: named targets and a subset.
  - Empty commits push no transaction; the oracle ignored clears; a refused undo drops history; `byteSize` 0 made a
    test vacuous: `undo_count()` compared, UberTopo's oracle wording, an estimate.
  - UnrealHistory expired only the failed change, and two Libraries could undo each other's commands: two fixes, S12
    and S13.
  - Smaller: no refusing `serialize` slot (`Unspecified` storage instead); `Invalidation` in the shim; the re-entrancy
    rule; zero `release` calls in finalizer mode; a configure-only test for step 3; the second-`require` test dropped;
    `finishInteractive` on `ScriptCommand` and in the slot scopes; path.ux's own `DataPathSetOp` turned off.
- **Left open:** whether WebGPU draws in faberforge's hidden window, and whether path.ux's `ResolvePathResult` can be
  filled from coredcc's meta.

## Outcome
### What each step did
| Step | Commits | Result |
|---|---|---|
| 1 | `b95caae` | Kept last-used lines; PropKind, PropSubtype, UnitFamily and LayoutSeverity bound; TS unions and a type test |
| 4 | `068281f` | `historyState`; ids through fold, undo, redo, `popHead`, `rerunHead`, truncation, eviction and `clear` |
| 5 | `bef9820`, `eea3e2e` | `defineObjectType`; `object.test.ts` on both backends; `test_bind_object` |
| 6, 7 | `be14e17` | `apps/ubertopo-spike`, `tools/ubertopo-spike.mjs`; the configure refusal and `host_litestl_config_werror_*` |
| 8 | `143d10c` | UnrealHistory's two faults fixed; S12 to S16; `unreal-spike.mjs` passes 16 of 16 |
| 9 | faberforge `143e9ac9` | The addon loads coredcc in faberforge's app; the boot test passes |
| 10 | faberforge `54ada8fc` | `faber.object` and `faber.euler`, the proxy ToolOps, the ToolMode `coredcc.transform` |

Steps 2 and 3 were coredcc PRs #2 and #1. What they left is done: the TS `finishInteractive` case runs on N-API (it
is in `ui.test.ts`, which `spike_napi` runs), and `unreal-spike.mjs` passed with the slot in use (S16).

### Checks
- `node tools/gate.mjs pre-commit --jobs 2` passed before each code commit (174 to 176 tests).
- CI mode, one preset at a time, after step 5:
  - `native-clang-debug` passed (176 tests).
  - `wasm-st-debug` failed once. `object.test.ts` expected releases at exit, which WASM never makes because it has
    no exit listener. Fixed in `eea3e2e`, after which `spike_ts` passed.
  - `apps/testapp`'s `pnpm run typecheck` passed.
- The spikes ran outside the gates:
  - `tools/ubertopo-spike.mjs`: 34 of 34 tests;
  - `tools/unreal-spike.mjs`: 16 of 16;
  - faberforge's `addons/builtin/coredcc/tests/` (`load`, `objects`, `gizmo`): 5 of 5.

### Deviations
- **Last-used (step 1):** a kept line is dropped at save only when the store has values of its own for that command,
  found through an alias too. Otherwise it is written back, and read again at the next load.
- **Foreign objects (step 5):**
  - `setFlags`, `setLocks` and `setParentId` are kept by the C++ record, not passed to the script.
  - `release` and `localBounds` are optional slots.
  - `notifyChanged` now also invalidates the block's kept data (its Invalidation). Without that, bounds stayed old
    after a host changed its geometry.
  - The C++ test is a new `tests/bind/test_bind_object.cc`, not part of `test_bind_foreign.cc`.
  - A throwing `writeChannels` during `updateDrag` returns the error, and the executor doesn't cancel. The built-in
    tools do cancel, so the test drives the gizmo tool.
- **History ids (step 4):** a `rerunHead` that works gives a new id; one that fails keeps the old one.
- **`COREDCC_LITESTL_SYSTEM` (step 6, left open by step 3):** OFF with `COREDCC_WERROR` ON now refuses at configure.
  The spike measured it before the refusal existed: `coredcc_command` failed with 26 errors in litestl's headers.
  The configure-only tests are `host_litestl_config_werror_ON` and `_OFF`, over `tests/host/`.
- **The UberTopo tool** takes the repository as a path relative to the checkout's parent (`tools/ubertopo.json`), so
  no machine path is committed. `--repo` overrides it.
- **faberforge (step 9):**
  - The addon loads coredcc's **test-app addon** (`coredcc_testapp.node`), not `coredcc.node`. `coredcc.node` has no
    way to make a document: a Runtime with the scene types, commands and tools, a Library and a history. A host
    with only scripts needs one, which is a gap in coredcc (see "Open").
  - The aliases are machine-local, so `sync.mjs` writes them (`vendor/paths.json`, `vendor/tsconfig.json`) instead
    of faberforge's generator. The generator only leaves an addon with its own `tsconfig.json` out of the root
    program. `builtin_addons.js` treats an addon that has a `sync.mjs` and no `vendor/paths.json` as unavailable.
  - The tests are `node:test` files in the addon (`tests/*.test.mjs`), not faberforge jest suites, because
    faberforge's integration suites need a sculptcore build that the spike's worktree doesn't have. faberforge's
    unit tests (54 suites), its typecheck and its layer check pass. Its integration suites were not run.
- **faberforge (step 10):**
  - The mirror links objects with `core.scene.link` and parents them with `core.object.setParent`, then clears
    coredcc's history (faberforge's undo owns adding objects). The selection is copied by a `NoUndo` script
    command, `faber.syncSelection`, which runs `core.scene.select` under it, so it adds no record.
  - The gizmo is drawn as lines only: line records as they are, and each shape as one line along its matrix's
    axis. Shapes are not tessellated.
  - The drag test checks the move against coredcc's own rays, which are first checked against faberforge's
    projection at two points (to 1e-14): the grabbed point of the axis stays under the cursor.

### What the spikes found
- **UberTopo** (the report is `build/ubertopo-spike/report.txt`):
  - S0: with `COREDCC_LITESTL_SYSTEM` ON, the probe header in UberTopo's tree is silent, because UberTopo's headers
    are hidden as `SYSTEM`. With it OFF, the probe warns twice. So UberTopo must build coredcc with it OFF, as PR #1
    said.
  - FP: UberTopo's 56 TUs and its litestl's 31 have `/fp:precise`. coredcc's 185 have no FP flag, and clang-cl's
    default is precise. No TU has `/arch:`, `-mfma` or `-march`.
  - coredcc's `test_command_*`, `test_lib_*` and `test_scene_eval` (32 tests) pass under UberTopo's flags.
  - The adapter on today's API behaves in every case but one:
    - interleaving with object moves;
    - drags (committed, cancelled, unmoved), with depth 0 after each;
    - an outside write: the undo fails with `JournalStale`, the history drops it and what came after, and the
      oracle agrees;
    - a host's own commit: the label check refuses;
    - eviction and `clear`.
    The barrier ABA case fails, as expected.
- **Unreal:**
  - Both faults are fixed and tested (S12, S13).
  - UE's buffer outliving the Runtime works (S14).
  - UE's own eviction discards the records it drops (S15: a queue of 1).
  - A failing `finishInteractive` inside the adapter's transaction leaves UE no transaction (S16).
- **faberforge:**
  - The app boots headless with the addon. A page's `require` of a copied `.node` works.
  - coredcc's world matrices of 100 random faberforge objects (six Euler orders, nonuniform scale, parents) equal
    faberforge's within 1e-9. The two flat layouts agree with no transposition.
  - A coredcc View made from faberforge's camera (`cameramat`, `persmat`, depth -1 to 1) agrees with faberforge's
    projection.
  - Proxy ToolOps keep the two undo stacks in one order: an undo, a redo, three folded sets as one proxy, and a
    faberforge op between two coredcc commands all undo in order, and no proxy ever met another's record.
  - The X arrow drag moves the object along x only, by the expected amount, and faberforge's undo and redo take
    it back and forth through coredcc's history.
  - Headless NW.js draws WebGPU: a `--screenshot` shows the scene (open question left by the pressure test). The
    gizmo's lines didn't show in it. Diagnosed after the review: the ToolMode copied the selection to coredcc only
    on a press, so there was nothing to draw the gizmo on. It now does that when the mode becomes active, and a
    test checks the gizmo draws before any press (faberforge `e88f0523`).
  - `core.object.setParent` with `keepWorld` on randomly parented objects failed with "the target isn't
    representable: the translation differs" in `faber.euler`'s `setWorld`. Diagnosed after the review: shear. With a
    nonuniform scale on the parent or the child, rotated against each other, inverse(parent) * world can't be
    location, Euler rotation and scale; faberforge's world = parent * local sends the parent's translation through
    the child's matrix, so the translation is where it shows. Uniform scales reparent exactly; a refusal leaves
    faberforge's parent edge as it was (faberforge `aa7354b8`). The mirror keeps `keepWorld=false`.
- **Step 11 built the property sheet** (faberforge `e88f0523`).
  - Built as planned, through a `ModelInterface`, not the fallback. `CoredccModel` answers `resolvePath`,
    `getValue`, `setValue` and `getDescription` for paths under `coredcc.`; `composeInto` wraps those four methods
    of faberforge's DataAPI instance, since path.ux's DataAPI has no hook for a second model and path.ux is a
    submodule. Path watchers go through the same methods, so they work unchanged.
  - The layout (location, rotation, scale and rotation order of `scene.activeObject.transform`, and a Nudge X
    command) is drawn with path.ux's widgets: three vector panels and a dropbox. Each prop has a label of coredcc's
    unit text ("2 m, 0 m, 0 m", "0°, 0°, 0°"); path.ux's widgets show plain numbers.
  - A widget's edit is coredcc's `set`: one record and one proxy ToolOp, with `useDataPathUndo` off. faberforge's
    undo restores it. A gizmo drag reaches the sheet through `flushChanges` and a PathReader, during the drag too.
    The command button runs through `invokeAt` and undoes the same way.
  - The mirror copies faberforge's active object too, so `scene.activeObject` is faberforge's.
  - Tests: 2 in `sheet.test.mjs`, besides 7 earlier ones; 9 of 9 pass.

### For UberTopo's session (the user decides whether to pass it on)
UberTopo's section 3.2 mechanisms, against what the spike needed:
- **Ids and generations:** needed, shown by the barrier ABA test (a host's barrier is undone as coredcc's).
- **Ids kept through undo and redo:** not needed by the spike. Today's labels survive undo and redo, so a label token
  stands in for an id.
- **`commit(uint64_t *id)`:** not needed by the spike. The label and the journal's position were enough.
- **`top_id()` and `undo_expect` / `redo_expect`:** needed, shown by the host-commit test. The label check refuses,
  but only because the adapter's labels are unique; `NotOnTop` would make it a contract.
- **`release(id)`:** needed, shown by the eviction and clear tests. The journal keeps 6 transactions while coredcc's
  history keeps 3, and it keeps all 6 after `clear`.
- **The spike did not test that `rollback()` leaves outside writes unabsorbed.** The outside-write test writes with no
  transaction open, and `JournalStale` catches it.
- **`txn_bytes(id)`:** needed, shown by the eviction test: coredcc's budget counts only what the adapter estimates.
- **Barrier snapshots without `geom`:** not needed by the spike.

### Open
- The sheet's slider drags: each step of a drag is its own `set`, so its own record and proxy. A gesture per drag
  (`beginGesture`) would fold them; path.ux doesn't say when a drag starts and ends to a model.
- The sheet's widgets show path.ux's plain numbers beside coredcc's unit text; typing "2 cm" into a widget isn't
  parsed by coredcc.
- The sheet's PathReader isn't disposed when the editor closes.
- A new screenshot with the gizmo, to confirm the fix in pixels as well as in the ToolMode's lines.
- The UberTopo adapter waits for UberTopo's ids, generations and `release`.
