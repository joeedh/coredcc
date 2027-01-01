# Scene evaluation

How the transform solver, `View` and rays, the BVHs, picking and `evaluateScene` work, what was measured and
against what bar. The host rules (notifications, places, picking calls) are in [embedding.md](embedding.md). Built
from [P3](plans/2026-11-24-p3-objects-bvh.md) and [P5c](plans/2026-11-25-p5c-scene-evaluator.md).

## Transforms (`scene/`)
- A `TransformModel` is stateless. Channels are a flat array of doubles on the object. A model reads them through
  `EvalCtx`, where an override wins over the stored value. A parent arrives as data, `TransformState {world,
  rotation, localScale}`, not as an interface.
- The carried global rotation `GR` goes down the chain. It is carried, not decomposed: decomposing differed by 16
  under shear and reflection, and carrying gives `R(all)·S(product)` for reflected chains.
- FBX inherit types (`core.transform.fbx`, `inheritType`, default RSrs). With `GSM = GR⁻¹ · linear(parentWorld)`,
  `LR` and `LS` the node's rotation and scale, and `pls` the parent's local scale, the linear part of the world is:
  - RrSs: `GR · LR · GSM · LS`;
  - RSrs: `GR · GSM · LR · LS` (the same as `parentWorld · local`);
  - Rrs: `GR · LR · GSM · S(pls)⁻¹ · LS`.
  - The translation is `parentWorld · localTranslation` for all three.
- Formulas are from Autodesk's "Transformations" sample; the FBX SDK is not installed. `tests/scene/gen_fbx_golden.mjs`
  is a second implementation, and mutation checks (dropping GSM, reordering it, decomposing `GR`) must fail.
  Identities such as "an all-Rrs chain is Maya's" are weak tests on their own.
- Rrs differs from Maya's segment scale compensation outside all-Rrs chains (by 6 in one case). Documented, not changed.
- FBX local: `T·Roff·Rp·Rpre·R·Rpost⁻¹·Rp⁻¹·Soff·Sp·S·Sp⁻¹`. The `rotationOrder` numbers are the library's, which
  swap YXZ and YZX relative to FBX. Angles are radians.
- A zero scale evaluates. Rrs uses 1 for a zero component of `pls`.
- A non-finite result gives the object its parent's state and `EvalStatus::Invalid`. A throwing foreign model gives
  `ModelFailed`, and `evaluate` returns the first such error after finishing.
- Huge coordinates: 1e12 works to about 1e-4; 1e200 overflows and ends as Invalid.

## Setting a world and deltas
- `setWorldOf` tries the object's current channels first. If they already give the target, they are returned with no
  model call. So an object's own world is always found, with odd scales, pivots, a non-unit quaternion or a
  singular parent.
- Otherwise the model solves against the parent's state, and the result is checked by evaluating it:
  - linear part: each column within 1e-9 of the target's length (`solve::kSameResidual`);
  - translation: within `16 ε · (|P|·L + |t|)`, where `L` sums the magnitudes of the Distance channels (translation,
    offsets, pivots) times `1 + largest local scale`. Without pivots in `L`, 2,598 of 3,000 objects with pivots of 100
    were refused.
  - Beyond the bounds: FailedPrecondition, "not representable".
- Modes: `EXACT` refuses what it can't keep (float32 matrices: 1,998 of 2,000). `CLOSEST` drops shear and keeps the
  translation. Commands and importers use `CLOSEST`. A zero-scale target is fine; a singular parent fails in both.
- Solver for TRS and RSrs (where `A` is the identity), with `X = (GR·GSM)⁻¹ · target`:
  - scales: `|LS_i| = |X_i| / |A_i|` by column, trying all 8 sign patterns;
  - rotation: from orthonormal frames of the two most independent columns of `A` and of `X · LS⁻¹`;
  - residual: the largest relative error of a column of `LR·A` against `X·LS⁻¹`;
  - choice: among patterns within 1e-9 of the smallest residual, the fewest sign changes from the current channels,
    then the rotation nearest the current one. The smallest residual must come first: sign changes alone lost a
    mirror in 2,000 of 2,000 sheared targets.
  - Zero columns (under 1e-12 of the longest) get scale 0, and the rotation is completed from the others.
