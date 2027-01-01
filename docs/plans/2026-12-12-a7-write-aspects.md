# A7: aspects of a datapath write

Status: plan, revised after its pressure test (the last section but one), which broke the claim that the
waste is large. The owner, 2026-12-12, to open question 5: "Do 1 and 3", that is W0 (the measurement) and
W1 (the mechanism, with nothing tagged). Both are done (`b980fad`, 2026-12-12, after one review;
"Results"). W2 and W3 are not built: no row W2 could change met W0's bar. The owner, 2026-12-13: they are put
off until later; a workload that shows the cost is what brings them back.
Track A, step 7 of
[the host integration strategy](strategy/README.md); row 12c of
[the task list](../implementation-tasklist.md).

## Goal and non-goals

- **Goal:** a write to a non-geometry property should cost less than a geometry edit costs. A member of
  the data model says which aspects of its owner a write to it changes, the two general write paths post
  those, and the scene evaluator stops redoing work for a change that says it touched nothing it reads.
- To keep today's behaviour, a write to a member that declares no aspects posts every aspect. Nothing a
  host has registered changes until the host tags it.
- **Not in this plan:**
  - Finer aspects than one new bit (a bit for an object's transform, say). Bits 5 to 13 stay free for them.
  - The watchers. They go by owner and member, not by aspects, and stay as they are.
  - What a Library change (a reference written, a block made) costs the evaluator. That is its lookup key,
    not an aspect.
  - Undo by block snapshot. A restore keeps posting every aspect (`command/block_snapshot.cc:344`): it
    doesn't know what differed.

## What exists

- **The aspects** (`api/change_bus.h:20-27`, `base/invalidate.h`): a `uint32_t` of bits.
  - Bits 0 to 4 are `InvalidateKinds`: Topology, Positions, Attributes, Selection, Materials.
  - Bit 15 is `kDrivenAspect`: an object's driven channels have other values.
  - Bits 16 to 31 are the client's. `kAllAspects` is every bit.
- **Who posts with fewer than all:** `invalidateData` (`scene/object.cc:610`, the kinds it is given) and the
  driver provider (`drive/provider.cc:139`, `kDrivenAspect`). Every other `notify` posts all of them.
- coredcc has two general write paths, and each of the two posts every aspect:
  - `setValue`: `api/resolve_write.cc:198`.
  - The `core.property.set` command: `command/set_property.cc:297` (`written`).
- **About 20 direct `notify` calls** in commands and helpers (the table in §4).
- **Who listens with aspects** (`addChangeListener`), three in coredcc:
  - **The scene evaluator** (`scene/evaluator.cc:722-737`). For a block's change it drops the block's kept
    bounds if the aspects have Topology or Positions, and it marks the block dirty whatever the aspects are.
    Marking a data block dirty also makes every object that uses it look its `Spatial` up again
    (`scene/evaluator_dirty.cc:19-24`).
  - **The graph system** (`graph/system.cc:53-75`). A kernel follows a block with the aspects it asked for
    (`useBlock(id, aspects)`, default all); a change moves the versions whose aspects it shares a bit with.
  - **The driver provider** (`drive/provider.cc:176`): only the null owner of `notifyAll`. Not touched.
- **Who asks for fewer than all:** no kernel in coredcc, forgedcc or UberTopo. Only
  `tests/scene/test_scene_aspects.cc` does. So today's saving in graphs is nothing until kernels ask; the
  evaluator's saving is immediate.
- **What already forces a full pass, whatever the aspects** (found by the pressure test):
  - The evaluator's lookup key holds the Library's epoch (`scene/evaluator.cc:117-124`). A new epoch forgets
    every kept box and runs a full pass (`:740-751`).
  - A rename moves the epoch (`lib/placeholder.cc:105-118`). So does the first custom property on a block,
    which attaches `coredcc.CustomProperties` (`lib/library.cc`, `attach`).
  - A type without `Invalidation` has its bounds asked for in every pass (`boundsEachPass`,
    `scene/evaluator.h:166-169`): no box is kept for it at all.
- **The `name` member has no setter** (`scene/object_struct.cc:67-76`). A name is written only by the rename
  command.
- **A script's object type is promised every aspect** for coredcc's own changes of the object
  (`bind/foreign_object.h:17-19`, `bind/ts/object.ts:39-41`), and its `localBounds` may read anything of
  the block, a custom property included.
- **A member of the data model** is an `ApiMember` (`api/struct.h:165-248`): a `PropertyDef` plus its
  accessors and three hooks that only the datapath uses (`update`, `dynamic`, `undoHandler`).
- The size of `PropertyDef` is 680 bytes, and resolvers copy a `PropertyDef` on their stacks. A5 measured those
  stack frames by hand, and `PropertyDef` must not grow. `PropertyDef` lives in `props/`, below `api/`, and doesn't know `ChangeAspects`. It is also what a
  command input, a custom property's definition and a schema in a file are made of.

## The design

### 1. One new bit: `kOtherAspect`

- `inline constexpr ChangeAspects kOtherAspect = 1u << 14;` in `api/change_bus.h`, beside `kDrivenAspect`.
- **Meaning:** stored data of the owner changed that is none of the `InvalidateKinds`, and that no coredcc
  capability is made from: not `Spatial`, `RenderGeometry` or `Transformable`, and nothing the scene
  evaluator reads. A name, a lock, a material's roughness.
- **Why a bit and not zero aspects:** a kernel that follows a block with every aspect (the default) reads
  anything, a name included, and has to run again. It shares the bit; a kernel that follows only Positions
  doesn't.
- **A change of meaning is breaking.** Moving a member from `kOtherAspect` to a finer bit later would stop
  the kernels that follow `kOtherAspect` alone. So finer bits are added beside it (a member then posts
  both), never in place of it.

### 2. The member says: `ApiMember::posts`

- `ApiMember &posts(ChangeAspects aspects)` and `ChangeAspects postedAspects() const`, default
  `kAllAspects`. Set while the struct is built, as `update` and `undoHandler` are.
- The plan stores the posted aspects on the member (`ApiMember`), although the strategy's one line put them on the
  `PropertyDef`. The reasons are:
  - `PropertyDef` can't grow, and a `uint32_t` has no free padding promised there.
  - `props/` would have to learn a type of `api/`.
  - A def is saved in files (custom definitions, schemas) and describes command inputs. What a write posts
    is neither.
  - The hooks of the same kind already live on `ApiMember`.
- **What it costs a kit:** `.posts(kOtherAspect)` on the `ApiMember&` that `add`, `addField`,
  `addPointer` and `addCollection` already return.
- A dynamic member (`MemberDynamicFn`) posts the aspects that its `ApiMember` declares. The dynamic hook changes
  only a copy of the def, and the def does not store the aspects.
- **Zero is allowed** and means what it means to `invalidateData(None)` today: listeners are called with no
  aspect. coredcc tags nothing with it.

### 3. The two write paths post what the member says

- `api/resolve_write.cc:198`: `notify(rp.canonical.owner, m.name(), m.postedAspects())`.
- `command/set_property.cc:297`: the same with `rp.member`.
- **A write below a member** (a component `location[0]`, a field of a struct value, an item of a list)
  resolves to that member and posts its aspects.
- A struct reached through a pointer or a collection (an attachment's data struct, a custom property's slot)
  has its own `ApiMember`s, and each of those members declares its own aspects. A write to such a member still
  posts the block as the owner.
- **A member's `update` hook that posts again** posts what its author writes there. coredcc has one
  (custom properties, §4).

### 4. The direct `notify` calls

Each call stays as it is unless the table says otherwise. "All" is right wherever the evaluator or a
capability reads what changed, and wherever the caller can't know.

| Call | What changed | Posts after this plan |
|---|---|---|
| `command/block_edits.cc:113` | a block's name | `kOtherAspect`: for graphs only, since the new epoch already runs a full pass |
| `scene/object.cc:573` and the `locks` member | an object's locks | `kOtherAspect` |
| `scene/custom/api.cc:279` (the `update` hook), its `value` member, and `scene/custom/data.cc:474` | a custom property's value; properties added, removed, renamed, redefined | all, unless the owner's block type says its capabilities don't read custom properties (below) |
| `scene/custom/data.cc:472` | the custom-properties attachment came or went | all |
| `scene/object.cc:517`, `555`, `592` | an object's transform, flags, parent | all |
| `command/attachment_commands.cc:153-156` | an attachment added, removed, reordered | all |
| `scene/active_attributes.cc:203-227` | an active attribute | all (row 12d's plan decides) |
| `command/block_edits.cc:194` | a block's references | all |
| `scene/membership_commands.cc:216` | a scene's or a collection's members | all |
| `drive/commands.cc:139`, `graph/def.cc:516` | a driver list, a graph definition | all |
| `api/library_io.cc:22`, `command/block_snapshot.cc:344`, `bind/scene_facades.cc:285` | a block loaded, restored, or written by a facade | all |
| `scene/evaluator.cc:858` | the evaluated scene | all |

- **Why so few:** a wrong tag gives stale results with no error.
- **Custom properties are not tagged by coredcc** (changed by the pressure test). A script's object type, or
  a host data type that inherits `coredcc.ObjectData`, may compute its bounds or its transform from a
  custom property; coredcc can't know, the type can't untag a member it inherits, and the first draft's tag
  would have left its box, the BVH and picking stale with no error.
  - If W0 shows the saving is worth having: a block type opts in
    (`BlockTypeInfo::customIsOther`, say), and a script's object type never does.
  - The tag goes in `decorate()` (`scene/custom/api.cc:262`), so that every kind's struct gets it.
- The members of attachments need no separate rule, because the data struct of an attachment type is an `ApiStruct`
  and each member of that struct declares its own aspects. A write to a kit's material slot posts all aspects until
  the kit tags the slot.

### 5. The scene evaluator goes by the aspects

- **The rule:** a block's change is ignored when no coredcc bit but `kOtherAspect` is set:
  `(aspects & 0xFFFF & ~kOtherAspect) == 0`. No bounds dropped, nothing marked dirty, no `Spatial`
  looked up again. Anything else is handled as now.
- **This also ignores a change that has only client bits, or none.** Today those mark the block dirty. A
  host that posts only its own bit is saying no coredcc aspect changed; neither host posts one today.
- We can trust a tag only after the safety test checks the tagged member. The test works like this:
  - An explicit list, one case for each tag (a walk of the registry can't make a valid value for any def,
    or an owner for an attachment's struct): locks on an object; a rename; and, for a type that opted in, a
    custom value on an object, on a data block and on a scene.
  - Each case writes, evaluates incrementally, and compares the whole output (worlds, bounds, visibility,
    order) with a full pass on a second evaluator.
  - Run with a data block shared by several objects, and with a driven object.
  - A test that fails when a member is tagged and has no case: it lists the tagged members of the registry
    and compares them with the cases' names.
- **Still heard:** after each tagged write a watcher of the member fires, and a kernel that follows the
  block with the default aspects runs again.
- **What the test can't see:** a host's or a script's capability that reads a tagged member. That is why
  coredcc tags only what its own types own (locks, the name), and why custom properties are opt-in.

### 6. Scripts

- **A script-defined property is a custom property,** and those keep posting every aspect unless the
  block's type opts in (§4); a script's object type never does. A script can't add members to a block's
  struct (`registerForeignObjectType` makes a struct with no members of its own), so there is nothing for
  a script to tag.
- **A script kernel can already ask for fewer aspects** (`useBlock(param, aspects)`,
  `bind/ts/graph.ts:124`), but has no names for the bits. Add them as constants beside it, `kOtherAspect`
  included.

### 7. Stack and size

- `ApiMember` gains four bytes. It is held in its struct's vector and reached by pointer
  (`ResolvedPath::member`); the resolver's frames don't hold one by value.
- `PropertyDef`, `PropertyBag`, `Object`, `BlockPayload`, `BlockEntry` and `Context` are untouched.
- No file format changes: nothing here is saved.

## Stages

| Stage | What | Gate |
|---|---|---|
| W0 | A benchmark of the waste, in time (see "What to measure"). No library change. | pre-commit |
| W1 | `kOtherAspect`, `ApiMember::posts`, the two write paths. No member is tagged, so nothing behaves differently. | pre-commit |
| W2 | The evaluator's rule (§5) and its safety test, with a test-only tagged member. | pre-commit, clang-debug |
| W3 | The tags of §4, the opt-in for custom properties, the script constants (§6), the documents. | all four presets |

- **W0 and W1 are built now** (the owner, 2026-12-12), on one branch with one review. The pressure test
  expects W0 to meet the stop condition below; W1 is built whatever W0 says, so that kits can start
  declaring. W2 and W3 wait on W0's numbers and on the owner.
- **Documents W3 changes:** the aspects comment in `api/change_bus.h`; `bind/foreign_object.h:17-19` and
  `bind/ts/object.ts:39-41` (what a script's type is promised); the header of `scene/evaluator_dirty.cc`;
  `invalidateData` in `scene/capabilities.h`; `docs/embedding.md`.

## What to measure

- **W0, before any change,** as rows of a new `tests/bench/bench_aspects.cc` (it needs `coredcc_graph`,
  which `bench_scene` doesn't link), run with `node tools/bench.mjs aspects`:
  - A scene of 10,000 objects, 1,000 of them sharing one data block. The data type has `Invalidation`, so
    that the evaluator keeps its box (`bench_scene`'s shape has none, and its bounds are asked for every
    pass whatever is posted). Its `localBounds` is run twice: cheap (kept by a stamp, as UberTopo's is,
    `complex_spatial.h:269-276`) and costly (a loop of a known length, as a host without a cache).
  - **Rows, each a write followed by one evaluation:** set a lock; set a custom property that exists, on an
    object; the same on the shared data block; a rename; and `invalidateData(Selection)` on the shared
    block, which is what a write would cost if W2 ignored it (it marks the block dirty and keeps the box).
  - **The floor:** an evaluation with no write before it.
  - **A kernel** that follows the shared block with Positions only, and one that follows everything: runs
    of each per row.
- **The bar to go on to W1,** in time, since the first draft's counter bar could not fail (an all-aspects
  post always drops the box):
  - Go on if some row with the cheap bounds costs at least 100 µs more than the floor, or more than twice
    the `invalidateData(Selection)` row. That is a cost a user would see when a property sheet drags a
    value at 60 writes a second over a few hundred blocks.
  - Otherwise stop and report. The pressure test estimates tens of microseconds for a write on the shared
    block and under one for an object, and no saving for a rename.
- If stage W3 is built, measure the benchmark rows listed above again after W3. We expect these results: the lock row at the floor; a rename unchanged; the
  Positions-only kernel doesn't run for a lock or a rename.
- The geometry rows of `bench_scene` and `bench_tool_drag` must not get slower: their new timings must be within
  noise of the old timings.

## Claims this plan depends on

1. coredcc has no general write path other than the two listed under "What exists". Every datapath write to a member posts through
   `resolve_write.cc:198` or `set_property.cc:297`. (To try: stored-value writes, pending writes
   (`scene/pending_writes.cc`), list edits, script facades.)
2. **Only three listeners use aspects** in coredcc, and no host listener depends on a datapath write
   posting every aspect.
3. **The evaluator reads nothing that the tagged members change.** Its output for an object depends on the
   object's transform, parent, flags, data link, driven values and scene membership, and on its data
   block's `Spatial`; not on a name, a lock or a custom property.
4. **Looking a data block's `Spatial` up again is needed only when the block's data may be other data,**
   which a `kOtherAspect` write never causes.
5. **A kernel that follows a block with the default aspects still runs** after a `kOtherAspect` change, in
   both the incremental and the full graph evaluator.
6. **Nothing follows a name through aspects.** A rename is seen by watchers and by paths keyed on a name
   through the owner and member, or the structural epoch.
7. **`ApiMember` isn't copied on the deep resolver stacks,** and four more bytes grow none of the frames
   A5 measured.
8. **A custom property's write posts twice today** (the write path, then the `update` hook), and both can
   carry `kOtherAspect` without a listener missing the change.
9. **A script can't add a member to a block's struct.**
10. **Ignoring a client-bits-only change in the evaluator breaks neither host.**
11. Writes to non-geometry properties waste a measurable amount of time. W0 measures that time, and the pressure
    test may measure it first.
12. **Undo and redo of a tagged write post no less than the write did,** and at worst everything (a
    snapshot restore).

## Open questions for the owner

1. Should the member or the def declare the aspects (§2)? The strategy's wording is "a property def says". I
   recommend that the member declares them, for the four reasons in §2.
2. I recommend adding one bit now (`kOtherAspect`, bit 14) and adding finer bits next to `kOtherAspect` later.
   The alternative is to design the
   finer set now (transform, visibility, name), which needs kernels that would use them, and there are none.
3. **Only names and locks are tagged in coredcc; custom properties are opt-in for each block type** (§4).
   Active attributes wait for row 12d's plan; attachments' members are the kits' to tag.
4. **The evaluator ignores a change with only client bits** (§5). The cautious alternative is to ignore
   only `kOtherAspect` exactly and keep marking the block dirty for a client bit.

5. **Whether to build any of it now** (new, from the pressure test). **Answered 2026-12-12: the first and
   the third.** Building W1 follows the recommendations of questions 1 and 2 (on the member; one bit),
   which the owner has seen and not changed. The choices were:
   - **Run W0 only** (recommended): one small stage, no library change, and it replaces an estimate with
     numbers.
   - **Put step 7 off** until a kernel exists that follows a block with fewer than all aspects (step 6, or
     milestone 4's shading networks), and keep this plan as the record.
   - **Build only W1** (the bit and `ApiMember::posts`, with no member tagged), so that hosts and kits can
     start declaring aspects. W1 alone changes no behaviour and saves no time.

## Pressure test

Run 2026-12-12 by a fresh subagent given this file and the code, not the author's reasoning. It worked by
reading: coredcc, forgedcc, UberTopo, and two other checkouts that vendor coredcc. It ran no timings.

### Claims that survived

- **1, the two write paths are the only ones.** Every `notify` is in §4's table; pending writes go through
  the `write*` helpers, and undo through `setStoredValue` and `written()`.
- **2, three listeners,** with one addition: the incremental graph evaluator also filters by aspects, through
  the graph system's journal (`graph/incremental.cc:61,143`). Neither host listens with aspects.
- **4, 5, 6, 7, 9, 12:** as stated. A rename is followed through the epoch and the Library's renames.
- **8, custom properties post twice;** the tag has to go in `decorate()` to reach every kind's struct.
- **10, a change of only client bits:** no host posts one, and nothing but tests calls
  `invalidateData(None)`. The formula and the text agree; a change of Selection, Attributes or Materials
  alone still marks the block dirty.

### Claims that broke

- Claim 11, which says that the wasted time is real, mostly broke.
  - A rename moves the epoch, which is in the evaluator's key: every box is forgotten and a full pass runs,
    whatever the rename posts.
  - So does the first custom property on a block.
  - A lock, or a later custom property, on an object: one object evaluated again, under a microsecond and
    at most one bounds call.
  - A custom property on a shared data block with `Invalidation`: one `localBounds` call (kept by a stamp
    in UberTopo, so cheap) and a bounds-only step for each user.
  - A type without `Invalidation` gets its bounds every pass anyway.
  - Estimated in all: tens of microseconds for a write.
- **3, the evaluator reads no custom property: broke for script and host types.** A script's object type
  whose `localBounds` reads `custom.size`, or a host data type that inherits `coredcc.ObjectData` and
  computes `Spatial` from a custom property, would keep a stale box, BVH and picking after a write tagged
  `kOtherAspect`, with no error. No host does this today. The safety test couldn't see it.
- **Unstated:**
  - The `name` member has no setter, so its row in §4 did nothing.
  - W0's counters (`Spatial` lookups, objects evaluated) can't be read without a library change, and its
    kernels need `coredcc_graph`, which `bench_scene` doesn't link.
  - W0's bar couldn't fail: an all-aspects post always drops a kept box, and the bench's shape has no
    `Invalidation`, so no box is kept for it at all.
  - The safety test as a walk of the registry can't be built.

### How the plan changed

- **Custom properties are no longer tagged by coredcc;** a block type opts in (§4).
- We removed the row for the `name` member from the plan, and the plan now says that tagging a rename helps only
  graphs.
- We changed W0 into a new benchmark that has a pass threshold measured in time and that uses a data type with
  `Invalidation`.
- **The safety test is an explicit list,** with a check that no tagged member lacks a case, and a
  "still heard" test for watchers and default kernels.
- **The documents W3 must change are listed,** the scripts' promise of every aspect among them.
- **Only W0 is proposed,** and open question 5 asks whether to do even that.
- We did not change the bit, `ApiMember::posts`, the two write paths or the evaluator's rule. The pressure test found
  nothing wrong with the mechanism, only with what it would save and what coredcc may safely tag.

## Results

### W0: the measurement

- **The bench:** `tests/bench/bench_aspects.cc`, run with `node tools/bench.mjs aspects`. Built as "What to
  measure" says, with these choices:
  - 10,000 TRS objects in one flat scene. Objects 9,000 to 9,999 share one data block; the others have a
    block each. The data type has `Spatial` and `Invalidation`, and a struct that inherits
    `coredcc.ObjectData`, so it has `custom`.
  - `localBounds` is the bounds of a loop of 10,000 pseudo-random points: about 11.5 µs a call. The cheap
    variant keeps the result by a stamp that only Topology and Positions move; the costly one runs the loop
    at every call.
  - Writes go through `setValue` (the lock as `locks`, custom values as `custom["c"].value`), to object 0
    (which has a block of its own) and to the shared block. The custom properties exist before the first
    evaluation, so the first one's epoch move isn't measured.
  - **The rename row renames the shared block, not an object,** so that the kernels follow it. It does what
    `core.block.rename`'s `apply` does (`Library::rename`, then `notify(owner, "name")`), without the
    history.
  - The kernels are two nodes of one graph instance (incremental, the default), evaluated after each
    repetition outside the time, as is a `ChangeBus::flush`.
  - Times are of the write and one `evaluateScene`, 41 repetitions a row.
- **Results,** median µs of three runs (the best is within 1 to 3 µs of the median, except for the rename
  and run 3's shared-block row with the cheap bounds, 54.7 against 65.4). Bounds calls are of one
  repetition. The bench prints the kernels' runs summed over the 41 repetitions; the table gives those sums
  divided by 41, the runs per write:

| Row | cheap, run 1 / 2 / 3 | costly, run 1 / 2 / 3 | bounds calls | Positions kernel | all kernel |
|---|---|---|---|---|---|
| floor (no write) | 22.3 / 25.4 / 26.8 | 23.1 / 26.2 / 27.5 | 0 | 0 | 0 |
| lock on an object | 24.1 / 25.5 / 29.3 | 25.0 / 27.0 / 29.3 | 0 | 0 | 0 |
| custom on an object | 24.3 / 27.1 / 30.5 | 24.8 / 27.8 / 29.4 | 0 | 0 | 0 |
| custom on the shared block | 46.6 / 46.4 / 65.4 | 59.8 / 57.9 / 67.7 | 1 | 1 | 1 |
| rename of the shared block | 1,837 / 1,867 / 1,982 | 112,977 / 113,192 / 108,090 | 9,001 | 1 | 1 |
| `invalidateData(Selection)` on the shared block | 24.8 / 26.9 / 29.2 | 25.4 / 28.4 / 25.1 | 0 | 0 | 1 |

- **The bar** (a row with the cheap bounds at least 100 µs over the floor, or more than twice the
  `invalidateData(Selection)` row), row by row:
  - The row "lock on an object" did not meet the bar. The write costs 0 to 3 µs more than the floor and makes
    no bounds call, and the evaluator evaluates one object again.
  - **Custom on an object: not met.** 2 to 4 µs over the floor, no bounds call.
  - **Custom on the shared block: not met, but close.** 21 to 39 µs over the floor; 1.9, 1.7 and 2.2 times
    the `invalidateData(Selection)` row, so twice only in the noisiest run. Its one bounds call is free
    with the cheap variant; the rest is the bounds-only step for the 1,000 users. With the costly bounds
    it is 32 to 40 µs over the floor, which is the 11.5 µs call and the same step, and more than twice
    the `invalidateData(Selection)` row in all three runs (2.35, 2.04 and 2.70 times). The bar is on the
    cheap bounds, so the verdict stands; a host without a cache of its bounds would meet it.
  - The rename row meets the bar's numbers, but W2 could not save that time. The rename costs 1,815 to 1,955 µs
    more than the floor, but a rename moves the epoch, so the evaluator runs a full pass whichever aspects the
    rename posts (9,001 bounds calls, and every block's box is forgotten). With W2, a rename would only stop
    running the kernels.
  - **What W2 would save, per write:** §5's rule marks nothing dirty for a `kOtherAspect` write, so a
    tagged write would cost the floor. The saving is a row's distance from the floor: 21 to 39 µs for a
    write to the shared block with 1,000 users (32 to 40 µs with the costly bounds), and 0 to 4 µs for a
    write to one object. At 60 writes a second that is 1.3 to 2.3 ms a second.
  - **The `invalidateData(Selection)` row** is what a write costs that marks the block dirty and keeps its
    box: within 3 µs of the floor. The bar compares the other rows with this row. This row does not show the cost of a write after W2.
- **The kernels:** an all-aspects write to the shared block runs both; `invalidateData(Selection)` runs only
  the one that follows everything, as it should. Writes to object 0 run neither, since neither follows it.
- **Verdict:** the pressure test's estimate holds: tens of microseconds for a write to a shared block, about
  nothing for an object, no saving for a rename. The bar is not met by any row W2 could change.

### W1: the mechanism, nothing tagged

- **Built:**
  - `kOtherAspect` (bit 14), with §1's meaning and the warning in its doc comment.
  - `ApiMember::posts(ChangeAspects)` and `postedAspects()` (`api/struct.h`), default `kAllAspects`.
  - `writeAt` (`api/resolve_write.cc`, so `setValue` and `setStoredValue`) and `SetProperty::written`
    (`command/set_property.cc`) post `postedAspects()`. Nothing else changed: no member in coredcc is
    tagged, the evaluator, the graph system and every direct `notify` are as they were.
  - A section "What a write to a member posts" in `docs/embedding.md`.
- **Different from the plan:**
  - **The constants moved to a new header, `api/aspects.h`**: `ChangeAspects`, `kAllAspects`,
    `kDrivenAspect` and `kOtherAspect`. `struct.h` couldn't see `ChangeAspects`, and including
    `change_bus.h` there would have pulled the bus into every struct. Both headers include it, so every
    existing include still works.
  - `ApiMember` grows by 4 bytes of field (and the padding the alignment gives).
- **Tests:** `tests/command/test_command_aspects.cc`, on a test-only host object type `test.Tagged` (a
  `Transformable`) with members tagged `kOtherAspect`, a client bit (`1 << 16`), zero, and none; a
  dynamic member; a vector, a struct value and a list; a pointer and a collection to a struct with a
  tagged and an untagged member. A change listener hears exactly one change of the member's aspects, with
  the block as owner, for `setValue`, `setValueUndo`, `runSetProperty`, and each one's undo and redo.
  Watchers fire for each. A kernel following the block with every aspect runs after a write to the tagged
  member and one following Positions doesn't, in the incremental and the full graph evaluator. The
  evaluator still reads the object again after a tagged write (W2 isn't built).
  - **Added after the review:** a tagged member whose accessor has `save` (`core.property.set`'s undo and
    redo go through `restore`), and a tagged Pointer member with a cell whose old target is a placeholder
    (the undo writes the cell). Before them, `SetProperty::written` was never reached: with its line set
    back to every aspect the test still passed.
  - **Mutation checks:** with `written` posting every aspect, the new cases fail (`saved: undo`, `saved:
    redo` and `link: undo: heard 1 changes of T, not one of ... with 0x4000: ... 0xffffffff`); with
    `writeAt` posting every aspect, `saved: setValueUndo`, `link: setValueUndo` and `link: redo` fail the
    same way (the pointer set is `writeAt`'s `setPointer` branch).
- **Seen failing first,** with the API in place and the write paths not yet changed: every tagged case
  of `setValue`, `setValueUndo`, `runSetProperty`, undo and redo (`heard 1 changes of T, not one of other
  with 0x4000: other 0xffffffff`), and the Positions-only kernel in both evaluators (`a kernel of aspects
  0x2 ran 1 times`). The watcher, untagged and evaluator cases passed before and after, as pins.
- **Sizes** (a temporary `static_assert` in the test, clang-cl x64, removed before the commit):
  `PropertyDef` 680, `PropertyBag` 3,200, `Object` 328, `BlockPayload` 240, `BlockEntry` 208, `Context`
  496, all unchanged. No function holds an `ApiMember` by value: the only ones are `ApiStruct::members_`
  and the local each `add*` builds and moves into it (`api/struct.cc`). `members_` is
  `Vector<ApiMember, 1>`, so each `ApiStruct` holds one `ApiMember` inline. An `ApiStruct` is held by value
  only while it is built, in registration functions (`api/format.cc:349`, `graph/api.cc`,
  `bind/foreign_object.cc` and the like); the resolver's files (`api/resolve*.cc`, `api/static_resolve.cc`)
  have none, and reach members through pointers into the registry.
- We ran the benchmarks after W1. W1 tags no member, so no timing should change. The machine was busy with other
  sessions, so `bench.mjs --against` never found it quiet; instead the W0 build of `bench_aspects` (kept by
  `--keep`, built from W1's tree with W1's library changes stashed) and W1's ran in turns, three times each.
  - Every row's bounds calls and kernel runs are the same as W0's.
  - Times are within the noise between runs. In the quietest round (the third), the floor, lock, custom and
    `invalidateData` rows are 1 to 2 µs slower with W1 (as the floor is) and the shared block's custom row
    4 µs faster; the rename is 1,857 against 2,136 µs, and it moved as much between W0's own runs (1,857
    to 2,099). In the second round W1 was faster on every row; the first was disturbed for both.
  - `bench_scene` (W0's build against W1's, in turns, twice): every case within noise, the largest
    difference 4 ms on "structural (a parent)" in a busy round, in W0's favour once and W1's once.
    `bench_scene` doesn't write through `setValue`, so it shows only that the evaluator didn't change.
- **Gates on `b980fad`** (the code of the branch's tip): pre-commit (255 tests), `native-clang-debug` (257),
  `native-msvc-release` (254) and `wasm-st-debug` (250) passed. A first `wasm-st-debug` run, on `86f5d38`,
  failed when the disk filled (`llvm-objcopy` crashed, see `docs/debugging.md`).

