# Debugging: CI and tests

Part of the [debugging guide](../debugging.md), which has the entry format. Areas here: CI, Test run, Tests, Technique.

## CI: `spike_ts`, `spike_napi` or `wasm-st-debug` hangs while it bundles a suite
- **Symptom:** (2026-12-11) a script suite's run was stopped after 120 s, or ran until ctest's limit, at the step
  that bundles the suites.
- **Cause:** an `esbuild-wasm` process that never exited. Why isn't known. 600 bundles on a developer's machine,
  4 at a time (Node 24.22.1), had no hang.
- **Fix:** `tests/wasm/run.mjs` calls the native `esbuild`, the version `apps/testapp` has, through its API. No
  record says why `esbuild-wasm` was chosen. The retry that hid the hang is gone: a bundle that takes 120 s fails
  the run with "esbuild timed out after 120 s".
- **How to spot it next time:** a run fails with "esbuild timed out after 120 s". Search for "esbuild timed out"
  only in the logs of failed runs: ctest prints the output of failed tests only, so nothing a passing test says,
  such as "attempt 2 of 3", is in a CI log.

## Tests: `core.block.delete` of one object deletes another that only points to it
- **Symptom:** after `core.block.delete` of T, `scene.objects["O"]` is "no such item in 'objects'": O is
  InHistory too, though only an attachment of O pointed to T.
- **Cause:** the test's RefCell was `RefKind::Strong`. Strong means "meant to be non-null", and the delete's
  cascade (on by default) deletes every block whose Strong ref would break, an attachment's cell included.
- **Fix:** an Optional pointer's cell is `RefKind::OptStrong` (`test_scene_attachments.cc`, the attachments
  plan's A1).
- **How to spot it next time:** check the deleted target's users (`lib->usersOf`) and the kinds of their cells;
  `cascade=false` makes the delete refuse and name them.

## Test run: `spike_ts` missing from ctest, or skipped
- **Symptom:** wasm-st ctest shows `spike_ts` as Skipped (or, before `2790143`, ran 36
  tests and passed).
- **Cause:** `tests/wasm/node_modules` isn't installed. `run.mjs` exits 77, which
  `SKIP_RETURN_CODE` turns into a skip.
- **Fix:** `npm ci` in `tests/wasm`.
- **How to spot it next time:** check the ctest summary for Skipped, not only the pass
  count.

## Tests: A native test dies with exit code 0xC00000FD (-1073741571)
- **Symptom:** a test exits with no output, and ctest reports it as a SegFault.
- **Cause:** a stack overflow (STATUS_STACK_OVERFLOW). Windows gives the main thread
  1 MB, and Debug frames are large: nested commands overflowed at 52 levels, about 20
  KB each, on both compilers.
- **Fix:** bound the recursion. Commands nest at most `CommandExecutor::kMaxNesting`
  (32) deep.
- **How to spot it next time:** run the test's exe directly and check `$LASTEXITCODE`.
  Print a depth counter to stderr to find where it stops.

## CI: clang-cl fails in MSVC's `<format>` ("implicitly-deleted default constructor of 'basic_format_arg'")
- **Symptom:** both clang jobs fail in litestl's `binding.cc`, inside `__msvc_ranges_tuple_formatter.hpp`. MSVC
  builds, and the same commit builds locally.
- **Cause:** GitHub's Windows image has LLVM 20 in `C:\Program Files\LLVM\bin`, before Visual Studio's clang on the
  PATH. MSVC 14.52's STL needs a newer clang. The "Compiler versions" step showed `clang version 20.1.8`.
- **Fix:** `tools/devshell.cmd` puts Visual Studio's `VC\Tools\Llvm\x64\bin` first.
- **How to spot it next time:** an error inside the STL's own headers, under clang only: check which clang ran.

## CI: a test's time limit fails on GitHub's machines
- **Symptom:** `test_graph_limits` failed in `native-msvc-release`: "the doubling graph took 1.16693 s". It passed
  locally in 0.5 s.
- **Cause:** GitHub's runners are about 2.3 times slower than the development machine, and run four tests at a time
  on four cores.
