# Debugging guide

Running notes on how to diagnose problems in this project. Add an entry whenever a bug
took real effort to find, or when you learn a diagnostic technique worth reusing.

The entries are in [`debugging/`](debugging/), one file per group of areas. This page has no entries of its own.

- [Build, Windows and tools](debugging/build.md): compiling and linking, shells and scripted edits, the gate, Unreal, faberforge, benchmarks and performance. Areas: Build, Windows, Tools, Gate, Unreal, Faberforge, Benchmarks, Performance.
- [Build cache and worktrees](debugging/build-cache.md): how the shared sccache and worktrees work, and what goes wrong with them.
- [CI and tests](debugging/ci-and-tests.md): failures that show up on CI or in ctest, and techniques for measuring and checking. Areas: CI, Test run, Tests, Technique.
- [Test app](debugging/test-app.md): NW.js, N-API and CDP, including litestl's N-API host. Areas: Test app, litestl.
- [Scripts, commands and undo](debugging/scripts-and-undo.md): the TS binding, command inputs and context, undo and redo. Areas: Scripts, Commands, Undo.
- [Scene, drivers and graphs](debugging/scene-and-graphs.md): scene evaluation, drivers and graph evaluation. Areas: Scene, Drivers, Graphs.
- [Files and data](debugging/files-and-data.md): saving and loading, migrators, custom properties, block relations and kits. Areas: Files, Migrators, Custom properties, Library, Kits.

## Entry format

- **Where:** the end of the file above that lists the area.
- **Heading:** `## Area: symptom`, with the error text quoted. A way of measuring or checking is
  "Technique:".
  Find an entry with `grep -rn "^## Area" docs/debugging/` or `grep -rn "^##.*text" docs/debugging/`.
- **Symptom:** what you saw
- **Cause:** what was actually wrong
- **Fix:** what changed (commit hash if useful)
- **How to spot it next time:** the check, log, or tool that reveals it
