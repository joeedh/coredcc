# Building and testing

Only Windows is built and tested so far.

## What you need
- **Visual Studio 18**, any edition, with the C++ and clang-cl components. `tools\devshell.cmd <command>`
  runs a command in its environment: cl, clang-cl, CMake (3.25 or later) and Ninja.
  - From Git Bash, set `MSYS_NO_PATHCONV=1`, or use PowerShell.
- **litestl**, the submodule: `git submodule update --init`.
- **The hook** that keeps the submodule on litestl's master: `git config core.hooksPath tools/hooks`, once
  for each clone.
- **The node-api headers,** for the N-API addons that the native presets build: `node tools/install-node-api.mjs`.
  They go into `build/deps/node-api-headers`, the main checkout's for a worktree. Without them configuring fails;
  `-DCOREDCC_NAPI=OFF` leaves the addons out.
- **For WASM, and the tests of scripts:**
  - Node 22.18 or later (of 23, 23.6 or later), and pnpm.
  - The pinned Emscripten SDK: `node tools/install-emsdk.mjs`. It goes into `build/deps/emsdk`.
  - `npm ci` in `tests/wasm`, and `pnpm install` in `apps/testapp`.

## Presets

| Configure preset | Compiler | Build and test presets |
|---|---|---|
| `native-clang` | clang-cl | `native-clang-debug`, `native-clang-release` |
| `native-msvc` | cl | `native-msvc-debug`, `native-msvc-release` |
| `wasm-st` | Emscripten, no threads | `wasm-st-debug`, `wasm-st-release` |
| `wasm-mt` | Emscripten, pthreads | `wasm-mt-debug`, `wasm-mt-release` |

- `-release` is RelWithDebInfo. A preset's build folder is `build/<configure preset>`.
- **Configure:** `tools\devshell.cmd cmake --preset native-clang`
- **Build:** `tools\devshell.cmd cmake --build --preset native-clang-debug -j 5`. Without `-j`, a machine with
  many cores may run out of memory.
- **Test:** `tools\devshell.cmd ctest --preset native-clang-debug`. One test: add `-R test_base_signal`.
  - Four tests run at a time (`jobs` in `CMakePresets.json`; `-j 1` for one).
  - Tests that time themselves are `SERIAL` in `tests/CMakeLists.txt`.
    - No two of them run at once.
    - Each takes two of the four slots, so at most two other tests run beside it.
  - `host_litestl_werror` runs alone, because its build uses every core. Only coredcc's own builds have it.
  - `testapp` and `testapp_napi` take three slots, and no two tests that start NW.js run at once.
  - `test_layout_validate` also runs alone. Its 20 s limit failed on
    CI's `native-msvc-debug` with the BVH tests beside it.
- WASM tests run in node.
- `wasm-mt` needs COOP and COEP headers in a browser. `wasm-st` doesn't.

## Tests on a shared library
Design and measurements: retired plan 2026-12-16-tests-on-a-shared-library.
- **Option `COREDCC_TEST_SHARED`:** on by default in coredcc's own native Windows build (CMake 3.27 or later), off
  for a host and under Emscripten. With it off the tests link the static libraries, as a host does.
- **What it does:** `coredcc_library` compiles its sources once, into the object library `<name>_objects`; the
  static library `<name>` and the DLL `coredcc_shared` both take those objects. litestl's sources are compiled
  again into the DLL with litestl's own flags. The DLL exports every symbol (`WINDOWS_EXPORT_ALL_SYMBOLS`).
- **The tests** (`coredcc_test`) link the DLL, which `tests/<config>/` holds beside them, and take only the
  include directories and definitions of their `DEPS`. Configure fails if one of them also links a static coredcc
  or litestl library. `STATIC` keeps a test on the static libraries (`test_scene_custom_hostile` replaces
  `operator new`; `test_bind_napi_scan`). Benchmarks, tools, the N-API addons and `tests/host` stay static.
