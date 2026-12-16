# Tests on a shared library

Status: step 1 not started. Nothing here is on master but this plan.

## Why
- Build folders are too big. forgedcc's `build/native-clang` reached 25 GB, 11.3 GB of it Debug PDBs
  (forgedcc's `docs/plans/2026-12-16-tests-only-in-relwithdebinfo.md`).
- In coredcc's own release build (2026-12-16, `build/native-clang`, RelWithDebInfo only) 243 executables take
  0.78 GB and their PDBs 6.29 GB: 27 MB of PDB for the median test.
- The cause: each test links the static libraries, and the linker writes the libraries' debug info into each
  test's PDB again.
- Owner's decision (2026-12-16), for coredcc and UberTopo, in stages. Each repository does steps 1 and 2 in a
  worktree with a Sonnet agent, then recommends step 3 or finishing with the trim.
  1. Try a shared library for the tests, with every symbol exported.
  2. If that works, remove tests until the test executables and PDBs are 20% smaller, measured after step 1.
  3. If step 1 doesn't work, or the library is close to the export limit: change the tests so that they reach
     the internals they need another way (build settings, wrapper libraries and so on).
- forgedcc's request to compile coredcc's tests only in RelWithDebInfo is not applied while this runs.

## What is known before starting
- **Symbols.** The release static libraries (coredcc's 14 modules, litestl's `util`, `binding`, `io`, `lz4`,
  `litestl_path`, and MikkTSpace) define 16,228 distinct external symbols: 10,436 functions, 3,976 string
  literals, and 878 other data symbols that aren't vtables or float constants. A DLL exports at most 65,535.
  Debug builds were not counted; they inline less and will have more.
- **No export annotations.** coredcc's libraries are all `STATIC` (`coredcc_library`). Tests call internals
  (`detail::`), so only export-all can work without touching the sources.
- **Type identity by address** breaks across a DLL boundary on Windows, where a static in a header gets one
  copy in the DLL and one in each executable:
  - `Runtime::ext<T>()` checks `extTag<T>()` (`base/runtime.h`, a `static char` in a function template) and
    stops with "two extension types share a kExtName".
  - litestl's `TypeKeyHolder<T>::key` (`binding/binding_struct.h`) is the key of `Struct<T>`.
- **Data symbols** aren't covered by export-all's import side: a test that names a global of the library
  directly needs `__declspec(dllimport)` on it, or an accessor.
- **WASM** keeps static linking. Emscripten has no practical shared libraries, and there are no PDBs there.
- **Hosts** link coredcc statically (forgedcc, UberTopo, the N-API addon, the test app). They keep doing so.

## Step 1: the shared library
- **Target.** One DLL, used only by the native tests, holding every coredcc module and the litestl libraries
  the tests use. The static libraries stay as they are for hosts, the addon, the test app, the tools
  (`coredcc_gen_ts`, `host_probe`), the benchmarks and the host sub-builds under `tests/host*`.
- **How the DLL is made** (the builder tries these in order and records which worked):
  - A. `coredcc_library` makes an object library and builds the static library from its objects; the DLL takes
    the same objects with `WINDOWS_EXPORT_ALL_SYMBOLS`. litestl's sources are compiled into the DLL from its
    targets' `SOURCES`, since its targets are another repository's.
  - B. A script writes the `.def` from the symbols of the static libraries, and the DLL links them whole
    (`/WHOLEARCHIVE`). Nothing is compiled twice and no target changes kind.
- **Tests link the DLL alone.** `coredcc_test` gives a test the include directories and compile definitions of
  its `DEPS`, and the DLL's import library in place of the static libraries. A static coredcc or litestl
  library on a test's link line means two copies of the allocator, the leak tracker and the registries; the
  build must fail when that happens, not only the tests.
- **Finding the DLL.** Tests and the DLL share an output directory, or ctest puts the DLL's directory on
  `PATH`.
- **The two identity checks** are fixed where they are: `extTag` in coredcc, and litestl's type key as a patch
  in the worktree's submodule. A litestl PR waits on the owner's decision after the recommendation.
- **Tests that stay static:** compile-fail tests (no executable), the N-API and NW.js tests, `spike_*`, the
  host sub-builds, and anything under Emscripten.

### "It works" means
- Every test that passes on master passes: `node tools/gate.mjs pre-commit` (clang RelWithDebInfo) and
  `node tools/gate.mjs ci --only native-clang-debug`.
- `native-msvc-debug` and `native-msvc-release` build and pass, or each failure is listed with its cause.
- The WASM presets still configure and build (they don't use the DLL).
- The exported symbol count is recorded for each of the four native builds. **Close to the limit** is more than
  45,000 (about 70%) in any of them.
- No source under `source/coredcc/` changes but what the identity checks and data symbols need, and each such
  change is listed.

### Measured, before and after, on one commit with clean build folders
- Size by kind (`.exe`, `.pdb`, `.dll`, `.lib`, `.obj`) for Debug and RelWithDebInfo of `native-clang`.
- Each test's `.exe` plus `.pdb`, as a table.
- Wall time of a clean build and of the test run. The `SERIAL` tests have time limits; a slower call through
  the DLL may trip them.

## Step 2: 20% smaller by removing tests
- Input: the per-test table from step 1, after the refactor.
- Goal: the sum of the tests' `.exe` and `.pdb` falls by 20%.
- A candidate is a whole test executable. For each one the builder records its size, what it asserts, and which
  remaining test covers the same code. A test that nothing else covers is marked as such.
- Order of removal: tests fully covered by another first, largest first. If those don't reach 20%, the builder
  stops and says how far it got and what the rest would cost in coverage; it doesn't delete an uncovered test
  to make the number.
- Never removed: a module's only test, the fuzz and model tests, compile-fail tests, and the tests the gates
  name (`napi_load`, `spike_napi`, `spike_ts`, `testapp`, `testapp_napi`).
- The removal is its own commit in the worktree, so it can be dropped or merged apart from step 1.

## Step 3 (only if step 1 fails or is close to the limit)
- Not designed here. The recommendation after steps 1 and 2 says which internals tests reach, by module, and
  what each way of exposing them would cost.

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

## Pressure test
- Not run yet.

## Results
- None yet.
