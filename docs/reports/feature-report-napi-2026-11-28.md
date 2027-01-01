# Feature report: the N-API addon (P6a), 2026-11-28

- **Reviewed:** P6a on branch `p6a-napi` at `74e7a3a`: the addon's init and scan (`bind/napi/`), the TS layer's
  loading and sessions (`bind/ts/core.ts`, `gen.ts`), the Node and NW.js tests (`tests/napi/`, `tests/wasm/`),
  and what `embedding.md` says about them.
- **Reviewer:** a fresh agent reviewed the code. The agent never saw the author's reasoning. Every finding was
  checked against the code before it was fixed.
- **This file:** a rewrite of its review. Each finding ends with its resolution. The eleven findings come first,
  then the two questions the reviewer left open.
- **Fixes:** in four commits after `74e7a3a`: `771cc86` (C++ and the addon's tests), `6001b02` (the TS layer and
  its tests), `3eacafb` (documents) and `2961502` (the scan of interface methods). Nothing is deferred.

## Summary
- **Not questioned:** the review raised no objection to the one-env rule or to the teardown order at Node exit
  (sessions first, then finalizers). The NW.js reload that the reviewer asked about works.
- **What it found:**
  - a refused install kept the env claimed, so a retry gave the wrong error;
  - `checkCtx` hid fatal errors;
  - the scan skipped fields, and checked interface methods only as slots;
  - R7's sessions test could pass with the exit listener doing nothing, and `run.mjs` let a todo pass;
  - the docs missed coredcc's one process global, and `load()`'s second argument meant nothing for an addon.

## Findings
1. **`checkCtx` hid fatal errors.** It probes the context with a cheap call and turned any error into "the
   context was disposed". After a WASM abort the probe throws a `RuntimeError` or `ExitStatus`, and the callers
   that test `isFatal(e)` (a command's `byteSize` and `discard`, a brush's `byteSize`) then treated a dead module
   as an ordinary failure. *Fixed* (`6001b02`):
   - Only the backends' own detached-wrapper errors ("bound object was disposed", "outlived its call") become
     "the context was disposed". Every other error (fatal or not) is rethrown unchanged.
2. **A refused install made every later `require` say "already in use".** `install` claimed the process's env
   before scanning the bindings, and returned on a refusal without releasing it. A second `require` in the same
   env then reported "already in use by another environment" instead of the scan's list. *Fixed* (`771cc86`):
   - The scan runs before the env is claimed. If litestl's `installExports` fails, the env is released.
   - The cleanup hook is added only after a successful install. Adding it earlier and then retrying would add
     the same (function, argument) pair twice, which aborts Node.
   - *Tested:* `napi_load` requires a test addon whose manager the scan refuses (`tests/napi/bad_addon.cc`)
     twice, and both attempts must give the scan's list. With the old `install` the second gave "already in
     use"; that was checked before the fix went in.
3. **R7's "sessions" test could not detect an exit listener that did nothing.** The test only checked that the
   child exited with code 0 and no failed assertion. A child that closes no session passes the same checks.
   *Fixed* (`6001b02`):
   - The child adds its own exit listener after the TS layer's, and prints whether all sessions were closed and
     the foreign count before and after.
   - The parent checks it. Under N-API in "sessions" mode the sessions are closed and the count drops (8 to 2
     in a Debug run; the loose host keeps the rest). In "finalizers" mode, and on WASM, which has no exit
     listener, nothing is closed and the count is unchanged.
4. **`gen.ts` resolved an addon's path against its own file.** The `.node` branch went through
   `createRequire(import.meta.url)`, so a relative path resolved from the bundle's directory, or as a package
   name. The WASM branch resolves against the cwd. *Fixed* (`6001b02`): the path goes through `resolve()` first.
   The suites' `fixture.ts` and `gen_paths.ts` had the same pattern and got the same fix.
5. **The docs wrongly said that coredcc has no process globals.** The addon has the process global `g_env`, which
   belongs to coredcc, and `embedding.md` listed only litestl's globals. *Fixed* (`3eacafb`):
   - `embedding.md` lists it in a table of its own under litestl's, with the reason: it guards litestl's globals
     and the per-thread foreign host, which one env at a time may use.
   - It also says that each env leaks one litestl N-API `Runtime` on purpose, because its wrappers and
     finalizers point at it until the env is gone. A process that runs a series of workers, each loading the
     addon after the last one ended, leaks one per worker. That is accurate: each successful install allocates
     one under `PermanentGuard` and never frees it.
