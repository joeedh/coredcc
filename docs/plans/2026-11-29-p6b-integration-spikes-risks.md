# P6b appendix: research, design detail and risks

The appendix of [the P6b plan](2026-11-29-p6b-integration-spikes.md). What the code of the three repositories says,
read on 2026-11-29; the design of the Unreal and faberforge steps; the risk table; and the pressure test's record. Line numbers will drift.

## What coredcc has today
- **TS can implement** commands (`registerForeignCommand`), tools, stroke brushes, graph node types and transform
  models (`registerForeignTransformType`, `bind/foreign_transform.h`). Nothing else is registered from a script.
- **Host objects are C++ block types.** The test app's `testapp.Box` (`testapp/boxes.cc`) registers a
  `BlockProvider` and a `Spatial` by type name. A block type is an object when it implements `Transformable`
  (`scene/capabilities.h:64`), and has geometry when it implements `Spatial` (`:133`). Their slots are bound
  (`BIND_STRUCT_METHOD`), so P6a's scan already checks them under N-API's rules.
- **`UndoHistory`** (`command/executor.h:118`) is a C++ abstract class, not a §2a interface: push, pushBarrier,
  canUndo, canRedo, undo, redo, head, popHead, clear. No interactive hooks; the executor keeps the open record.
- **`DelegatedUndo`** (`command/undo_strategies.h`) is three callbacks and a size. UberTopo's plan decided not to use
  it (its review 1): a command with several journal transactions needs its own slots.
- **`LastUsedStore::load`** skips a line whose command isn't registered (`command/last_used.cc:185-187`), so the
  next `serialize` loses it.
- **TS string types:** `PathMeta.subtype` and `PathMeta.unit` are `string` (`bind/ts/index.ts`), `PathKind` and
  `LayoutIssue.severity` are unions, `SceneResults.status` is `number[]` (`bind/ts/scene.ts:384`). The TS unions
  `DepthMode`, `ShapeKind` and `ModalResult` import the generated enums under the aliases `BoundDepthMode`,
  `BoundShapeKind` and `BoundModalResult` (`drawlist.ts:6,10`, `tool.ts:25`).
- **litestl as a host's:** `if(NOT TARGET util)` (`CMakeLists.txt:63`), then a loop that sets `SYSTEM` on
  `util platform math binding binding_napi io lz4` whatever their origin (`:73-77`).
- **FP flags:** coredcc sets one, `-ffp-contract=off` (or `/fp:precise` with cl) on `bvh/kernels.cc` only
  (`source/coredcc/bvh/CMakeLists.txt:10-18`); `embedding.md` says "none", which step 3 corrects. litestl's `attr` has a PUBLIC `/fp:precise` (or `-ffp-contract=off` and
  friends), and `predicates` and `detmath` PRIVATE ones. Nothing in coredcc or litestl sets `/arch:` or `-mfma`.
- **The addon** lands at `build/native-clang/source/coredcc/bind/napi/<config>/coredcc.node`. The generated TS is
  made from a loaded module or addon (`generateTypeScript()`), as `tests/wasm/run.mjs` does.

## UberTopo (`C:\dev\UberTopo`, `0175d8a`)
- **Working tree:** only `Testing/` is untracked at that commit. Its session is writing
  `docs/plans/2026-11-29-delegated-undo.md` (draft v3), which plans the same integration from UberTopo's side.
- **litestl:** a submodule at `source/litestl`, gitlink `c88ed58`, the same commit as coredcc's `extern/litestl`.
- **Root CMakeLists:** `project(UberTopo)`, C++20; MSVC-style frontends (cl and clang-cl) get `/fp:precise` and
  `_CRT_SECURE_NO_WARNINGS`, others `-ffp-contract=off -fno-fast-math`, all through directory-scoped
  `add_compile_options`. `include(CTest)`; `UT_LITESTL_TESTS` (off) forces `LITESTL_BUILD_TESTS`; then
  `add_subdirectory(source/litestl)` and `source/ubertopo`.
- **`source/ubertopo/CMakeLists.txt`** uses `${PROJECT_SOURCE_DIR}/source` as its include root, so it must be added
  through UberTopo's root (where `project(UberTopo)` sets `PROJECT_SOURCE_DIR`), not on its own.
