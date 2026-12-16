# Tests on a shared library

Status: step 1 is on master (2026-12-16). The owner dropped step 2's test removal, and step 3 is not needed.
See "Results" and "Outcome".

## Why
- Build folders are too big. forgedcc's `build/native-clang` reached 25 GB, 11.3 GB of it Debug PDBs
  (forgedcc's `docs/plans/2026-12-16-tests-only-in-relwithdebinfo.md`).
- In coredcc's own release build (2026-12-16, `build/native-clang`, RelWithDebInfo only) 243 executables take
  0.78 GB and their PDBs 6.29 GB: 27 MB of PDB for the median test.
- The cause: each test links the static libraries, and the linker writes the libraries' debug info into each
  test's PDB again. A test's object file is about a twentieth of its PDB (`test_scene_solve`: 0.85 MB of
  object, 32.7 MB of PDB).
- Owner's decision (2026-12-16), for coredcc and UberTopo, in stages. Each repository does steps 1 and 2 in a
  worktree with its own Sonnet agent, then recommends step 3 or finishing with the trim.
  1. Try a shared library for the tests, with every symbol exported.
  2. If that works, remove tests until the test executables and PDBs are 20% smaller, measured after step 1.
  3. If step 1 doesn't work, or the library is close to the export limit: change the tests so that they reach
     the internals they need another way (build settings, wrapper libraries and so on).
- forgedcc's request to compile coredcc's tests only in RelWithDebInfo is not applied while this runs.

## What is known before starting
- **Exports.** A DLL exports at most 65,535 symbols. What export-all would export (CMake's `__create_def`,
  which leaves out string literals and float constants), counted on 270 object files of coredcc and litestl
  from forgedcc's builds of coredcc `3253206`:

  | Build | Exports | Of the limit |
  |---|---|---|
  | clang RelWithDebInfo | 9,791 | 15% |
  | clang Debug | 39,386 | 60% |
  | MSVC RelWithDebInfo | 43,175 | 66% |
  | MSVC Debug | about 42,000 (32,850 from 210 objects of an older build, scaled) | 64% |

  MSVC emits every inline function and template instance, and Debug inlines nothing.
- **No export annotations.** coredcc's libraries are all `STATIC` (`coredcc_library`). Tests call internals
  (`detail::`).
- **Export-all sees a target's own objects only.** It exports nothing from a static library that the DLL
  links, even whole. It works on `$<TARGET_OBJECTS:...>`, with clang-cl and MSVC.
- **Data symbols** are exported but not imported: a test that names a library global fails to link. One is
  reached from headers: `litestl::task::detail::pool` (`util/task.h:312`), through `bvh/bvh.h`.
- **One per module, not one per process.** On Windows a static in a header, or in an inline function, gets one
  copy in the DLL and one in each executable. Found so far:
  - `Runtime::ext<T>()`'s `extTag<T>()` (`base/runtime.h`): an extension made in the DLL and asked for by the
    test stops with "two extension types share a kExtName". Tests call `ext<` 717 times.
  - litestl's `typeKeyOf<T>()` (`binding/binding_struct.h`), compared by pointer in seven places in coredcc
    (`base/iface/iface.h`, `base/iface/registry.h` and `.cc`, `graph/node_type.h`, `graph/socket_type.h` and
    `.cc`).
  - An interface's descriptor (`base/iface/iface.h:354`, a static in an inline function). The registry compares
    descriptor pointers, so an implementation registered by the DLL and one registered by a test are "two C++
    interfaces with one name". `tests/api/scene_fixture.h` (ten tests) and `tests/command/kept_fixture.h` do
    this.
  - litestl's `inline thread_local` flags in `util/task.h` (`tl_in_pool_worker`, `tl_band_override`):
    `test_bvh_build` sets the test's copy while the library reads its own.
- **A test can pass on the wrong copy.** The cases above that don't stop or fail to link give a test that
  exercises its own copy of a static and not the library's.
- **WASM** keeps static linking. Emscripten has no practical shared libraries, and there are no PDBs there.
- **Hosts** link coredcc statically (forgedcc, UberTopo, the N-API addon, the test app). They keep doing so,
  and they supply their own litestl, which won't have a litestl change until they pin it.
- **The C runtime** is the DLL one (`/MD`, `/MDd`) in every native build, so memory may cross the boundary.

## Step 1: the shared library
- **Switch.** An option `COREDCC_TEST_SHARED`, on by default only when coredcc is the top-level project, on
  Windows, not under Emscripten. With it off everything is as today, which is what a host gets.
- **Target.** One DLL, `EXCLUDE_FROM_ALL` (built because tests depend on it), holding every coredcc module and
  the litestl libraries the tests use: `util`, `platform`, `binding`, `binding_generators`, `io`, `lz4`,
  `litestl_path`, `math`. The static libraries stay for hosts, the addon, the test app, the tools
  (`coredcc_gen_ts`, `host_probe`), the benchmarks and the host sub-builds under `tests/host*`.
- **How the DLL is made.** `coredcc_library` makes an object library and builds the static library from its
  objects; the DLL takes the same objects with `WINDOWS_EXPORT_ALL_SYMBOLS`. litestl's sources go into an
  object library of their own, with litestl's flags and not coredcc's `/W4 /WX`.
- **Tests link the DLL alone.** `coredcc_test` gives a test the include directories and compile definitions of
  its `DEPS`, and the DLL's import library in place of the static libraries. A static coredcc or litestl
  library anywhere in a test's link closure means two copies of the allocator, the leak tracker and the
  registries; configure fails when that happens.
- **Finding the DLL.** Tests and the DLL share an output directory, or ctest puts the DLL's directory on
  `PATH`.
- **One per process.** The statics above are made one per process, not patched one at a time:
  - litestl: `typeKeyOf<T>()` asks a function in `util` (one copy, in the DLL) for the key of the type's name;
    the task pool and the two thread-local flags move behind functions in `task.cc`; the functions that
    `path/path.h` defines without `inline` become `inline` (two DLL objects define them).
  - coredcc: `extTag<T>()` is `typeKeyOf<T>()`; the interface registry compares interfaces by key, not by the
    descriptor's address.
  - The litestl changes are a local branch in the worktree's submodule, not pushed. PRs wait on the owner's
    decision after the recommendation; the gitlink doesn't move.
- **Tests that stay static:** compile-fail tests (no executable), the N-API and NW.js tests (`napi_*`,
  `test_bind_napi_scan`), `spike_*`, the host sub-builds, anything under Emscripten, and
  `test_scene_custom_hostile`, which replaces `operator new` and counts the library's allocations with it.

### "It works" means
- Every test that passes on master passes: `node tools/gate.mjs pre-commit` (clang RelWithDebInfo) and
  `node tools/gate.mjs ci --only native-clang-debug`.
- `native-msvc-debug` and `native-msvc-release` build and pass, or each failure is listed with its cause.
- The WASM presets still configure and build (they don't use the DLL).
- With `COREDCC_TEST_SHARED=OFF` the pre-commit gate passes too: a host's build.
- The export count is recorded for each of the four native builds. **Close to the limit** is more than 45,000
  (about 70%) in any of them. The counts above are already within 5 to 15% of that in three builds, so the
  recommendation says what a smaller export list would be: only the symbols that tests import.
- Each change under `source/coredcc/` and in litestl is listed with its reason.
- No test passes on the wrong copy: the builder searches headers for statics, inline variables and
  thread-locals (coredcc and the litestl headers coredcc uses) and accounts for each.

### Measured, before and after, on one commit with clean build folders
- Size by kind (`.exe`, `.pdb`, `.dll`, `.lib`, `.obj`) for Debug and RelWithDebInfo of `native-clang`.
- Each test's `.exe` plus `.pdb`, as a table.
- Wall time of a clean build and of the test run. The `SERIAL` tests have time limits; a slower call through
  the DLL may trip them.
- An edit of one library source: how many tests relink, and how long that takes, before and after. lld-link
  rewrites the import library when nothing in it changed, so every test relinks.

## Step 2: 20% smaller by removing tests
- Input: the per-test table from step 1, after the refactor.
- Goal: the sum of the tests' `.exe` and `.pdb` in `native-clang`, Debug and RelWithDebInfo added, falls by
  20%. The DLL, its PDB and its import library are reported beside it; they don't shrink when a test goes.
- A candidate is a whole test executable. Joining two executables is not a removal.
- Evidence that another test covers a candidate is measured where it can be: line coverage of the library
  (`-fprofile-instr-generate -fcoverage-mapping`), a candidate being covered when the other tests together
  reach every library line it reaches. Where coverage can't be made to work, the builder says so and gives
  what each candidate asserts and which test asserts the same; that is weaker and is marked as such.
- Order of removal: covered tests first, largest first. If those don't reach 20%, the builder stops and says
  how far it got and what the rest would cost; it doesn't delete an uncovered test to make the number.
- Never removed: a module's only test; the fuzz, model and hostile-input tests; compile-fail tests; the tests
  the gates name (`napi_load`, `spike_napi`, `spike_ts`, `testapp`, `testapp_napi`); and any test a host names
  (forgedcc's `CMakeLists.txt` sets a property on `test_lib_library_hostile`).
- The removal is its own commit in the worktree, so it can be dropped or merged apart from step 1.

## Step 3 (only if step 1 fails or is close to the limit)
- Not designed here. The recommendation after steps 1 and 2 says which internals tests reach, by module, and
  what each way of exposing them would cost.

## Other ways to the same saving (for the recommendation)
- Link tests without a PDB by default. The debug info is already in the objects; a test one wants to debug is
  relinked with it. Removes the test PDBs outright, changes no source, and keeps Debug tests.
- Less debug info for the tests' own sources (`-gline-tables-only`).
- One executable per module.

## Claims to falsify
- C1: 16,228 release symbols is the right count, and the Debug counts stay under 45,000.
- C2: `WINDOWS_EXPORT_ALL_SYMBOLS` (or a script-made `.def`) exports what tests call, for clang-cl and MSVC.
- C3: No test reads or writes a library global directly, or the few that do can be given an accessor.
- C4: The two identity-by-address cases are the only ones (coredcc and litestl).
- C5: Nothing a test does needs the library's state twice, or in the executable (the leak tracker's report at
  exit, `test_init`, the no-dialogs hook in `tests/support/no_dialogs.cc`).
- C6: A test's PDB gets much smaller. Header templates still land in each test.
- C7: forgedcc and UberTopo, which add coredcc as a subdirectory and build its tests, still configure. forgedcc
  excludes coredcc's test executables from Debug by a same-named test; the DLL must not break that rule.
- C8: The CRT is the DLL one (`/MD`) everywhere, so memory may cross the boundary.

## Pressure test (fresh Sonnet agent, 2026-12-16)
It built throwaway projects outside the repository: export-all on a small project, and a DLL of coredcc's
`base` and `bvh` with litestl, linked by eight real tests, under clang-cl Release and MSVC Debug.
- **C1 broke.** 16,228 reproduces but is the wrong number and the smallest build. Export-all's own count is in
  the table above: 9,791 to 43,175. Changed: the table; "close" is judged per build; the recommendation gives
  the count of a list limited to what tests import.
- **C2 mixed.** Export-all works on object files, with both compilers, and not on linked static libraries.
  Six of the eight real tests linked and passed; the two `bvh` tests failed to link on `task::detail::pool`.
  The DLL also needs `binding_generators`, `platform` and `math`, and two objects define `path.h`'s functions.
  Changed: the object-library way is the only one; the litestl list; the `path.h` fix.
- **C3 broke in effect.** No test names a global, but `bvh.h`'s templates reach litestl's `pool`. Changed: the
  pool goes behind a function, in litestl.
- **C4 broke.** Besides the two, the interface descriptors and litestl's thread-local task flags are one per
  module, and litestl's type key has seven users in coredcc. Reproduced with real code: a second
  implementation registered from the test fails. Changed: the "one per process" design above replaces "fixed
  where they are".
- **C5 mixed.** The leak tracker and the no-dialogs hook work across the boundary. `test_scene_custom_hostile`
  replaces `operator new`; the DLL's allocations bypass it, and freeing a DLL block through it corrupted the
  heap. Changed: that test stays static.
- **C6 survived.** A test's object is about a twentieth of its PDB.
- **C7 broke on one point.** The DLL isn't an executable, so forgedcc's rule isn't tripped. But forgedcc names
  `test_lib_library_hostile`, which step 2 could have removed; a host's litestl lacks the litestl changes; and
  a DLL built by a host's Debug `all` would add a large PDB. Changed: the switch is off for hosts; the DLL is
  `EXCLUDE_FROM_ALL`; host-named tests are never removed.
- **C8 survived.** `/MD` and `/MDd` in every native build.
- **New risks, now in the plan:** every test relinks after any library edit; tests passing on the wrong copy;
  static libraries reaching a test's link line through another dependency (`test_optional_inventory` through
  `binding_generators`); step 2's number ignoring the DLL; crash reports in `docs/debugging.md` giving offsets
  into the executable, which would now be into the DLL.
- **Not checked by it:** a full build with the DLL and all tests; MSVC's linker and the import library; test
  timing; WASM; a host's configure; sanitizer builds.

## Results
Built by a Sonnet agent in `../coredcc-shared-test-lib`, branch `shared-test-lib` (five commits on `594f044`),
with litestl changes on the local branch `coredcc/shared-test-lib` of that worktree's `extern/litestl` (two
commits on `20b5e1d`, patch in `build/litestl-shared.patch`). Nothing is pushed or merged. The planner read the
whole diff and the logs; what the planner checked itself is marked.