6. **`load()`'s second argument meant nothing for an addon.** The native test app passed `'TESTAPP_GetManager'`,
   which an addon ignores. *Fixed* (`6001b02`):
   - `load(module, opts)` takes `{getManager, replace}` (`LoadOptions`, exported). The older
     `load(module, getManager, opts)` still works, and a test covers it.
   - The native test app calls `load(addon)`. The other callers pass `{getManager: 'TESTAPP_GetManager'}`.
   - One part of the finding was wrong: `tests/wasm/fixture.ts` serves both backends, and on WASM the export name
     is needed, so it still passes one.
   - `embedding.md` documents both options (`3eacafb`). The name `LoadOptions` follows `naming.md`: TS types
     take the name of what they describe.
7. **Sessions dropped without `dispose` left dead WeakRefs behind.** `openSessions` only lost an entry on
   `dispose`. *Fixed* (`6001b02`): a `FinalizationRegistry` removes the WeakRef when its session is collected,
   and `dispose` unregisters it.
8. **`napi_load_nw` could read a half-written result.** The page wrote the result file in place, and the test
   polls for the file's existence. *Fixed* (`6001b02`): the page writes `<out>.tmp` and renames it, and the
   test reports an unreadable file as a failure instead of throwing.
9. **The delay-load hook didn't try `libnode.dll`.** A Node built as a shared library exports N-API from
   `libnode.dll`, not from its executable. *Fixed* (`771cc86`): the hook tries `node.dll`, then `libnode.dll`,
   and takes one only if it exports `napi_module_register`. Otherwise it falls back to the executable. No
   shared-library Node was available to test it on.
10. **The doc comment of `redirectStderr` wrongly said that the call affects only "this module's stderr".** With
    the shared CRT (`/MD`, CMake's default here) a process has only one `stderr`, so the call also redirects the
    output of the host and of every DLL. *Fixed* (`771cc86`): the doc comment and `embedding.md` now both state
    this.
11. **`run.mjs` didn't count todos.** A test marked `todo` passes in node:test, so a run could hide one. *Fixed*
    (`6001b02`): the TAP summary's `# todo` count must be 0, as `# skipped` must.

## Open questions
12. **NW.js page reloads:** the reviewer asked whether a reload breaks the addon. The concern was that the new
    page's `require` might run before Node tears down the old env, and that the addon would then refuse the
    `require`. *Not a bug.* A probe page required the addon, made a `Status` and reloaded itself twice. All three
    loads worked. The exports object was the same each time, and the require cache held it: NW.js keeps the Node
    env across a reload, so the addon's init doesn't run again.
    - *Recorded* in `embedding.md` (`3eacafb`): a reload keeps the env, the new page's `load()` takes the same
      exports, and nothing closes the Sessions the old page left open. It isn't in `debugging.md`, since nothing
      fails.
13. **Can a bound field have a type that N-API can't marshal?** Yes. `BIND_STRUCT_MEMBER` takes any bound type,
    and the scan only looked at methods and constructors. The runtime reads a field with `toJS` and writes it
    with `assign` (`napi_runtime.cc`). *Fixed* (`771cc86`):
    - The scan reports a field that is a pointer or reference to a non-struct: `toJS` reads it, but `assign`
      can't write it. WASM writes through such a pointer, so the two backends would differ.
    - It also reports any kind `toJS` doesn't handle, such as a union, which reads as `undefined` with no error.
    - Embedded structs aren't reported: both backends refuse to write them, and coredcc's own result structs
      have such fields.
    - *Tested:* `test_bind_napi_scan` binds a struct with an `int32_t *` field beside plain and struct-pointer
      fields, and only the first is reported. coredcc's own bindings still have no issues.
    - **Interface methods got only the slot rules.** But they are also bound as methods JS can call on a
      wrapper of the interface: their forwarders dispatch to the implementation, and the runtime binds them like
      any struct's methods. *Fixed* (`2961502`): an interface's methods are scanned with the call rules as well,
      and the slot rules' lines say "(slot)". coredcc's bindings pass both.

## Checks run
- `node tools/gate.mjs pre-commit --jobs 2`: passed at `2961502` (native-clang-release, 172 tests).
- `node tools/gate.mjs ci --only native-clang-debug --jobs 2`: passed at `2961502` (174 tests).
- `node tools/gate.mjs ci --only wasm-st-debug --jobs 2`: passed at `2961502` (170 tests).
- `pnpm run typecheck` in `apps/testapp`: passed.
