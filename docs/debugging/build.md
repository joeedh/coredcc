# Debugging: Build, Windows and tools

Part of the [debugging guide](../debugging.md), which has the entry format. Areas here: Build, Windows, Tools, Gate, Unreal, Faberforge, Benchmarks, Performance.

## Build: A planted fault doesn't build under `/WX`
- **Symptom:** a fault that replaces a condition with `false` fails to build: an unused variable or
  parameter.
- **Fix:** keep the use: `(void(x), false)`.

## Build: `alloc::New` fails with a deleted copy constructor
- **Symptom:** a compile error about `ForeignBindings`' deleted copy constructor, at a
  call to `litestl::alloc::New<T>(name, obj)`.
- **Cause:** `alloc::New` takes its constructor arguments by value, so passing an object
  copies it.
- **Fix:** pass a pointer (`this`) and have the constructor take `T *` (`1d0f667`).

## Windows: A path with `%` breaks a node tool on Windows
- **Symptom:** esbuild wrote to `pWindows_NTq` when asked for `p%OS%q`.
- **Cause:** `node_modules/.bin/*.cmd` shims run through `cmd.exe`, which expands `%VAR%`
  even inside quotes.
- **Fix:** run the package's JS entry point with `process.execPath`, with no shell
  (`2790143`).

## Build: Builds pass on clang-cl but fail on MSVC
- **Symptom:** `native-msvc` fails with C4267 (`size_t` to `int`) where `native-clang`
  builds cleanly.
- **Cause:** litestl's `Vector::operator[]` takes `int`, and MSVC warns on the narrowing
  that clang-cl accepts. With `/WX` it is an error.
- **Fix:** cast the index (`v[int(i)]`). The pre-commit gate builds with clang only, so
  MSVC's errors show in CI. `node tools/gate.mjs ci --only native-msvc-debug` shows them sooner.
- **The same for C4458** ("declaration of 'lib' hides class member"): a member function's parameter has
  the name of a member. clang-cl doesn't warn. Rename the member (drive/'s `State::library`).
  - A lambda's parameter counts too, when the lambda is written inside a member function or a constructor's
    initializer list: `AttDoc() : CommandDoc([](Runtime &rt, …) {…})` hid `Doc::rt` and failed both MSVC jobs of
    CI (`tests/scene/test_scene_attachments.cc`, 2026-12-16). The builder's gates were clang and WASM only.
- **The same for C4456** ("declaration of 'm' hides previous local declaration"): a name declared in an
  `if`'s condition is still in scope in its `else if`, so `if (const A *m = …) {…} else if (const B *m = …)`
  hides the first. Give each its own name (`props/def_compound.cc`, 2026-12-04, which failed both MSVC
  jobs of CI after the clang gate passed).
- **Before pushing code with new files or long new functions,** build what changed with MSVC:
  `tools\devshell.cmd cmake --preset native-msvc`, then
  `cmake --build --preset native-msvc-debug --target <the libraries and tests touched>`.

## Benchmarks: A benchmark's numbers don't fit the code
- **Symptom:** one run of `bench_scene` reported 15 ms, but the same commit measured 21 ms in another place.
  Targets seemed met for hours.
- **Cause:** the program was old. The benchmarks aren't in `all`, so building and gating the rest doesn't
  rebuild them.
- **Fix:** `node tools/bench.mjs` builds before it runs, and prints the commit and the link time. CI builds
  the benchmarks, so that they compile.
- **How to spot it next time:** compare the program's time with the commit's. To find where a slowdown came
  from, build several commits from scratch, and run the programs in turns: that rules out the machine.

## Benchmarks: Evaluating many objects is slower, and no code in its path changed
- **Symptom:** `evaluateScene` became slower by half, in two steps.
- **Cause:** `Object` had grown to 2,152 bytes. Two inline `Vector<BlockEntry>`s that only loading uses had been
  added to each object.
- **Fix:** what few objects have is allocated when it is needed. A `static_assert` in `object.cc` limits the
  size (`fd1aa75`).
- **How to spot it next time:** `sizeof` of what is evaluated in bulk, before looking for slow code.

## Build: a failing wasm test passes
- **Symptom:** a native test fails under a wasm build, but its ctest reports success.
- **Cause:** without `-sEXIT_RUNTIME=1`, `main`'s return value never becomes node's exit code.
- **Fix:** the test link options in `cmake/CoredccHelpers.cmake` set it, with the pre-js that copies the environment.
- **How to spot it next time:** a wasm test prints a failure but exits with code 0. Look for `EXIT_RUNTIME` on
  the link line.

