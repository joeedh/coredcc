# Debugging guide

Running notes on how to diagnose problems in this project. Add an entry whenever a bug
took real effort to find, or when you learn a diagnostic technique worth reusing.

## Entry format

- **Symptom:** what you saw
- **Cause:** what was actually wrong
- **Fix:** what changed (commit hash if useful)
- **How to spot it next time:** the check, log, or tool that reveals it

## Entries

### A graph payload made by hand fails to read: "a count of more items than the data holds"
- **Symptom:** a test that writes a `coredcc.GraphDef` payload byte by byte, and tags it with
  `kGraphDefPayload`, fails to read it with that message, or with "a kind that isn't a name", near the start.
- **Cause:** payload version 2 (2026-12-13, A6 stage G1) puts the def's kind first, as a string; the reader
  takes the first count of the version 1 layout as the kind's length.
- **Fix:** write the kind first (`str("")` for the evaluated kind), as `test_graph_io_hostile`'s `Fields`
  does, or tag the bytes with version 1, which is read as the evaluated kind.
- **How to spot it next time:** `BlockReader::version()` is what the graph reader branches on; compare it
  with the layout the bytes have.

### "this object was saved before objects had a schema" on load
- **Symptom:** a file opens with one issue per object, "this object was saved before objects had a schema,
  and only a build from before that change can read it: this build keeps it and saves it unchanged, so open
  the file in such a build to work with it". The objects are missing from the viewport and the outliner;
  `listPlaceholders` lists them, a script's `scene.objects["name"]` finds none, and an evaluation skips
  them. The load report keeps the first 1,000 issues and counts the rest, so a file of 100,000 old objects
  reports 100,000 and holds 1,000.
- **Cause:** the file was saved by a build before 2026-12-12, whose `coredcc.Object` payloads were named
  entries (payload version 1). This build reads only fields of a schema (version 2) and keeps each old
  object as a `MissingType` placeholder holding its payload.
- **What it means:** nothing is lost while the file is only opened and saved: the old payloads are written
  back byte for byte, and a file with nothing else new keeps `minReader` 1. A file that is given new
  objects and saved holds old objects that no build after the change reads and new ones (`minReader` 2)
  that no build before it reads. Open the file in an older build to keep working with the old objects.
- **How to spot an old-form object:** `Datablock::placeholderData().version == 1` on a block of type
  `coredcc.Object`, and its payload has no schema (`placeholderData().schema` is null). A version-2 payload
  without a schema fails as damaged ("an object payload without a schema: the file is damaged"), as does
  version 0 or a version 1 with a schema ("an object payload of version 1, with a schema: the file is
  damaged"), and a numbered payload without a type name ("an object payload without a transform type:
  the file is damaged"). A new
  object's payload's record type name starts with `coredcc.Object` (`docs/file-format.md`).

### A custom pointer reads as accepted though its target is of the wrong struct
- **Symptom:** a file whose custom pointer named the Scene, for a definition whose target is
  `coredcc.Object`, read the Scene back as the value.
- **Cause:** the live view dropped only blocks that weren't Live. The write checks the struct, but a load
  doesn't go through the write.
- **Fix:** `Data::live` (`scene/custom/data.cc`) also drops a target whose block type's `dataStruct` isn't a
  target (`blockIsA`); the stored view keeps it, and a save writes it back.
- **How to spot it next time:** `test_scene_custom_pointer_io`'s hostile cases build payloads by hand; one
  for each way a file can disagree with the definition. A test target that loads as a Placeholder (an
  unregistered block type) doesn't test the wrong-struct case: use a Live block of another struct.

### A planted fault doesn't build under `/WX`
- **Symptom:** a fault that replaces a condition with `false` fails to build: an unused variable or
  parameter.
- **Fix:** keep the use: `(void(x), false)`.

### A context silently reads another document after GC
- **Symptom:** in the TS spike, `cdcc.get(ctx, 'count')` returned another host's value,
  and `cdcc.set` wrote into the other document. No error.
- **Cause:** `spike.context(host)` returns a non-owning view. When nothing held the Host
  wrapper, its finalizer freed the Host, and the next `spike.create()` reused the block.
  The view still held the old pointer.
- **Fix:** `Session(host, ctx)` in the TS layer: the ctx keeps the host alive, and
  disposing of the session zeroes the ctx (`2790143`). Hosts hand scripts Sessions.
- **How to spot it next time:** run under `--expose-gc` (or `setFlagsFromString` plus
  `runInNewContext('gc')`), drop the owner, `gc()`, allocate another, then use the view.
  Any bound function returning a pointer into an argument can do this.

### A script command reports success but does nothing
- **Symptom:** an `async exec` was recorded in the history as a success, `count` never
  changed, and an unhandled rejection ("bound object was disposed") named no command.
- **Cause:** the TS `Adapter` called the user's method and returned `undefined`, so
  litestl's "returned a Promise" check never saw the Promise. The body ran after the
  slot closed, against a dead ctx.
- **Fix:** each adapter slot rejects a returned thenable (`2790143`).
- **How to spot it next time:** an unhandled rejection mentioning a disposed ctx means
  some script code outlived its slot: an `await`, a timer, or a ctx kept in a field.

### A test expecting NotFound gets Internal after a failed undo
- **Symptom:** `test_command_values` failed: undo returned Internal instead of the
  NotFound the failing write produced.
- **Cause:** `LinearHistory::undo` built its own Internal error and ignored the sticky
  error the failing slot had left on the Runtime.
- **Fix:** take the sticky error and keep its code, combined with the "dropped" message
  (`b881658`).
- **How to spot it next time:** when a code changes between the slot and the caller,
  look for a layer that makes a new Status instead of passing on or taking the sticky one.

### "NotFound: NotFound: ..." in script errors
- **Symptom:** errors from a script command's slot had their code prefix repeated once
  per nesting level.
- **Cause:** the TS layer passed `statusText(s)` (which includes the code) back as the
  message of the next Status.
- **Fix:** `ScriptError` carries `detail` (the Status's own message), and slots pass that
  on (`e7bf769`).
- **How to spot it next time:** compare `e.detail` with `e.message`; only `message` should
  have the "Code: " prefix.

### Generated TS fails to compile on interface names
- **Symptom:** `tsc` errors on the generated bindings, at identifiers like
  `coredcc.Command`.
- **Cause:** litestl derives TS identifiers from binding names, and a `.` in a name isn't
  turned into a namespace. Only `::` is.
- **Fix:** bind names as `coredcc::X`, never `coredcc.X` (`1d0f667`).
- **How to spot it next time:** grep the generated directory for the name; any binding
  name with a `.` is suspect.

### `alloc::New` fails with a deleted copy constructor
- **Symptom:** a compile error about `ForeignBindings`' deleted copy constructor, at a
  call to `litestl::alloc::New<T>(name, obj)`.
- **Cause:** `alloc::New` takes its constructor arguments by value, so passing an object
  copies it.
- **Fix:** pass a pointer (`this`) and have the constructor take `T *` (`1d0f667`).

### `spike_ts` missing from ctest, or skipped
- **Symptom:** wasm-st ctest shows `spike_ts` as Skipped (or, before `2790143`, ran 36
  tests and passed).
- **Cause:** `tests/wasm/node_modules` isn't installed. `run.mjs` exits 77, which
  `SKIP_RETURN_CODE` turns into a skip.
- **Fix:** `npm ci` in `tests/wasm`.
- **How to spot it next time:** check the ctest summary for Skipped, not only the pass
  count.

### A path with `%` breaks a node tool on Windows
- **Symptom:** esbuild wrote to `pWindows_NTq` when asked for `p%OS%q`.
- **Cause:** `node_modules/.bin/*.cmd` shims run through `cmd.exe`, which expands `%VAR%`
  even inside quotes.
- **Fix:** run the package's JS entry point with `process.execPath`, with no shell
  (`2790143`).

### Builds pass on clang-cl but fail on MSVC
- **Symptom:** `native-msvc` fails with C4267 (`size_t` to `int`) where `native-clang`
  builds cleanly.
- **Cause:** litestl's `Vector::operator[]` takes `int`, and MSVC warns on the narrowing
  that clang-cl accepts. With `/WX` it is an error.
- **Fix:** cast the index (`v[int(i)]`). The pre-commit gate builds with clang only, so
  MSVC's errors show in CI. `node tools/gate.mjs ci --only native-msvc-debug` shows them sooner.
- **The same for C4458** ("declaration of 'lib' hides class member"): a member function's parameter has
  the name of a member. clang-cl doesn't warn. Rename the member (drive/'s `State::library`).
- **The same for C4456** ("declaration of 'm' hides previous local declaration"): a name declared in an
  `if`'s condition is still in scope in its `else if`, so `if (const A *m = …) {…} else if (const B *m = …)`
  hides the first. Give each its own name (`props/def_compound.cc`, 2026-12-04, which failed both MSVC
  jobs of CI after the clang gate passed).
- **Before pushing code with new files or long new functions,** build what changed with MSVC:
  `tools\devshell.cmd cmake --preset native-msvc`, then
  `cmake --build --preset native-msvc-debug --target <the libraries and tests touched>`.

### The test app has no backend, or TA1's tests all skip
- **Symptom:** `info().backend` is `'none'`, and TA1's tests are skipped (outside ctest)
  or fail with "the page has no backend" (under ctest). `info().backendError` and the
  CDP log say why.
- **Causes, by message:**
  - "no --apptest-module given": the page was launched without the launcher.
  - A failed import of `backend-wasm.js`: `build.mjs` found no wasm-st module and built
    the page without the backend. Build the wasm-st preset, then `pnpm run build`.
  - "not compiled for this environment (did you build to HTML...)": a Debug web module
    (emscripten ASSERTIONS) saw `process.versions.node`, which NW.js has. The page hides
    `globalThis.process` around the module factory (`src/backend/wasm.ts`,
    `instantiate`); this error means that was bypassed.
  - "Failed to fetch dynamically imported module: node:module": the page loaded a module
    built for node too (`-sENVIRONMENT=web,node`). NW.js takes the node path; use the
    web-only `coredcc_testapp.mjs`.
- **How to spot it next time:** `node apps/testapp/cdp.mjs --port <port> call info`.

### A native test dies with exit code 0xC00000FD (-1073741571)
- **Symptom:** a test exits with no output, and ctest reports it as a SegFault.
- **Cause:** a stack overflow (STATUS_STACK_OVERFLOW). Windows gives the main thread
  1 MB, and Debug frames are large: nested commands overflowed at 52 levels, about 20
  KB each, on both compilers.
- **Fix:** bound the recursion. Commands nest at most `CommandExecutor::kMaxNesting`
  (32) deep.
- **How to spot it next time:** run the test's exe directly and check `$LASTEXITCODE`.
  Print a depth counter to stderr to find where it stops.

### The test app says "the wasm-st module aborted"
- **Symptom:** every testbus call fails with "the wasm-st module aborted: ...", and
  `info().backendError` says the same.
- **Cause:** a trap, an abort (a failed `CDCC_CHECK`) or a poisoned module. The message
  ends with the module's last stderr lines, which hold the C++ check's text.
- **How to spot it next time:** read the message's tail, or the run's `cdp-log.json`
  under `apps/testapp/test-artifacts/`, which a failed run keeps.

### An object's world or bounds are old
- **Symptom:** `Scene::evaluated`, or `evaluated.objects[...]`, shows where an object was, or the
  bounds of geometry it had.
- **Cause:** results are from the last `evaluateScene`. Hosts call it once a frame, before
  drawing; nothing calls it by itself. It evaluates again only the objects whose blocks were
  notified or named by a move of the epoch, what is below them, and the bounds it can't keep; a
  move of the time, `notifyAll`, or an epoch move that names nothing evaluates everything.
- **If it stays old after evaluateScene:** something changed an object without a notification
  (embedding.md, "Objects and geometry of a host"). Set `SceneSettings::incremental = false`: if
  that fixes it, find the write and notify the block after it. If it only goes away with
  `SceneSettings::patchLookups = false`, an answer changed with an epoch move that didn't name
  the block: turn `auditLookups` on (next entry).
- **If the bounds stay old after it:** the evaluator keeps those of a type that implements Invalidation, and the
  data block may keep them too. Whoever changes a block's data
  directly must call `invalidateData(ctx, block, kinds)`, which calls the block's `Invalidation`
  and posts the change for watchers. The kinds must include Topology or Positions.
- **If a driven channel stays old:** ask the Library's `OverrideProvider` itself, for that time. Only one that
  answers for another time or an older document can be the reason.
- **Commands and tools** that must not see old results use `computeState`, which reads the
  objects themselves.
- **The same goes for picking:** `pickScene` answers for what was drawn. Objects that were added or
  moved since are where they were. An object without bounds (no Spatial, or an empty
  `localBounds`) can't be picked at all.

### evaluateScene's lookup audit fails
- **Symptom:** with `SceneSettings::auditLookups` on (coredcc's native test documents in debug
  builds), `evaluateScene` fails with Internal: `auditLookups: block 'h' at place 3: the parent
  differs from a fresh lookup`, or one of: whether it has a place, member, `read`'s ids, the data
  block, the types, a null flag, an interface mode, the cycle flag, the kept box (or its users),
  the kept Spatial, `placeOf_`, `dataUsers_`/`parentUsers_`; or `the scene counts N member cells
  of <id>, its cells M`. The results of that evaluation were made and kept; only the check failed.
- **Cause:** the evaluation patched its lookups for the blocks the change log named (the
  [evaluator plan](plans/2026-12-13-evaluator-structural-changes.md) §5.4), and a fresh lookup of
  every object finds something else for the block named. Either the block's answers changed with
  nothing that named it (a notification counts only for what `read` gives in a pass, not for the
  parent, data, modes or kept bounds a lookup keeps), or the patch has a bug.
  - `the parent`, `` `read`'s ids ``, `the data block`: `read` gives another parent or data than when the
    block was last looked up. A host type whose `read` follows another block, or the host's own
    table, without a report naming the object (`noteRefsChanged(owner)`, `writeRef(owner, …)`).
  - `an interface mode`, `a null flag`, `the kept Spatial`: the block's data pointer, its overrides or what
    its provider's `queryInterface` answers changed with no report naming it (`adoptData`, `setState`,
    `setOverride` all name it).
  - `the kept box`: bounds kept for a block whose answers depend on another's: name or notify it, or
    give its type `BlockTypeInfo::askOnEpoch`.
  - `member cells`: a scene cell was written without its report (`Scene`'s own methods report
    each one; anything else must report with the scene's block, or with none).
  - With none of those, it is the patch's bug: `evaluator_patch.cc`.
- **How to read it:** the block's name and place are in the message; the place indexes
  `Scene::evaluatedObjects()`. The step before the failing `evaluateScene` is what changed it. Set
  `patchLookups = false` to see the right result; if the results are the same with and without it
  and only the audit complains, the difference is in what the lookup keeps (a mode, a kept box).
- **Not an audit failure:** a host whose `read` answers otherwise each time gets Internal here
  instead of FailedPrecondition; turn the audit off for such tests (`test_scene_cache.cc`,
  `testUnstable`).
- **Vacant places (S3):** `auditLookups: place 7: …` is about the places themselves, not a block:
  - `the index names another block`: the shared `HandleIndex` and the evaluator's places disagree. The index
    is patched only at the swap (`applyIndex`); a change to it anywhere else, or a place vacated or taken
    without `reindex(i)`, shows here.
  - `a vacant place keeps what its object had`: `vacatePlace` left a member flag, a parent, data, a kept box,
    a users-list link or a kept Spatial behind.
  - `a vacant place's result isn't Vacant`: the pass didn't write `ObjectEval::vacant()` for a place vacated
    in this patch (the forced Changed pass, `reindex_`).
  - `a vacant parent`: a child still points at a place that was vacated: its parent's children weren't found
    through `parentUsers_`.
  - `vacant_ isn't the number of vacant places`: the count that compaction reads is off.
- **The audit is skipped when the Library changed during the run:** foreign code in a `read` may create or
  delete blocks, and the next run reads those changes. A patch that sees the change log move while it runs goes
  full instead.

### A reader of the scene's results asserts or crashes on a null handle
- **Symptom:** a walk over `Scene::evaluatedObjects()`, `results()` or the BVH's primitives passes a null
  `BlockHandle` on (`Doc::result` fails "found", a `lib.get` returns null, a pick returns nothing), or a test
  that expected `evaluatedObjects().size() == 0` after removing everything finds places left.
- **Cause:** places are stable since the evaluator plan's S3. An object that leaves the scene leaves its place
  vacant: a null handle, `EvalStatus::Vacant`, an empty box. The places are laid out again only by a full
  lookup (`Changes::all`), for example after more than max(64, places / 4) vacancies.
- **Fix:** skip null handles; count objects with `ObjectEval::member` or a non-null handle, not the number of
  places. `children()` and the BVH's queries already skip vacant places.

### A test that checks the order of places, children or BVH results fails after S3
- **Symptom:** a test expected the members first, in the scene's order (`evaluatedObjects()[2] == b` after
  removing and re-adding `b`, the scene's order deciding between twin picks, `objectsInRegion` in the scene's
  order), and now finds another order.
