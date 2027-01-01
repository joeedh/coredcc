# Debugging: Scripts, commands and undo

Part of the [debugging guide](../debugging.md), which has the entry format. Areas here: Scripts, Commands, Undo.

## Scripts: A context silently reads another document after GC
- **Symptom:** in the TS spike, `cdcc.get(ctx, 'count')` returned another host's value,
  and `cdcc.set` wrote into the other document. No error.
- **Cause:** `spike.context(host)` returns a non-owning view. When nothing held the Host
  wrapper, its finalizer freed the Host, and the next `spike.create()` reused the block.
  The view still held the old pointer.
- **Fix:** `Session(host, ctx)` in the TS layer: the ctx keeps the host alive, and
  disposing of the session zeroes the ctx (`2790143`). Hosts hand scripts Sessions.
- **How to spot it next time:** run under `--expose-gc` (or `setFlagsFromString` plus
  `runInNewContext('gc')`), drop the owner, `gc()`, allocate another, then use the view.
  Any bound function returning a pointer into an argument can do this.

## Scripts: A script command reports success but does nothing
- **Symptom:** an `async exec` was recorded in the history as a success, `count` never
  changed, and an unhandled rejection ("bound object was disposed") named no command.
- **Cause:** the TS `Adapter` called the user's method and returned `undefined`, so
  litestl's "returned a Promise" check never saw the Promise. The body ran after the
  slot closed, against a dead ctx.
- **Fix:** each adapter slot rejects a returned thenable (`2790143`).
- **How to spot it next time:** an unhandled rejection mentioning a disposed ctx means
  some script code outlived its slot: an `await`, a timer, or a ctx kept in a field.

## Scripts: Generated TS fails to compile on interface names
- **Symptom:** `tsc` errors on the generated bindings, at identifiers like
  `coredcc.Command`.
- **Cause:** litestl derives TS identifiers from binding names, and a `.` in a name isn't
  turned into a namespace. Only `::` is.
- **Fix:** bind names as `coredcc::X`, never `coredcc.X` (`1d0f667`).
- **How to spot it next time:** grep the generated directory for the name; any binding
  name with a `.` is suspect.

## Scripts: `TypeMismatch: the pointer's target is of another struct type` from a Ref
- **Symptom:** `set(ctx, '<graph>.nodes[#n].params.object', ref)` fails in TS with a Ref from
  `core.object.new`, while native tests pass.
- **Cause:** TS Refs carry the block's own struct (`coredcc.Object`); native tests' pointers often have no
  struct. `coerce` compares struct ids exactly, so a param whose target is the base `coredcc.SceneObject`
  refused them.
- **Fix:** `GraphDef::setParamRef` makes a pointer to a struct that inherits from the target one to the
  target (`ApiRegistry::isA`) before it coerces.
- **How to spot it next time:** a native test that sets a pointer param with a typed `StableRef`
  (`testDerivedPointer` in `test_drive_review`).

## Scripts: A TS test sees an object where it shouldn't be
- **Symptom:** an object made with `core.object.new(name="b")` is where the object made before it is.
- **Cause:** commands remember their last inputs (`LastUsedStore`): `location` came from the call before.
- **Fix:** give the inputs that matter each time.