- **Targets the spike needs:** `ubertopo_topo` (22 sources, including `topo/edit/editor.cc`, which instantiates
  `Editor<double>`, `Editor<float>` and `Editor<geom::Lattice>`), and through it `ubertopo_spatial`,
  `ubertopo_curves`, `ubertopo_geom`, `ubertopo_ident`, and litestl's `attr`, `util`, `math`, `predicates`, `detmath`.
  Not `ubertopo_csg`.
- **No exceptions or RTTI** in UberTopo's library sources (no `try`, `throw`, `typeid` or `dynamic_cast` outside
  tests), but UberTopo builds with both on.
- **Headers the adapter uses:** `topo/complex.h`, `topo/builder.h`, `topo/edit/editor.h`, `topo/edit/journal.h`,
  `topo/io.h` (`content_hash`).
- **Editor API today** (`topo/edit/editor.h:106-263`): `begin(label)`, `commit()`, `rollback()`, `depth()`, `undo()`,
  `redo()`, the primitives, `rebuild_regions()`, `compact()`, `collect_geometry()`. `Journal` (`journal.h:84`):
  `undo_count()`, `redo_count()`, `txn(i)` (applied, oldest first), `clear()`. `undone_` is private.
- **Labels:** `begin_internal` stores the label (`editor_impl_txn.h:116`), `commit_internal` moves it into the `Txn`
  (`:179`), `undo` moves it into the redo entry (`:368`), `redo` passes it to `begin_internal` (`:412`). Barriers use
  `"compact"` or `"rebuild_regions"` (`editor_impl_face.h:642`).
- **Refusals that clear the journal:** `JournalStale` in `undo` (version or schema moved) and `redo` (version moved,
  or a `verify_redo` mismatch, which only Debug builds check), and the silent clear in `begin_internal` after an
  outside write (`editor_impl_txn.h:105-109`).

## faberforge (`C:\dev\webgl-app-framework`, master `9b9ce0ca`)
- **State:** master has untracked work, and four sibling worktrees belong to other sessions
  (`-agent`, `-port-node-editor-ts`, `-remesh-fast-mode`, `-todos`). `tools/new-worktree.mjs <name>` makes
  `C:\dev\webgl-app-framework-<name>` on a new branch, fills submodules from their remotes (path.ux, sculptcore),
  and takes `--no-emsdk` and `--build-jobs <n>`.
- **Distributions:** `distributions/faber-leaf-core/index.ts` ships `leafmesh` and `uv_editor` and no sculptcore; it
  is faberforge's no-sculptcore CI lane. sculptcore's WASM and addon are build outputs, not tracked, so a full
  distribution in a new worktree would need a sculptcore build.
- **Addons:** `addons/builtin/<id>/` with a `manifest.json` and a `register(api)` hook; imports through
  `@framework/api` and `@addon/<id>/api`; a checklist in `documentation/addons.md`, "Adding a new builtin addon".
- **NW.js 0.112.0-sdk,** as coredcc's test app. The app root is the repo root; the page can't load files outside
  it, but `require` reaches any path.
- **UI:** path.ux. Widgets reach data through `ctx.api` (`getValue`, `setValue`, `resolvePath`; about 60 call
  sites), a `ModelInterface` (`path.ux/scripts/path-controller/controller/controller_abstract.ts:90`).
  `resolvePath` returns a `ResolvePathResult` with a `DataPath`, a `DataStruct` and a tool property.
- **Viewport:** `scripts/editors/view3d/` (`view3d_toolmode.ts`, `widgets/widgets.ts`, `view3d_draw_webgpu.ts`);
  `scripts/editors/properties/PropsEditor.ts`. Rendering is WebGPU only.
- **Objects** (prior art): matrix from Euler rotation in a chosen order, then scale, then translation, then the
  parent; `getBoundingBox` transforms two corners only.

## Unreal (`apps/unreal-spike/`)
- `FUnrealHistory` (`Private/UnrealHistory.{h,cpp}`, 9.7 KB) implements every `UndoHistory` method over
  `GEditor->Trans`, with an `FCommandChange` per record on a rooted `UCoredccDocument`. It folds while
  `HeadIsOurs()`, expires changes on `popHead`, `clear` and `Shutdown`, and cancels an open drag from
  `OnBeforeRedoUndo`. Failed undo and redo set `LastError` and expire the change.
