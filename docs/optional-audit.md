# Optional audit: which Pointer defs may be empty

The method of the audit in `docs/plans/2026-12-02-optional-props.md` §4.4, and its decisions. Paths are under
`source/coredcc/`; line numbers are from coredcc master `2aadbec`.

- **Status:** O2 decided the value inputs and outputs (below). The Pointer table covers defs in `source/` that
  the plan's author read; O3 decides the rest of the Pointers from the inventory. The list of defs is the
  golden file `tests/bind/optional_inventory.txt`, which `test_optional_inventory` compares against (plan
  §4.4); this document keeps the decisions and their reasons.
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
- **Since A2:** Pointer item and field defs inside list and struct defs. None exists before A2's P1.
- **Outside this repo:** UberTopo has 11 `pointerProp(` calls in `C:\dev\UberTopo\source\ubertopo\dcc\` and
  its tests, and forgedcc has its renderkit and host. Each host audits its own.

## The inventory

- **`test_optional_inventory`** (`tests/bind/test_optional_inventory.cc`, native only), with its golden file
  `tests/bind/optional_inventory.txt`. `COREDCC_UPDATE_INVENTORY=1` writes the file; the test's head says what
  a line is. A node type's own structs are one line for all types (`coredcc.GraphNode:*.group`), and the
  copies that `commandDefaults` and `toolSettings` make of inputs and settings aren't listed.
- **It registers** everything the Document and the test app register,
  and writes one line per Pointer def: struct members (`ApiRegistry`), command inputs and outputs
  (`CommandRegistry`), node-type params and tool settings, each with its owner, name, Optional, and whether a
  default is set. It also lists every value input and output without an explicit default (plan §4.3), and
  walks item and field defs (plan §4.5). It compares against a golden file in `tests/`, so a new def changes
  the golden file in the same commit.
- **Targets:** a Pointer with `refine` and `candidates` but no `target` lists its candidates.
- **The test-app host is built only as an N-API addon or WASM** (`testapp/CMakeLists.txt:6-20`), so the test
  compiles `testapp/host.cc`, `items.cc` and `boxes.cc` into itself, as the N-API addon does, and makes a
  host with `testapp::create` (`testapp/host.h`).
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
- **Outputs without an explicit default:** Optional if some successful run leaves them unset, an explicit
  default if the implicit one is meant, and otherwise left as they are, since an unset one now fails the run
  (plan §4.3, OQ-O15).
- **Known outputs to decide:** `core.stroke.apply`'s `samples` (Int, no default, `tool/stroke_command.cc:300`),
  which nothing writes: Optional or removed, or every stroke fails from O3. Decided in O2: Optional.
- **Node types' Pointer params** become Optional when the node type registers (plan §4.2), the test fixtures'
  included (`tests/graph/def_fixture.h:41-42`, `foreach_fixture.h:157-168`, `random_world.h:241`,
  `test_graph_api.cc:31`, `:353`, `tests/bench/bench_graph.cc:141`).
- **Struct-value inputs:** each field without an explicit default is required, so a caller that leaves it out
  is refused (plan §4.5). Give a default to a field that callers may leave out.
- **Sub-runs of an instance** pass `def.newInputs()` (`command/executor.h:452` at `2aadbec`). `runGraphEdit` sets `name` only
  on its `runInstance` branch (`graph/ops.cc:700-703`), so `core.graph.edit`'s `name` (`:675`) gets an explicit
  default `""` (done in O2); otherwise every graph edit inside an exec would be refused.

## Value inputs and outputs (decided in O2)

Found by the inventory, and by the throwaway prints of plan §4.4 run over the native tests, the Node suites of
`tests/wasm` and the test app on the N-API addon (the same TS the WASM build runs). After the decisions below
no print came from a run whose exec succeeded. The checks that refuse a missing input or an unset output are
O3's; O2 changes no run.

- **An explicit default equal to the implicit one,** where a run that succeeds leaves the input out, and its
  meaning is "the obvious value":
  - the delta commands (`core.object.applyDelta`, `dragDelta`, `core.element.applyDelta`, `dragDelta`):
    `kind` TRANSLATE, `pivot` and `vector` (0, 0, 0), `angle` 0; the element ones' `domain` POINT and
    `symmetry` false;
  - `core.object.new`'s `location` (0, 0, 0) and `select` false; `core.scene.select`'s `mode` SET;
    `core.object.setWorld`'s `mode` CLOSEST;
  - text that is empty for "none": `core.block.delete` and `duplicate`'s `blocks` (then `block` is used),
    `core.block.unlinkRef`'s `attachment` (the block's own refs), `core.object.setLocks`' `channels`,
    `core.scene.duplicate`'s `name` (keep the name), `core.graph.node.add`'s `label`, and `core.graph.edit`'s
    `name` (registered on the first edit, so the inventory can't see it; `runGraphEdit` sets it only on its
    `runInstance` branch);
  - `core.graph.node.add`'s `position` (0, 0);
  - the test app's `testapp.echo` inputs: the empty list and no bytes.
- **Required** (no run leaves them out; each gets its negative test in O3):
  - `core.block.attach` and `detach`'s `type`, `core.block.rename`'s `name`, `core.block.unlinkRef`'s `index`;
  - the graph edits' ids and names: `core.graph.node.add`'s `type`, `node.remove`'s `node`, `link.add`'s
    `from`, `fromSocket`, `to`, `toSocket`, `link.remove`'s `link`, `interface.add`'s `side` and `name`,
    `interface.remove`'s and `move`'s `socket`, `move`'s `index`, `setType`'s `socket` and `type`;
  - `core.list.insert`, `remove` and `move`'s `path`;
  - `core.object.setFlags`' `flags`, `core.object.setWorld`'s `objects` and `matrices`;
  - the stroke's `brush`, `space`, `method`, `radiusIsWorld` and `symmetry`: the stroke tool passes every
    setting on each stroke (plan §4.3), and O6 makes them `fromContext`;
  - the fields of `testapp.echo`'s stops, `position` and `mode`. The stop's `tint` is Optional, for the script
    test of an absent field.
- **Outputs:** each value output without an explicit default is written by every exec that succeeds, and stays
  as it is, except:
  - `core.scene.select`'s `skipped`, which a select that skips nothing leaves unset: an explicit default 0;
  - `core.stroke.apply`'s `samples`, which nothing writes or reads: Optional.
  - The Pointer outputs (`core.object.new`'s `object`, `core.scene.new`'s and `duplicate`'s `scene`,
    `core.graph.new`'s `graph`, `core.block.duplicate`'s `block`) are O3's, with the Pointers.
- **Test fixtures** (`tests/`): those that runs leave out got an explicit default equal to the implicit one
  (`test.add`'s `mem` and `mode`, `test.parent`'s `fail`, `test.grow`'s `times`, `x.dyn`'s `amount`, `text`
  and `many`, `compound.take`'s `faces` and `stop`, the layout test's `test.take` values, `review.counted`'s
  and `review.barrier`'s Ints, `test.needs`' `least` and `sticky`, `addon.late`'s `amount`). The others are
  always given, so the rule changes nothing for them.

## Hosts: known cases

Each host decides its own before it takes O2 and O3, and readies one commit for O3 with A2's P1a and P2, which are
pushed together (plan §4.4).

### UberTopo

Paths are under UberTopo's `source/ubertopo/`:
- `dcc/complex_drag.h:136`: `ubertopo.complex.drag`'s `block` input (product code);
- `tests/dcc/test_dcc_serialize.cc:142` and `test_dcc_spatial.cc:762` read a Pointer output with `asPointer()`,
  which aborts if the output is left unset; from O3 such a run fails instead (OQ-O15);
- `tests/dcc/dcc_rig.h:444-448`: the edit commands' `n` and `fail` (Int, no default). `test_dcc_random.cc:391-397`
  re-runs the head with `newInputs()` and sets `block` and `n` but not `fail`;
- `tests/dcc/dcc_rig.h:462`: `ut.move`'s `by` and `mem` (Int, no default); the re-run sets `by` only;
- `dcc/complex_object.h:120-125`: `complex.newObject`'s `select` (Bool), its `parent` and `data` Pointers, and
  its `object` output.

### forgedcc

forgedcc relies on "empty means none" (paths under `C:\dev\forgedcc`; master at review 4, 2026-12-04):
- `kits/renderkit/src/camera.cc:432-440`: `render.scene.setCamera`'s `camera` input ("Leave the camera empty");
- `kits/renderkit/src/slot.cc:237-238`: Assign Material's `material` input ("Leave the material empty to remove"),
  and its `target` input (`slot.cc:237`);
- `camera.cc:428` and `slot.cc:227`: the `camera` and slot `material` members, whose getters return
  `PointerRef()` when empty: Optional, or they read Internal errors from O3;
- look_at's `object` input, and the `object` and `material` outputs;
- `source/forgedcc/host/host.cc:110`: the host's `scene` member.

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
| `blockInputProp` inputs (`scene/membership_commands.cc`; O2 split `blockInputDef` in two) | `object` or `objects`; `parent` and `data` may be absent | Optional, per input |
| New Scene's `scene` and Add Object's `object` outputs, made by `blockOutputProp` (`scene/membership_commands.cc`) | to check | to decide |
| `scene` (`bind/document.cc:47`, `testapp/host.cc:226`), `activeObject` (`scene/scene.cc:619`), `parent`, `data`, `transform` (`scene/object_struct.cc:140-161`, `:216-238`), `group` (`graph/api.cc:693`), test app `other` and `activeItem` (`testapp/items.cc:143`, `:203`) | getters that can return nothing | Optional. O2 marked those with a cell (`activeObject`, `coredcc.Object`'s `parent` and `data`, `group`, `other`, `activeItem`), and `coredcc.SceneObject`'s `parent` and `data`, which `coredcc.Object` overrides and so must agree with |
| `activeAttributes` of `coredcc.ObjectData` (`scene/active_attributes.cc`, added 2026-12-03) | always a target: it answers for the block, with or without the attachment | non-Optional |
| `block` of `core.attribute.setActive` (`scene/active_attributes.cc`, added 2026-12-03) | `blockInput` fails on null | required |
| `evaluated` (`scene/evaluated.cc:208`) | null while the evaluated owner isn't registered (`:194`, `:206`) | Optional |
| `units` (`api/format.cc:354`), `addPart` members (`graph/api.cc:627`) | always a target | non-Optional |
| `object` param (`drive/node_types.cc:73`), script `pointerParam` | a param nobody set | Optional: from O2 every node type's Pointer params are, when it registers (§4.2) |

