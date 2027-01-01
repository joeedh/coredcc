# Debugging: Test app

Part of the [debugging guide](../debugging.md), which has the entry format. Areas here: Test app, litestl.

## Test app: The test app has no backend, or TA1's tests all skip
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

## Test app: The test app says "the wasm-st module aborted"
- **Symptom:** every testbus call fails with "the wasm-st module aborted: ...", and
  `info().backendError` says the same.
- **Cause:** a trap, an abort (a failed `CDCC_CHECK`) or a poisoned module. The message
  ends with the module's last stderr lines, which hold the C++ check's text.
- **How to spot it next time:** read the message's tail, or the run's `cdp-log.json`
  under `apps/testapp/test-artifacts/`, which a failed run keeps.

## Test app: The test app's screenshot shows only the background
- **Symptom:** In TA3, `shot()` returned a canvas that showed only the background color, even though `frame()`
  had drawn the gizmo without a WebGPU error.
- **Cause:** the test app runs in a hidden NW.js window. A hidden window doesn't composite frames that were
  drawn outside `requestAnimationFrame`, and rAF doesn't run there, so `capturePage` returns an old frame.
- **Fix:** the testbus method `pixel(x, y)` reads the canvas texture back from the GPU
  (`copyTextureToBuffer`; the canvas is configured with `COPY_SRC`). `ta3.test.ts` asserts on that.
- **How to spot it next time:** a screenshot that doesn't change after a draw, in a window that isn't
  shown. Read the pixel from the GPU before suspecting the renderer.

## Test app: Nested script commands fail with "Maximum call stack size exceeded" on N-API
- **Symptom:** TA1's A1 (a script command that invokes itself) passed on wasm-st, but on the native test app it
  failed with `Internal: exec: Maximum call stack size exceeded` instead of OutOfRange "nested deeper than 32".
- **Cause:** under N-API each level's C++ frames (executor, binding dispatch, foreign call) are on the thread's
  stack, which V8 counts against its own limit; under WASM they are in linear memory. About 22 levels fit in a
  Debug build and 25 in RelWithDebInfo, with Node's default `--stack-size`.
- **Fix (2026-12-21):** a level now takes about 17 KB, so all 32 fit and A1 meets the cap's error; and a call
  into a script with too little stack left is refused with coredcc's own error (the last bullets of this
  entry; `docs/script-hosts.md`, "The stack guard"). Before that A1 accepted V8's error on native.
- **How to spot it next time:** a JS RangeError text inside a coredcc Status means the stack, not coredcc, ran
  out. Count the levels with a command that stops at a given depth.