- Tests S1 to S7 and S10 are in `Private/Tests/HistoryTests.cpp` and `ActorTests.cpp`; S8, S9 in `ToolTests.cpp`;
  S11 in `HeaderTests.cpp`. `tools/unreal-spike.mjs` builds coredcc with `/EHsc /GR- /MD`, the module with UBT, and
  runs them headless.

## Design: UnrealHistory (step 8)
The spike's `FUnrealHistory` (`apps/unreal-spike/Source/CoredccSpike/Private/UnrealHistory.cpp`) passed S1 to S7, S10
and S11. What it hasn't been tested on, and two faults the pressure test found by reading it:
- **A failed undo or redo expires only that change.** UE then redoes newer changes over a half-undone state. It must
  expire every change newer than the failed one, as `LinearHistory` drops the failed record and everything after it.
- **Two Libraries in one editor share UE's buffer.** History A's `undo()` calls `GEditor->UndoTransaction()`, which
  undoes whatever is on top, perhaps B's command, and A reports success. A's `undo` must refuse unless UE's next undo
  is one of A's changes; UE's own Ctrl+Z still undoes in UE's order, which is right.
- Untested: the Runtime destroyed while UE's buffer still holds its transactions, then UE's undo, redo and `Reset`;
  UE evicting transactions itself (`UTransBuffer::MaxMemory`; evicted ones are destroyed at the end of the next
  transaction); a drag whose `finishInteractive` fails inside the ITF adapter's open transaction, which then closes
  empty.
- The architecture says an interactive command maps to a transaction the history holds open. The spike's history
  doesn't; the ITF adapter does. P6b keeps it that way and corrects §6, because `UndoHistory` has no interactive hooks
  (P4 plan, "What P4 built differently") and the adapter is what knows when a gesture starts.

## Design: faberforge (steps 9 to 12)
- **Loading:** `addons/builtin/coredcc/sync.mjs` copies `coredcc.node` and generates `coredcc-gen` from it into the
  addon's `vendor/` (git-ignored), from a coredcc build directory of the spike's own (`build/faber-spike`, configured
  from `native-clang`). Never the gates' `build/native-clang`: the pre-commit gate re-links that file, which a running
  NW.js holds open, and the generated TS would drift from the addon.
- **TS:** the addon gets its own tsconfig program (ES2022 target, `allowImportingTsExtensions`), because coredcc's TS
  layer uses `.ts` imports and BigInt literals that faberforge's `es6` program refuses. esbuild aliases
  `coredcc-script` to `C:\dev\coredcc\source\coredcc\bind\ts`, `coredcc-gen` to `vendor/`, and
  `@litestl/typescript-runtime` to coredcc's `extern/litestl` copy, not faberforge's workspace package (sculptcore's
  older litestl). Path aliases go through faberforge's generator (`tools/gen-tsconfig-paths.mjs`), not by hand.
- **Objects:** faberforge's `SceneObject`s are mirrored as coredcc objects of a type `faber.object` (step 5). Its
  transform type `faber.euler` is a TS transform model (`defineTransformType`) that builds faberforge's matrix: Euler
  rotation in the object's order, then scale, then translation, then the parent (`sceneobject.ts:300-336`).
  `localBounds` returns the data's own box (`this.data.getBoundingBox()`), not the object's world box.
- **Selection** is faberforge's. The addon copies it to the mirror scene (`setSelection`, `activeCell`) when it
  changes, as `embedding.md` ("A host's own scenes") says.
- **The gizmo tool:** a ToolMode `coredcc.transform` forwards pointer and key events to `sendToolEvent`, with a View
  built from faberforge's camera. It draws `drawTools`' DrawList through faberforge's own WebGPU overlay drawing
  (`view3d_draw_webgpu.ts`), as a host would from `drawlist-format.md`. If that costs more than a day, the test app's
  renderer (`apps/testapp/src/overlay/`) is used instead and the gap is written down.