- Measured: own worlds with random signs and depths 1 to 4 had 0 of 40,000 refused (the first draft refused 29% to
  76%). Scales from 1/1000 to 1000 had 0 of 8,000 refused. The limit is TRS and RSrs with non-uniform scales at
  several levels: at 0.01 to 100 under 1, 2 and 3 parents, 0, 20 and 457 of 8,000 random targets were refused, and at
  1/1000 to 1000, 6, 1,160 and 4,051. RrSs and Rrs have a known `A`, and had 0 of 8,000.
- Translation gets two steps of iterative refinement. Without it, the residual at parent conditions of 1e6 was
  8,600 times the bound.
- `TransformDelta` is the total from the start (`base`), and `near` is the previous result. Trs and Fbx pick the Euler
  solution nearest `near`, so a 720° drag ends at 720°.
  - Translate changes only the location. Scale changes the location and the scales, never turns the node, and goes
    through 0 to a mirror.
  - Rotate conjugates with the parent's carried rotation for RrSs and Rrs, which is exact under any parent. For TRS
    and RSrs it turns about `P⁻¹ · axis`, which is exact without non-uniform parents.
  - A pivot at the node's origin does not move it, to the bit.
- Records that must re-run use `core.object.setWorld`. The record of a drag with several deltas stores values and
  redo writes them.

## Driven channels and commands (the contract for overrides)
- One `OverrideProvider` per Library. Evaluation, `computeState`, `computePivot` and all commands query the
  provider through `overridesOf`. The provider answers for the current state of the document and the requested
  time, and returns the same answer until the document changes.
- Its stored values stay as they are, except in `setTransformType`, which bakes the driven values into the new type.
  Setting a path writes the stored value and doesn't see the driven one.
- `applyDelta` and drags never fail on a driven or locked channel. The solver sees the driven value, the free channels
  do what they can, and the object is counted in `driven` or `locked`.
- `setWorld` CLOSEST counts an object in `approximate`. EXACT leaves it out (`skipped`) when a fixed channel is in the way.
- With keepWorld (`setParent`, `setTransformType`, `delete`), driven channels are fixed. Locks are ignored, since the
  user locked them against tools and wants the object to stay.
- A drag uses the time of its start throughout. `applyDelta` reads the overrides once, at its start, so a driven
  channel keeps its start value during a drag even if its driver moves.
- `ApplyDelta::update` takes the total since the start. `startParent`, `startState` and `startPivot` give what a tool
  computes its deltas from. `changed()` says whether to commit, so a click with no change makes no step. The
  `gesture` input folds nudges of one gesture into one undo step.
- Optional slot `TransformModel::pivot(ctx, parent)` gives the point the object turns about. Without it, the pivot is
  the translation of the state's matrix.

## Views and rays (`draw/view.h`)
- `View::validate()` checks that everything is finite and invertible, and that the flags agree with the matrices:
  `ortho` against the projection's w row; `reversedZ` and the depth range against where two probe points land;
  handedness against the sign of `det(proj · view)`, flipped for reversed depth.
- Not decidable from the matrices: a [0, 1] projection declared [-1, 1], and a float projection with a distant far plane
  declared infinite. Refused: oblique near planes, and an orthographic `infiniteFar`.
- The near plane comes from the projection: `z >= 0`, `w + z >= 0`, or `w - z >= 0` when reversed. Rays start on it. In
  orthographic views it can be behind the eye, so depths are negative there.
- Pixel radii are logical, multiplied by `dpiScale`. `unproject` at an infinite far plane is FailedPrecondition.
- The pick region is four side planes and the near plane around a square of at least 0.5 px. Each plane moves out
  by 1e-12 of its terms' magnitude, and the radius grows by 1e-9. This is conservative; scoring decides. The
  pick region computation stays exact in double precision for offsets up to about 1e9. At 1e12, double itself is
  off by up to 20 px.

## BVH (`bvh/`)
- Binned SAH with 16 bins, over centroids `0.5·min + 0.5·max`, with areas in double over extents scaled by the
  node's largest one.
- Median split when there is no finite best split, the centroids are equal, an extent's reciprocal isn't finite, or
  depth passes 48 (`kMaxSahDepth`). The stack is 96 entries. Equal SAH costs go to the more balanced split: without
  that, evenly spaced primitives in a line made a deep tree.
