# Optional audit: which Pointer defs may be empty

The method of the audit in `docs/plans/2026-12-02-optional-props.md` §4.4, and its decisions. Paths are under
`source/coredcc/`; line numbers are from coredcc master `2aadbec`.

- **Status:** preliminary. The table covers defs in `source/` that the plan's author read. Stage O3 replaces it
  with one line per def of `test_optional_inventory`, which then compares against it.
- **Decisions:** Optional (it can be empty in a valid state), required (an input that must be given), or
  non-Optional (a member or output that always has a target).

## Where Pointer defs are made

- **119 `pointerProp(` calls:** 33 in `source/`, 2 in `apps/`, 84 in `tests/`, and the declaration and
  definition (`props/def.h:133`, `props/def.cc:183`).
- **Helpers hide more defs than the count shows:**
  - `blockInputDef` (`scene/membership_commands.cc:836-839`) makes seven inputs and outputs (`:854-905`). O2
    splits it into an input helper and an output helper, so outputs are decided on their own;
  - `graphCommand` (`graph/commands.cc:215-221`) gives every graph edit command its `graph` input;
  - `objectParam` (`drive/node_types.cc:71-74`) is used by three node types;
  - `addPart` (`graph/api.cc:621-628`) adds fixed sub-structs;
  - scripts make graph Pointer params through `pointerParam` (`bind/ts/graph.ts:182-189`,
    `bind/graph_facades.cc:151`).