### Step 1: works
- **Shape:** `COREDCC_TEST_SHARED`, on by default only for coredcc's own native Windows build. `coredcc_library`
  compiles `<name>_objects` once; the static library and `coredcc_shared.dll` both take them. litestl's sources
  are compiled a second time for the DLL. Tests link the DLL alone, and configure fails when a shared test also
  links a static coredcc or litestl library.
- **Static tests:** `test_scene_custom_hostile` and `test_bind_napi_scan`. `coredcc_bind_napi` stays out of the
  DLL.
- **Gates, all passed, none failed:**
  - On `6d254ad` (step 1): pre-commit (273 tests), `native-clang-debug` (275), `native-msvc-debug` and
    `native-msvc-release` (272 each), `wasm-st-debug` (268), `wasm-mt-debug` (266).
  - With the option off: pre-commit (273) and `native-clang-debug` (275).
  - On the final tree (after step 2): pre-commit (251) and `native-clang-debug` (253) only.
  - Not run: the napi and testapp tests outside those presets, and the whole `ci` gate in one go.

**Exports** (limit 65,535; the plan's "close" is 45,000). The clang figures are the planner's own count of
`exports.def`.

| Build | Exports | Of the limit |
|---|---|---|
| clang RelWithDebInfo | 12,002 | 18% |
| clang Debug | 39,514 | 60% |
| MSVC Debug | 41,553 | 63% |
| MSVC RelWithDebInfo | 43,281 | 66% |

- A list of only what the tests import has 1,675 symbols in every build (the builder's figure, not checked).
  That is the cheap way out if the count nears the limit: no test has to change.

**Sizes** (GB, the 255 tests' executables plus PDBs, clang, static and shared both built in the worktree):

| Build | Static | Shared | Change |
|---|---|---|---|
| RelWithDebInfo | 7.11 | 1.63 | -77% |
| Debug | 7.49 | 1.76 | -76% |

- MSVC shared: Debug 2.11, RelWithDebInfo 2.28. MSVC static was not built.
- Median test, RelWithDebInfo: PDB 28.2 MB to 6.3 MB, executable 3.6 MB to 0.76 MB.
- The DLL is 10 MB with a 62 MB PDB (RelWithDebInfo). Objects and static libraries are unchanged (about 1.4 GB).
- Per-test table: [shared-test-lib-per-test-sizes-2026-12-16.csv](../reports/shared-test-lib-per-test-sizes-2026-12-16.csv).

**Time:**
- After an edit to `base/status.cc`: 256 executables relink either way; 9.7 s shared, 16.3 s static.
- Clean build: 418 s shared against 174 s static (RelWithDebInfo), but the shared run came first and filled the
  cache, so this is not a comparison. litestl being compiled twice is a real cost of unknown size.
- ctest times were too noisy to compare.

**Source changes it needed:**
- litestl: `util::typeKey<T>()` (one address per type name, kept in `util.cc`), used by `typeKeyOf<T>()`; the
  task pool and its two thread-local flags behind functions in `task.cc`; `path.h` functions made `inline`. A
  second commit does the same for `attr` (`class_tag`, `static_tag`, `next_version`), for UberTopo; coredcc has
  no test of it.
- coredcc: `extTag<T>()` is `typeKey<T>()`; interface descriptors live in one cell per type per process
  (`detail::descriptorCell`), and the registry compares descriptors by type key; the `Runtime::ext` recursion
  check compares names by content.
- These changes are in the static build too, and hosts need the litestl that has them.

**Inventory of statics that are one per module** (data symbols defined in both the DLL's objects and the
tests'):
- Fixed: the ones above.
- Left, equal in every module: `typeKey<T>()`'s cached pointers, the descriptor-cell caches, constant tables.
- Not fixed: `litestl/math/matrix_bindings.h:18` caches an `Enum *` per module (matters only if something
  compares it by pointer).
- New weakness: two different types with one name in unnamed namespaces now share a key. The planner checked
  the nine extension types in `source/`: their names differ.

**Not checked before a merge:**
- The benchmarks. `typeKeyOf<T>()` and `Runtime::ext<T>()` went from a constant address to a guarded static.
- A fair clean-build time.
- UberTopo's tests on the `attr` commit.
- Hosts against the litestl changes (`task::detail::pool` and `TypeKeyHolder` are gone).

### Step 2: 7.9%, and the evidence did not hold up
- **Done:** 22 tests removed in their own commit (`02bd318`), 289 MB of 3,645 MB. A test went when every library
  line it reaches is reached by a kept test (clang coverage, one run per test). 38 tests were never candidates.
- **Short of 20%:** 30 more tests would reach it and leave 132 of 66,602 library lines reached by no test. The
  builder stopped, as the plan says.
- **Review (planner):** line coverage is not enough to call these tests redundant.
  - Of six removed tests read, four assert what coverage can't see: `test_graph_growth` (time grows no faster
    than a bound), `test_scene_scale` (results against matrices made in the test), `test_graph_flat_key_bytes`
    (keys that must differ), `test_command_evaluating` (every call is Busy during evaluation).
  - 16 of the 22 are named in plans or documents as the test of a fix or a stage. `test_relations_sticky` is
    the test of a bug in `docs/debugging.md`; `test_graph_scene` is named in `docs/embedding.md` and
    `docs/modules.md`.
- **So:** `02bd318` should not merge as it is. Table:
  [shared-test-lib-step2-candidates-2026-12-16.md](../reports/shared-test-lib-step2-candidates-2026-12-16.md).

### Recommendation (to the owner, 2026-12-16)
- **Step 3: no.** Step 1 works without it, and the count is at most 66% of the limit. Keep the tests-only export
  list as the fallback, and fail the build when the count passes a bar well under the limit.
- **Step 2:** do not finish it by line coverage. Either choose tests by what they assert (a reviewer reads each
  candidate beside the tests that cover the same lines), or reach the size by putting a module's small tests in
  one executable, which removes no assertion.

### Outcome (2026-12-16)
- **Owner's decisions:** step 1 goes to master; the 20% cut is skipped; no step 3. The removal commit was
  dropped from the branch, and no test was removed.
- **litestl:** PR 52 (the three commits above, merged by the owner) and PR 53 (below); coredcc's pin is
  `1bc7694`. UberTopo's suite passed on the `attr` commit, on the DLL and with its own option off.
- **Benchmarks found one slowdown, fixed in PR 53:**
  - With `typeKey<T>()` kept in a function-local static, `scene`'s "every root moved" was 13% slower at best
    and 19% at the median, in each of five rounds. That static's thread-safety check reads a thread-local on
    every call.
  - `typeKey<T>()` now keeps its answer in `detail::TypeKeyCache<T>::key`, an atomic pointer that is null until
    first asked. That case is level with master again.
  - `scene`, `graph`, `drive`: level. `scene_commands` and `values`: no case slower in every one of five rounds
    against a baseline built the same way in the worktree; totals within 0.4%.
  - The benchmark tool's `--against` waits for under 0.6 busy cores and never got it, so these were run in
    turns by hand, on a machine with about 1.1 of 16 cores busy.
  - A comparison of two programs built in different build folders showed three cases 10 to 13% slower that the
    same-shape comparison did not. Compare within one build shape.
- **Added on the way in:** the build of `coredcc_shared` fails past 55,000 exports
  (`cmake/CoredccExportCount.cmake`).
- **Gates on the merged tree's content:** pre-commit (273 tests), `native-msvc-debug` (272) and
  `native-clang-debug` (275), all passed. The other presets ran on the earlier tree and run again in CI.
- **Still not measured:** a fair clean-build time (litestl compiles twice), and ctest time on the DLL (UberTopo
  saw its Debug tests 18% slower in total before PR 53).
- **For hosts:** `COREDCC_TEST_SHARED` is off when coredcc is a subdirectory. A host must supply litestl at or
  past `1bc7694`.