- Parallel: the top is split serially until a subtree has 4,096 primitives or fewer, or there are 64 subtrees. Subtrees
  are built largest first and interleaved, and appended in tree order. The tree is bit-identical for any worker
  count. Builds are serial inside a pool worker and on a browser's main thread.
- Failures: over 2³¹−1 primitives is OutOfRange. Primitives with non-finite bounds are skipped, counted by `skipped()`,
  and never hit. A refit with another skipped set is FailedPrecondition.
- Leaf size 8, and why: [bvh-leafsize.md](bvh-leafsize.md).
- Ray-triangle is watertight (Woop, Benthin and Wald): edge functions with closed signs, so a ray through a shared
  edge hits one side. Möller–Trumbore leaked 8.8% of rays aimed at edges; the watertight test leaked none in
  100,000 per class (random, edges, vertices, axis-aligned edges).
- The test needs `a*b - c*d` to change sign exactly when its operands swap, so `bvh/kernels.cc` is built with
  `-ffp-contract=off`. With fused products in two or three edge functions, the aimed-ray test leaked 3 to 42 rays.
- The slab test pads `tMax` by 4 ulp. Without it, 3.3% of rays aimed at vertices were lost.
- Node boxes grow by `kNodeSlack` (1e-12) of their reach. A zero-area triangle is hit by no ray, but is a segment or a
  point to nearest queries. A zero-length capsule is a sphere. A negative or NaN radius skips the primitive.
- A shared-edge hit may be found twice; "closest" keeps the lower primitive id.
- `AnyBvh` gathers all bounds on the calling thread, in chunks of 4,096, before it builds. No slot is called from a
  worker. The build fails if a chunk has the wrong length (or leaves a sticky error), and `AnyBvh` then keeps
  the previous tree.
- `SceneBvh` refits when the refit costs less than twice the last build, and rebuilds otherwise.

## Picking (`scene/pick*`, `scene/outline`)
- Ranking: (1) thin shapes (points, segments, and solids up to `PickOptions::thinRadius`, 4 px) not behind the occluder,
  by distance, then dimension, then depth; (2) what covers the cursor, by depth; (3) the rest, by distance, then depth.
  The old rule (ray hits before misses) made a radius do nothing for a point over a filled background, since a
  surface behind everything always covers the cursor.
- The occluder is the frontmost surface under the cursor, in any domain. A thin shape is behind it if it is deeper by
  more than `slope` (2) times the reach at that depth. A hit's distance doesn't count its own pixel radius.
- One hit per object (its best), or one per domain with `everyDomain`. With `maxHits` 1, candidates go front to back, and
  each object's query gets the best depth so far.
- The rule for stopping is `detail::PickSoFar` (`pick_order.h`). `pickScene` uses it for objects, and `InstanceIndex` for
  the instances of one block ([render-instances.md](render-instances.md), "Picking").
  - One object has one hit, so a block can stop with any `maxHits`: at the deeper of its occluder's reach and its
    frontmost hit that covers the cursor. Another object can only bring a nearer occluder, which hides more.
  - A thin hit of a block doesn't end its search for surfaces that are only near the cursor, unless one hit is wanted in
    all or `occlusion` is off. Another object can hide the thin one, and then such a surface is the block's hit.
- The keys of instances are asked for right after an object's `pick`, from the block whose `Spatial` answered. If that
  throws, the object has no hits and hides nothing.
- Sphere and capsule distance is exact, in pixels, from the cursor to the outline of the solid clipped by the near
  plane (`outline.cc`):
  - 2D GJK on the projected, clipped solid, which is convex. It stops when the certified gap is under 0.01 px, or at 0
    when the cursor is inside. It takes 5 to 7 iterations.
  - The support point in a screen direction `n` maximizes `n·(x, y) / w`. It is found by maximizing the linear function
    `n·(X, Y) - h·W`, repeated while `h` grows (2 or 3 times). Clipping makes every point have `w > 0`.
  - The linear maximum over a clipped capsule is closed form.
  - Measured: against an independent minimizer on 393 solids (whole, across the near plane, across the eye plane),
    never more than 1e-4 px above it. Against GJK on dual conics, on 36,000 whole capsules, within 1e-5 px. 2.5 to
    6.4 µs per candidate in JS.