## Build: raw `crypto.getRandomValues` on a shared view
- **Cause:** browsers throw when `crypto.getRandomValues` is given a view of shared memory, so a threaded wasm build can't seed ids that way.
- **Rule:** the GUID source is `Runtime::setGuidSource`. Its default is `getentropy` (`rand_s` on Windows), which emscripten implements safely for shared memory. Hosts that supply their own must do the same.

## Build: wasm-mt-release: "ReferenceError: ENV is not defined"
- **Symptom:** `test_base_id` fails under `wasm-mt-release`, every time, before `main`.
- **Cause:** `tests/support/node_env.js` copies the environment to `ENV`, which emscripten leaves out of a release
  build when the program doesn't read the environment.
- **Fix:** none yet. The debug build, which the gate uses, isn't affected.

## Tools: A rotate gizmo's turn has the wrong sign, or none, in some views
- **Symptom:** a drag-math test failed for views where the eye is close to the gizmo: a turn came out with
  the wrong sign, or as no turn at all.
- **Cause:** the ring passed behind the eye. Such a ring projects to no closed curve on the screen, so it
  has no orientation there, and the sign of a turn can't be taken from it.
- **Fix:** the turn's sign comes from the screen's handedness at the pivot (`screenHandedness`). The test
  checks the sign only where the whole ring is in front of the eye (step 3's notes).
- **How to spot it next time:** check whether every point of the ring has `ViewPoint::behind == false`
  before blaming the turn's math.

## Unreal: MSVC refuses a `std::span` of a struct (C2233) only in Unreal
- **Symptom:** the Unreal spike's module failed with C2233 ("arrays of objects containing zero-size
  arrays are illegal") at a `std::span<const InputEvent>`. Native builds were fine.
- **Cause:** `InputEvent` had a `litestl::util::Vector<PointerSample, 0>`. litestl keeps the inline storage
  in an array, and a zero-size array is an MSVC extension, which Unreal's flags turn into an error.
- **Fix:** `Vector<PointerSample, 1>` (`tool/input.h`). Don't give a litestl Vector 0 inline elements in
  a type that a host may see.
- **How to spot it next time:** C2233 pointing at a litestl Vector member. `tools/unreal-spike.mjs` builds
  the headers with Unreal's flags (S11).

## Unreal: Eigen's C4668 in an Unreal module, although coredcc's includes are wrapped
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

## Unreal: A View from an `FSceneView` validates as "not a perspective"
- **Symptom:** `ViewFromSceneView` failed with "the projection isn't a perspective one: ortho is missing"
  for a view that a test built.
- **Cause:** `FViewMatrices::GetProjectionNoAAMatrix()` is only filled when the renderer adds TAA's jitter
  (`SaveProjectionNoAAMatrix`). Before that it is the identity.
- **Fix:** `ComputeProjectionNoAAMatrix()`, which takes the jitter out of the live projection.
- **How to spot it next time:** log the projection matrix, and suspect this bug if the logged matrix is the identity.

## Gate: The gate fails with "the code changed while the gate ran"
- **Symptom:** `node tools/gate.mjs` built and tested everything, then failed at the end.
- **Cause:** the gate takes a digest of the tree when it starts and when it ends. Any edit in between fails it,
  even an edit in a submodule or in a file the build doesn't use, because the results no longer match the tree.
- **Fix:** don't edit the worktree while a gate or `tools/unreal-spike.mjs` runs. Prepare edits elsewhere (the
  naming pass kept edit scripts in a scratch folder) and apply them afterwards.
- **How to spot it next time:** the message names the digest. Check `git status` against what you changed
  during the run.

## Tools: clang-format on a whole file rewrites lines the change didn't touch
- **Symptom:** after `clang-format -i` on the files a rename touched, the diff had dozens of hunks that only
  re-wrapped code or comments.
- **Cause:** not every file in the tree is formatted to the current `.clang-format`, so formatting a whole
  file reformats lines that are unrelated to the change.
- **Fix:** run clang-format, then reverse the hunks that only change whitespace or comment markers
  (`git diff -U0`, keep the reformat-only hunks, and `git apply -R --unidiff-zero` them). The lines the change
  touched keep their new format.
- **How to spot it next time:** `git diff -w --stat` against `git diff --stat`. A large gap means reformatting.

## Unreal: A tree-wide rename changes a name the engine owns
- **Symptom:** the Unreal spike failed with "'DrawRecord': is not a member of 'FCanvas'" after `DrawItem` was
  renamed to `DrawRecord`.
- **Cause:** a word rename over `apps/` also matched Unreal's own `FCanvas::DrawItem`.
- **Fix:** keep the engine's name (`Canvas->DrawItem(L)`). The spike report also needs care: when the build
  fails, `build/unreal-spike/report.txt` is the previous run's and still says "11 of 11 passed".
