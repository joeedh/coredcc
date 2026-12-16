# Tests on a shared library

Status: pressure-tested (2026-12-16), which changed step 1 a good deal; see "Pressure test". Step 1 is being
tried in a worktree. Nothing here is on master but this plan.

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
- None yet.