- Rejected: the support of the dual conic along the separation direction. The dual-conic support along that
  direction gives only a lower bound: for radii 10 and
  - Rejected: separate rules for solids that cross the eye plane. The dual-conic support is exact only for solids wholly
    in front. The clipped support is closed form, so one method covers all cases, at about twice the cost per candidate.
  cross the eye plane, since the clipped support is closed form and one method covers all cases at about twice the cost.
- Cost: 0.04 to 0.07 ms with 36 candidates, and 14 to 24 ms with 7,000. An earlier map keyed for ranking collided
  on all keys: 11,685 candidates took 200 ms, and about 35 ms after the fix.
- Candidate interfaces are queried again for each candidate. The pick skips a candidate interface that is no
  longer Live (or whose data is null).

## Evaluator (`scene/evaluator*`)
- `evaluateScene` order: check Busy and the sticky error, flush pending writes, `OverrideProvider::prepare` (the drivers),
  `beginNoCollect`, then `SceneEvaluator::run`, which opens the `EvaluationScope`. `run` revalidates its lookups when the
  key moves (the Library's epoch, the interface table count, the client generation), evaluates, and compares each
  result bitwise against the front store. It swaps the stores only if something differs.
- Results go to a second store that is swapped in at the end. A foreign slot that reads results during a pass sees the
  previous evaluation, whole.
- Lookups are cached per member. They are checked on each evaluate: `Library::data()` again, and `read`'s parent and data
  ids. A different id rebuilds the cache. Another difference in the same call is FailedPrecondition, and the last
  results stay.
- A table is cached only when it comes from the block's own type and the data is non-null. Overrides are not cached.
  A provider's `queryInterface` is asked each time when there is no table, also after a null answer.
- Full pass: the first evaluation, `incremental = false`, a time change (models may read the time without saying so),
  `notifyAll`, an epoch move that names no block, or a change of the driven set.
- Incremental pass: the dirty objects are those notified, those whose parent's state moved in this pass, those that
  were ModelFailed, and any kept bounds that are stale. A state that comes out bitwise the same stops the walk below.
- Back store: only the places that the last swapping pass wrote, and those a Stale pass wrote, are copied first. A
  full copy of 100,000 objects costs about 2 ms and was replaced.
- SceneBvh: a partial refit (`Bvh::refitPositions`) is used only when fewer than 1% of boxes changed. At 100,000 boxes
  a full refit took 0.29 ms, a partial one 0.23 ms for 1,000 boxes, 3.5 ms for 25,000 and 10.5 ms for all. `growth()`
  (0.76 ms at 100,000) is measured after full refits, and after partial ones that touched 10% of the boxes.
- `Object` must stay at 384 bytes or less (`static_assert`). At 2,152 bytes, `evaluateScene` was 50% slower with no
  change in its path.

## Measured (100,000 objects, each with a data block, in chains of four)
- The bar, on an idle machine: unchanged 20 ms (SceneBvh refit included); epoch moved, such as a selection, 40 ms;
  structural (a parent, or unlink and link) 80 ms.
- Provisional results, Intel Core Ultra 9 386H, native-clang RelWithDebInfo, 2026-11-25 and -26, on a busy machine
  (best of runs, ms):

  | Case | Before incremental pass | With it |
  |---|---|---|
  | unchanged | 16.4 | 2.7 |
  | one object moved | - | 2.6 |
  | a root with 1,000 below moved | - | 2.7 |
  | every root moved (notified) | 17.1 | 7.6 |
  | epoch moved (selection) | 23.9 | 21.5 |
  | structural: a parent; unlink and link | 64.8; 62.4 | 65.1; 65.7 |
  | time changed (a full pass, drivers bench) | 19.6 | 21.3 |
- Finding the driver scenes: a scan on each epoch move would have added 1.7 ms to each selection click, so the scan
  runs only when the Library's size or removed count moves.
  scene-finding scan on each epoch move would have added 1.7 ms to each click, so the scan is keyed by the Library's
  size and removed count.
- Rejected approaches, with the numbers that ruled them out:
  - a transform node for every object in a driver graph: 70 ms per epoch move, 130 ms per structural change, and
    1,848 bytes per node (185 MB at 100,000), against 40 and 80 ms;
  - a provider call per object in the direct pass: 0.2 to 1 ms per pass even when it does nothing; the provider now
    gives the set of driven objects, and only those are asked;
  - copying the whole store each pass: about 2 ms.

## Driver graphs (`drive/`)
- The generated graph holds only the objects that a reader graph reads (`G`), with all their ancestors. Every other
  object goes through the direct pass, with its driven channels from the provider. We chose this design for two
  reasons: the cost given above, and because the design reads a driven parent of a driver in the same
  evaluation, with no frame of lag.
- An object in `G` is evaluated twice per pass, by its node and by the direct pass, with the same inputs. For pure
  models they agree bitwise, and a test checks it. A non-pure foreign model can break that; the direct pass's
  result is shown.
- Graphs are listed by one document-wide block, `coredcc.DriverList`, not per scene. Per-scene lists drove objects
  twice when a scene was duplicated. A list in the library file would need a new part of the format below graphs, and
  a block already gets save, load, unread fields, GC roots, undo and append. A duplicate of a list is empty.
  Several lists can exist after an append; each graph drives once.
- A reader that reads a driven object whose driver failed fails too. Commands leave out objects whose driver fails.
- A driven value's change is posted as a notification with `kDrivenAspect` (`api/aspects.h`), so the objects are
  notified whoever evaluated, and no caller can use up another's change.
- Rejected for now: a graph attached to the object it drives (Blender-style, acting on self). It would be listed by the
  object, and scanned with the document's list.

## Objects, scenes and their paths (`scene/`, `api/`)
- **The active item is an ordinary settable Pointer member** of the holder (Scene's `activeObject`, a Weak cell). Its
  setter refuses an object outside the scene. `CollectionAccessor::activeMember` names it: a write to a path ending in
  `.active` goes to that member, and reads are unchanged (`objects.active` is NotFound with no item). So undo, watchers
  and folding come from the ordinary path. Resolving `.active` also touches the member, since watchers of
  `brushes.active.size` would not otherwise fire.
- **Results by path:** the runtime owner `coredcc.evaluated` has `objects`, keyed by the object's `BlockId` text (not its
  handle, which names another object after a reload), with `world`, `bounds` and `status`. It is notified after the
  scope closes, only when a result changed, compared bitwise.
- **Scene data:** OptStrong member cells, Weak `activeObject` and selection, the unit settings, and the current frame.
  Weak references keep the id of a block that isn't there, and answer none. A save writes null for deleted members,
  and the load drops them. `duplicate` doesn't copy Root.
- **Object payload:** two entry lists. The first has `transformType`, `transformVersion`, `flags`, `parent` and `data`. The
  second has the channels by name, and channels of an unknown type are kept as entries, written back byte for byte.
  Enums are saved as their items' keys.
- **Frame rates** are fractions in lowest terms, from 1/1000 to 1,000,000. 29.97, 23.976 and 23.98 are the broadcast
  rates over 1001. `startFrame` is the frame at time 0, so `time = (frame - startFrame) / fps`. A frame is a Time unit
  of `1/fps`.
- If a `PropertyDef` sets both a unit and a subtype, **the unit and subtype must agree** (`validate()` checks
  this). A subtype without a unit is fine.

## Conventions and gotchas (`bvh/`, `draw/`, `scene/`)
- litestl's `Matrix * Vec` uses the transpose of the convention that `Matrix * Matrix` uses. sculptcore relies on it, so
  `matrix.h` is untouched. coredcc's `scene/`, `draw/` and `bvh/` never use `Matrix * Vec`, `operator*=` or `inverse()`,
  and a grep test checks the text (it can't tell `Matrix * Vec` from `Matrix * Matrix`; reviews do that).
- A singular `Matrix::inverse()` is NaN, and the default `AABB` isn't empty. `rayTriIsect` has an absolute epsilon and
  misses triangles with 1e-4 edges.
- `task::parallel_for` gives each worker one contiguous band, without rebalancing. `parallel_for_chunks` and
  `parallel_reduce` have chunk boundaries that don't depend on the worker count.
