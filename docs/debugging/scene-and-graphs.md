# Debugging: Scene, drivers and graphs

Part of the [debugging guide](../debugging.md), which has the entry format. Areas here: Scene, Drivers, Graphs.

## Graphs: A graph payload made by hand fails to read: "a count of more items than the data holds"
- **Symptom:** a test that writes a `coredcc.GraphDef` payload byte by byte, and tags it with
  `kGraphDefPayload`, fails to read it with that message, or with "a kind that isn't a name", near the start.
- **Cause:** payload version 2 (2026-12-13, A6 stage G1) puts the def's kind first, as a string; the reader
  takes the first count of the version 1 layout as the kind's length.
- **Fix:** write the kind first (`str("")` for the evaluated kind), as `test_graph_io_hostile`'s `Fields`
  does, or tag the bytes with version 1, which is read as the evaluated kind.
- **How to spot it next time:** `BlockReader::version()` is what the graph reader branches on; compare it
  with the layout the bytes have.

## Graphs: A graph keeps an old output, or a kernel runs with no edit
- **Symptom:** after the host changed block data, a graph still shows the old value; or a kernel runs on every pull though
  nothing changed. A fresh instance gives another answer than a long-lived one.
- **Cause:** the host changed block data without `ChangeBus::notify` (or `notifyAll`), or a `queryBlock` answer changed
  without a notification or an epoch move. Or a kernel reads something that isn't a block or an input (a file, a clock,
  its own state), and keeps its old outputs until `clear`, `drop` or an edit (`docs/embedding.md`, "Graphs").
- **Fix:** notify with the block's owner after the change, with the aspects that moved if known. For state the graph
  can't see, `clear()` or `drop(node)`, or give the kernel a block input.
- **How to spot it next time:** `setIncremental(false)` forces a full walk. A different answer means a notification is
  missing. `report(node)` gives each node's state and run count, which shows what ran again. See
  `docs/graph-evaluation.md`.

## Scene: An object's world or bounds are old
- **Symptom:** `Scene::evaluated`, or `evaluated.objects[...]`, shows where an object was, or the
  bounds of geometry it had.
- **Cause:** results are from the last `evaluateScene`. Hosts call it once a frame, before
  drawing; nothing calls it by itself. It evaluates again only the objects whose blocks were
  notified or named by a move of the epoch, what is below them, and the bounds it can't keep; a
  move of the time, `notifyAll`, or an epoch move that names nothing evaluates everything.
- **If it stays old after evaluateScene:** something changed an object without a notification
  (embedding.md, "Objects and geometry of a host"). Set `SceneSettings::incremental = false`: if
  that fixes it, find the write and notify the block after it. If it only goes away with
  `SceneSettings::patchLookups = false`, an answer changed with an epoch move that didn't name
  the block: turn `auditLookups` on (next entry).
- **If the bounds stay old after it:** the evaluator keeps those of a type that implements Invalidation, and the
  data block may keep them too. Whoever changes a block's data
  directly must call `invalidateData(ctx, block, kinds)`, which calls the block's `Invalidation`
  and posts the change for watchers. The kinds must include Topology or Positions.
- **If a driven channel stays old:** ask the Library's `OverrideProvider` itself, for that time. The provider
  can be the cause only if it returns the value for another time or for an older document.
- **A command or tool** that must not see old results should call `computeState`, which reads the objects themselves.
- **The same goes for picking:** `pickScene` answers for what was drawn. Objects that were added or
  moved since are where they were. An object without bounds (no Spatial, or an empty
  `localBounds`) can't be picked at all.

## Scene: evaluateScene's lookup audit fails
- **Symptom:** with `SceneSettings::auditLookups` on (coredcc's native test documents in debug
  builds), `evaluateScene` fails with Internal: `auditLookups: block 'h' at place 3: the parent
  differs from a fresh lookup`, or one of: whether it has a place, member, `read`'s ids, the data
  block, the types, a null flag, an interface mode, the cycle flag, the kept box (or its users),
  the kept Spatial, `placeOf_`, `dataUsers_`/`parentUsers_`; or `the scene counts N member cells
  of <id>, its cells M`. The results of that evaluation were made and kept; only the check failed.