## Undo: a moved-from `std::function` keeps its target
- **Symptom:** a `DelegatedUndo` step is released twice, in a libc++ build only.
- **Cause:** a moved-from `std::function` (litestl's `util::function`) can keep a small target, so a defaulted move released it again.
- **Fix:** the moves clear their source explicitly (`command/undo_strategies.h`). Don't rely on a moved-from `std::function` being empty.
- **How to spot it next time:** a double release in a move, in a build that uses libc++ (emscripten does).

## Scripts: A facade renamed like a library function calls itself, or fails to compile
- **Symptom:** after a facade was renamed to match its C++ function (`libraryResolve` → `resolvePlaceholders`,
  `layoutJson` → `parseLayout`), its body failed with "call to 'resolvePlaceholders' is ambiguous" or "no
  matching function for call to 'parseLayout'".
- **Cause:** facades are declared in `coredcc::script`. Unqualified lookup inside a facade finds the facade's
  name in `script` first, so the library function in `coredcc` is hidden. When both are visible, a call that
  converts its arguments can also be ambiguous. If the signatures happen to match, the facade calls itself and
  recurses, with no compile error at all.
- **Fix:** qualify the call with `coredcc::` (naming pass, step 5). A test helper named like the renamed
  function (`fixture::newGraph` after `createGraph` → `newGraph`) needs the same care: it was renamed to
  `makeGraph` before the rename.
- **How to spot it next time:** before renaming a facade, grep for the new name in `source/coredcc/<module>/`
  as well as in `bind/`. Any hit is a call that has to be qualified.

## Scripts: An enum bound in place of its accessors is missing in scripts
- **Symptom:** after `typeValue`/`setType` and `pointerValue`/`setPointer` were removed in favor of typed
  `InputEvent` members, the wasm tests (`spike_ts` and the test app) failed. Native tests passed.
- **Cause:** the code binds the enum type (`Binder<EventType>`) but never binds the struct member of type `EventType`.
  The member needs its own `BIND_STRUCT_MEMBER`.
- **Fix:** `BIND_STRUCT_MEMBER(st, type)` and `(st, pointer)` in `tool/bindings.cc` (naming pass, step 3).
- **How to spot it next time:** when an accessor is removed, grep the struct's `defineBindings` for the member.
  No native bind test read these members, so only the wasm gate caught it.

## Scripts: "the target isn't representable: the translation differs" from a script's transform type
- **Seen:** faberforge's `core.object.setParent(... keepWorld=true)` refused random objects, although its inverse
  and decompose were right.
- **Cause:** shear. inverse(parent) * world has shear when either object has nonuniform scale and they are rotated
  against each other, and location, rotation and scale can't hold it. The translation is checked first, and in a
  model whose world is parent * local (row vectors) the parent's translation goes through the child's matrix, so a
  wrong rotation or scale shows up there.
- **Check:** retry with uniform scales; if that is exact, the model is right and the target can't be represented.

## Commands: "runSub(X): 'Y' has no redo slot ... and 'X' has a redo slot and isn't RerunSafe"
- **Symptom:** a script command (or a native one) that ran fine before now fails at the
  first sub-command that makes a block, a node or a journal step. Or its redo fails with
  that message after an undo.
- **Cause:** the re-run rule (architecture §6, "Redo"). `Y` (or a command above `Y`) has no `redo` slot, so
  redoing that command would throw `X` away and make `X` again with new ids. The check runs at every runSub, at
  redo time too, so a redo whose exec takes another branch than the first run is refused there.
- **Fix:** give `Y` a `redo` slot (a no-op is enough when its sub-commands hold all of its
  work: they are redone in order). Mark `X` RerunSafe only if running it again from the same
  inputs gives the same state with the same identities, and add its case to
  `tests/scene/test_scene_rerun.cc`. A NoUndo top-level command is exempt, since nothing
  redoes it.
- **How to spot it next time:** the message names both commands. In tests, a fake script
  command registered with the slots "canRun exec undo byteSize discard" has no redo.

## Commands: "'X' needs input 'y'", "'X' left its output 'y' unset", or "y: needs a value (it isn't Optional)"
- **Symptom:** a run, `canRun`, a redo or an interactive commit that worked before optional-props O3 fails
  with one of these; or a datapath read of a pointer gives "the getter of 'y' returned no target".
- **Cause:** only an Optional property may be absent (`retired plan 2026-12-02-optional-props` §4.2-§4.3).
  An input without an explicit default that isn't Optional must be given; an output like it must be written,
  and not with `Undefined`; a Pointer member whose getter can give no target must be Optional.
- **Fix:** decide the def (`docs/optional-audit.md`, "Deciding"): mark it `PropAccess::Optional` if it may
  be empty in a valid state, give it an explicit default if the implicit one is meant, or give the input in
  the caller. A test fixture's def is decided the same way. Regenerate the inventory's golden file
  (`COREDCC_UPDATE_INVENTORY=1`) if the def is in `source/`.
- **How to spot it next time:** if a breakpoint in the command's `canRun` is never hit, check for a missing
  required input. coredcc refuses the run before it calls `canRun`. The error message names the command and the
  property.

## Commands: "fromContext('p') found nothing" or "the context root 'R' has no such path"
- **Symptom:** a command with a `fromContext` input (the stroke tool's `core.stroke.apply`, a script's
  `fromContext(...)`) fails to run or begin, though it worked with another document or host.
- **Cause:** "found nothing" is a required input whose path is empty now: no active object, an empty
  pointer, or a member the active object's struct doesn't have. "has no such path" is the static check:
  the Context's root type lacks a step of the path. For the stroke tool, that is usually a root without
  `toolSettings`.
- **Fix:** give the input in the run, make the context hold something there, or add the missing member to
  the root (`ToolSettingsStore::addCollectionTo(root)` for `toolSettings`). A typo in the path is fixed in
  the def.
- **How to spot it next time:** both messages name the command, the input and the path; the second also
  names the root's struct. `lastCommand().captured` lists what a run captured.

## Undo: Undo fails with "undo: a group is open"
- **Symptom:** every undo and redo fails with "a group is open" (or "a group is open until
  the interactive command ends"), and nothing changes.
- **Cause:** a `beginGroup` without its `endGroup`. Undo, redo and rerunHead refuse while a
  group is open, so that a group is never half recorded. The second message means an
  `UndoGroup` went out of scope during a drag: its group ends when the drag is committed or
  cancelled, and debug builds assert where it happened.
- **Fix:** end every group on every path: use `UndoGroup` rather than the bare calls, and
  don't let one go out of scope while an interactive command it began is still open. A host
  that clears the history calls `CommandExecutor::clearHistory`, which discards an open
  group; `UndoHistory::clear` can't see it.
- **How to spot it next time:** check `CommandExecutor::groupDepth()` between UI actions. If the depth is above
  0, call `openGroup()` to see which commands went into the open group.

## Undo: Undo does nothing and reports no error, and `canUndo` is false after it
- **Symptom:** undo returns ok but nothing changes, and nothing older can be undone. Or redo
  returns ok, nothing is redone, and the redo side is gone.
- **Cause:** the preflight found a lost history: a command's `checkUndo` (or `checkRedo`)
  answered `HistoryLost`. For `core.property.set` that is a Library that is gone, or a path
  that no longer resolves while its owner block exists (a NoUndo rename of a keyed item,
  or a group that adds or removes a graph node and also sets its label by path). The params and inputs
  of a node have a command of their own, which doesn't need the path (`graph/set_value.h`).
  `LinearHistory` then stops undo there as at a barrier and releases the records below it.
- **Fix:** read `LinearHistory::lastNotice()` (TS: `cdcc.historyNotice(ctx)`), which names
  the command and the cause. Find what lost the history (a journal cleared by an outside
  write, a rename with NoUndo) and route it through a command.
- **How to spot it next time:** `historyState().undoId` drops to 0 after an undo that
  returned ok. A refusal that can pass ("'X' can't be undone: ...") returns an error
  instead and changes nothing.

## Undo: Undo fails with "... failed and was redone; undo can try again" (or "nothing before it can be undone")
- **Symptom:** undo returns an error, but nothing changed: the document is as before the
  undo. With "nothing before it can be undone", `canUndo` is false after it too.
- **Cause:** a command's `undo` failed while acting (it set the sticky error), after
  the preflight had passed. `CommandRecord::undo` then redid what it had undone (a
  roll-forward), so the record is applied as before. If the failing command has a
  `checkUndo` slot, the record is kept, and the next undo tries again; if it fails again,
  or the command has no `checkUndo`, `LinearHistory` sets a barrier above the record, as
  for a lost history.
- **Fix:** read the first error in the message, which comes from the failing command itself. Fix what made it fail; if
  that can be checked without acting, add a `checkUndo` that refuses (the undo then
  changes nothing and says why) or answers `HistoryLost`.
- **How to spot it next time:** a roll-forward that fails too ("rolling forward, a redo
  failed too") is the bad case: the record and the redo side are dropped, because what is
  applied is unknown. It means a command's `undo` or `redo` isn't atomic or exact.

## Undo: "snapshot audit: 'X' changed blocks that its undo won't restore"
- **Symptom:** the warning, on a Runtime where a test turned `SnapshotAudit` on.
- **Cause:** command X uses a `BlockSnapshot`, and the audit compared the Library around its code. The message names
  each block and why:
  - "not listed with willChange": X changed it and never listed it, so undo leaves the change;
  - "changed before its willChange": the before image already holds the change.
- **Fix:** call `willChange` for the block first, before any change and any sub-command. Edit a block that a
  sub-command made in a later sub-command. If X didn't change the block, its payload changes when it is read: register
  such blocks with `SnapshotAudit::addSkip`, as `scene/object.cc` does for objects that wait for their transform type.
- **How to spot it next time:** call `rt.ext<SnapshotAudit>().setEnabled(true)` in the command's test, and
  assert that `findings()` is 0.

## Undo: A redo warns "ran in a changed context"
- **Symptom:** `lastNotice()` (or `historyNotice` in a script, or stderr) says
  "redo of 'X' ran in a changed context: what it read from the context differs from its first run".
- **Cause:** X has no `redo` slot, so its redo ran its `exec` again, and the exec read something else than its
  first run did: another `.active` item, a host root's member, a dynamic def, a `fromContext` capture, or the
  sub-commands it ran and what they read (`retired plan 2026-12-02-rerun-determinism` §4.3). The redo kept
  what it did.
- **Fix:** if the command must act on what it first acted on, take that as a `fromContext` input, or give it a
  `redo` slot. If the read is UI state that doesn't matter, such as `evaluated` results or the command's own
  `commandDefaults`, the warning is noise: don't read it in `exec`.
- **How to spot it next time:**
  - A debug build adds the first step that differs, such as "(first at step 3, an .active step)".
  - To see what is read, break on `DriftHash::read` (`command/record.h`) while the exec runs.
  - In a test, `rt.setWarningHandler` collects the warnings.