- **The margin is thin (Debug, NW.js).** On A5's U1 branch, 8 more bytes in `PropertyDef` (a `bool` in
  `EnumMeta`: `PropertyBag` 3,200 to 3,232 bytes) turned A1's clean RangeError into a renderer crash:
  `testapp_napi` lost its CDP socket. The minidump (`apps/testapp/test-artifacts/ta1-*/crash-reports`) showed
  a breakpoint exception (0x80000003, V8's failed check, see below) with about 1,029 KB of the main thread's stack in use,
  just past V8's limit of about 984 KB. Keep frames on the command path from growing: check
  `sizeof(PropertyDef)` and `sizeof(PropertyBag)` (a `template <int> struct S; S<sizeof(X)> s;` compile
  error prints them) when adding members to defs, and run `testapp_napi` in Debug.
- **RelWithDebInfo crashes the same way, now and then (2026-12-17).** In forgedcc's suite, coredcc `a1b0e39`
  built as a subdirectory with clang RelWithDebInfo, `testapp_napi` failed once at "A1: ... nesting cap" and
  then "reset()", and passed when run again. The machine was busy with other builds.
  - The minidump showed the same thing: exception 0x80000003 in `nw.dll`, with 1,048 KB of the crashed
    thread's stack in use.
  - It happened again on 2026-12-19, in the same suite at coredcc `994f78e`: the same two cases, and a dump
    with the same code, the same address in `nw.dll` and the same 1,048 KB. Two failures in three days of
    forgedcc's runs.
  - **The cause, found 2026-12-20** by an agent's investigation (dumps, disassembly, V8's source, and a
    probe build in a worktree). The crash is a check in V8, not a real overflow:
    - Every dump holds V8's message on the crashed thread's stack: `Check failed: IsOnCentralStack().` The
      address in `nw.dll` is the trap in V8's abort. The message follows a `0xdecade10` marker a little above
      the stack pointer.
    - V8 (14.9, in NW.js 0.112) throws only while the stack pointer is within 1,048,576 bytes of the stack's
      top: its limit of 984 KB plus 40 KB of margin. It checks the limit only on entry to a JS function.
    - One nesting level of commands takes 42,928 bytes of stack, and the stretch of C++ between two JS
      checks (`runCommand`, `subRun`, `start`, `makeInstance`, then the JS constructor) is about 42.4 KB,
      more than the margin. `PropertyBag` (about 3.2 KB) held by value and in `Result<PropertyBag>` makes
      `subRun` and `start` about 10 KB and 7.7 KB each.
    - So when the limit falls inside that stretch, the constructor's entry notices the overflow below the
      1,048,576 line, and the throw aborts. Otherwise JS notices it within the margin and throws cleanly.
    - Which of the two happens is decided at the thread's start: its outermost frame sits 264 to 2,024
      bytes below the stack's top, differently in each run, and every frame below shifts with it. Over 30
      probe runs the first level's depth varied by about 1.9 KB, and the band that crashes is a few hundred
      bytes wide. That the shift is Windows placing the stack is inferred, not checked.
    - V8's optimization timing is ruled out: the spacing between levels was the same in every run.
  - **How often:** 3 crashes in 80 runs of the unchanged `native-clang-release` build (about 4%), one run
    at a time on a loaded machine. forgedcc's checkout had four such dumps by 2026-12-20.
  - **Scripts outside the tests can hit the same problem.** When a script nests commands deeply under N-API, the
    renderer can abort in the same way, although the script should get a RangeError.
  - To read a dump without a debugger: the exception stream (type 6) holds the code and address, and the
    thread list (type 3) holds each thread's captured stack, whose size is the stack in use.
  - So a failure of A1 followed by every later case in the file is this, if `ta1-*/crash-reports` holds a
    dump with that code and that message.
- **Fixed 2026-12-21** (`docs/plans/2026-12-20-script-call-stack-guard.md`), in three parts:
  - **Smaller frames.** `PropertyBag` keeps one entry inline, not four (824 bytes, from 3,200). A level of
    script commands fell from 42,928 to 16,784 bytes in clang RelWithDebInfo. Two tests bound it, and their
    failure message says what to look at.
  - **litestl refuses below V8's floor.** Its N-API host measures the lowest address at which V8 runs JS,
    and `foreign::call` fails below it without entering V8. This is what ends the abort.
  - **coredcc refuses 64 KB above the floor**, with `OutOfRange` "too little stack left to call into a
    script", so that a script sees that error and not V8's.
  - Sweeps of 600 runs each, placing a nesting command at depths around the limit, lost no process in clang
    RelWithDebInfo, clang Debug or MSVC Debug.
- **How to spot a regression:** `test_command_stack_frames` or A1's "takes little stack a level" step fails
  when a frame grows. `Internal` with "too little stack left" means a call reached litestl without passing
  coredcc's guard. A dump with `Check failed: IsOnCentralStack().` means something enters V8 from deep C++
  by a path that neither guard covers.

## Test app: An addon loads in Node but the NW.js page dies at its `require`
- **Symptom:** in NW.js, the page stops at `require('...node')` with no error and no log line, and nw.exe exits 0.
  The same file loads in Node.
- **Cause:** the addon imports the node-api functions from `node.exe`. NW.js has them in `node.dll`, so the
  loader can't bind them and the renderer ends.
- **Fix:** build the addon with `coredcc_napi_addon` (`cmake/CoredccNapi.cmake`), which delay-loads `node.exe`
  and links `bind/napi/delay_load.cc`, whose hook answers with `node.dll` or the host exe.
- **How to spot it next time:** `dumpbin /imports` on the `.node`. `node.exe` should be among the delay-load
  imports, not the ordinary ones.

## Test app: LNK1104 on a `.node` file
- **Symptom:** relinking `coredcc.node` or `coredcc_testapp.node` fails with LNK1104, "cannot open file".
- **Cause:** a running Node or NW.js has the addon loaded, and Windows keeps a loaded DLL locked.
- **Fix:** end that process (a test app left open by `pnpm run launch`, or a hung test), then build again.
- **How to spot it next time:** `Get-Process node, nw` before a build that relinks an addon.

