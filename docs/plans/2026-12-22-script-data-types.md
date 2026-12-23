# Data block types defined by a script (2026-12-22)

**Superseded** (2026-12-22): the owner chose UberTopo complexes for script geometry, then moved that work to
forgedcc, in its own repo and submodules. coredcc's part was `hostGate`, `geometryVersion` and the failure table,
built in `ccb1696` (`docs/script-hosts.md`, `docs/render-geometry.md`).

Draft 3. This is coredcc's half of the strategy's §8 item "Geometry from script objects" (§14, "Open forgedcc
items", item 2).
- It was revised after one pressure test, and again after forge-planner's review of §3.9 (§10).
- It is a plan only. Nothing is built until the owner has read it.

## 1. Problem
- **forgedcc draws data blocks, not script objects.** It draws any object's data block that gives render geometry.
  It skips objects that carry their own geometry, and those are a script's object types.
  - The reason is in forgedcc's `docs/plans/2026-12-21-render-geometry-source.md`, under "Not in it".
- **A script can define an object type but not a data block type.** So script geometry can't be shared between
  objects, and it can't reach forgedcc's data-block path.
  - A3's plan says so (`2026-12-03-a3-render-geometry.md`, §3.7 and §12, "Not done").
- **forgedcc asks three things** (forgedcc-1, at coredcc `868c6cf`):
  1. Data block types defined by a script, which can give render geometry.
  2. Can a host tell that a script's `fill` or `version` is running, so that it can refuse a render or a command
     started from inside one?
  3. What does a throw in `fill` give the host? Is it a Status for that object, so the rest of the frame draws?
     Is the object asked again on the next frame, or only after its version changes?

## 2. What exists
- **Script object types** (`bind/foreign_object.{h,cc}`, `bind/ts/object.ts`):
  - One C++ shim, `ForeignObject`, serves every script type. It forwards to one script object per type, the
    `ObjectModel`, and passes the object's key.
  - The shim implements `Transformable`, `Invalidation`, and optionally `Spatial` and `RenderGeometry`.
  - Blocks are made with no undo and flagged `Root`, and their storage is `Unspecified`, so the host saves them.
  - `release(key)` is called once, when a block is destroyed for good.
- **A native object can point at any data block.** `coredcc.Object` has a settable `data` pointer.
  - The target's struct must derive from `coredcc.ObjectData`. Both the path write
    (`api/resolve_write.cc:80`) and `core.object.new` (`scene/membership_commands.cc:687`) check it with `isA`.
  - `geometryOwner` names the data block when it has `RenderGeometry` (`scene/render_geometry.cc:415`).
  - The scene evaluator takes the data block's `Spatial` and `Invalidation` for the object's box. The box it
    keeps is keyed by the data block, so objects that share the block share one box (`scene/evaluator.cc`,
    204–245 and 696–715).
- **Script objects have no data.** `ForeignObject::read` sets `info.data` to null, and a `SceneObject`'s `data`
  has no setter.
- **Native code can tell when a script slot is running** (`bind/foreign_command.h`):
  - `inForeignCall(rt)` says whether any call into a script is in progress.
  - `inForeignSlot(rt, iface, slots)` says whether the *innermost* call is one of `iface`'s methods.
  - `ForeignBindings` keeps the whole stack of calls, and every call into a script goes through
    `ForeignBindings::call` (`foreign_command.cc:120`), for both N-API and WASM.
  - `inSlot` in `bind/ts/core.ts` is only the script layer's own count.
- **coredcc's facades refuse calls from inside a model's slots,** one facade at a time, through `kernelGate` or
  `slotGate` (`bind/facades.cc:71–147`). So a script can't reach coredcc from inside `fill`. It can still reach
  a host's own facades, such as a forgedcc render.
- **Failures in `GeometryBuffers::update`** (`scene/geometry_buffers.cc`, around 290–350):
  - A failure in `version` records a failed version of 0, so `version` is asked again next time.
  - A failure in `fill` or `changes` records the version it was given. While the version stays that value,
    `update` returns the stored error without calling the script.
  - Either way the buffers are emptied: `valid()` is false, and `error()` says why.
- **forgedcc's reads** (`forgedcc/source/forgedcc/render/extract/`):
  - It asks `version()` itself, outside `GeometryBuffers` (`read_mesh.cc:43`).
  - It makes a new `GeometryBuffers` for each read (`read_mesh.cc:72`).
  - It returns from the whole extract on any error from `evaluateScene` (`extract.cc:251`) or from a read
    (`extract.cc:326`).
  - It links `coredcc_bind`, so it can call `bind/`'s C++ API.
- **`core.object.duplicate` shares data by default** (`linkData` defaults to true,
  `scene/duplicate_commands.cc:261`). Only `linkData=false` copies the data block, through its saved form.

## 3. Design

### 3.1 The interface: `DataModel`
- **A new interface,** `coredcc::DataModel`, in `bind/foreign_data.h`. Every slot is optional:
  - `localBounds(key)`, the box around the data in its own space;
  - `release(key)`;
  - `geometryVersion(key)`, `geometryFill(key, sink)` and `geometryChanges(key, since, sink)`.
- **The geometry slots follow `ObjectModel`'s rules:** the first two come together, and `geometryChanges` only
  with them. Otherwise registration fails with InvalidArgument.
- **`ObjectModel` is not reused,** since it requires `read` and `writeChannels`, which data doesn't have.
- **No other interface can be implemented.** The architecture's general `rt.implement(block, iface, object)` is
  still not in this plan (§7).

### 3.2 Registering a type: `registerForeignDataType`
`script::registerForeignDataType(ctx, name, model, slots)` checks what `registerForeignObjectType` checks, and
refuses in the same ways:
- the name must be dotted, and the `core.` namespace is reserved;
- the name may not be a block type or a struct already;
- `slots` must name only `DataModel` slots;
- it takes one count of the model handle, whatever the outcome.

What it registers:
- **A block type.** Its data is a small C++ record, `ForeignData`, holding the type and the key. It has no
  Library pointer, since it has no parent to describe.
  - Its storage is `Transient`: a save leaves it out, and the host makes it again after a load (§3.9).
  - `askOnEpoch` is true, as for objects.
- **A struct of the type's name, whose parent is `coredcc.ObjectData`.** A native object can then take it as
  `data`, by path and by `core.object.new`.
  - The struct inherits `activeAttributes`, custom properties and attachments, as every `ObjectData` does.
  - The active attributes can be written only on a type with geometry slots. On any other type a write
    fails, as it does for a camera's data.
  - They are saved with the block's record (§3.9), so the host doesn't need `setActiveAttribute` for them.
- **A `BlockProvider` of its own C++ type, `ForeignDataProvider`,** distinct from `ForeignObjectProvider`.
  - `foreignType` and `foreignObjectKey` tell the kinds apart by that type. With one shared type,
    `foreignObjectKey` would accept a data block, and a parent write would cast it to `ForeignObject`.
- **`Invalidation` always,** so the evaluator keeps the box until a notice.
  - The host calls `notifyChanged(ctx, block)` on the data block when its bounds change. It is called from
    outside the slots, or from a command's `exec`, `undo` or `redo`.
- **`Spatial` when `localBounds` is given,** with no elements, as `ForeignObject`'s is.
- **`RenderGeometry` when the geometry slots are given.** `changes` answers `all()` when the script has none.

### 3.3 Making a block: `newForeignData`
- **`script::newForeignData(ctx, type, key, name)`** returns a pointer to a new block. The block is made with no
  undo and flagged `Root`, as `newForeignObject`'s is.
  - Root means `collect` never takes it, even when no object uses it. It goes only through a delete
    (`core.block.delete`, whose record then has to leave the history) or the Library's end.
  - It is AlreadyExists while a block of the type has the key, in any Library of the Runtime. The key is free
    again after `release`.
- **`script::foreignDataKey(ctx, block)`** gives a block's key, and NotFound for any other block, a script
  object's included.
- **To share the data,** native objects point at the block, with `core.object.new(data=…)` or a write to `data`.
  `core.object.duplicate` shares it by default.
  - `geometryOwner` names the data block for each such object.
  - A host that keys its buffers by owner block then fills once per version for all of them. coredcc doesn't
    do that keying for the host. The test app keys its buffers by object today, and stage 1 changes it to key
    them by owner.
- **Removing one:**
  - **Through coredcc:** `core.block.delete` of a block that objects use needs `cascade`, which deletes those
    objects too, as for a native data block. Undo puts them back.
  - **Through the host's own undo:** `blockHostDestroyed` and `blockHostRestored`, which work for any block.
    The block stays Detached, and its key stays taken. A host that makes the data again under the same key
    calls `blockHostRestored` instead.

### 3.4 Shared code
- **One internal header, `bind/foreign_keyed.{h,cc}`,** holds what objects and data share:
  - the check for dotted names;
  - the map of keys per type;
  - a provider's `destroy`, which calls `release` and reports only the first failure at exit;
  - the parts of registration that come before anything is registered.
- **The two providers stay distinct C++ types** (§3.2). The shared code is functions and a member they both
  hold, not a common provider.
- `foreign_object.cc` keeps what is only an object's: channels, parent, flags and locks.

### 3.5 Gates, the stack guard, and the bindings
- **`detail::kernelGate` adds `DataModel`.** Inside any of its slots, every coredcc facade that goes through the
  gates is Busy, reads too, as inside `ObjectModel`'s. The message names the interface and the slot
  (`currentFrame()`).
- **`DataModel::release` is a cleanup slot** in `isCleanupSlot` (`bind/stack_guard.cc`), which compares
  descriptors, so `stack_guard.cc` includes `foreign_data.h`.
  - Below the stack floor a cleanup slot is skipped. coredcc then frees the key, but the script still holds
    the entry, as for objects today.
  - `newForeignData` with that key works, and the script finds the stale entry. Its `defineDataType` adapter
    therefore drops the entry of a key given to `newForeignData` before it is made again (§3.6).
- **The bindings:** `Bind<DataModel>()` in `bind/manager.cc`, and `BIND_FACADE` for the three facades. The
  `coredcc-gen` types are generated again.

### 3.6 TS: `defineDataType`
A new file, `bind/ts/data.ts`, exported by `index.ts`:
```ts
defineDataType(ctx, {
  id: 'host.mesh',
  localBounds: (key) => meshes.get(key).bounds,      // optional
  release: (key) => meshes.delete(key),              // optional
  renderGeometry: { version, fill, changes },        // optional, the same as an object type's
})
const mesh = newForeignData(ctx, 'host.mesh', key, 'Mesh')     // a Ref
invoke(ctx, `core.object.new(name="a", data=${mesh.text})`)
```
- **The adapters for bounds and geometry move from `ObjectAdapter`** into one shared class, so the two kinds
  can't drift apart. The rules for `renderGeometry` are those of `docs/render-geometry.md`, "From a script".
- **`foreignDataKey(ctx, ref)`** gives a block's key.
- **A skipped `release`** (§3.5) is the script's to handle: `newForeignData` calls the spec's `release` for the
  key first, when one was skipped for it. That needs the C++ facade to say so, with a flag in its result.

### 3.7 Telling a host that a script slot is running (forgedcc's question 2)
- **Yes, a host can tell today,** with `script::inForeignCall(rt)` and `script::inForeignSlot(...)`. But
  `inForeignSlot` looks only at the innermost call. Consider this chain:
  1. `fill` calls a host facade that has no gate.
  2. That facade runs a tool's event slot or a script command.
  3. That slot or command starts a render.
  - The innermost frame is then a tool's or a command's, and a render would pass, with the outer fill half
    written.
- **The plan adds `script::hostGate(ctx, what, kind)`** to `bind/foreign_command.h`, with a public enum
  `script::HostGate` of `Read` and `Write`. It looks at the *whole* stack of calls:
  - **Busy while any frame on the stack is a slot of `ObjectModel`, `DataModel`, `TransformModel` or
    `GraphKernel`,** for both kinds. These are the slots that run in the middle of an evaluation or a read.
  - **Otherwise `Read` passes.** A script command's `exec` may render, for example.
  - **Otherwise `Write` follows `invoke`'s rule** (`bind/facades.cc:545`): it passes outside every slot, in a
    tool's event slots, and in a command's `exec`, where it runs as a sub-command.
  - The messages are coredcc's own: what was refused, and the slot found.
- **So forgedcc puts one call at each entry point** of a render and of a command, and needs no list of slots.
- **No flag on `GeometryBuffers`.** Draft 1 had a reentry flag as a backstop. It never fires for forgedcc,
  which makes new buffers for each read, so the gate is the only guarantee. A reentered render can reallocate
  the scene's results under the outer extract.

### 3.8 Failures in a read (forgedcc's question 3)
For objects these are the rules today. This plan keeps them, makes them hold for data blocks, and writes them in
`docs/render-geometry.md`:

| What fails | What `update` returns | When the script is asked again |
|---|---|---|
| `fill` throws | The script's message. A `ScriptError`'s code is kept; any other throw is Internal | When `version` gives another value or fails, after `retarget`, or when the buffers are given another block |
| A write that coredcc refuses, even if the script catches it | That write's error | The same |
| `changes` throws | Internal, with the script's message | The same |
| A refusal for lack of stack | OutOfRange | The same |
| `version` throws, or gives a value that isn't a whole number from 1 to 2^53 | The error | On the next update: `version` is the probe that runs every time |

- **Within `update`, each block has its own Status,** and no sticky error is left. After a failure the buffers
  are empty: `valid()` is false, `error()` holds the Status, and `changed()` reports the drop once.
- **A host that reads `version()` itself** gets a sticky error from a throw, and a meaningless number. So the
  plan adds `Result<double> geometryVersion(Runtime &rt, const RenderGeometry &g)` to
  `scene/render_geometry.h`.
  - It takes the sticky error and checks the value, as `update` does.
  - Its result is that block's Status alone.
- **A failure in `localBounds`** is not geometry, but forgedcc meets it first:
  - The scene evaluator gives the object an empty box and asks again next time.
  - `evaluateScene` returns the error (`evaluator.cc:909`).
  - The plan writes this down, and doesn't change it.
- **What the host does, so that the rest of the frame draws:**
  - It skips a block whose read failed, and warns once for each block and version, not once per frame.
  - It probes with `geometryVersion(rt, g)`, not `g.version()`.
  - It doesn't abort a frame on a script's error from `evaluateScene`. The objects with empty boxes are the
    ones it names.
  - This is a change in forgedcc (§9).

### 3.9 Saving
Revised in draft 3. forgedcc saves through coredcc today (`saveLibrary` in its `tests/node/smoke.test.ts:327` and
its native tests), so `Unspecified` storage would break a save as soon as a script makes one block.
- **Storage is `Transient`.** A save leaves the script's blocks out, and the rest of the document saves.
  - `SaveReport.transient` lists them, and `throughTransient` lists what only they lead to.
  - The native objects that point at one are saved. Their `data` loads as a MissingBlock record with the
    block's id (`docs/embedding.md`, "Transient blocks").
  - The active attributes and custom properties of a script data block are kept in the file, in a record
    without data, until the block is made again.
- **The host saves the data and makes the blocks again after a load.**
  - `newForeignData(ctx, type, key, name, id)` takes an optional block id.
  - With an id it fills the MissingBlock record of that id (`Library::createWithId`). The objects that point
    at it then draw it again.
  - The host keeps each block's id with its own data: `foreignDataId(ctx, block)` gives it.
  - The fill is made with no undo, as a new block is. A load needs a library without records anyway.
- **Until a block is made again,** its objects have a MissingBlock as `data`, which has no `RenderGeometry`.
  forgedcc then draws nothing for them, as for any other data it can't read.
- **Duplicates:** `core.object.duplicate` shares the data by default, and works. With `linkData=false` it
  copies the data through its saved form, so it fails with Unsupported, since a Transient type has no
  payload.
- **A later step, if wanted:** two optional slots, `save(key) → Uint8Array` and `load(bytes) → key`, with
  storage `Payload`, would let coredcc save the data itself, and would make `linkData=false` work. That
  needs a plan of its own, covering:
  - a file loaded before its type is registered;
  - versions;
  - what `load` may do, since it runs inside a load.
- **Script object types stay `Unspecified`.** This plan doesn't change them.

## 4. Edge cases
- **An object type and a data type with one name:** refused, since the registry of block types holds both.
- **The same key in an object type and a data type:** allowed. Keys are counted per type.
- **A script data block deleted while objects point at it:** the same as for a native data block (§3.3).
- **`release` during `collect`, `clearHistory` or the Library's end:** the same as for objects. Inside it, every
  coredcc call is Busy.
- **A data block in two Libraries:** can't happen. A block belongs to one Library, and a key to one block in the
  Runtime.
- **A render started from inside `fill`:**
  - refused by `hostGate`, however many frames lie between;
  - not caught if the host doesn't call the gate (§3.7).
- **An object whose data changes from a script block to a native block:** `GeometryBuffers` fills everything
  again for the other block. That already happens for native blocks.
- **A Detached data block's key** stays taken until the block is restored or destroyed (§3.3).
- **The active UV set** on a script data block is kept by coredcc, and it is the host's to save, as for script
  objects (`render-geometry.md`, "Active attributes").
- **Custom properties and attachments** on a script data block are inherited from `ObjectData`. Their undo works
  in memory, and they are saved in the block's record (§3.9).

## 5. Stages
- Each stage is one commit, and runs the pre-commit gate once.
- While working, run single tests (`ctest -R`), to stay within 10 minutes of local tests an hour.

1. **Native.**
   - Write `foreign_keyed.{h,cc}`, and move into it what `foreign_object.cc` shares (§3.4).
   - Write `foreign_data.{h,cc}`, `hostGate`, and `geometryVersion(rt, g)`.
   - Make `newForeignData` take an optional id, and write `foreignDataId`.
   - Add `DataModel` to `kernelGate`, `isCleanupSlot` and `bind/manager.cc`. Add the facades.
   - Change the test app to key its buffers by owner block.
   - Add a gated facade to the test app's host, `geometryUpdateGated`, bound in both the WASM and N-API
     builds. It stands for a host's render.
   - Tests: a new `tests/bind/test_bind_data.cc`, written as `test_bind_object.cc` and `test_bind_geometry.cc`
     are:
     - registration and its refusals;
     - keys, and `foreignObjectKey` of a data block being NotFound;
     - two native objects sharing one block, filled once per version;
     - `geometryOwner`;
     - every row of §3.8's table, for a data block;
     - `geometryVersion(rt, g)` after a throw, leaving no sticky error;
     - a `localBounds` throw;
     - `hostGate` inside each kind of slot, with a tool's slot or a command between;
     - `release` on a delete whose record leaves the history;
     - a save and a load, with the block made again under its id. Its objects draw it, and its active
       attributes are back.
2. **TS.**
   - Write `data.ts`, and move the bounds and geometry adapters into one shared class (§3.6).
   - Tests: `tests/wasm/data.test.ts`, under WASM and N-API:
     - two objects share one mesh;
     - a throw in `fill` fails only that block's update, and isn't asked again at the same version;
     - `geometryUpdateGated` called from inside `fill` is Busy;
     - a skipped `release` is made up for before its key is used again.
3. **Docs.**
   - `docs/render-geometry.md`: "From a script" covers data types and the table of §3.8, and its two "only object
     types" lines go.
   - Also `docs/script-hosts.md`, `docs/modules.md`, and the strategy's §8 and §14.

## 6. Claims this plan depends on
After one pressure test: 1 to 8 hold, by reading the code; 9 was broken, and §3.9 was changed.
1. A block whose struct derives from `coredcc.ObjectData` can be set as a `coredcc.Object`'s `data`, by path and
   by `core.object.new`.
2. `geometryOwner` and the scene evaluator use the data block's capabilities whatever its type, a shim's
   included.
3. `GeometryBuffers::update` doesn't call `fill` again while the version stays the same after a failed fill. It
   does call `version` again after a failed `version`.
4. Every call into a script goes through `ForeignBindings::call`, N-API and WASM alike, and its stack holds every
   frame. So a gate can see `fill` under any number of frames.
5. The registry of block types refuses a second type with one name, whichever function registers it.
6. One shim can serve every script data type, as long as its provider's C++ type differs from objects'.
7. A Root block made with no undo, and pointed at by an object made with undo, survives undo and redo of that
   object's creation, and `collect`.
8. forgedcc can call `bind/`'s C++ API: it links `coredcc_bind`.
9. ~~`core.object.duplicate` copies an object's data block.~~ It shares it by default. It copies it only with
   `linkData=false`.
10. (Draft 3, not yet tested.) A `Transient` block that is `Root` is left out of a save. A native object's `data`
    pointing at it loads as a MissingBlock record of the same id, and `createWithId` can fill that record with
    a block of a script's type. Stage 1's save-and-load test checks this first.

## 7. Not in this plan
- **Script object types with a data block.** That would need `Transformable` to gain a `setDataId` slot, and
  `data` to become settable on a `SceneObject`. Native objects sharing script data cover forgedcc's need.
- **Saving through coredcc** (§3.9).
- **Script blocks implementing any interface** (`rt.implement`).
- **A heap view for WASM fills** (A3 §3.7). They still copy one value at a time.

## 8. Questions for the owner
1. **Saving** (§3.9): the plan makes script data `Transient`.
   - The rest of a document saves, and the host saves the data and makes the blocks again after a load.
   - Is that enough, or should coredcc save the data itself through `save`/`load` slots, as a plan of its own?
2. **Script objects with data** (§7) are left out. Is that right?

## 9. For forgedcc
- **Drawing script data:** a script's data block has `RenderGeometry` like any other, so forgedcc's data-block
  path reads it with no change. Three changes are needed so that one script's failure doesn't stop the frame:
  - probe with `coredcc::geometryVersion(rt, g)` in place of `g.version()` (`read_mesh.cc:43`);
  - skip a block whose read fails, with a warning for each block and version, in place of `CDCC_TRY` on the
    read (`extract.cc:326`);
  - draw on after a script's error from `evaluateScene` (`extract.cc:251`).
- **Guarding a render or a command:** call `script::hostGate(ctx, "forge.render", script::HostGate::Read)`
  first, or `Write` for a command. It returns Busy inside the slots of §3.7, however deep.
- **Saving:** a document with script data saves. The data itself is the script's to save and to make again
  after a load, under the same block ids (§3.9).
- **The pin:** the commit that lands stage 3 is named here, and sent to forgedcc-1 once it is pushed.

## 10. Pressure test record
One pressure test, by a fresh subagent that had the plan and the code, and read only.

### Survived
- Claims 1 to 8 (§6), each by reading the code.
- `hostGate`'s rules mirror `slotGate`'s.
- Script throws keep their codes as §3.8 says.
- `core.block.delete` and its undo keep a block with `Unspecified` storage in memory.

### Broke, and what changed
- **forgedcc's frame doesn't survive one script's failure.**
  - It asks `version()` itself, so a throw leaves a sticky error.
  - It aborts the extract on any read error, and on any error from `evaluateScene`.
  - Change: `geometryVersion(rt, g)` is added (§3.8), and §9 names forgedcc's three changes. Draft 1 said
    forgedcc needed none.
- **The reentry flag on `GeometryBuffers` never fires for forgedcc,** which makes new buffers for each read.
  Change: it is dropped, and the gate is the guarantee (§3.7).
- **The gate looked only at the innermost frame,** so a tool's slot or a command between `fill` and a render
  let the render pass. Change: `hostGate` looks at the whole stack.
- **"One `GeometryBuffers` serves them all" is the host's choice, not coredcc's.** Neither host keys its buffers
  by owner. Change: §3.3 says so, and stage 1 changes the test app.
- **Duplicates share data by default** (claim 9). Change: §3.9 is corrected.
  - It also says that no document holding a script data block can be saved, its native objects included. That
    makes owner question 1 more pressing.
- **The table's "only after another version" was not exact.** A `version` that fails once resets the record, so
  the same version later fills again. Change: the table says "gives another value or fails".

### Added from what it found undefined
- **The providers' C++ types must differ** (§3.2, §3.4).
- **What to do about the stack:**
  - a skipped `release` below the stack floor (§3.5, §3.6);
  - `isCleanupSlot` compares descriptors (§3.5).
- **What stage 1 must add:** the bindings, the facades and the generated types (§3.5), and a test facade bound in
  both builds (§5).
- **Rules that were unstated:**
  - bounds notices on a data block (§3.2);
  - a `localBounds` failure (§3.8);
  - a Detached block's key (§3.3);
  - cascade deletes (§3.3);
  - active attributes on a type without geometry (§3.2);
  - custom properties (§4).
- **`hostGate(Write)` follows `invoke`'s rule,** so a script command's `exec` may run a host's command.

### After the pressure test: §3.9 (forge-planner, 2026-12-22)
- **Broke:** "forgedcc has no save path yet". forgedcc saves through coredcc in its smoke test and native tests.
  `Unspecified` storage would have failed those saves as soon as a script made one block.
- **Change:** the storage is `Transient`, and the host makes the blocks again by id after a load. This is the
  route `docs/embedding.md` gives for a host's own blocks. Owner question 1 now asks whether that is enough.