- **Undo:** one proxy ToolOp on faberforge's tool stack per coredcc record, kept in step with `historyState` (step 4).
  Every coredcc command the addon runs goes through one helper that reads `historyState` after it. faberforge's Ctrl+Z
  is then the only undo, and coredcc's and faberforge's steps have one order (open question 4).
- **The property sheet:** a faberforge editor shows a coredcc layout (XML, parsed and validated by coredcc) with
  path.ux's widgets. Widgets reach data only through `ctx.api`, so the bridge is a path.ux `ModelInterface` over
  coredcc's `get`, `set` and `meta`, composed into faberforge's `DataAPI` under the prefix `coredcc.`, with
  `useDataPathUndo` off on the sheet's widgets so that path.ux pushes no `DataPathSetOp` of its own. If path.ux's
  `ResolvePathResult` (a `DataPath`, a `DataStruct`, a tool property) can't be filled from coredcc's meta, the fallback
  builds path.ux widgets with callbacks (open question 5).

## Risk table
| # | Risk | Likelihood | Effect | What the plan does |
|---|---|---|---|---|
| R1 | Foreign object types cost too much per call: the evaluator, `SceneBvh` and picking call `read` and `localBounds` for every object | Medium | The spike works but faberforge scenes of a few thousand objects are slow | Step 5 measures 1,000 script objects, and the shim implements `Invalidation` so bounds are kept against 1,000 C++ boxes. Batch slots (`readMany`) are the follow-up, as `evaluateMany` is for transform models |
| R2 | A key released twice or never: a block destroyed by GC, by `onHostDestroyed` then restored, at Node exit after the foreign host is gone | Medium | A host object leaks or is freed while coredcc still points at it | `release` runs from the provider's `destroy` only; the teardown test expects one call in `sessions` mode and none in `finalizers` mode; a restored block keeps its key |
| R3 | faberforge's TS program (`es6`, no `allowImportingTsExtensions`) refuses coredcc's TS (`.ts` imports, BigInt literals); its dependency-cruiser may refuse the alias | High (the first part is certain) | Step 9 is slower | The addon gets its own tsconfig program; aliases through faberforge's generator; copying the TS in would not help |
| R4 | Two undo stacks disagree in faberforge: a coredcc command run from a script or a coredcc hotkey has no proxy | Medium | An undo reverts the wrong step | `historyState` (step 4): proxies follow record ids, folds make no new proxy, a proxy refuses unless `undoId` is its own; the spike counts refusals |
| R5 | path.ux's `ResolvePathResult` needs a `DataStruct` and tool property that can't be made from coredcc's meta | Medium | The property sheet uses the fallback | Open question 5's fallback |
| R6 | Two litestl copies in the UberTopo spike: the clone's `source/litestl` and coredcc's `extern/litestl` | Low | Duplicate definitions, or `#pragma once` letting both copies of a header in | coredcc adds its own only `if(NOT TARGET util)`; the report checks one include root |
| R7 | Inline litestl math compiled with UberTopo's FP flags in its TUs and without them in coredcc's, linked into one binary | Low | An inline function's contracted copy replaces UberTopo's exact one | Moot on Windows: no TU has `/arch:`, `-mfma` or `-march` (pressure test), and cl and clang-cl default to the precise model. A gcc host (or a host that enables FMA) must give coredcc the same FP flags |
| R8 | coredcc built with exceptions and RTTI on (UberTopo's defaults) | Low | Something assumes they are off | The Unreal spike built coredcc with `/EHsc`; no coredcc code uses either. A compile error here is a finding |
| R9 | UberTopo headers warn under coredcc's warning flags | High | With `COREDCC_LITESTL_SYSTEM` off, a spike TU fails `/WX` | The spike's own target builds without `/WX`; the report counts warnings for UberTopo's session |
| R10 | Label identity: a barrier after `clear()` at the same position (ABA); a host commit with an empty label at the top | Certain for the ABA case | A wrong undo the spike can't detect | The ABA case is a known failing check, and evidence for UberTopo's generations |
| R11 | The journal never shrinks: no `release` in today's API | Certain | coredcc's budget evicts records whose journal memory stays | `byteSize` is an estimate from `txn(i)`; the report shows both sizes |
| R12 | UE evicts or resets transactions after the Runtime is gone | Medium | A change touches freed memory | `Shutdown` expires every change and nulls its history pointer; S14 and S15 test it |
| R13 | Building UberTopo in coredcc is heavy (`editor.cc` instantiates three coordinate types) | Medium | Memory pressure beside other sessions | The tool checks free memory, uses 2 jobs, and adds UberTopo and coredcc `EXCLUDE_FROM_ALL`, building named targets only |
| R14 | The N-API nesting depth (40 KB of stack per level) is hit by faberforge macros or nested script commands | Low | "Maximum call stack size exceeded" in faberforge | Not planned; "Tracked, not fixed" in the plan |
| R15 | Two Libraries' `FUnrealHistory`s share UE's buffer, so one's `undo()` undoes the other's top command and reports success | Certain (found by reading) | A wrong undo, reported as OK | Step 8: `undo` and `redo` refuse unless UE's next step is the history's own change; S13 |
| R16 | The pre-commit gate re-links `build/native-clang/.../coredcc.node` while faberforge's NW.js holds it open | High | The gate fails with a locked file; the generated TS drifts | `sync.mjs` copies the addon from a build of the spike's own |

## Pressure test record
A fresh agent ran this pressure test on 2026-11-29. The agent saw the plan and the three repositories but did not see the author's reasoning. It read the
code, and built one experiment: UberTopo cloned at `0175d8a` with coredcc's litestl, and a top-level project laid out
as step 6 says, configured with clang-cl and with cl, a few TUs compiled at 2 jobs, and a warning probe in the
clone. The section "Pressure test" in the P6b plan summarizes the results of that review.

### The failing scenarios it constructed
1. **Last-used, a stale value wins.** With an addon off, `foo.op(x=1)` is kept as unknown. The addon registers
   `foo.op` and the user runs it with `x=5`. `serialize` wrote `foo.op(x=5)` and then `foo.op(x=1)`, and the later line
   wins at the next load. The same happens with `addAlias` after `load`.
2. **A type test with nothing to import:** `PropSubtype` isn't in `coredcc-gen`, because it isn't bound.
3. **A drag that didn't move:** the outer transaction commits nothing, so no `Txn` is pushed, and the command recorded
   the previous transaction's position. The next undo failed the token check, and `LinearHistory` dropped the command
   and everything after it.
4. **An outside write, then undo:** `JournalStale` clears the journal, and an oracle without "since the last clear"
   disagrees with the complex. Each older `EditCommand` then fails on its own undo, one press each.
5. **Picking a moved object:** a cube at (10, 0, 0) with faberforge's world box as `localBounds` gives [9, 11], which
   coredcc transforms again to [19, 21]; the pick misses.
6. **The gate against faberforge:** NW.js holds `build/native-clang/.../coredcc.node`; the pre-commit gate's link of
   the same file fails, and the generated TS drifts from the addon.
7. **Unreal, redo after a failed undo:** A, B, C; undo C; the undo of B fails and B expires; UE still redoes C over B's
   half-undone state. `LinearHistory` would have dropped C.
8. **Two Libraries in one editor:** history A's `undo()` calls `GEditor->UndoTransaction()`, which reverts B's top
   command; A's `LastError` is empty, so A reports success.
9. **Re-entrant write-back:** the shim's `writeChannels` sets faberforge's location; faberforge's change listener, which
   mirrors faberforge's own translate, calls coredcc inside the slot and is refused.
10. **Fold over-count:** nudges fold into one coredcc record, but a proxy per run would push three.

Its experiment files are in the session scratchpad, `p6b-pt\` (`ut\` is the clone, `spike\` the project and its build
directories). Nothing in the three repositories was changed.

### What survived
- The UberTopo layout: it configures, coredcc takes the host's litestl, and there is one litestl include root.
  `BUILD_TESTING` off keeps UberTopo's tests out.
- `SYSTEM` on hides UberTopo headers' warnings and off shows them, with both compilers; with it off, coredcc's `/W4`
  sees litestl's warnings, so the refusal is justified.
- coredcc compiles with exceptions and RTTI on (two TUs checked, not a full build).
- No TU has `/arch:`, `-mfma` or `-march`, so R7 (FP contraction) is moot on Windows.
- UberTopo's labels survive undo and redo; barriers have fixed labels; `undone_` is private.
- The scene evaluator reads bounds on the calling thread; a block can carry its own `Spatial`.
- `finishInteractive` fits in `commit` before the push; `SceneResults.status` and `EvalStatus` are as stated.
- faberforge: the worktree tool's flags, `faber-leaf-core` without sculptcore, and the matrix order.
- Unreal: S12 to S16 can be written (`MaxMemory` is public).
- Open questions 1, 2, 3, 6, 7, 8, 9 and 11.

### What broke, and how the plan changed
- **faberforge's undo proxies had no API to follow.** TS can't tell one record from the next, `head()` is null after
  any undo, and folds merge runs. *Changed:* new step 4, `historyState` with record ids and a serial; key decision 6;
  open question 4 rewritten.
- **`localBounds` as a world box** would be transformed twice, so picks miss. *Changed:* local bounds, untransformed,
  and a pick test in steps 5 and 10.
- **faberforge's TS program refuses coredcc's TS** (`.ts` imports, BigInt literals, `es6` target), copied or aliased,
  and `@litestl/typescript-runtime` resolves to sculptcore's older litestl. *Changed:* an own tsconfig program, the
  explicit alias, paths through faberforge's generator.
- **Loading the gates' `coredcc.node`** would lock it against the pre-commit gate's link. *Changed:* `sync.mjs` copies
  from a build directory of the spike's own.
- **Kept last-used lines could overwrite newer values** and duplicate on a second load. *Changed:* one kept line per
  command, dropped at save when the command is back; the scenario is a test.
- **The type test had no enums to check against:** the four enums aren't bound. *Changed:* step 1 binds them.
- **The report's include-flag and FP checks were wrong:** clang-cl uses `-imsvc`, UberTopo's `source/` is always also a
  plain `-I`, and coredcc does set `-ffp-contract=off` on `bvh/kernels.cc` (`embedding.md` is stale there too).
  *Changed:* a compiled warning probe decides; the FP check reports flags by group; `embedding.md` is corrected in
  step 3.
- **coredcc wasn't `EXCLUDE_FROM_ALL`,** so the spike would build all 184 coredcc TUs; and UberTopo's S0 asks for
  coredcc's tests under its flags. *Changed:* named targets, and a subset of coredcc's tests.
- **Empty commits push no transaction,** so a drag that didn't move recorded the previous command's position.
  *Changed:* compare `undo_count()` before and after.
- **The oracle ignored clears,** and a refused undo drops history in `LinearHistory`. *Changed:* UberTopo's wording
  ("since the last clear, from that state"), and the tests expect the drop.
- **`byteSize` 0 made the budget test vacuous.** *Changed:* an estimate from `txn(i)`.
- **UnrealHistory expired only the failed change, and two Libraries could undo each other's commands.** *Changed:*
  two fixes in step 8, with S12 and S13 written for the scenarios.
- **A refusing `serialize` slot** would make the type Payload, which needs `deserialize`. *Changed:* no slot,
  `BlockStorage::Unspecified`, which already fails a save naming the type.
- **Bounds are asked in every evaluation without `Invalidation`.** *Changed:* the shim implements it.
- **Re-entrant calls from faberforge's listeners** into coredcc inside `writeChannels`. *Changed:* the slot rule is
  stated and tested.
- **`release` can't run at Node exit in finalizer mode.** *Changed:* the test expects zero calls and no crash there.
- **Step 3 had no test in the gates.** *Changed:* a configure-only ctest, and the option is ignored when coredcc
  adds its own litestl.
- **"A second `require` is refused"** can't fail: `require` caches by file. *Changed:* dropped; P6a's tests cover a
  second env.
- **`finishInteractive` belonged on `ScriptCommand`, not `CommandSpec`,** and must run in the slot scopes and collect
  its sticky error. *Changed* in "Design" and step 2.
- **path.ux pushes its own `DataPathSetOp`** for each widget edit, so "faberforge's undo restores it" could pass
  without coredcc. *Changed:* `useDataPathUndo` off, and the test counts one entry, the proxy.

### Left open
- Whether WebGPU draws in faberforge's hidden headless window (step 10 falls back to a visible one).
- Whether path.ux's `ResolvePathResult` can be filled from coredcc's meta (open question 5's fallback).