## Test app: "already in use by another environment" from coredcc's addon
- **Symptom:** a `require` or `process.dlopen` of the addon throws that message.
- **Cause:** the addon serves one `napi_env` per process. A `process.dlopen` of a file that is already loaded runs
  its init again with a new env, and so does a worker thread, or a `require` after the require cache was cleared.
- **Fix:** require it once, on the main thread, and keep the exports. `load()` returns the same backend again.
- **How to spot it next time:** the refusal is `install`'s (`bind/napi/addon.cc`); `checks.cjs` in `tests/napi`
  shows the `dlopen` that triggers it.
- **Not this cause:** a first `require` that `install` refused (its scan found signatures it can't marshal).
  Until the P6a review, that refusal kept the env claimed, so each later `require` gave this message instead of
  the list. Now the list comes back each time. With an older build, look for the first `require`'s error.

## Test app: A finalizer test passes before anything is finalized
- **Symptom:** a test calls `gc()` twice, then checks `foreignCount()`, and passes though nothing was finalized.
- **Cause:** for an N-API 8 addon, finalizers run deferred, in their own task. A synchronous `gc()` runs none.
- **Fix:** `await new Promise(setImmediate)` between the `gc()` calls, as T1 in `tests/wasm/spike.test.ts` does, and
  check that the object was finalized, not only the count.
- **How to spot it next time:** the count doesn't change across the `gc()` calls.

## Test app: Node aborts when a cleanup hook is added twice
- **Symptom:** Node aborts with `AddEnvironmentCleanupHook ... Assertion failed: result.second`.
- **Cause:** `napi_add_env_cleanup_hook` refuses a second hook with the same function and argument.
- **Fix:** give each registration its own argument. litestl passes a fresh pointer each time; an `install` hook
  must not pass a constant.

## litestl: A DrawList read copies one element at a time under N-API
- **Symptom:** the read of a 10k-line DrawList took 22 ms per frame in N-API Debug, against 3 ms on WASM, and the
  copy was most of a frame's coredcc time.
- **Cause:** litestl's `FlagOperators` took the left operand of `|=` by value, so no unsigned number's descriptor was
  flagged unsigned. A `span<uint8_t>` then missed the typed-array path and was copied element by element, in and
  back out (about 6 ms per 64 KB).
- **Fix:** litestl #21, which fixes the operators and has a test (`tests/test_flag_operators.cc`).
- **How to spot it next time:** a large read share in the N-API column of the DrawList timing, where WASM's is small.

## Test app: A native crash in the test app leaves no dump and no message
- **Symptom:** on the native backend, the page vanishes (the CDP socket closes), NW.js exits 0, and there is no
  crash dump and no `CDCC_CHECK` text in nw.exe's output.
- **Cause:** with the CRT's dialogs off, `abort()` is `_exit(3)`: nothing for crashpad to write. The renderer's
  stderr reaches no one.
- **Fix:** read `<--apptest-log>.stderr`. The native page sends the addon's stderr there (`testapp::redirectStderr`);
  a failed test keeps it in `apps/testapp/test-artifacts/`.
- **How to spot it next time:** `app.crashed()` is true, although the exit code doesn't show any failure.

## Test app: A test app test fails with "could not connect to CDP on port N: no page target yet"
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

## Test app: A test app test fails with "EPERM, Permission denied" on a folder in `test-artifacts`
- **Symptom:** in `testapp_napi`, "two instances run side by side, and both profiles are deleted"
  (`ta0.test.ts`) failed in `close`, at `fs.rmSync` of `apps/testapp/test-artifacts/pair-a-...`. Seen once
  in ten local runs of `native-clang-debug`, on a machine busy with other builds (2026-12-06). One more of
  the ten failed, and its output wasn't kept.
- **Cause:** `close` (`tests/harness.ts`) deleted the test's artifacts folder right after NW.js exited, and
  Windows still held it. The profile next to it is deleted by `deleteProfile`, which tries again for three
  seconds; the artifacts folder had one try.
- **Fix:** the `rmSync` has `maxRetries`, which tries again on EPERM, EBUSY and ENOTEMPTY.
- **How to spot it next time:** a test passes every step before its `close`, then fails with an error from `rm`
  (not from an assertion). The same test passes when you run it again.