- **Outside this repo:** UberTopo has 11 `pointerProp(` calls in `C:\dev\UberTopo\source\ubertopo\dcc\` and
  its tests. UberTopo audits its own.

## The inventory

- **`test_optional_inventory`,** a native test, registers everything the Document and the test app register,
  and writes one line per Pointer def: struct members (`ApiRegistry`), command inputs and outputs
  (`CommandRegistry`), node-type params and tool settings, each with its owner, name, Optional, and whether a
  default is set. It also lists every value input without an explicit default (plan §4.3). It compares against
  a golden file in `tests/`, so a new def changes the golden file in the same commit.
- **Targets:** a Pointer with `refine` and `candidates` but no `target` lists its candidates.
- **The test-app host is built only as an N-API addon or WASM** (`testapp/CMakeLists.txt:6-20`), so the test
  compiles `testapp/host.cc`, `items.cc` and `boxes.cc` into itself, as the N-API addon does.
- **It can't see** defs that scripts register, kits that aren't loaded, commands that `tests/` fixtures
  register (about 90 value inputs without a default, for example `tests/command/command_fixture.h:385`,
  `:422-429`, which tests run with `newInputs()`, `tests/command/test_command_review.cc:690-691`), or
  UberTopo's. The throwaway branch's prints find those.

## Deciding

Each def gets a decision from the code that reads it. The evidence is one of:
1. **a reader that branches on null:** `blocksInput`'s `hasBlock` (`command/block_edits.cc:40`), `blockOf`'s
   callers that use an empty handle (`scene/duplicate_commands.cc:204`), a getter that can return a null
   `PointerRef` (`scene/object_struct.cc:144-148`, `:152-158`), or a setter that clears on null
   (`scene/scene.cc:607-609`). → **Optional**;
2. **a reader that fails on null,** in `canRun` or `exec` ("no such block", "no object"). → **required**, and
   that failure moves to `start`;
3. **a getter or output write that always gives a target** (a fixed sub-struct, `graph/api.cc:621-628`). →
   **non-Optional**.

The sites to read: grep `blockOf(ctx, "<name>")`, `inputs()->get("<name>")`, `outputs()->set("<name>"`,
`tryPointer()`, `asPointer()` and `isNull()` near each def's name. An override (`coredcc.Object`'s `parent`,
`data`, `transform`) gets its parent's decision.

Also, for each command:
- **Value inputs without an explicit default:** an explicit default equal to today's implicit one, or required
  with a negative test (plan §4.3).
- **Non-Optional outputs:** the exec writes them after capturing its undo state, since a refused output write
  now calls its `undo` (plan §4.3).
- **Sub-runs of an instance** pass `def.newInputs()` (`command/executor.h:452`). `runGraphEdit` sets `name` only
  on its `runInstance` branch (`graph/ops.cc:700-703`), so `core.graph.edit`'s `name` (`:675`) gets an explicit
  default `""`; otherwise every graph edit inside an exec would be refused.

## Hosts: UberTopo's known cases

UberTopo decides these before it takes O2 and O3 (paths under UberTopo's `source/ubertopo/`):
- `tests/dcc/dcc_rig.h:444-448`: the edit commands' `n` and `fail` (Int, no default). `test_dcc_random.cc:391-397`
  re-runs the head with `newInputs()` and sets `block` and `n` but not `fail`;
- `tests/dcc/dcc_rig.h:462`: `ut.move`'s `by` and `mem` (Int, no default); the re-run sets `by` only;
- `dcc/complex_object.h:120-125`: `complex.newObject`'s `select` (Bool), its `parent` and `data` Pointers, and
  its `object` output.

## Decisions

| Def | Evidence | Decision |
|---|---|---|
| `block` of block delete and duplicate (`command/block_commands.cc:440`, `command/library_commands.cc:223`) | `block` or `blocks` (`command/block_edits.cc:36-48`) | Optional |
| duplicate's `block` output (`command/library_commands.cc:225`) | always set, to the first copy (`:83-85`) | non-Optional |
| `block` of rename, unlink-ref, attachment commands (`command/block_edits.cc:236`, `:241`, `command/attachment_commands.cc:346`) | `blockInput` fails on null (`command/block_edits.cc:27-31`) | required |
| `graph` of graph edits (`graph/commands.cc:219`) and the driver commands (`drive/commands.cc:318`, `:322`) | "no such graph" in `canRun` (`graph/commands.cc:47-49`); InvalidArgument (`drive/commands.cc:45-50`) | required |
| `scene` of scene duplicate (`scene/duplicate_commands.cc:277`) | null means the active scene (`:204`) | Optional |
| scene duplicate's `scene` output (`scene/duplicate_commands.cc:281`), New Graph's `graph` output (`graph/commands.cc:241`) | to check: set on every successful run? | to decide |
| `parent` of set-parent (`scene/transform_commands.cc:575`) | null clears (`:139-141`) | Optional |
| `object` of the stroke command (`tool/stroke_command.cc:289`) | "no object" in exec (`:79-83`) | required |
| `blockInputDef` inputs (`scene/membership_commands.cc:860-903`) | `object` or `objects`; `parent` and `data` may be absent | Optional, per input |
| New Scene's `scene` and Add Object's `object` outputs, also made by `blockInputDef` (`scene/membership_commands.cc:854`, `:905`) | to check, after splitting the helper into an input and an output helper | to decide |
| `scene` (`bind/document.cc:47`, `testapp/host.cc:226`), `activeObject` (`scene/scene.cc:619`), `parent`, `data`, `transform` (`scene/object_struct.cc:140-161`, `:216-238`), `group` (`graph/api.cc:693`), test app `other` and `activeItem` (`testapp/items.cc:143`, `:203`) | getters that can return nothing | Optional |
| `activeAttributes` of `coredcc.ObjectData` (`scene/active_attributes.cc`, added 2026-12-03) | always a target: it answers for the block, with or without the attachment | non-Optional |
| `block` of `core.attribute.setActive` (`scene/active_attributes.cc`, added 2026-12-03) | `blockInput` fails on null | required |
| `evaluated` (`scene/evaluated.cc:208`) | null while the evaluated owner isn't registered (`:194`, `:206`) | Optional |
| `units` (`api/format.cc:354`), `addPart` members (`graph/api.cc:627`) | always a target | non-Optional |
| `object` param (`drive/node_types.cc:73`), script `pointerParam` | a param nobody set | Optional (§4.2) |

