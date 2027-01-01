# Debugging: Build cache and worktrees

Part of the [debugging guide](../debugging.md), which has the entry format.

Design: `retired plan 2026-11-23-build-cache-worktrees`. Windows only, native builds only.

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
- **CI caches compiles** with mozilla's sccache and doesn't use the fork (see "CI" in [the building
  guide](../building.md)).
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
- **MSVC needs `/Z7`.** With `/Zi`, CMake's default, concurrent compiles can't share the PDB and fail with C1041.
  `cmake/CoredccCache.cmake` sets `Embedded` for Debug and RelWithDebInfo, cache or not.
- **Why the fork.** Upstream sccache keyed clang-cl on `-E` output without line markers, so line numbers went stale.
  With preprocessor mode on, it lost dependencies: after an edit to `status.h`, nothing rebuilt. Restarting its server
  while other worktrees compiled failed them with "All pipe instances are busy (os error 231)". The fork's fixes are
  on branch `windows-named-pipe-support` in `C:\dev\sccache` (2026-11-24). If the fork is replaced, check that a
  second worktree's build is all hits and that `ninja -t deps` names only its own headers.
- **Known limits:** `source_location::column()` and clang-cl's debug columns can be stale. With `/Z7` a source checksum
  can be stale after an edit that changes only line endings, encoding or trailing blank lines. A checkout under a
  non-ASCII path hits less (6 of 30 in a test); its objects are right.
