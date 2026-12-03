# Optional audit: which Pointer defs may be empty

The decision for each Pointer def, and its evidence, as `docs/plans/2026-12-02-optional-props.md` §4.4 describes.
Paths are under `source/coredcc/`. Line numbers are from coredcc master `2aadbec`.

- **Status:** preliminary. It covers the defs in `source/` that the plan's author read. Stage O3 replaces it
  with one line per def of `test_optional_inventory`, and that test then compares against it.
- **Decisions:** Optional (it can be empty in a valid state), required (an input that must be given), or
  non-Optional (a member or output that always has a target).

| Def | Evidence | Decision |
|---|---|---|
| `block` of block delete and duplicate (`command/block_commands.cc:440`, `command/library_commands.cc:223`) | `block` or `blocks` (`command/block_edits.cc:36-48`) | Optional |
| duplicate's `block` output (`command/library_commands.cc:225`) | always set, to the first copy (`:83-85`) | non-Optional |
| `block` of rename, unlink-ref, attachment commands (`command/block_edits.cc:236`, `:241`, `command/attachment_commands.cc:346`) | `blockInput` fails on null (`command/block_edits.cc:27-31`) | required |
| `graph` of graph edits (`graph/commands.cc:219`) and the driver commands (`drive/commands.cc:318`, `:322`) | "no such graph" in `canRun` (`graph/commands.cc:47-49`); InvalidArgument (`drive/commands.cc:45-50`) | required |
| `scene` of scene duplicate (`scene/duplicate_commands.cc:277`) | null means the active scene (`:204`) | Optional |
| `parent` of set-parent (`scene/transform_commands.cc:575`) | null clears (`:139-141`) | Optional |
| `object` of the stroke command (`tool/stroke_command.cc:289`) | "no object" in exec (`:79-83`) | required |
| `blockInputDef` inputs (`scene/membership_commands.cc:860-903`) | `object` or `objects`; `parent` and `data` may be absent | Optional, per input |
| `scene` (`bind/document.cc:47`, `testapp/host.cc:226`), `activeObject` (`scene/scene.cc:619`), `parent`, `data`, `transform` (`scene/object_struct.cc:140-161`, `:216-238`), `group` (`graph/api.cc:693`), test app `other` and `activeItem` (`testapp/items.cc:143`, `:203`) | getters that can return nothing | Optional |
| `evaluated` (`scene/evaluated.cc:208`) | null while the evaluated owner isn't registered (`:194`, `:206`) | Optional |
| `units` (`api/format.cc:354`), `addPart` members (`graph/api.cc:627`) | always a target | non-Optional |
| `object` param (`drive/node_types.cc:73`), script `pointerParam` | a param nobody set | Optional (§4.2) |