- **Cause:** a place keeps its object while it stays, and a new object takes a vacant place or is appended. An
  unlink and re-link of the same object takes its old place back, so moving a member in the scene's list
  doesn't move its place.
- **Fix:** compare sets, or sort. A test that needs the scene's order can force a full lookup with an unnamed
  report (`lib.noteRefsChanged()`), which lays the places out in the scene's order again.

### A host's `read` sees the next results while a pass runs, but only in debug tests
- **Symptom:** a `read` callback that looks at `Scene::evaluated` during `evaluateScene` (to check that it sees
  the last results, whole) finds the new objects in some calls.
- **Cause:** with `auditLookups` on (coredcc's test documents in debug builds), the audit runs a fresh lookup
  after the swap, while the evaluation is still on, and calls `read` again. Those calls see the new results.
- **Fix:** record the first call of the pass only, or turn the audit off for that test.

### An object doesn't follow its driver graph
- **Is there a `SceneDrivers` for the Library,** and does the document's list of drivers name the graph
  (`DriverList::allGraphs`, or the path `driverGraphs`)? Without both the graph is data and drives nothing.
  A list that is a placeholder (its type wasn't registered when the file was loaded) drives nothing, and
  is a diagnostic.
- **Look at `SceneDrivers::diagnostics()`:** a channel the transform type doesn't have, an adapter of another
  kind, a channel driven twice (also by one subgraph used twice), a link that would make a cycle, an
  adapter inside a foreach body.
- **The object is ModelFailed:** `computeState` and the commands give the reason (FailedPrecondition, "its
  drivers: ..."). A graph that reads an object whose driver failed fails too.
- **It moves only after another edit:** the host changed something that a graph reads without a notification
  or an epoch move. `SceneDrivers` re-reads the document when the edit counter, the epoch or the time moves.
- **A cache of driven objects is stale after a graph edit:** driven objects are notified when the graphs are
  evaluated, not when they are edited. Call `SceneDrivers::update(time)` (evaluateScene does) before reading
  the cache.
- **An inner provider's change isn't seen:** it must notify its objects (`kDrivenAspect` is enough); graphs
  that read them are evaluated again then.

### A TS test's scene doesn't change after a script's model changed
- **Symptom:** after a transform model written in TS starts answering otherwise (it throws now, say),
  `evaluateScene` still gives the old result and doesn't fail.
- **Cause:** the scene's pass is incremental (P5c, part B). It evaluates only objects that were notified,
  whose parent moved, or that failed last time. A model whose answer changes without a change to the
  document isn't pure, and nothing tells the scene.
- **Fix:** call `notifyChanged(ctx, object)` after the change (`tests/wasm/scene.test.ts`), or set
  `SceneSettings::incremental = false` natively.
- **How to spot it next time:** `computeState` (TS `worldMatrix`) gives the new answer while the evaluated
  scene keeps the old one.

### `TypeMismatch: the pointer's target is of another struct type` from a Ref
- **Symptom:** `set(ctx, '<graph>.nodes[#n].params.object', ref)` fails in TS with a Ref from
  `core.object.new`, while native tests pass.
- **Cause:** TS Refs carry the block's own struct (`coredcc.Object`); native tests' pointers often have no
  struct. `coerce` compares struct ids exactly, so a param whose target is the base `coredcc.SceneObject`
  refused them.
- **Fix:** `GraphDef::setParamRef` makes a pointer to a struct that inherits from the target one to the
  target (`ApiRegistry::isA`) before it coerces.
- **How to spot it next time:** a native test that sets a pointer param with a typed `StableRef`
  (`testDerivedPointer` in `test_drive_review`).

### A TS test sees an object where it shouldn't be
- **Symptom:** an object made with `core.object.new(name="b")` is where the object made before it is.
- **Cause:** commands remember their last inputs (`LastUsedStore`): `location` came from the call before.
- **Fix:** give the inputs that matter each time.

### A benchmark's numbers don't fit the code
- **Symptom:** `bench_scene` gave 15 ms, and the same commit gave 21 ms elsewhere. Targets seemed met for hours.
- **Cause:** the program was old. The benchmarks aren't in `all`, so building and gating the rest doesn't
  rebuild them.
- **Fix:** `node tools/bench.mjs` builds before it runs, and prints the commit and the link time. CI builds
  the benchmarks, so that they compile.
- **How to spot it next time:** compare the program's time with the commit's. To find where a slowdown came
  from, build several commits from scratch, and run the programs in turns: that rules out the machine.

### Evaluating many objects is slower, and no code in its path changed
- **Symptom:** `evaluateScene` became slower by half, in two steps.
- **Cause:** `Object` had grown to 2,152 bytes. Two inline `Vector<BlockEntry>`s that only loading uses had been
  added to each object.
- **Fix:** what few objects have is allocated when it is needed. A `static_assert` in `object.cc` limits the
  size (`fd1aa75`).
- **How to spot it next time:** `sizeof` of what is evaluated in bulk, before looking for slow code.

### wasm-mt-release: "ReferenceError: ENV is not defined"
- **Symptom:** `test_base_id` fails under `wasm-mt-release`, every time, before `main`.
- **Cause:** `tests/support/node_env.js` copies the environment to `ENV`, which emscripten leaves out of a release
  build when the program doesn't read the environment.
- **Fix:** none yet. The debug build, which the gate uses, isn't affected.

### CI: clang-cl fails in MSVC's `<format>` ("implicitly-deleted default constructor of 'basic_format_arg'")
- **Symptom:** both clang jobs fail in litestl's `binding.cc`, inside `__msvc_ranges_tuple_formatter.hpp`. MSVC
  builds, and the same commit builds locally.
- **Cause:** GitHub's Windows image has LLVM 20 in `C:\Program Files\LLVM\bin`, before Visual Studio's clang on the
  PATH. MSVC 14.52's STL needs a newer clang. The "Compiler versions" step showed `clang version 20.1.8`.
- **Fix:** `tools/devshell.cmd` puts Visual Studio's `VC\Tools\Llvm\x64\bin` first.
- **How to spot it next time:** an error inside the STL's own headers, under clang only: check which clang ran.

### CI: a test's time limit fails on GitHub's machines
- **Symptom:** `test_graph_limits` failed in `native-msvc-release`: "the doubling graph took 1.16693 s". It passed
  locally in 0.5 s.
- **Cause:** GitHub's runners are about 2.3 times slower than the development machine, and run four tests at a time
  on four cores.
- **Fix:** limits on time are for catching runaway work (hours), so they get room: 5 s there.
- **How to spot it next time:** a test with `steady_clock` that fails only in CI. `grep -rln steady_clock tests`
  lists them.

### CI: `test_scene_growth` fails "a budget that drops as many deletions"
- **Symptom:** "0.0782 ms for 100, 7.1124 ms for 1600" in `native-clang-release` (run 48065496050, 2026-12-08); a
  re-run passed.
- **Cause:** two things. `enforceBudget` took records out with `remove_at(0)`, one shift each, so eviction was
  quadratic (fixed in `1d186c5`). The rest is memory latency: 100 records fit in cache and 1600 don't, so the small
  run's time is too good and the ratio sits near the limit of 64. Every part of dropping a record (discard, bags,
  command, free) slows by the same factor, about 2.3x per record from 1600 to 6400, which is the cache's signature
  rather than an algorithm's.
- **Fix:** the sizes are 400/6400 since the relations-index plan's S5 (2026-12-13). Before, building 6400 blocks
  with one delete each took about a minute, because each delete walked the whole library three times
  (`DeleteObjects::children`, `KeptWorlds::remember`, and `deletePreview`'s `usersOf`, which rebuilt the relations
  whenever the epoch moved). The relations index (S1-S4) made a delete independent of the library's size, so the
  case now takes about 0.13 s at 6400 in clang release and 1.5 s in msvc debug. Locally the ratio is about 30 at
  400/6400, against the limit of 64.
- **How to spot it next time:** make `grows()` print always, and time the phases with `steady_clock` around them. If
  every phase grows by the same factor, it is the cache; if one grows faster, that one is the algorithm.
  `testOneDelete` in the same file counts what the relations index does for one delete at 400 and 6400 blocks; if
  it fails, a delete has started to depend on the library's size again.
- **Again at 400/6400 (2026-12-15):** another repo's CI (clang release) failed it with "0.5897 ms for 400, 39.93 ms
  for 6400", a ratio of 68.
  - Larger sizes don't help. Each run built one history and dropped it at once, while it was still in the cache.
    That small run is about twice as fast per record as dropping a cold history, at every size from 200 to 3200.
    So the ratio stayed at 20 to 46 locally whatever n was.
  - Dropping is linear. The time per record levels off at large sizes: 2.7 us at 400, 4.5 us at 12800, and 3.9 us
    at 51200. Most of it is freeing the records; destroying the blocks is about a tenth.
  - Fix: each run now builds 16n objects in histories of its size and drops them all. The small histories are then
    as cold as the large one, and the ratio is 17 to 22 at every n.
  - n is 800 in release. At 400, an injected quadratic costing one pointer read per pair of records gave a ratio
    of 48 to 59 and passed; at 800 it gave 123 to 128. Debug builds keep 400 for time: the case takes 8 s at 800
    in clang debug.
  - Lesson: when a growth case's small run reuses data it has just built, check how much of its speed is the cache.
    Time it again with the small run made cold.

### A relations audit fails: "the relations index is stale"
- **Symptom:** `Library::auditRelations()` (or `collect()` while `auditsRelations()`, or `CommandDoc` after a
  command, undo or redo) fails with Internal: "the relations index is stale: a reference of 'X' to 'Y' changed
  without writeRef(owner, ...) or noteRefsChanged(owner)".
- **What it means:** block X's `forEachRef` now reports a different number of references to Y (of some kind) than
  the index counted. If X has no entry in the index at all, Y is any target X reports, or "nothing" when it
  reports none; "a block with no record" is a target that isn't in the Library.
  Some write to one of X's cells wasn't reported with X as the owner.
- **The usual causes:**
  - a cell assigned directly (`cell.target = ...`, or a struct copied over one) instead of `writeRef(owner, ...)`;
  - `initRef` on a cell that then joined X's list without `noteRefAdded(X, cell)`, or a cell that left without
    `noteRefRemoved`;
  - a report naming the wrong owner: another block's handle, or a `Scene` method given a handle that isn't the
    scene's own block (it is then a null owner, and nothing is reported);
  - a provider whose `forEachRef` changes what it reports without any write (a kind that depends on state, cells
    built on the fly), or a block restored by the host's own undo without `noteRefsChanged(X)`.
- **The same message from a delta** ("stale", naming X and the target it lost): `noteRefRemoved` or
  `writeRef(owner, ...)` took away a reference the index never counted. It is reported once, and the block is
  enumerated again, so the next audit passes; the missing report happened earlier, when that reference came in.
- **Finding the writer:** turn the audit on (`setAuditRelations(true)`) and call `auditRelations()` after smaller
  and smaller steps of the failing test; the first step after which it fails holds the write. Then look in that
  step for writes to X's cells (search for the cell's member name), and check each names X. A quick check that a
  report is the culprit: add `noteRefsChanged(X)` after the suspect write; if the audit then passes, the write
  was the unreported one.
- **The other audit messages** ("has an entry for a block that isn't indexed", "reverse table names a user ...",
  "reverse table misses users") are bugs of the index itself (`lib/relations.cc`), not of a writer. "a provider's
  forEachRef failed" means a provider set a sticky error while being enumerated; take the error to see why.

### The test app's screenshot shows only the background
- **Symptom:** in TA3, `shot()` gave a canvas of the background color, although `frame()` had drawn the
  gizmo without a WebGPU error.
- **Cause:** the test app runs in a hidden NW.js window. A hidden window doesn't composite frames that were
  drawn outside `requestAnimationFrame`, and rAF doesn't run there, so `capturePage` returns an old frame.
- **Fix:** the testbus method `pixel(x, y)` reads the canvas texture back from the GPU
  (`copyTextureToBuffer`; the canvas is configured with `COPY_SRC`). `ta3.test.ts` asserts on that.
- **How to spot it next time:** a screenshot that doesn't change after a draw, in a window that isn't
  shown. Read the pixel from the GPU before suspecting the renderer.

### A rotate gizmo's turn has the wrong sign, or none, in some views
- **Symptom:** a drag-math test failed for views where the eye is close to the gizmo: a turn came out with
  the wrong sign, or as no turn at all.
- **Cause:** the ring passed behind the eye. Such a ring projects to no closed curve on the screen, so it
  has no orientation there, and the sign of a turn can't be taken from it.
- **Fix:** the turn's sign comes from the screen's handedness at the pivot (`screenHandedness`). The test
  checks the sign only where the whole ring is in front of the eye (step 3's notes).
- **How to spot it next time:** check whether every point of the ring has `ViewPoint::behind == false`
  before blaming the turn's math.

### MSVC refuses a `std::span` of a struct (C2233) only in Unreal
- **Symptom:** the Unreal spike's module failed with C2233 ("arrays of objects containing zero-size
  arrays are illegal") at a `std::span<const InputEvent>`. Native builds were fine.
- **Cause:** `InputEvent` had a `litestl::util::Vector<PointerSample, 0>`. litestl keeps the inline storage
  in an array, and a zero-size array is an MSVC extension, which Unreal's flags turn into an error.
- **Fix:** `Vector<PointerSample, 1>` (`tool/input.h`). Don't give a litestl Vector 0 inline elements in
  a type that a host may see.
- **How to spot it next time:** C2233 pointing at a litestl Vector member. `tools/unreal-spike.mjs` builds
  the headers with Unreal's flags (S11).

### Eigen's C4668 in an Unreal module, although coredcc's includes are wrapped
- **Symptom:** C4668 in Eigen (`__LDBL_MANT_DIG__`, `__BYTE_ORDER__`) in translation units that include
  ITF headers, and in the module's generated file. The coredcc includes were all inside the warning push.
- **Cause:** the module put `extern/litestl/` on the include path, so engine headers that include
  `"Math/Vector.h"` (CoreUObject's `Misc/WorldCompositionUtility.h`) found litestl's `math/vector.h`,
  because Windows' file system ignores case. litestl's math, and Eigen with it, came in outside the push.
  Moving litestl's root to the system path broke litestl instead: its own `"math/matrix.h"` then found
  Unreal's.
- **Fix:** litestl includes its own headers, and Eigen, by relative path, so the module's include roots
  are only `source/` and `extern/`, and C4668 is an error again outside the push. Don't put
  `extern/litestl/` back on a host's include path.
- **How to spot it next time:** compile the failing file with `/showIncludes` from `Engine\Source` (where
  UBT runs the compiler) and look for an `extern\litestl` path under an engine header.

### A View from an `FSceneView` validates as "not a perspective"
- **Symptom:** `ViewFromSceneView` failed with "the projection isn't a perspective one: ortho is missing"
  for a view that a test built.
- **Cause:** `FViewMatrices::GetProjectionNoAAMatrix()` is only filled when the renderer adds TAA's jitter
  (`SaveProjectionNoAAMatrix`). Before that it is the identity.
- **Fix:** `ComputeProjectionNoAAMatrix()`, which takes the jitter out of the live projection.
- **How to spot it next time:** log the matrix. An identity projection is the sign.

### A facade renamed like a library function calls itself, or fails to compile
- **Symptom:** after a facade was renamed to match its C++ function (`libraryResolve` → `resolvePlaceholders`,
  `layoutJson` → `parseLayout`), its body failed with "call to 'resolvePlaceholders' is ambiguous" or "no
  matching function for call to 'parseLayout'".
- **Cause:** facades are declared in `coredcc::script`. Unqualified lookup inside a facade finds the facade's
  name in `script` first, so the library function in `coredcc` is hidden. When both are visible, a call that
  converts its arguments can also be ambiguous. If the signatures happen to match, the facade calls itself and
  recurses, with no compile error at all.
- **Fix:** qualify the call with `coredcc::` (naming pass, step 5). A test helper named like the renamed
  function (`fixture::newGraph` after `createGraph` → `newGraph`) needs the same care: it was renamed to
  `makeGraph` before the rename.
- **How to spot it next time:** before renaming a facade, grep for the new name in `source/coredcc/<module>/`
  as well as in `bind/`. Any hit is a call that has to be qualified.

### An enum bound in place of its accessors is missing in scripts
- **Symptom:** after `typeValue`/`setType` and `pointerValue`/`setPointer` were removed in favor of typed
  `InputEvent` members, the wasm tests (`spike_ts` and the test app) failed. Native tests passed.
- **Cause:** binding the enum type (`Binder<EventType>`) does not bind the struct member that has that type.
  The member needs its own `BIND_STRUCT_MEMBER`.
- **Fix:** `BIND_STRUCT_MEMBER(st, type)` and `(st, pointer)` in `tool/bindings.cc` (naming pass, step 3).
- **How to spot it next time:** when an accessor is removed, grep the struct's `defineBindings` for the member.
  No native bind test read these members, so only the wasm gate caught it.

### The gate fails with "the code changed while the gate ran"
- **Symptom:** `node tools/gate.mjs` built and tested everything, then failed at the end.
- **Cause:** the gate takes a digest of the tree when it starts and when it ends. Any edit in between fails it,
  even an edit in a submodule or in a file the build doesn't use, because the results no longer match the tree.
- **Fix:** don't edit the worktree while a gate or `tools/unreal-spike.mjs` runs. Prepare edits elsewhere (the
  naming pass kept edit scripts in a scratch folder) and apply them afterwards.
- **How to spot it next time:** the message names the digest. Check `git status` against what you changed
  during the run.

### clang-format on a whole file rewrites lines the change didn't touch
- **Symptom:** after `clang-format -i` on the files a rename touched, the diff had dozens of hunks that only
  re-wrapped code or comments.
- **Cause:** not every file in the tree is formatted to the current `.clang-format`, so formatting a whole
  file reformats lines that are unrelated to the change.
- **Fix:** run clang-format, then reverse the hunks that only change whitespace or comment markers
  (`git diff -U0`, keep the reformat-only hunks, and `git apply -R --unidiff-zero` them). The lines the change
  touched keep their new format.
- **How to spot it next time:** `git diff -w --stat` against `git diff --stat`. A large gap means reformatting.

### A tree-wide rename changes a name the engine owns
- **Symptom:** the Unreal spike failed with "'DrawRecord': is not a member of 'FCanvas'" after `DrawItem` was
  renamed to `DrawRecord`.
- **Cause:** a word rename over `apps/` also matched Unreal's own `FCanvas::DrawItem`.
- **Fix:** keep the engine's name (`Canvas->DrawItem(L)`). The spike report also needs care: when the build
  fails, `build/unreal-spike/report.txt` is the previous run's and still says "11 of 11 passed".
- **How to spot it next time:** check the exit status of `tools/unreal-spike.mjs`, not only the report.
  Before renaming, grep the spike for `->Name(` and `::Name` on engine types.

### Nested script commands fail with "Maximum call stack size exceeded" on N-API
- **Symptom:** TA1's A1 (a script command that invokes itself) passed on wasm-st, but on the native test app it
  failed with `Internal: exec: Maximum call stack size exceeded` instead of OutOfRange "nested deeper than 32".
- **Cause:** under N-API each level's C++ frames (executor, binding dispatch, foreign call) are on the thread's
  stack, which V8 counts against its own limit; under WASM they are in linear memory. About 22 levels fit in a
  Debug build and 25 in RelWithDebInfo, with Node's default `--stack-size`.
- **Fix:** none yet; A1 accepts the stack error on native (P6a plan, "Outcome", step 4). `node --stack-size=4000`
  lets all 32 levels run, which confirms the cause.
- **How to spot it next time:** a JS RangeError text inside a coredcc Status means the stack, not coredcc, ran
  out. Count the levels with a command that stops at a given depth.
- **The margin is thin (Debug, NW.js).** On A5's U1 branch, 8 more bytes in `PropertyDef` (a `bool` in
  `EnumMeta`: `PropertyBag` 3,200 to 3,232 bytes) turned A1's clean RangeError into a renderer crash:
  `testapp_napi` lost its CDP socket. The minidump (`apps/testapp/test-artifacts/ta1-*/crash-reports`) showed
  a breakpoint exception (0x80000003, V8 giving up) with about 1,029 KB of the main thread's stack in use,
  just past V8's limit of about 984 KB. Keep frames on the command path from growing: check
  `sizeof(PropertyDef)` and `sizeof(PropertyBag)` (a `template <int> struct S; S<sizeof(X)> s;` compile
  error prints them) when adding members to defs, and run `testapp_napi` in Debug.

### An addon loads in Node but the NW.js page dies at its `require`
- **Symptom:** in NW.js, the page stops at `require('...node')` with no error and no log line, and nw.exe exits 0.
  The same file loads in Node.
- **Cause:** the addon imports the node-api functions from `node.exe`. NW.js has them in `node.dll`, so the
  loader can't bind them and the renderer ends.
- **Fix:** build the addon with `coredcc_napi_addon` (`cmake/CoredccNapi.cmake`), which delay-loads `node.exe`
  and links `bind/napi/delay_load.cc`, whose hook answers with `node.dll` or the host exe.
- **How to spot it next time:** `dumpbin /imports` on the `.node`. `node.exe` should be among the delay-load
  imports, not the ordinary ones.

### LNK1104 on a `.node` file
- **Symptom:** relinking `coredcc.node` or `coredcc_testapp.node` fails with LNK1104, "cannot open file".
- **Cause:** a running Node or NW.js has the addon loaded, and Windows keeps a loaded DLL locked.
- **Fix:** end that process (a test app left open by `pnpm run launch`, or a hung test), then build again.
- **How to spot it next time:** `Get-Process node, nw` before a build that relinks an addon.

### "already in use by another environment" from coredcc's addon
- **Symptom:** a `require` or `process.dlopen` of the addon throws that message.
- **Cause:** the addon serves one `napi_env` per process. A `process.dlopen` of a file that is already loaded runs
  its init again with a new env, and so does a worker thread, or a `require` after the require cache was cleared.
- **Fix:** require it once, on the main thread, and keep the exports. `load()` returns the same backend again.
- **How to spot it next time:** the refusal is `install`'s (`bind/napi/addon.cc`); `checks.cjs` in `tests/napi`
  shows the `dlopen` that triggers it.
- **Not this cause:** a first `require` that `install` refused (its scan found signatures it can't marshal).
  Until the P6a review, that refusal kept the env claimed, so each later `require` gave this message instead of
  the list. Now the list comes back each time. With an older build, look for the first `require`'s error.

### A native crash in the test app leaves no dump and no message
- **Symptom:** on the native backend, the page vanishes (the CDP socket closes), NW.js exits 0, and there is no
  crash dump and no `CDCC_CHECK` text in nw.exe's output.
- **Cause:** with the CRT's dialogs off, `abort()` is `_exit(3)`: nothing for crashpad to write. The renderer's
  stderr reaches no one.
- **Fix:** read `<--apptest-log>.stderr`. The native page sends the addon's stderr there (`testapp::redirectStderr`);
  a failed test keeps it in `apps/testapp/test-artifacts/`.
- **How to spot it next time:** `app.crashed()` is true, and the exit code says nothing.

### CI: a test app test sees exit code `null` after a clean quit
- **Symptom:** "a quit with an open document and script commands is not a crash" failed in `native-clang-debug`
  with `null !== 0` at `(await app.exited).code`. The test took about 10 s. Its artifacts had no crash dump, and
  `cdp-log.json` showed nothing but the start-up lines. Run 46356087406 (bd28734): a rerun of the job passed.
- **Cause:** NW.js answered `quit` but did not exit within the 5 s that `close()` in `apps/testapp/tests/harness.ts`
  allows, so the harness killed it, and a killed child exits with code `null`. GitHub's runners are slow
  (see "a test's time limit fails on GitHub's machines").
- **Fix:** none yet; the rerun passed. If it recurs, give the kill timer in `close()` more room.
- **How to spot it next time:** the code is `null`, not a number, and the test ran about 5 s longer than usual
  (the kill timer).

### PowerShell: `[IO.File]` writes into the wrong checkout
- **Symptom:** a file written with `[IO.File]::WriteAllText('docs/x.md', ...)` from a worktree changed the main
  checkout's copy instead (P6b, 2026-11-29).
- **Cause:** .NET resolves a relative path against the process's current directory, which `cd` (Set-Location) in
  PowerShell does not change. The tool's shell started in the main checkout.
- **Fix:** give `[IO.File]` absolute paths, or write with a tool that takes them. Restore the other checkout with
  `git -C <checkout> checkout -- <files>`.
- **How to spot it next time:** `git -C <main checkout> status` after any scripted write.

### A ctest regex through `devshell.cmd` runs a program named after part of it
- **Symptom:** `ctest -R "^(a|b)$"` run through `cmd.exe /c tools\devshell.cmd` failed with "'b$' is not
  recognized as an internal or external command".
- **Cause:** cmd.exe reads the `|` in the regex as a pipe; Node's `spawnSync` doesn't quote it.
- **Fix:** run `ctest.exe` directly (it needs no Developer environment). It sits beside the `CMAKE_COMMAND` that
  `CMakeCache.txt` names, which is where the tool that hit this (the retired `tools/ubertopo-spike.mjs`) took it
  from.

### A build started from Git Bash sits at a `cmd` prompt and builds nothing
- **Symptom:** `cmd //c "tools\devshell.cmd cmake --build ..."` from Git Bash, with `MSYS_NO_PATHCONV=1`
  exported, ran for ten minutes in the background with no compiler output. It looked like a slow full
  rebuild. The log held cmd's banner and a `C:\...>` prompt.
- **Cause:** most likely the `//c`. Git Bash turns it into `/c` only while path conversion is on. With it
  off, cmd.exe gets `//c`, takes no command from it, and waits for input.
- **Fix:** start builds from PowerShell: `cmd /c "tools\devshell.cmd cmake --build --preset ..."`.
- **How to spot it next time:** a build log with "Microsoft Windows [Version" in it and no `[n/m]` lines.
  Read a background build's log once, early, before waiting on it.

### An Unreal automation test fails although every check passed
- **Symptom:** `Coredcc.History.S12` reported `Fail` with no failed `Test*` call; the log showed only the
  history's own `UE_LOG(..., Error, ...)` lines.
- **Cause:** UE's automation framework counts every Error-verbosity log line during a test as a test error.
- **Fix:** a test that provokes an expected error declares it: `AddExpectedErrorPlain(TEXT("flaky undo"), ...)`.

### faberforge: `tools/eslint.mts --fix` on a directory rewrites other files
- **Symptom:** after `node tools/eslint.mts --fix addons/builtin/coredcc/src ...` in faberforge, six unrelated
  files under `scripts/` and `addons/builtin/litemesh/` were modified.
- **Cause:** the wrapper's project service lints and fixes more than the files named.
- **Fix:** name files, not directories, or `git checkout --` what it touched outside the change. The coredcc
  addon is outside the root TS program, so eslint checks little of it anyway.

### "the target isn't representable: the translation differs" from a script's transform type
- **Seen:** faberforge's `core.object.setParent(... keepWorld=true)` refused random objects, although its inverse
  and decompose were right.
- **Cause:** shear. inverse(parent) * world has shear when either object has nonuniform scale and they are rotated
  against each other, and location, rotation and scale can't hold it. The translation is checked first, and in a
  model whose world is parent * local (row vectors) the parent's translation goes through the child's matrix, so a
  wrong rotation or scale shows up there.
- **Check:** retry with uniform scales; if that is exact, the model is right and the target can't be represented.

### A pre-commit gate fails with "the code changed while the gate ran"
- An edit of a source file during the run, even of a comment, fails it after the tests pass. Work in another
  checkout while it runs, and run it again.

### A native test dies of an access violation now and then
- **Symptom:** `test_lib_library_hostile` exits with 0xC0000005 (ctest: "SegFault", Git Bash: 139) after all
  of its output, about once in 20 runs on a busy machine and never on an idle one. Seen in forgedcc's Debug
  CI and in loops while other builds ran. No assert fails first.
- **Cause, as far as it is known:** the machine was out of memory to commit.
  - With memory free, about 750 runs passed. Under a per-process memory limit (a job object) the test fails
    cleanly at most limits: the loader's 160 MB probe is refused and an assert reports it. At a limit where that
    allocation just fits, about one run in a hundred dies as in the symptom.
  - What fails after the big allocation is not known. No "allocation error" line from litestl's allocator
    comes first, which points at the stack failing to grow: when Windows can't commit the next stack page,
    the thread loses its guard page and a deeper call faults.
  - Since litestl `6571a5b` (coredcc's pin from 2026-12-03) a failed `alloc::alloc` prints that line and
    aborts, where it used to return null to containers that didn't look. A probe that may fail uses
    `alloc::tryAlloc`, as the loader's does.
- **Fix:** none in the loader. Every native test now reports a crash on stderr (`tests/support/no_dialogs.cc`),
  and forgedcc runs this test alone.
- **How to spot it next time:** read the report.
  - "in the part of the stack that is reserved and not committed" and a small "left to commit" mean out of
    memory. A test that dies of 0xC0000005 with no report at all had no stack left to run the report on, which
    means the same.
  - "a null pointer" with memory left is a bug. Symbolize the frames:
    `llvm-symbolizer --relative-address --obj=<exe> 0x<offset>`.
  - Git Bash's exit codes: 139 is 0xC0000005, 127 is a stack overflow (0xC00000FD) or a fail-fast, and 3 is a
    breakpoint from a failed `test_assert` or an abort.
  - To make a test run out of memory on purpose, run it in a job object with `JOB_OBJECT_LIMIT_PROCESS_MEMORY`.

### coredcc's targets fail on warnings in litestl's headers, in a host's build
- **Symptom:** with `COREDCC_WERROR` on in a host that added litestl itself, `coredcc_command` and what it links
  fail with about 1000 errors in `litestl/util/vector.h`, `string.h` and the binding headers (`-Wsign-compare`,
  `-Wunused-parameter`, `-Wreorder-ctor`).
- **Cause:** litestl's headers aren't clean at `/W4`. In coredcc's own build they are system headers, because
  coredcc adds litestl with `SYSTEM`. A host that adds litestl without it passes them with `-I`.
- **Fix:** `coredcc_target_flags` adds litestl's include roots to each coredcc target as `SYSTEM PRIVATE`, which
  turns `-I` into `-imsvc` (clang-cl) or `-external:I` (MSVC) for that target only. The host's targets are
  untouched.
- **How to spot it next time:** the `host_litestl_werror` test builds that layout. In a compile command of a
  coredcc file, look for litestl's directory after `-I`.

### "runSub(X): 'Y' has no redo slot ... and 'X' has a redo slot and isn't RerunSafe"
- **Symptom:** a script command (or a native one) that ran fine before now fails at the
  first sub-command that makes a block, a node or a journal step. Or its redo fails with
  that message after an undo.
- **Cause:** the re-run rule (architecture §6, "Redo"). `Y`, or a command above it, has no
  `redo` slot, so its redo would throw `X` away and make it again with new ids. The check
  runs at every runSub, at redo time too, so a redo whose exec takes another branch than
  the first run is refused there.
- **Fix:** give `Y` a `redo` slot (a no-op is enough when its sub-commands hold all of its
  work: they are redone in order). Mark `X` RerunSafe only if running it again from the same
  inputs gives the same state with the same identities, and add its case to
  `tests/scene/test_scene_rerun.cc`. A NoUndo top-level command is exempt, since nothing
  redoes it.
- **How to spot it next time:** the message names both commands. In tests, a fake script
  command registered with the slots "canRun exec undo byteSize discard" has no redo.

### "'X' needs input 'y'", "'X' left its output 'y' unset", or "y: needs a value (it isn't Optional)"
- **Symptom:** a run, `canRun`, a redo or an interactive commit that worked before optional-props O3 fails
  with one of these; or a datapath read of a pointer gives "the getter of 'y' returned no target".
- **Cause:** only an Optional property may be absent (`docs/plans/2026-12-02-optional-props.md` §4.2-§4.3).
  An input without an explicit default that isn't Optional must be given; an output like it must be written,
  and not with `Undefined`; a Pointer member whose getter can give no target must be Optional.
- **Fix:** decide the def (`docs/optional-audit.md`, "Deciding"): mark it `PropAccess::Optional` if it may
  be empty in a valid state, give it an explicit default if the implicit one is meant, or give the input in
  the caller. A test fixture's def is decided the same way. Regenerate the inventory's golden file
  (`COREDCC_UPDATE_INVENTORY=1`) if the def is in `source/`.
- **How to spot it next time:** the message names the command and the property. A required input is refused
  before the command's `canRun` runs, so a breakpoint there is never hit.

### "fromContext('p') found nothing" or "the context root 'R' has no such path"
- **Symptom:** a command with a `fromContext` input (the stroke tool's `core.stroke.apply`, a script's
  `fromContext(...)`) fails to run or begin, though it worked with another document or host.
- **Cause:** "found nothing" is a required input whose path is empty now: no active object, an empty
  pointer, or a member the active object's struct doesn't have. "has no such path" is the static check:
  the Context's root type lacks a step of the path. For the stroke tool, that is usually a root without
  `toolSettings`.
- **Fix:** give the input in the run, make the context hold something there, or add the missing member to
  the root (`ToolSettingsStore::addCollectionTo(root)` for `toolSettings`). A typo in the path is fixed in
  the def.
- **How to spot it next time:** both messages name the command, the input and the path; the second also
  names the root's struct. `lastCommand().captured` lists what a run captured.

### Undo fails with "undo: a group is open"
- **Symptom:** every undo and redo fails with "a group is open" (or "a group is open until
  the interactive command ends"), and nothing changes.
- **Cause:** a `beginGroup` without its `endGroup`. Undo, redo and rerunHead refuse while a
  group is open, so that a group is never half recorded. The second message means an
  `UndoGroup` went out of scope during a drag: its group ends when the drag is committed or
  cancelled, and debug builds assert where it happened.
- **Fix:** end every group on every path: use `UndoGroup` rather than the bare calls, and
  don't let one go out of scope while an interactive command it began is still open. A host
  that clears the history calls `CommandExecutor::clearHistory`, which discards an open
  group; `UndoHistory::clear` can't see it.
- **How to spot it next time:** `CommandExecutor::groupDepth()` is not 0 between UI
  actions, and `openGroup()` shows what went into it.

### Undo does nothing and reports no error, and `canUndo` is false after it
- **Symptom:** undo returns ok but nothing changes, and nothing older can be undone. Or redo
  returns ok, nothing is redone, and the redo side is gone.
- **Cause:** the preflight found a lost history: a command's `checkUndo` (or `checkRedo`)
  answered `HistoryLost`. For `core.property.set` that is a Library that is gone, or a path
  that no longer resolves while its owner block exists (a NoUndo rename of a keyed item).
  `LinearHistory` then stops undo there as at a barrier and releases the records below it.
- **Fix:** read `LinearHistory::lastNotice()` (TS: `cdcc.historyNotice(ctx)`), which names
  the command and the cause. Find what lost the history (a journal cleared by an outside
  write, a rename with NoUndo) and route it through a command.
- **How to spot it next time:** `historyState().undoId` drops to 0 after an undo that
  returned ok. A refusal that can pass ("'X' can't be undone: ...") returns an error
  instead and changes nothing.

### Undo fails with "... failed and was redone; undo can try again" (or "nothing before it can be undone")
- **Symptom:** undo returns an error, but nothing changed: the document is as before the
  undo. With "nothing before it can be undone", `canUndo` is false after it too.
- **Cause:** a command's `undo` failed while acting (it set the sticky error), after
  the preflight had passed. `CommandRecord::undo` then redid what it had undone (a
  roll-forward), so the record is applied as before. If the failing command has a
  `checkUndo` slot, the record is kept, and the next undo tries again; if it fails again,
  or the command has no `checkUndo`, `LinearHistory` sets a barrier above the record, as
  for a lost history.
- **Fix:** the first error in the message is the command's own. Fix what made it fail; if
  that can be checked without acting, add a `checkUndo` that refuses (the undo then
  changes nothing and says why) or answers `HistoryLost`.
- **How to spot it next time:** a roll-forward that fails too ("rolling forward, a redo
  failed too") is the bad case: the record and the redo side are dropped, because what is
  applied is unknown. It means a command's `undo` or `redo` isn't atomic or exact.

### A test app test fails with "could not connect to CDP on port N: no page target yet"
- **Symptom:** in the `testapp` ctest, every test of one file fails, and the first error is
  this one from `CdpClient.connect` (`apps/testapp/cdp.mjs`). Seen once, on CI's
  `wasm-st-debug`, in `ta3.test.ts`.
- **Cause:** NW.js started, but its page didn't appear within the 20 s connect timeout.
  `node --test` ran up to four test files at once, each launching its own NW.js, on a small
  runner. `RUN_SERIAL` keeps other ctests away, not the suite's own files.
- **Fix:** `run-tests.mjs`, which `pnpm test` and the ctests use, runs the files four at a
  time, then those in its `alone` list (now `ta3.test.ts`) each by itself. If another file
  does this, add it to `alone`.
- **Again, 2026-12-04:** `ta0`, `ta1` and `ta2` all failed this way in one run of CI's `wasm-st-debug`
  (run 47235468101, `2cd8c8c`), on a runner that had been queued for forty minutes. `alone` is for one slow
  file, and this was the first batch of four.
  - **Fix:** on CI (`CI` is set) the files run two at a time, and `CdpClient.connect` waits 60 s for the page.
    A page that never comes now takes a minute to fail.
- **How to spot it next time:** the error names the connect, not an assertion, and the same
  file passes when re-run.

### CI: "a renderer crash is detected" fails with "socket closed without close()"
- **Symptom:** in `testapp_napi` on CI's `native-clang-debug`, `ta0.test.ts` failed at
  `assert.ok(app.crashed(), ...)`, after about 17 s. Run 47221917956 (baa564b); the other five jobs
  passed, and the commit didn't touch the test app's page.
- **Cause:** the test sent `Page.crash` and then made a call with a 5 s limit. It took a failed call to
  mean that the socket had closed. On the slow runner the call timed out first, with the crashed renderer
  still on its way out, so `crashed()` was still false.
- **Fix:** the test waits for the app to exit (up to 30 s) before it looks, as the abort test in
  `ta1.test.ts` does (5225514).
- **How to spot it next time:** an assertion about a crash or an exit right after a call with a short
  `timeoutMs`. A timeout and a closed socket both give `ok: false`.

### A test app test fails with "EPERM, Permission denied" on a folder in `test-artifacts`
- **Symptom:** in `testapp_napi`, "two instances run side by side, and both profiles are deleted"
  (`ta0.test.ts`) failed in `close`, at `fs.rmSync` of `apps/testapp/test-artifacts/pair-a-...`. Seen once
  in ten local runs of `native-clang-debug`, on a machine busy with other builds (2026-12-06). One more of
  the ten failed, and its output wasn't kept.
- **Cause:** `close` (`tests/harness.ts`) deleted the test's artifacts folder right after NW.js exited, and
  Windows still held it. The profile next to it is deleted by `deleteProfile`, which tries again for three
  seconds; the artifacts folder had one try.
- **Fix:** the `rmSync` has `maxRetries`, which tries again on EPERM, EBUSY and ENOTEMPTY.
- **How to spot it next time:** the error is from `rm`, not an assertion, in a test that passed everything
  before its `close`, and the same test passes when run again.

### The relations index forgets a block's references after a provider failed twice
- **Symptom:** after a provider's `forEachRef` failed, `usersOf` misses a user whose cells are plainly there, or
  a later `auditRelations()` says the index is stale for a block that reported every change.
- **Cause:** `forEachRefWith` reports a failure only when the provider sets a *new* sticky error. While one is
  still pending (nobody took it), a second failing enumeration looks like success, and a rescan records the
  cells it got before the failure (often none) as the block's references, and marks it clean. Found in S3 of the
  relations-index plan: `destroyFromHistory` settles once to find Strong users and again before its sweep, and
  takes the sticky error only at its end.
- **Fix:** `Library::forEachRefWith`, through which every enumeration of a provider or attachment passes,
  takes any pending sticky error before calling the provider and checks whether the provider set one. If it
  did, the call fails (its Status carries the provider's message) whether or not an error was pending. The
  earlier error then goes back as the sticky one (the first error wins, as in `Runtime::setStickyError`);
  with none pending, the provider's stays sticky as before. Tests: `tests/drive/test_relations_sticky.cc`.
- **How to spot it next time:** a provider failure in the log, then a stale index; `RelationsStats::rescans`
  moved for the block although its rescan should have failed.

### lld-link: "IO failure on output stream: no space on device"
- **Symptom:** the gate's build fails while linking, on a test that the change didn't touch. Then git and the
  shell fail too, with "No space left on device".
- **Cause:** C: is full. Each worktree's `build/native-clang` is several GB, and a second preset's tree
  (`native-msvc`, `wasm-*`) is another 5 to 10 GB. Several worktrees building at once can fill the disk in
  minutes. Found in A5 stage F1.
- **Fix:** free space. Never delete another worktree's build outputs. Your own you may delete, but it
  costs a full rebuild. After the build stops at a link error, the next gate picks up where it stopped.
- **How to spot it next time:** `(Get-PSDrive C).Free/1GB` in PowerShell. Check it before a gate or a
  `gate.mjs ci --only` run, and wait when it is under 4 GB.

### A test fails because it took version 2 to mean "a newer build"
- **Symptom:** after `kVersion` moved to 2, a test that builds files by hand (`RawFile`) expects Unsupported and
  gets InvalidArgument, or a golden differs in one byte and the checksum.
- **Cause:** the test wrote `2` where it meant `kVersion + 1`. A code a build doesn't know is "from a newer
  build" (Unsupported) only in a file of a later version than its own; in its own version it is damage
  (InvalidArgument). Found in `test_io_review` in A5 stage F1.
- **Fix:** write versions relative to `detail::libio::kVersion`. Regenerate a golden from the test's
  "the golden is now:" output, after checking which bytes differ.
- **How to spot it next time:** search the tests for a literal version beside `RawFile::version` or
  `minReader`.

### "coredcc assertion failed: ... (a NUL in a name, key or string)" while reading fields
- **Symptom:** a hostile or damaged payload of fields aborts in `base/text.cc` instead of failing its read.
- **Cause:** litestl allows a NUL in a record's names, strings and enum items; coredcc's strings don't.
  Any text from a record that becomes a `PropValue`, a `KeySegment` or a name has to be checked first.
  Found in A5 stage F2 by `test_fields_hostile`: a pointer's key segment was built after the damage was
  noted.
- **Fix:** check with `memchr` before building the string, and skip the build once the read is failed.
  Names in a schema are checked once per schema (`detail::cleanNames`), not per block.
- **How to spot it next time:** `test_lib_fields_hostile` flips every bit of a payload. Run it after
  any change to `lib/field_map/read.cc`.

### A field of a payload of fields is read into the wrong def, or a pointer into the wrong block
- **Symptom:** values load into the neighbouring field, or every pointer of a list names its first target.
- **Cause:** the two places an index is kept: a file schema's field index against the layout's def index
  (`FieldPlan::def`, from `matchFields`, kept per pair of schemas for a load), and a `Ref`'s ordinal into
  the block's rows, which counts the `Ref`s in the record's order across all fields.
- **Fix:** a plan is keyed by both schemas (the file's and the layout's), never by the layout alone; a
  writer appends a row each time it writes a `Ref`, in the order it writes them.
- **How to spot it next time:** `test_fields_unread`'s `test_two_schemas` and `test_thousand_pointers`.

### `fieldDefs` gives a field no def, or `readFields` leaves a field out
- **Symptom:** `fieldDefs` (`lib/read_fields.h`) answers NotFound or InvalidArgument for a field, or a
  field written with a value is missing from `readFields`'s struct.
- **Cause, by `why`:**
  - NotFound: the field has no meta. Its schema was written before stage F4, or it is a field kept
    unread, which carries its one-field type and no def.
  - InvalidArgument: the meta isn't a def this build can read: damaged, of a kind this build doesn't
    know, or nested past 12 levels. The message says which part. "isn't of the field's type": the def
    maps to another field type than the field has (a damaged or hand-made schema, or a pointer whose
    def names another target than its `type` meta).
  - `isLaterType`: the field's type is a later build's; its value is skipped, never guessed.
  - `isNamedEntry`: the field holds a named entry kept whole (tag 0xFE); its value is skipped too.
  - To see a field's value beside its def, use `FieldValues::byField[i]` with `fieldDefs(...)[i]`: the two
    are joined by position, and a name stored twice has an entry at each place.
- **How to check:** `defValueFromBytes` on the field's `meta()` gives the data as a value; print it
  with `toString()` and compare with the table in `props/def_data.h`.

### A file saved by a host has a KITS chunk that an older golden doesn't
- **Symptom:** a saved file grows by a chunk; a byte-for-byte golden of a host's file fails.
- **Cause:** a type it writes is owned by a kit other than `core`, so the save names that kit
  (`lib/io/kits.h`). Types registered outside any kit, and `core`'s, add nothing.
- **Fix:** regenerate the golden; the chunk isn't critical, so older readers still load the file.
- **How to spot it next time:** load the new file and look at `Library::fileKits()`: it lists each kit and
  type the chunk names ([schemas.md](schemas.md), "In a file").

### A crash in `PropValue::operator=` from `Vector::contract`, in release builds only
- **Symptom:** an access violation in `PropValue::freeHeap`, called from `PropValue::operator=` inside
  `litestl::util::Vector<T>::contract()`. Release only, and not every run.
- **Cause:** litestl's `contract()` move-assigns elements into memory it just allocated, which holds no
  constructed objects. `PropValue::operator=` then frees whatever heap pointer the garbage looks like. Any
  element type whose assignment reads its old value is affected.
- **Fix:** don't call `contract()` on a Vector of such types. Size it first with `reserve_exact(n)` and append
  (`scene/custom/data.cc`, `install`). litestl fixed `contract()` in PR #48 (`e85a8a5`, pinned since
  2026-12-11), and copy assignment, which destroyed its elements twice when it had to grow.
- **How to spot it next time:** symbolize the crash frames (`llvm-symbolizer --relative-address`); look for
  `contract` under `operator=`.

### A custom property's undo fails: "definitions aren't those this step was made for"
- **Symptom:** undo or redo of `core.customProperty.add`, `.remove` or `.rename` leaves a sticky error that
  says the block's definitions aren't those the step was made for, and the block is unchanged.
- **Cause:** something changed the block's custom properties outside the history after the step ran:
  `CustomProperties::add` and the other C++ calls, which aren't undoable. Each step keeps the set of
  definitions before and after by pointer and refuses to act on another.
- **Fix:** make the edit with the commands, or only on a library whose history is clear (setting a block
  up), or clear the history after it.
- **How to spot it next time:** `CustomProperties::def(lib, block, i)` lists what the block has; the step's
  record holds `before` and `after` (`scene/custom/commands.cc`).

### A block's custom properties can't be edited after a load: "can't be read"
- **Symptom:** after a load, `CustomProperties::add`, `remove` or `rename`, or the three commands, refuse a
  block with "custom properties ... can't be read", and `custom` is empty, though the file had properties.
- **Cause:** the attachment stayed opaque. Its payload was of a later version, had no schema, didn't fit
  its schema, passed the load's limit, or had no field at all; or this build registers the type Transient
  (a build before U2). The load report has an issue for the block that says which.
- **Fix:** none needed to keep the data: a save writes the opaque attachment back as it was read. To edit
  it, load the file in a build that reads it.
- **How to spot it next time:** `lib.hasAttachment(block, type)` is true while `lib.attachment(block, type)`
  is null. A property that is missing but whose neighbours read is a field kept unread, not an opaque
  attachment: look in `custom::dataOf(lib, block)->unread` (`scene/custom/internal.h`).

### A redo warns "ran in a changed context"
- **Symptom:** `lastNotice()` (or `historyNotice` in a script, or stderr) says
  "redo of 'X' ran in a changed context: what it read from the context differs from its first run".
- **Cause:** X has no `redo` slot, so its redo ran its `exec` again, and the exec read something else than its
  first run did: another `.active` item, a host root's member, a dynamic def, a `fromContext` capture, or the
  sub-commands it ran and what they read (`docs/plans/2026-12-02-rerun-determinism.md` §4.3). The redo kept
  what it did.
- **Fix:** if the command must act on what it first acted on, take that as a `fromContext` input, or give it a
  `redo` slot. If the read is UI state that doesn't matter, such as `evaluated` results or the command's own
  `commandDefaults`, the warning is noise: don't read it in `exec`.
- **How to spot it next time:**
  - A debug build adds the first step that differs, such as "(first at step 3, an .active step)".
  - To see what is read, break on `DriftHash::read` (`command/record.h`) while the exec runs.
  - In a test, `rt.setWarningHandler` collects the warnings.

### A block stays a placeholder: "has no migrator from version N"
- **Symptom:** a load, an append or `resolvePlaceholders` leaves a block (or an attachment, as opaque) with
  the issue "fields: the block type 'T' has no migrator from version N, so its payload of version M can't be
  read as version V". It loaded before the type registered migrators.
- **Cause:** once a type has any `PayloadMigrators` entry, `in.fields` needs one for every version from the
  lowest migrator to the registered one, and checks the whole chain before it runs any. A payload older
  than the lowest migrator (version 0 too) enters the chain at the lowest one, so only a missing version
  above it is a gap: a type with migrators for 1 and 3 but not 2, say.
- **Fix:** register a migrator for each missing version, one that returns ok if the step changed nothing a
  migrator sees. A kit registers them with its types.
- **How to spot it next time:** `rt.ext<PayloadMigrators>().find(kind, type, v)` for each v from the
  payload's version (`placeholderData().version`) up.

### A migrator doesn't see a field the payload has
- **Symptom:** a migrator's `fields.field("x")` is empty, though the file has `x`.
- **Cause:** a migrator sees only what this build can read as a value, by the name it was stored under. Not
  shown: a field of a later litestl type, a named entry kept whole (a list or struct with an item of an
  unknown tag), a pointer set to null, a value nested 32 levels deep, and the earlier fields of a name
  stored twice. Those are read as without migration. Former names (`FieldLayout::formerly`) apply after
  the whole chain, so a migrator sees `rough`, not `roughness`, even one of a version after the rename.
- **Fix:** match the stored name. A type that has migrators renames fields in the migrator of the version
  that renamed them (`fieldedit::renameField`). With `formerly()` as well, `fields()` fails with
  FailedPrecondition.
- **How to spot it next time:** `writePayload` the block in the old build and list its schema's field names;
  a hand-made reader with `PayloadAccess::setSubject` runs the chain in a test.

### A read fails with "has migrators and its layout has former names"
- **Symptom:** every read of a type fails with FailedPrecondition, and its blocks stay placeholders.
- **Cause:** the type has migrators and its `FieldLayout` has `formerly()` names. Former names would apply
  after the chain, where no migrator sees them, so `fields()` refuses the two together.
- **Fix:** drop `formerly()` and rename in the migrator of the version that renamed the field, with
  `fieldedit::renameField`; or, when the first migrator came after the rename, in the lowest one.

### A migrator gives another result after a later version changed the type's defs
- **Not a bug, since the feature review:** a migrator's input is read from the file alone, by the field
  types and defs the file stores, never by the type's current layout. If a migrator's result changes with
  the layout, check that it doesn't read `Library` state that changed too. `test_input_from_file_alone`
  pins this for dropped, retyped and renumbered fields.

### After a chain, a value is wrong but the same file reads right without migrators
- **Symptom:** a field the migrators don't touch has another value, type or reference kind after a migrated
  read than after one without migrators.
- **Cause:** a bug: the rule (A5's "F3 results", "Review") is that a field the chain didn't change reads
  exactly as without migration. The F3 review found three ways this broke: a later null dropped before the
  chain, an earlier field of a name kept unread instead of offered, and unread fields rebuilt from their
  values (which lost their stored types, and took reference kinds by target, swapping weak and strong).
- **How to spot it next time:** `test_lib_fields_migrate_keep` reads one payload by hand with and without a
  subject (`PayloadAccess::setSubject`) and an identity migrator, and compares the defs and the unread
  entries byte for byte; add the failing payload to it.

### Reading fields asserts "handles are non-negative"
- **Symptom:** a damaged payload of fields trips `KeySegment::ofHandle`'s assertion in a debug build.
- **Cause:** the pointer reader made the key segment before it checked the handle read from the file. Found
  by F3's damage test, which flips each bit of a payload that has pointers with key segments.
- **Fix:** `lib/field_map/read.cc` checks the handle first and reports the payload as damaged.
- **How to spot it next time:** a value read from a file goes through the same check the entries reader
  (`props/value_io.cc`) makes before it reaches an asserting constructor.

### An object's save of a file it didn't change differs from the file
- **Symptom:** loading a file and saving it again, with no edit, changes an object's payload or the `SCHM`
  section (`test_scene_object_invariants`'s `testSameBytes` fails).
- **Causes seen** (the object schema's second review, 2026-12-12):
  - a field was given a def it didn't have in the file (a waiting object's plan made defs for values written
    without one); the rule now is that no def is made for a field that had none;
  - a field the record left out (its presence bit clear) was dropped by the read, so the schema written back
    lacked it. `ObjectReadView::keepsAbsent` keeps such fields as absent ones (`kKeptFieldTag`, value Bool
    false);
  - (third review) an absent field named like a channel was kept while the object waited, written as a
    kept field once the type arrived, and dropped by the next typed read, so the first re-save after the
    type's arrival differed from the second. Now the arrival consumes it, as a typed read does.
- **How to spot it next time:** print `payloadFieldDefs` of both payloads; a missing or extra field, or one
  whose def changed, names the cause. Compare `unreadFields()` with what a read through a layout without
  defs keeps (`keptOf` in the test).

### A value another build refused comes back, or a save loses it
- **Symptom:** after an edit, a save, an undo or a copy, a field another build wrote is gone, or the next
  build reads an old value instead of the one this build wrote.
- **History:** the second review wrote a refused value in its channel's place while the channel held the
  default, and dropped it once the channel changed (`dropRefused`). The third review (2026-12-12) found
  that this lost fields on saves and undos and changed bytes on const paths, and removed it.
- **The rule now is master's:** kept fields are written first and the object's own after them; a reader
  takes the last field of a name its channel accepts. Nothing drops a kept field. If a value seems to come
  back, check which field is last in the record (`payloadFieldDefs`) and whether the reader's channel
  accepts it (`detail::takeValue`).
- **Where it's pinned:** `tests/scene/test_scene_object_master.cc` (master's results, case by case) and
  `test_scene_object_invariants`'s `testConstPaths`.

## Techniques

### Measuring a function's stack frame
- **When:** a change touches a function on the nested-command stack (`walkPath`,
  `resolve(StableRef)`, `Walk::enter`, `setPointer`, `valueAt`), whose margin is thin.
- **How:** compile the file with its Debug command from `build/native-clang/compile_commands.json`, with
  `/clang:-fstack-usage` added, `/Fo` pointed at a scratch directory outside the tree and `/WX` dropped.
  clang-cl writes a `.su` beside the object: one line a function, its mangled name and its frame in
  bytes. For a baseline, `git archive <commit> source | tar -x -C <scratch>` and compile that tree with
  `-I<scratch>\source` in place of the worktree's. No test checks frames: `-fstack-usage` is clang only.
- **Fix:** move what grew (an error message built inline, a def, a Status from an extra check) into a
  function marked `CDCC_RESOLVE_NOINLINE` (`api/resolve_parts.h`), called only on the path that needs it.
  `/Od` gives each local its own slot, so even a `Status` temporary in a branch adds to the frame.

### Checking that a regression test can fail
- Disable the fix by changing its condition (`if (false && ...)`), not by removing the
  call, so the rest of the code path still runs. The test should fail; then restore the
  fix.
- For TS, copy the file to the scratchpad first and copy it back afterwards, then grep
  for the disabled marker to confirm it's gone.

### A memory peak measured by a sampling thread fails only on CI

- **Symptom:** a test that compares a load's charge with the most the heap held passes locally every time and
  fails on CI, with every measured peak too high by the same number of bytes (CI run 49017661771,
  `test_scene_object_load_cost`: 570 KB in each row of one block).
- **Cause:** litestl keeps a count of live bytes, not a high-water mark, so a peak is read by a thread that
  polls `alloc::getMemorySize()`. On a busy machine that thread can miss the peak, so a sampled peak is
  only a lower bound. The test took one sampled peak from another (a file's, less a base file's), and the
  base's came out low.
- **Rule:** a sampled peak may only be compared as "at least this much was held". Take away only numbers
  that don't depend on the thread (what a load holds after it), and keep the base small so that this is close
  to its peak.
- **Check:** run the test at twice the core count at once (`Start-Process` in a loop); the sampler then misses
  whole loads, and the test must still pass.

### A test that bounds the ratio of two timings fails now and then

- **Symptom:** a test that checks code is linear by timing it at two sizes fails once in the pre-commit gate
  and passes when run alone (`test_scene_object_invariants`, 2026-12-13: `large < 96 * small`, with a
  ratio of 98.7).
- **Cause:** the bound was set from the sizes alone (32 times the fields, so "about 32 to 46 times the
  time"). The measured ratio is about 80, because the large case doesn't fit the cache and the small one
  does. Other tests running beside it then pushed it over 96.
- **Rule:** measure the ratio before choosing the bound, and write both in the comment. Put the bound
  several times over the measured ratio and several times under the ratio of the code it must catch. Take
  the best of more runs for the small case, which is cheap and the noisier of the two.
- **Check:** run the test alone several times and read the printed ratio; it varies by more than twice
  (35 to 81 here) even on a quiet machine.

### Scripted edits on Windows: CRLF and clang-format noise
- **Python's `open(p, 'w')` writes CRLF on Windows,** and the file then differs from a checkout on every
  line. Pass `newline='
'`; to repair, `sed -i 's/
$//' <file>`. `git diff --stat` showing every line of a
  file changed is the sign.
- **`clang-format -i` on a changed file reflows lines the change didn't touch:** much of `tests/` and some
  of `source/` aren't in its current form. Format only the lines you wrote, or drop the whitespace-only
  hunks afterwards. Dropping them with `git apply --unidiff-zero` after leaving some out misplaces the rest
  (the line numbers no longer match); apply the kept hunks by their old line numbers instead, and check that
  the file, whitespace removed, equals the formatted one.

### MSVC: LNK1235 "corrupt or invalid COFF symbol table"
- **Cause:** incremental linking. A build that changes many files (a rebase, a checkout) links
  some executables against stale `.ilk` files. The library named in the error is fine, and the
  next build works. Reproduced with the build cache off by building `4e3be76` then `3e6cc1d`
  (2 of 2 with `/INCREMENTAL`, 0 of 2 without).
- **Fix:** coredcc's own builds link with `/INCREMENTAL:NO` (`CMakeLists.txt`).

## Build cache and worktrees
Design: `docs/plans/2026-11-23-build-cache-worktrees.md`. Windows only, native builds only.

- **New worktree:** `node tools/new-worktree.mjs <branch> [--deps]`.
- **Removed a worktree:** run `node tools/cache.mjs setup` afterwards. Its own litestl
  repository goes with it, so push litestl branches first.
- **Is it working?** Configure prints `coredcc: using the build cache`, or why not.
  `node tools/cache.mjs stats` has the hits. An all-hit build still preprocesses every
  source and links everything.
- **Suspect the cache:** configure with `-DCOREDCC_SCCACHE=OFF` (recompiles everything).
- **Debugging:** an object's debug info names the checkout that compiled it. If the debugger
  opens another checkout's file, rebuild with the cache off.
- **Never run `sccache` by hand.** `--show-stats` and the like start nothing, but
  `--zero-stats`, `--start-server` and compiles start a server with the wrong settings. Use
  `tools/cache.mjs`.
- **No string define may hold a path.** The key has its checkout's folder removed, so
  another checkout would get the wrong string.
  - **What it looks like:** a test that opens a file by a compiled-in path fails in every checkout but the
    one that compiled it first, and in that one too once its folder is removed. `test_optional_inventory`
    did (2026-12-06): its golden file's path was a compile definition, and other checkouts got an object
    with a removed worktree's path. A test gets such a path from its environment, set where it is
    registered (`set_property(TEST ... APPEND PROPERTY ENVIRONMENT ...)` in `tests/CMakeLists.txt`).
- **wasm in a worktree** uses the main checkout's emsdk (`cmake/Emscripten.cmake`). Build
  folders from before 2026-11-24 need `cmake --fresh --preset wasm-st`.
- **CI's cache** is mozilla's sccache, not the fork (`docs/building.md`, "CI").
  - For cl and clang-cl it keys on preprocessed text that has no line markers. A change that only moves code
    lines can therefore hit, and the object's debug info then has old line numbers. The fork fixes this
    (d64d0f07).
  - A CI crash stack whose lines look off by a few: rerun the job with the cache off (delete the preset's
    `build-<preset>-...` caches under Actions, Caches).
  - For wasm it keys on `em++.bat`, which doesn't change between emsdk versions. So the cache's key includes
    `tools/emsdk.json`.
- **Line endings:** `git ls-files --eol` shows files that differ from a fresh checkout
  (`w/crlf` in coredcc, `w/lf` in litestl). They only cost misses. To fix an *unmodified*
  one, delete it and `git checkout -- <file>`; `git add --renormalize` doesn't rewrite it.
- **Tests of the tools:** `node --test tools/cache.test.mjs`.

### wasm: `llvm-objcopy` crashes with a stack dump while linking a test
- **Symptom:** `wasm-st-debug` stops with "PLEASE submit a bug report to https://github.com/llvm/llvm-project/issues/"
  and a stack dump of `llvm-objcopy.exe ... --remove-section=llvm.func_attr.annotate.*`, then
  "em++: error: ... failed (returned 1)".
- **Cause:** the disk was full (0.3 GB free, 2026-12-12). A wasm build of the tests takes about 9 GB, a
  native-msvc one about 14 GB, and other sessions' builds share the drive.
- **Fix:** free the space (delete a build directory you no longer need) and run it again.
- **How to spot it next time:** `(Get-PSDrive C).Free/1GB` before and during a gate; a toolchain crash with no
  change to the toolchain is more often the disk than the compiler.


### A graph keeps an old value after the luminance weights change
- **Symptom:** after `SocketTypeRegistry::setLuminanceWeights`, a `GraphInstance` evaluated before gave the old
  sum for a `color` into a `float`, even at an interface output with no kernel in between (found in G3 of
  `docs/plans/2026-12-13-a6-compiled-graphs.md`, by `test_graph_color`'s `testWeights`).
- **Cause:** the change moved the registry's stamp, so the pass was a full one and the topology was built again,
  but an input's converted value is reused while its `TraceInput` (origin and chain of socket types) is the
  same, and a kernel runs again only when a `TraceInput` it read changed. Neither moved: the types were the
  same, the conversion's meaning wasn't.
- **Fix:** `SocketTypeRegistry::conversionStamp(from, to)`, the stamp of the weights' last change for the
  rows that use them (0 for the rest), goes into the chain (`TypeChains::extend`). Only what a color-to-number
  conversion fed is converted and run again.
- **How to spot it next time:** any registry setting that changes what an existing conversion gives needs
  the same: evaluate, change it, evaluate the same instance, and compare with a fresh one.

### `test_graph_random`: "changedAt stood still" for a socket that changed between vec3 and color
- **Symptom:** `seed 14, batch 117: 0>s12: changedAt stood still`, where the oracle's old value was
  `color(0 0 0)` and its new one `vec3(0 0 0)`.
- **Cause:** the oracle (`naive_eval.h`) labels each value with its socket type; a GraphValue has only its
  value type, so a `vec3` and a `color` of the same numbers are one value to the engine, which rightly kept
  `changedAt`.
- **Fix:** the oracle compares such values with `sameAs` (`random_world.h`), and relabels a Vec3 for the
  socket that takes it (`Evaluation::as`).
- **How to spot it next time:** print both values in the failing check; a difference in the type name only is
  the oracle's.

### A test of "the order doesn't depend on edits" passes with the order broken
- **Symptom:** in G4 (`flattenGraph`), a mutation that followed each node's inputs in link order instead of
  the type's left `test_graph_flat`'s order test passing.
- **Cause:** in the structure built, both inputs of the node whose links were made in another order reached
  the same node first, through a group; the walk met the nodes in one order either way.
- **Fix:** give the node's inputs disjoint sources (`m4` feeds the group in `build`), so that the order of the
  walk shows in the view.
- **How to spot it next time:** prove an order test by such a mutation before trusting it; the comparison
  with the evaluator can't see the order at all.

### A mutation run leaves the mutated source behind, or a BOM in it
- **Symptom:** after mutating a file for a test and "restoring" it with `git checkout -- file`, the mutation
  was still there; after a PowerShell `Set-Content -Encoding utf8`, the file had a UTF-8 BOM.
- **Cause:** `git checkout` restores nothing for a file that isn't committed yet. Windows PowerShell 5.1's
  `utf8` writes a BOM.
- **Fix:** keep a copy of the good file outside the tree and copy it back in a `finally`; write with
  `[IO.File]::WriteAllText` (no BOM). From Git Bash, `cmd //c` with `MSYS_NO_PATHCONV=1` passes `//c` as is,
  and `cmd` waits for input: run `tools\devshell.cmd` from PowerShell instead.
- **How to spot it next time:** `git status` and `file <path>` after any mutation run.

### A walk over many frames is several times slower in debug than the evaluator's
- **Symptom:** `flattenGraph` over 262,142 group frames took 2.5 s in clang debug, against the evaluator's
  0.7 s on the same graph; in release both were about 0.3 s.
- **Cause:** each frame held six `std::vector`s. A debug MSVC STL vector allocates a proxy even when empty,
  and a vector was made per vertex of the walk.
- **Fix:** litestl `Vector`s in the frame, and no vector for a component of one vertex: 1.2 s.
- **How to spot it next time:** a debug-only slowdown that grows with the count of small objects; time the
  release build before optimizing anything else.

### A mutation survives because the test binary is stale
- **Symptom:** a mutation that should have failed a test "failed" it with the previous mutation's message.
- **Cause:** the mutated source didn't compile (`/WX`: an unused parameter), so the old binary ran.
- **Fix:** write mutations that compile (`(void)a;`), and read the build output before the test's.
- **How to spot it next time:** a mutation run whose build printed an error.

### Every line of a file shows as changed after a scripted edit on Windows
- **Symptom:** git warns "CRLF will be replaced by LF" for files a Python script edited, and their diffs are
  whole-file.
- **Cause:** Python's text mode on Windows writes `\r\n`. The tree is LF.
- **Fix:** open files with `newline=''` (or write bytes), or replace `\r\n` with `\n` afterwards.
- **How to spot it next time:** `git diff --stat` far larger than the edit, or that warning.

### `FlatGraph::current` says true, and a fresh view differs
- **Symptom:** in G5 of `docs/plans/2026-12-13-a6-compiled-graphs.md`, a link from a group node's output
  that its def didn't have (a socket removed) left the input unlinked; adding the socket back to that def made
  the input linked in a fresh view, while the old view's `current()` still said true.
- **Cause:** the view recorded as sources only the defs it expanded. A group that nothing reads isn't
  expanded, but the root's topology took that group node's sockets from its def, and found interior keys in
  it: so whether a link works depends on a def the walk never entered. Its edits move its own
  `contentVersion` and the ChangeBus's epoch, not the Library's.
- **Fix:** `flattenGraph` adds to `sources`, once per def, every Live def a frame's group nodes point at, and
  each def along an interior key's path (`addConsulted` in `flat.cc`).
- **How to spot it next time:** for anything that caches by versions, list what the cached answer was
  computed from, including what was looked up and found missing; `test_graph_flat_current` has a case for
  each.

### A view goes out of date when another def is edited
- **Symptom:** `current()` turned false after an edit of a def the view never read (`setGroup` in another
  graph).
- **Cause:** a block reference written anywhere in the Library moves `Library::epoch`, which `current()`
  compares; so do renames, deletes and new blocks.
- **Fix:** none needed: `current()` may say false when nothing a compiler reads changed, and the hash settles
  it. A test that wants `current()` true makes its other defs first.
- **How to spot it next time:** compare the Library's epoch before and after the step in question.

### `testapp_napi`: `reset()` finds one foreign handle left over, in some builds only
- **Symptom:** TA1's `beforeEach` or "reset() gives a fresh document" fails with `{foreignCountBetween: 1}`
  where 0 was expected, right after "A1: a command that runs itself fails at the nesting cap". Seen by hand in
  a release build (2026-12-12, master d17f76e) and in forgedcc's CI at coredcc 75edc97 (run 49199565065: all
  four runs of one commit, none of the commits before and after it). The gates run the test only in debug.
- **Cause:** in litestl's N-API runtime, `foreignHandle` calls into JS twice (a WeakMap's `get` and `set`).
  Natively the nesting test ends in "Maximum call stack size exceeded". When the stack ran out inside
  `foreignHandle`, called by a script command's factory, the handle was already in the table, and the caller
  got only the exception: one count nobody releases. Where the stack runs out depends on the sizes of the
  frames between script levels, so a build either hits the few kilobytes where this happens or doesn't.
- **Fix:** litestl PR #51 (`20b5e1d`): a `foreignHandle` call that fails leaves no handle. Its conformance
  test asks for a handle from each of the 2,000 deepest frames of an overflowing recursion: 19 handles
  leaked before the fix, none after.
- **Not shown:** the test app failing before the fix and passing after it. At 7dd2ba8 the release build
  passes with either litestl. A coredcc test that sweeps the depth would risk a real stack overflow in a
  debug build (the nesting test has little stack to spare).
- **How to spot it next time:** a handle count that is off by one after a test that ends in a stack
  overflow, in one build configuration or one commit only. Look for a call into JS between making something
  and telling the caller about it.