- **How to spot it next time:** check the exit status of `tools/unreal-spike.mjs`, not only the report.
  Before renaming, grep the spike for `->Name(` and `::Name` on engine types.

## Windows: PowerShell: `[IO.File]` writes into the wrong checkout
- **Symptom:** a file written with `[IO.File]::WriteAllText('docs/x.md', ...)` from a worktree changed the main
  checkout's copy instead (P6b, 2026-11-29).
- **Cause:** .NET resolves a relative path against the process's current directory, which `cd` (Set-Location) in
  PowerShell does not change. The tool's shell started in the main checkout.
- **Fix:** give `[IO.File]` absolute paths, or write with a tool that takes them. Restore the other checkout with
  `git -C <checkout> checkout -- <files>`.
- **How to spot it next time:** `git -C <main checkout> status` after any scripted write.

## Windows: A ctest regex through `devshell.cmd` runs a program named after part of it
- **Symptom:** `ctest -R "^(a|b)$"` run through `cmd.exe /c tools\devshell.cmd` failed with "'b$' is not
  recognized as an internal or external command".
- **Cause:** cmd.exe reads the `|` in the regex as a pipe; Node's `spawnSync` doesn't quote it.
- **Fix:** run `ctest.exe` directly (it needs no Developer environment). It sits beside the `CMAKE_COMMAND` that
  `CMakeCache.txt` names.

## Windows: A build started from Git Bash sits at a `cmd` prompt and builds nothing
- **Symptom:** `cmd //c "tools\devshell.cmd cmake --build ..."` from Git Bash, with `MSYS_NO_PATHCONV=1`
  exported, ran for ten minutes in the background with no compiler output. It looked like a slow full
  rebuild. The log held cmd's banner and a `C:\...>` prompt.
- **Cause:** most likely the `//c`. Git Bash turns it into `/c` only while path conversion is on. With it
  off, cmd.exe gets `//c`, takes no command from it, and waits for input.
- **Fix:** start builds from PowerShell: `cmd /c "tools\devshell.cmd cmake --build --preset ..."`.
- **How to spot it next time:** a build log with "Microsoft Windows [Version" in it and no `[n/m]` lines.
  Read a background build's log once, early, before waiting on it.

## Unreal: An Unreal automation test fails although every check passed
- **Symptom:** `Coredcc.History.S12` reported `Fail` with no failed `Test*` call; the log showed only the
  history's own `UE_LOG(..., Error, ...)` lines.
- **Cause:** UE's automation framework counts every Error-verbosity log line during a test as a test error.
- **Fix:** a test that provokes an expected error declares it: `AddExpectedErrorPlain(TEXT("flaky undo"), ...)`.

## Faberforge: `tools/eslint.mts --fix` on a directory rewrites other files
- **Symptom:** after `node tools/eslint.mts --fix addons/builtin/coredcc/src ...` in faberforge, six unrelated
  files under `scripts/` and `addons/builtin/litemesh/` were modified.
- **Cause:** the wrapper's project service lints and fixes more than the files named.
- **Fix:** name files, not directories, or `git checkout --` what it touched outside the change. The coredcc
  addon is outside the root TS program, so eslint checks little of it anyway.

## Build: coredcc's targets fail on warnings in litestl's headers, in a host's build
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

## Build: lld-link: "IO failure on output stream: no space on device"
- **Symptom:** the gate's build fails while linking, on a test that the change didn't touch. Then git and the
  shell fail too, with "No space left on device".
- **Also seen as:** `llvm-objcopy` crashing with "PLEASE submit a bug report" and a stack dump while linking a
  wasm test (2026-12-12, 0.3 GB free): a toolchain crash with no toolchain change is more often the disk.
- **Cause:** C: is full. Each worktree's `build/native-clang` is several GB, and a second preset's tree
  (`native-msvc` about 14 GB, `wasm-*` about 9 GB) is more. Several worktrees building at once can fill the disk in
  minutes. Found in A5 stage F1.
- **Fix:** free space. Never delete another worktree's build outputs. Your own you may delete, but it
  costs a full rebuild. After the build stops at a link error, the next gate picks up where it stopped.
- **How to spot it next time:** run `(Get-PSDrive C).Free/1GB` in PowerShell to see the free disk space in GB.
  Check it before a gate or a `gate.mjs ci --only` run, and wait when it is under 4 GB.

## Windows: Scripted edits on Windows: CRLF and clang-format noise
- **Python's `open(p, 'w')` writes CRLF on Windows,** and the file then differs from a checkout on every
  line. Pass `newline='\n'` (or write bytes); to repair, `sed -i 's/\r$//' <file>`. `git diff --stat` far
  larger than the edit, or git's "CRLF will be replaced by LF", is the sign.