- **Fix:** limits on time are for catching runaway work (hours), so they get room: 5 s there.
- **How to spot it next time:** a test with `steady_clock` that fails only in CI. `grep -rln steady_clock tests`
  lists them.

## CI: `test_scene_growth` fails "a budget that drops as many deletions"
- **Symptom:** a ratio over the limit of 64 between the time to drop n records and 16 times as many in
  `native-clang-release` ("0.0782 ms for 100, 7.1124 ms for 1600", 2026-12-08; "0.5897 ms for 400, 39.93 ms for
  6400", 2026-12-15). A re-run passed.
- **Cause:** memory latency made the ratio high, and the deletion algorithm was not at fault. A small run that
  drops a history it has just built finds it in the cache, and is about twice as fast per record as dropping a
  cold one, so the ratio sat near the limit whatever n was. Dropping itself is linear: most of its time is
  freeing the records.
- **Fix:** each run builds 16n objects in histories of its size and drops them all, so the small histories are
  as cold as the large one (ratio 17 to 22 at every n). n is 800 in release, because at 400 an injected
  quadratic still passed; debug keeps 400 for time (8 s at 800). Earlier quadratic causes, fixed: eviction
  with `remove_at(0)`, and a delete that walked the whole library (the relations index, S1-S5).
- **How to spot it next time:** make `grows()` print always, and time the phases with `steady_clock`. If every
  phase grows by the same factor, the cache causes the slowdown. If one phase grows faster than the others, the
  algorithm of that phase causes it. Time the small run again with it made cold. `testOneDelete` in the same
  file fails if a delete starts to depend on the library's size.

## CI: `test_scene_growth` fails "evaluate after each ..."
- **What it says:** the evaluations after n steps took more than 64 times as long at 6400 objects as at 400
  (normally 14 to 18), so one evaluation grows with the scene.
- **Look at the counts first:** `testEvaluatedSteps` runs before it and prints them. A count that differs
  between the sizes names the part. If they are all equal, look for a loop over all places that nothing
  counts, such as a sort in the patch. Time the evaluation alone:
  `node tools/bench.mjs scene_commands -- --only evaluated`, "of which evaluateScene".
- **`rebuilds - lookups <= 16` fails:** steps take the full path, or compaction comes too often. Both belong
  to `SceneEvaluator::patch`.
- **What it can't see:** one cheap scan of all places per step (about 4 us in the delete case) passes.

## CI: a test app test sees exit code `null` after a clean quit
- **Symptom:** "a quit with an open document and script commands is not a crash" failed in `native-clang-debug`
  with `null !== 0` at `(await app.exited).code`. The test took about 10 s. Its artifacts had no crash dump, and
  `cdp-log.json` showed nothing but the start-up lines. Run 46356087406 (bd28734): a rerun of the job passed.
- **Cause:** NW.js answered `quit` but did not exit within the time that `close()` in
  `apps/testapp/tests/harness.ts` allows (5 s then), so the harness killed it, and a killed child exits with
  code `null`. A slow runner was the first guess, and it was wrong.
- Evidence from 2026-12-16 shows that NW.js **hangs at exit** rather than exiting slowly. It recurred in
  forgedcc's clang Debug build of coredcc `3253206` (7.6 s; a second run passed). With the kill timer at 30 s,
  one `native-clang-debug` gate run here had five instances still alive 30 s after `quit`: three suites' main
  instances, one of a pair, and the one whose renderer had crashed. The next gate run and a run of the test
  alone had none.
  - The old 5 s kill hid it: only this test and "a renderer crash is detected" look at the exit.
  - It was seen before the tests moved to a shared library, so that is not the cause.
  - The machine was out of memory during that gate run: another session's compiler died with "out of
    memory" at the same minute, and 3.8 GB of 31.5 GB were free two minutes later. No other NW.js test ran
    then. So low memory may bring it on, and 30 s without an exit may be a starved machine and not a deadlock.
  - Not known: the cause. The earlier two sightings have no record of the machine's memory.
- **Fix:** none yet. `close()` kills after 15 s (`QUIT_MS`), and first writes `quit-timeout.txt` into the test's
  artifacts, which it keeps: the processes of that NW.js that were still alive, with their command lines. It
  prints "NW.js did not exit within 15 s of quit". It doesn't fail the test for it.
- **How to spot it next time:** that line in the test's output, or exit code `null`. Read `quit-timeout.txt`
  first: whether a renderer (`--type=renderer`, where the addon is loaded) or only the browser process was
  left says where to look. Note how much memory the machine had free, too.

## CI: "the app exits after its renderer crashed" fails, and a second run passes
- **Symptom:** "a renderer crash is detected and its artifacts are kept" (`testapp_napi`, `ta0.test.ts`) fails after
  40 to 60 s. forgedcc's CI had it three times in about 30 runs (2026-12-31); every second run passed.
- **Cause:** on Windows a crashed renderer stays alive until Crashpad's handler has written its dump, for up to 60 s
  (`kMillisecondsUntilTerminate` in Crashpad's `client/crashpad_client_win.cc`), and the app exits only after that.
  The test waited 35 s. In the runs that passed it took from 2 to 34 s, beside other tests that took all cores;
  in two of the three failures NW.js exited by itself within 15 s after the limit, so it was slow and not stuck.
  - That the dump is what takes the time on CI is concluded from this, not measured there. With the handler stopped for
    45 s after the crash (Linux, NW.js 0.112), the test failed with the same message; without that, the app exits 0.1 s after the crash.
- **Fix:** the test waits 95 s, longer than Crashpad does.
- **How to spot it next time:** if the renderer crash test fails after 95 s, Crashpad's dump did not cause the
  failure. Look for the NW.js hang at exit that the previous entry describes.

## Tests: A native test dies of an access violation now and then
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

## Tests: A mutation run leaves the mutated source behind, or a BOM in it
- **Symptom:** after mutating a file for a test and "restoring" it with `git checkout -- file`, the mutation
  was still there; after a PowerShell `Set-Content -Encoding utf8`, the file had a UTF-8 BOM.
- **Cause:** `git checkout` restores nothing for a file that isn't committed yet. Windows PowerShell 5.1's
  `utf8` writes a BOM.
- **Fix:** keep a copy of the good file outside the tree and copy it back in a `finally`; write with
  `[IO.File]::WriteAllText` (no BOM).
- **How to spot it next time:** `git status` and `file <path>` after any mutation run.

## Tests: A mutation survives because the test binary is stale
- **Symptom:** a mutation that should have failed a test "failed" it with the previous mutation's message.
- **Cause:** the mutated source didn't compile (`/WX`: an unused parameter), so the old binary ran.
- **Fix:** write mutations that compile (`(void)a;`), and read the build output before the test's.
- **How to spot it next time:** a mutation run whose build printed an error.

## Tests: a failing assert in a test run by hand breaks into the debugger, and a failing test takes 6.5 s
- **Symptom:** a test that fails under ctest took 6.5 s instead of 0.06 s, or a test binary run by hand stopped at a debugger break or an assert dialog.
- **Cause:** a failed `test_assert` calls `__debugbreak` unless `LITESTL_TEST_NO_BREAK` is set in the environment.
- **Fix:** `coredcc_test` sets `LITESTL_TEST_NO_BREAK=1` for each test (`cmake/CoredccHelpers.cmake`). Set it yourself when you run a test binary by hand.
- **How to spot it next time:** a failing test takes around 6 s to run, or a test that you run outside ctest
  stops at a debugger break.

## Technique: Measuring a function's stack frame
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

## Technique: Checking that a regression test can fail
- Disable the fix by changing its condition (`if (false && ...)`), not by removing the
  call, so the rest of the code path still runs. The test should fail; then restore the
  fix.
- For TS, copy the file to the scratchpad first and copy it back afterwards, then grep
  for the disabled marker to confirm it's gone.

## Tests: A memory peak measured by a sampling thread fails only on CI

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

## Tests: A test that bounds the ratio of two timings fails now and then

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