- **Cause:** the evaluation patched its lookups for the blocks the change log named (the
  evaluator plan §5.4), and a fresh lookup of
  every object finds something else for the block named. Either the block's answers changed with
  nothing that named it (a notification counts only for what `read` gives in a pass, not for the
  parent, data, modes or kept bounds a lookup keeps), or the patch has a bug.
  - `the parent`, `` `read`'s ids ``, `the data block`: `read` gives another parent or data than when the
    block was last looked up. A host type whose `read` follows another block, or the host's own
    table, without a report naming the object (`noteRefsChanged(owner)`, `writeRef(owner, …)`).
  - `an interface mode`, `a null flag`, `the kept Spatial`: the block's data pointer, its overrides or what
    its provider's `queryInterface` answers changed with no report naming it (`adoptData`, `setState`,
    `setOverride` all name it).
  - `the kept box`: bounds kept for a block whose answers depend on another's: name or notify it, or
    give its type `BlockTypeInfo::askOnEpoch`.
  - `member cells`: a scene cell was written without its report (`Scene`'s own methods report
    each one; anything else must report with the scene's block, or with none).
  - With none of those, it is the patch's bug: `evaluator_patch.cc`.
- **How to read it:** the block's name and place are in the message; the place indexes
  `Scene::evaluatedObjects()`. The step before the failing `evaluateScene` is what changed it. Set
  `patchLookups = false` to see the right result; if the results are the same with and without it
  and only the audit complains, the difference is in what the lookup keeps (a mode, a kept box).
- **Not an audit failure:** a host whose `read` answers otherwise each time gets Internal here
  instead of FailedPrecondition; turn the audit off for such tests (`test_scene_cache.cc`,
  `testUnstable`).
- **Vacant places (S3):** the message `auditLookups: place 7: …` reports a problem with the place itself rather
  than with a block:
  - `the index names another block`: the shared `HandleIndex` and the evaluator's places disagree. The index
    is patched only at the swap (`applyIndex`); a change to it anywhere else, or a place vacated or taken
    without `reindex(i)`, shows here.
  - `a vacant place keeps what its object had`: `vacatePlace` left a member flag, a parent, data, a kept box,
    a users-list link or a kept Spatial behind.
  - `a vacant place's result isn't Vacant`: the pass didn't write `ObjectEval::vacant()` for a place vacated
    in this patch (the forced Changed pass, `reindex_`).
  - `a vacant parent`: a child still points at a place that was vacated: `vacatePlace` didn't unparent the
    place's children (it finds them through the child lists since S5).
  - `vacant_ isn't the number of vacant places`: the count that compaction reads is off.
- **The hierarchy and the incremental pass's lists (S5):** a patch keeps child lists, depths and cycle flags
  itself (`evaluator_tree.cc`), and the next incremental pass starts from lists (`evaluator_walk.cc`):
  - `the depth` (with a block's name), `the cycle flag`: `settleTree` didn't walk below a place whose parent
    changed, or up far enough to see a cycle close; or `setParent` didn't clear a cycle it broke. A parent
    changed by anything but `setParent` shows here too. In debug builds a full pass after the patch also
    asserts "a cycle flag a patch got wrong", and the incremental pass "a place no deeper than its parent".
  - `place N: the child lists differ from the parents`, `a child list misses a place`, `a vacant place keeps
    its links`: a parent link changed without `setParent`, or a vacated place wasn't unlinked.
  - `staleBoxes_ misses the invalid box N`: a kept box was made invalid without `invalidateBox`, so the
    incremental pass wouldn't ask its users again; `the list of users differs from the count of the box`: a
    place's box changed outside `deriveBox` and `releaseBox`.
  - `eachPass_ misses the place N`, `failed_ misses the place N`: a patch changed a place's data or box without
    `noteEachPass`, or a pass's changed places weren't given to `noteFailed`.
- **The audit is skipped when the Library changed during the run:** foreign code in a `read` may create or
  delete blocks, and the next run reads those changes. A patch that sees the change log move while it runs goes
  full instead.

## Scene: A reader of the scene's results asserts or crashes on a null handle
- **Symptom:** a walk over `Scene::evaluatedObjects()`, `results()` or the BVH's primitives passes a null
  `BlockHandle` on (`Doc::result` fails "found", a `lib.get` returns null, a pick returns nothing), or a test
  that expected `evaluatedObjects().size() == 0` after removing everything finds places left.
- **Cause:** places are stable since the evaluator plan's S3. An object that leaves the scene leaves its place
  vacant: a null handle, `EvalStatus::Vacant`, an empty box. The places are laid out again only by a full
  lookup (`Changes::all`), for example after more than max(64, places / 4) vacancies.
- **Fix:** skip null handles; count objects with `ObjectEval::member` or a non-null handle, not the number of
  places. `children()` and the BVH's queries already skip vacant places.

## Scene: A test that checks the order of places, children or BVH results fails after S3
- **Symptom:** a test expected the members first, in the scene's order (`evaluatedObjects()[2] == b` after
  removing and re-adding `b`, the scene's order deciding between twin picks, `objectsInRegion` in the scene's
  order), and now finds another order.
- **Cause:** a place keeps its object while it stays, and a new object takes a vacant place or is appended. An
  unlink and re-link of the same object takes its old place back, so moving a member in the scene's list
  doesn't move its place.
- **Fix:** compare sets, or sort. A test that needs the scene's order can force a full lookup with an unnamed
  report (`lib.noteRefsChanged()`), which lays the places out in the scene's order again.

## Scene: A host's `read` sees the next results while a pass runs, but only in debug tests
- **Symptom:** a `read` callback that looks at `Scene::evaluated` during `evaluateScene` (to check that it sees
  the last results, whole) finds the new objects in some calls.
- **Cause:** with `auditLookups` on (coredcc's test documents in debug builds), the audit runs a fresh lookup
  after the swap, while the evaluation is still on, and calls `read` again. Those calls see the new results.
- **Fix:** record the first call of the pass only, or turn the audit off for that test.

## Drivers: An object doesn't follow its driver graph
- **Is there a `SceneDrivers` for the Library,** and does the document's list of drivers name the graph
  (`DriverList::allGraphs`, or the path `driverGraphs`)? Without both the graph is data and drives nothing.
  A list that is a placeholder (its type wasn't registered when the file was loaded) drives nothing, and
  is a diagnostic.
- **Look at `SceneDrivers::diagnostics()`:** a channel the transform type doesn't have, an adapter of another
  kind, a channel driven twice (also by one subgraph used twice), a link that would make a cycle, an
  adapter inside a foreach body.
- If a driver fails, the driven object gets the state ModelFailed. `computeState` and the commands report the
  reason (FailedPrecondition, "its drivers: ..."). A graph that reads an object whose driver failed fails too.
- **It moves only after another edit:** the host changed something that a graph reads without a notification
  or an epoch move. `SceneDrivers` re-reads the document when the edit counter, the epoch or the time moves.
- **A cache of driven objects is stale after a graph edit:** driven objects are notified when the graphs are
  evaluated, not when they are edited. Call `SceneDrivers::update(time)` (evaluateScene does) before reading
  the cache.
- **An inner provider's change isn't seen:** it must notify its objects (`kDrivenAspect` is enough); graphs
  that read them are evaluated again then.

## Scene: A TS test's scene doesn't change after a script's model changed
- **Symptom:** after a transform model written in TS starts answering otherwise (it throws now, say),
  `evaluateScene` still gives the old result and doesn't fail.
- **Cause:** the scene's pass is incremental (P5c, part B). It evaluates only objects that were notified,
  whose parent moved, or that failed last time. A model whose answer changes without a change to the
  document isn't pure, and nothing tells the scene.
- **Fix:** call `notifyChanged(ctx, object)` after the change (`tests/wasm/scene.test.ts`), or set
  `SceneSettings::incremental = false` natively.
- **How to spot it next time:** `computeState` (TS `worldMatrix`) gives the new answer while the evaluated
  scene keeps the old one.

## Graphs: A graph keeps an old value after the luminance weights change
- **Symptom:** after `SocketTypeRegistry::setLuminanceWeights`, a `GraphInstance` evaluated before gave the old
  sum for a `color` into a `float`, even at an interface output with no kernel in between (found in G3 of
  `docs/plans/2026-12-13-a6-compiled-graphs.md`, by `test_graph_color`'s `testWeights`).
- **Cause:** the change moved the registry's stamp, so the pass was a full one and the topology was built again,
  but an input's converted value is reused while its `TraceInput` (origin and chain of socket types) is the
  same, and a kernel runs again only when a `TraceInput` it read changed. Neither moved: the types were the
  same, the conversion's meaning wasn't.
- **Fix:** `SocketTypeRegistry::conversionStamp(from, to)`, the stamp of the weights' last change for the
  rows that use them (0 for the rest), goes into the chain (`TypeChains::extend`). Only what a color-to-number
  conversion fed is converted and run again.
- **How to spot it next time:** any registry setting that changes what an existing conversion gives needs
  the same: evaluate, change it, evaluate the same instance, and compare with a fresh one.

## Graphs: `test_graph_random`: "changedAt stood still" for a socket that changed between vec3 and color
- **Symptom:** `seed 14, batch 117: 0>s12: changedAt stood still`, where the oracle's old value was
  `color(0 0 0)` and its new one `vec3(0 0 0)`.
- **Cause:** the oracle (`naive_eval.h`) labels each value with its socket type; a GraphValue has only its
  value type, so a `vec3` and a `color` of the same numbers are one value to the engine, which rightly kept
  `changedAt`.
- **Fix:** the oracle compares such values with `sameAs` (`random_world.h`), and relabels a Vec3 for the
  socket that takes it (`Evaluation::as`).
- **How to spot it next time:** print both values in the failing check. If only the type names differ, the
  oracle is wrong and the engine is right.

## Graphs: A test of "the order doesn't depend on edits" passes with the order broken
- **Symptom:** in G4 (`flattenGraph`), a mutation that followed each node's inputs in link order instead of
  the type's left `test_graph_flat`'s order test passing.
- **Cause:** in the structure built, both inputs of the node whose links were made in another order reached
  the same node first, through a group; the walk met the nodes in one order either way.
- **Fix:** give the node's inputs disjoint sources (`m4` feeds the group in `build`), so that the order of the
  walk shows in the view.
- **How to spot it next time:** prove an order test by such a mutation before trusting it; the comparison
  with the evaluator can't see the order at all.

## Graphs: A walk over many frames is several times slower in debug than the evaluator's
- **Symptom:** `flattenGraph` over 262,142 group frames took 2.5 s in clang debug, against the evaluator's
  0.7 s on the same graph; in release both were about 0.3 s.
- **Cause:** each frame held six `std::vector`s. A debug MSVC STL vector allocates a proxy even when empty,
  and a vector was made per vertex of the walk.
- **Fix:** we changed each frame to use litestl `Vector`s and stopped allocating a vector for a component that
  has only one vertex. The debug run then took 1.2 s.
- **How to spot it next time:** a debug-only slowdown that grows with the count of small objects; time the
  release build before optimizing anything else.

## Graphs: `FlatGraph::current` says true, and a fresh view differs
- **Symptom:** in G5 of `docs/plans/2026-12-13-a6-compiled-graphs.md`, a link from a group node's output
  that its def didn't have (a socket removed) left the input unlinked; adding the socket back to that def made
  the input linked in a fresh view, while the old view's `current()` still said true.
- **Cause:** the view recorded as sources only the defs it expanded. A group that nothing reads isn't
  expanded, but the root's topology took that group node's sockets from its def, and found interior keys in
  it: so whether a link works depends on a def the walk never entered. Its edits move its own
  `contentVersion` and the ChangeBus's epoch, not the Library's.
- **Fix:** `flattenGraph` adds to `sources`, once per def, every Live def a frame's group nodes point at, and
  each def along an interior key's path (`addConsulted` in `flat.cc`).
- **How to spot it next time:** for anything that caches by versions, list what the cached answer was
  computed from, including what was looked up and found missing; `test_graph_flat_current` has a case for
  each.

## Graphs: A view goes out of date when another def is edited
- **Symptom:** `current()` turned false after an edit of a def the view never read (`setGroup` in another
  graph).
- **Cause:** a block reference written anywhere in the Library moves `Library::epoch`, which `current()`
  compares; so do renames, deletes and new blocks.
- **Fix:** none needed: `current()` may say false when nothing a compiler reads changed, and the hash settles
  it. A test that wants `current()` true makes its other defs first.
- **How to spot it next time:** compare the Library's epoch before and after the step in question.