- **`clang-format -i` on a changed file reflows lines the change didn't touch:** much of `tests/` and some
  of `source/` aren't in its current form. Format only the lines you wrote, or drop the whitespace-only
  hunks afterwards. Dropping them with `git apply --unidiff-zero` after leaving some out misplaces the rest
  (the line numbers no longer match); apply the kept hunks by their old line numbers instead, and check that
  the file, whitespace removed, equals the formatted one.

## Build: MSVC C4457 on a new parameter; clang and the gate pass
- **Symptom:** the two MSVC CI presets fail with warning C4457 (a declaration hides a function parameter), an
  error under `/WX`, in `BlockReader::readEntry`. Clang's presets and the pre-commit gate pass.
- **Cause:** a stage added a parameter to an old function and named it as a local inside the function's loop.
  clang doesn't warn of the shadowing.
- **Fix:** rename the parameter.
- **How to spot it next time:** before pushing a change that adds parameters to existing functions, run
  `node tools/gate.mjs ci --only native-msvc-release`.

## Build: MSVC LNK1235 "corrupt or invalid COFF symbol table"
- **Cause:** incremental linking. A build that changes many files (a rebase, a checkout) links
  some executables against stale `.ilk` files. The library named in the error is fine, and the
  next build works. Reproduced with the build cache off by building `4e3be76` then `3e6cc1d`
  (2 of 2 with `/INCREMENTAL`, 0 of 2 without).
- **Fix:** coredcc's own builds link with `/INCREMENTAL:NO` (`CMakeLists.txt`).

## Build: a test that links the shared library fails, or passes on its own copy of a static
- **Symptom:** a native test stops with "two extension types share a kExtName", an assertion "two C++ interfaces
  with one name", `lld-link: undefined symbol` on a variable, or a duplicate symbol while linking
  `coredcc_shared.dll`; or a test passes and yet exercises a copy of a static that only it has.
- **Cause:** with `COREDCC_TEST_SHARED` the library is a DLL, and on Windows a function-local static, an inline
  variable or a thread-local reached from a header has one copy in the DLL and one in each executable. A
  variable of the DLL can't be imported by a test either.
- **Fix:** make it one per process (docs/building.md, "Tests on a shared library"). The task pool, the type key
  and the descriptor cell are examples.
- **How to spot it next time:** `llvm-nm -g --defined-only` over the test's objects and the DLL's objects
  (`build/<preset>/CMakeFiles/coredcc_shared.dir/<config>/exports.def.objs` lists them); a data symbol in both is
  one per module. Leave out string literals, RTTI, vftables and float constants. What is left should be constant
  tables and caches whose values are equal in every module.
- **Also:** after changing which objects the DLL takes, if the link fails on a symbol of a library that is no
  longer in it, delete `exports.def` and `exports.def.objs` under `CMakeFiles/coredcc_shared.dir/<config>/` and
  configure again. The export list is made from the object list at configure time.

## Performance: a function-local static in a function that inner loops call
- **Symptom:** a benchmark case that visits every object is 10 to 20% slower after a small inline function
  gained a `static` local with a run-time initialiser (`scene`'s "every root moved", 2026-12-16).
- **Cause:** on Windows the thread-safety check of such a static reads a thread-local on every call. litestl's
  `typeKey<T>()` did, and type keys are compared per object.
- **Fix:** keep the value in a `static inline std::atomic` member that is null until first asked
  (`litestl/util/type_tags.h`), or in a variable defined in a `.cc`.
- **How to spot it next time:** compare benchmarks before and after, with both programs built in one build
  folder shape. Two build folders alone gave 10 to 13% on a few cases.

## Build: WASM "'library_v1.inc' file not found" though the include directory is set
- **Symptom:** the wasm presets fail on `#include "library_v1.inc"` in a test, while native builds find it
  (coredcc master 6ca5487, after tests were grouped into one executable per folder).
- **Cause:** the directory was set on the source (`set_property(SOURCE ... INCLUDE_DIRECTORIES)`). CMake writes
  a source's include directory with backslashes (`-IC:\...\fixtures`), and the wasm presets force response
  files. em++ reads a response file with GNU quoting, where a backslash is an escape, so the path arrives as
  `C:...fixtures`.
- **Fix:** set the directory on the target (`target_include_directories`), whose paths CMake writes with
  forward slashes.
- **How to spot it next time:** look at the source's `INCLUDES =` line in
  `build/wasm-st/CMakeFiles/impl-Debug.ninja`. A path with backslashes there breaks under em++.