- **A static in a header** (a function-local static, an inline variable, a thread-local) is one per DLL or
  executable on Windows. Make it one per process: litestl's `util::typeKey<T>()` for a key by type,
  `coredcc::detail::descriptorCell` for an interface's descriptor, a function defined in a `.cc` for the rest.
  To find them: list the data symbols (`llvm-nm -g --defined-only`, leaving out string literals, RTTI,
  vftables, float constants) of the test objects and of the DLL's objects, and look at what is in both.
- **Export count:** a DLL holds 65,535 exports; MSVC RelWithDebInfo had 43,281 on 2026-12-16. The build of
  `coredcc_shared` fails past 55,000 (`cmake/CoredccExportCount.cmake`). The way out is then to export only
  what the tests import, about 1,700 symbols (the plan's "Results").
- **It is also the host of the plugin tests:** in RelWithDebInfo with clang-cl, `coredcc_plugin_host` writes a build id
  into it after each link, and `coredcc_shared.plugin-host.json` beside it ([plugins.md](plugins.md)). "Build it again"
  in that step's output means that a header was edited during the build; the test `plugin_build` is skipped then.
- **Measured** (2026-12-16, RelWithDebInfo, clang, 255 tests): executables plus PDBs 7.11 GB static, 1.63 GB shared;
  a median test's PDB 28.2 MB to 6.3 MB. Debug: 7.49 GB to 1.76 GB. An edit to one library source relinks every
  test either way (256 executables: 9.7 s shared, 16.3 s static).
- **One executable for each folder of tests** (since 2026-12-29): `coredcc_test` links a folder's tests into
  `test_<folder>`, or a group named with `GROUP`. Each test is still a file with its own `main` and its own ctest,
  which runs `<executable> <test>` in a process of its own. Without arguments an executable lists its tests. To build what
  one ctest needs, build its folder's executable. A test that must link differently (`STATIC`) or replaces a global has an
  executable of its own, `<name>_alone`. The numbers above are from before this.
- **Not done:** removing tests. Removal by line coverage was rejected: removed tests asserted what
  coverage can't see (a time bound, keys that must differ). Untried: no PDB for tests by default (relink one to debug it), and
  `-gline-tables-only` for the tests' own sources.
- **For hosts:** a host that uses litestl's `task::detail::pool` or `TypeKeyHolder` needs litestl 1bc7694 or later:
  the pool moved behind a function, and `TypeKeyHolder` is gone.
- **Crash offsets** in a test's report are into `coredcc_shared.dll` when the address is in the library.

## N-API addons
The native presets also build coredcc as Node addons (`COREDCC_NAPI`, on by default in coredcc's own build).
Design: retired plan 2026-11-28-p6a-napi-addon.
- **Targets:** `coredcc_napi` (`coredcc.node`: coredcc's bindings) and `coredcc_testapp_napi`
  (`coredcc_testapp.node`: the test app's host, when tests are built). One binary loads in Node and in NW.js.
- **Your own addon:** `coredcc_napi_addon(<target> OUTPUT_NAME <name> SOURCES ... DEPS ...)` from
  `cmake/CoredccNapi.cmake` ([script-hosts.md](script-hosts.md), "Node and NW.js").
- **Tests, by label** (each needs what the one before it does):
  - `napi`: `napi_load`. Needs Node.
  - `napi-node`: `spike_napi`, the Node suites of `tests/wasm` on the test addon. Needs `npm ci` in `tests/wasm`.
  - `napi-nw`: `napi_load_nw` and `testapp_napi` (the test app on the native backend). Need `pnpm install` in
    `apps/testapp`.
- `-LE napi-n` leaves out both of the last two. Label patterns reach ctest through `cmd.exe`, so `|` can't be used.

## Gates

| Gate | When | What |
|---|---|---|
| `node tools/gate.mjs pre-commit` | by hand, before a commit of anything but documentation. It is not a git hook | builds and tests `native-clang-release`, with `napi_load`, `plugin_build` and `spike_napi` required |
| `node tools/gate.mjs ci` | by GitHub, after a push to master and for a pull request | builds and tests the four native presets, `wasm-st-debug` and `wasm-mt-debug`; builds the benchmarks |

- **They fail** if a test fails, times out, is skipped, is disabled or can't run, and if the script tests
  (`spike_ts`, `testapp`, and natively `napi_load`, `plugin_build`, `spike_napi`, `napi_load_nw`, `testapp_napi`) a step requires
  aren't there. Missing dependencies are a failure.
- **The N-API tests in CI:** `native-clang-debug` runs all four. The other native jobs run `napi_load` and leave
  out `napi-node` and `napi-nw`, which need the script dependencies only that job installs.
- **They fail if the code changes while they run.** Documentation may change: `docs/` and `*.md`.
- When one preset fails, **the gate still runs the other presets**. Logs are `build/gate/<preset>.log`.
- **Options:** `--jobs N` (5), `--fresh` to configure from scratch, and `--only <preset>`, as often as you
  like, to run a part. A part isn't the gate.
- **What they don't do:** sanitizers, `wasm-*-release`, running benchmarks, formatting, or any other
  operating system. The test app's `pnpm run typecheck` is separate.
- The gates' own tests: `node --test tools/gate.test.mjs`.

### CI
`.github/workflows/ci.yml`, on GitHub's hosted Windows machines (Visual Studio 18 Enterprise).
- **The workflow runs one job per preset.** The workflow takes its list of presets from `tools/gate.mjs` (`ci
  --matrix` prints the list). To add a preset, edit `tools/gate.mjs` and leave the workflow alone.
- **It doesn't run** if only documentation changed. It can be started by hand: `gh workflow run ci`.
- **Every push to master runs to the end.** A new push to a pull request stops the run of the previous one.
- **If a job fails,** its log has the end of the gate's log. The whole logs, and the test app's artifacts, are
  an artifact of the run: `gh run download <run> -n logs-<preset>`.
- **To reproduce it:** `node tools/gate.mjs ci --only <preset>`.
- **The build cache:** mozilla's sccache, as the compiler launcher, on a local folder per preset.
  - `actions/cache` keeps the folder between runs, together with ctest's timing data
    (`Testing/Temporary/CTestCostData.txt`), so that ctest starts the long tests first.
  - Runs on master write the cache, and a pull request reads master's: GitHub's caches are scoped by branch.
  - The first run after a change to a widely included header compiles most things again.
  - A job's log shows the cache's hits and misses in the step "Build cache statistics".
  - A new cache starts when `SCCACHE_VERSION` (at the top of the file) changes, or when `tools/emsdk.json`
    does.
  - `tools/gate.mjs` passes `SCCACHE_*` variables through only under GitHub Actions. Locally, coredcc's
    own cache launcher sets them.
- The actions are pinned by commit. Node's, pnpm's and sccache's versions are at the top of the file.

### Claude review
`.github/workflows/claude-review.yml` has Claude review a pull request and comment on it, through
`anthropics/claude-code-action`.
- **When:** once when a pull request is opened, reopened or marked ready. Not drafts, not later pushes, and not
  pull requests from forks, whose runs get no secrets.
- **Another review:** add the label `claude-review` (remove it first if it is already there). This only works once
  the pull request's branch contains the workflow, because a `pull_request` event uses the workflow files of the
  branch merged into master; rebase an older branch first.
- **Asking Claude:** a comment that mentions `@claude`, on a pull request or an issue, gets an answer from
  `.github/workflows/claude.yml` ("@claude review this"). Comment events use master's workflow, so this works on
  any pull request. It can comment but not push.
- **Needs** the Claude GitHub app installed on the repository (https://github.com/apps/claude) and the
  repository secret `CLAUDE_CODE_OAUTH_TOKEN`, from `claude setup-token`. To bill an API key instead, set
  `ANTHROPIC_API_KEY` and change the workflow's `claude_code_oauth_token` input to `anthropic_api_key`.
- **What it looks for** is in the workflow's prompt; it also reads `CLAUDE.md`, from the base branch.
- It doesn't block merging: nothing requires it to pass.

## Formatting
`.clang-format` is litestl's, and all of `source/` and `tests/` is formatted with it (2026-11-25). Nothing checks
it. `tools\devshell.cmd clang-format -i <file>` formats a file.

## Test app
`apps/testapp` is an NW.js app that hosts the wasm-st module, or the native addon. Build `wasm-st-debug` first.
- **Tests:** `pnpm test` there, or the wasm-st ctest `testapp`. They launch NW.js on throwaway profiles and
  drive it over CDP.
  - Both run `run-tests.mjs`: four test files at a time, then `ta3.test.ts` by itself. Its page once missed
    the 20 s CDP connect timeout on CI with three other NW.js instances starting. Don't run the files with
    `node --test` directly.
- **On the native backend:** the native ctest `testapp_napi`, or `node ctest.mjs --addon <coredcc_testapp.node>`.
  `COREDCC_TESTAPP_ADDON` makes the launcher pass the addon instead of a module.
- **By hand:** `pnpm run launch`, then `node apps/testapp/cdp.mjs --port <port> call info`.
- **Types:** `pnpm run typecheck`.
- Design: [plans/2026-11-19-test-app.md](plans/2026-11-19-test-app.md).

## Benchmarks
They aren't tests, and no normal build builds them. Always run them with these tools, which build first: a
program from an earlier build has given wrong numbers before.
- `node tools/bench.mjs aspects|drive|files|geometry|graph|scene|scene_commands|tool_drag|values`
  - `--keep FILE` keeps the program as a baseline.
  - `--against FILE` runs the baseline and the new one in turns, and waits until other programs leave the
    machine alone.
- `node tools/bench-bvh.mjs` measures the BVH's leaf size, and writes [bvh-leafsize.md](bvh-leafsize.md).
- Run them on an idle machine, and never during a gate.

## Build cache and worktrees
Native builds share a cache between checkouts, if a fork of sccache with named-pipe support is on the PATH.
Without it they build without a cache.
- `node tools/cache.mjs setup`, `stats`, `zero` and `stop`. Never run `sccache` by hand.
- `node tools/new-worktree.mjs <branch> [--deps]` makes a worktree next to the main checkout.
- Details: [debugging/build-cache.md](debugging/build-cache.md).
- **Layout:** the cache is `<parent>/.<checkout>-cache/` (`sccache.toml`, `launcher.txt`, and `objects/` at 5 GB). Its
  pipe name hashes the folder, so two clones never share a server.
- **Measured** (2026-11-24, a full Debug build, with the fork's fixes): clang-cl 14.9 s with no hits, and 5.2-5.7 s in
  a fresh worktree with every compile a hit. MSVC 18.0 s, and 8.6-16.2 s in a fresh worktree; most of what is left
  is linking, which isn't cached. A cache saves about 10 s per fresh worktree.
- **Rejected:**
  - No cache, while the fork's hits were unsound (see debugging/build-cache.md).
  - MSVC only, with preprocessor mode off: sound as tested, but it needs fixed worktree folder names and a server
    that is never restarted.
  - A launcher binary with a registry and server restarts: the first design, replaced after its pressure test.
  - Sharing faberforge's server or cache folder: two servers on one folder cause spurious build failures.
  - Junctions to the emsdk: deleting a worktree could follow one into the 1.9 GB install.
  - `git add --renormalize` for line endings: it rewrites nothing (debugging/build-cache.md).

## As part of another project
Add coredcc as a subdirectory. It uses the host's litestl if there is one, and leaves the flags to the host.
See [embedding.md](embedding.md#host-build-flags).
