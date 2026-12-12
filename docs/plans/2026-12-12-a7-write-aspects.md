# A7: aspects of a datapath write

Status: plan, not yet pressure-tested. Track A, step 7 of
[the host integration strategy](2026-12-01-dcc-host-integration-strategy.md); row 12c of
[the task list](../implementation-tasklist.md).

## Goal and non-goals

- **Goal:** a write to a property that isn't geometry stops costing what a geometry edit costs. A member of
  the data model says which aspects of its owner a write to it changes, the two general write paths post
  those, and the scene evaluator stops redoing work for a change that says it touched nothing it reads.
- **The rule that keeps today's behaviour:** a member that doesn't say posts every aspect, as now. Nothing a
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
- **The two general write paths**, both with every aspect:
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
- **A member of the data model** is an `ApiMember` (`api/struct.h:165-248`): a `PropertyDef` plus its
  accessors and three hooks that only the datapath uses (`update`, `dynamic`, `undoHandler`).
- **`PropertyDef` is 680 bytes** and is copied on resolver stacks; A5 measured those frames by hand and it
  must not grow. It lives in `props/`, below `api/`, and doesn't know `ChangeAspects`. It is also what a
  command input, a custom property's definition and a schema in a file are made of.

## The design

### 1. One new bit: `kOtherAspect`

- `inline constexpr ChangeAspects kOtherAspect = 1u << 14;` in `api/change_bus.h`, beside `kDrivenAspect`.
- **Meaning:** stored data of the owner changed that is none of the `InvalidateKinds`, and that no coredcc
  capability is made from: not `Spatial`, `RenderGeometry` or `Transformable`, and nothing the scene
  evaluator reads. A name, a lock, a custom property, a material's roughness.
- **Why a bit and not zero aspects:** a kernel that follows a block with every aspect (the default) reads
  anything, a name included, and has to run again. It shares the bit; a kernel that follows only Positions
  doesn't.
- **A change of meaning is breaking.** Moving a member from `kOtherAspect` to a finer bit later would stop
  the kernels that follow `kOtherAspect` alone. So finer bits are added beside it (a member then posts
  both), never in place of it.

### 2. The member says: `ApiMember::posts`

- `ApiMember &posts(ChangeAspects aspects)` and `ChangeAspects postedAspects() const`, default
  `kAllAspects`. Set while the struct is built, as `update` and `undoHandler` are.
- **This is on the member, not on the `PropertyDef`,** where the strategy's one line put it. Why:
  - `PropertyDef` can't grow, and a `uint32_t` has no free padding promised there.
  - `props/` would have to learn a type of `api/`.
  - A def is saved in files (custom definitions, schemas) and describes command inputs. What a write posts
    is neither.
  - The hooks of the same kind already live on `ApiMember`.
- **What it costs a kit:** `.posts(kOtherAspect)` on the `ApiMember&` that `add`, `addField`,
  `addPointer` and `addCollection` already return.
- **A dynamic member** (`MemberDynamicFn`) posts what the member says: the hook patches a copy of the def,
  and the aspects aren't in the def.
- **Zero is allowed** and means what it means to `invalidateData(None)` today: listeners are called with no
  aspect. coredcc tags nothing with it.

### 3. The two write paths post what the member says

- `api/resolve_write.cc:198`: `notify(rp.canonical.owner, m.name(), m.postedAspects())`.
- `command/set_property.cc:297`: the same with `rp.member`.
- **A write below a member** (a component `location[0]`, a field of a struct value, an item of a list)
  resolves to that member and posts its aspects.
- **A member of a struct reached through a pointer or a collection** (an attachment's data struct, a
  custom property's slot) is its own `ApiMember` and says for itself. The owner posted stays the block.
- **A member's `update` hook that posts again** posts what its author writes there. coredcc has one
  (custom properties, §4).

### 4. The direct `notify` calls

Each call stays as it is unless the table says otherwise. "All" is right wherever the evaluator or a
capability reads what changed, and wherever the caller can't know.

| Call | What changed | Posts after this plan |
|---|---|---|
| `command/block_edits.cc:113` | a block's name | `kOtherAspect` |
| the `name` member (`scene/object_struct.cc:75`) | the same, through the datapath | `kOtherAspect` |
| `scene/object.cc:573` and the `locks` member | an object's locks | `kOtherAspect` |
| `scene/custom/api.cc:279` (the `update` hook), and its `value` member | a custom property's value | `kOtherAspect` |
| `scene/custom/data.cc:474` | custom properties added, removed, renamed, redefined | `kOtherAspect` |
| `scene/custom/data.cc:472` | the custom-properties attachment came or went | all |
| `scene/object.cc:517`, `555`, `592` | an object's transform, flags, parent | all |
| `command/attachment_commands.cc:153-156` | an attachment added, removed, reordered | all |
| `scene/active_attributes.cc:203-227` | an active attribute | all (row 12d's plan decides) |
| `command/block_edits.cc:194` | a block's references | all |
| `scene/membership_commands.cc:216` | a scene's or a collection's members | all |
| `drive/commands.cc:139`, `graph/def.cc:516` | a driver list, a graph definition | all |
| `api/library_io.cc:22`, `command/block_snapshot.cc:344`, `bind/scene_facades.cc:285` | a block loaded, restored, or written by a facade | all |
| `scene/evaluator.cc:858` | the evaluated scene | all |

- **Why so few:** a wrong tag gives stale results with no error. Names, locks and custom properties are the
  ones written often that the evaluator provably doesn't read (§5's test).
- **Attachments' members** need no rule of their own: an attachment type's data struct is an `ApiStruct`,
  and each member says for itself. A kit's material slot posts all until the kit tags it.

### 5. The scene evaluator goes by the aspects

- **The rule:** a block's change is ignored when no coredcc bit but `kOtherAspect` is set:
  `(aspects & 0xFFFF & ~kOtherAspect) == 0`. No bounds dropped, nothing marked dirty, no `Spatial`
  looked up again. Anything else is handled as now.
- **This also ignores a change that has only client bits, or none.** Today those mark the block dirty. A
  host that posts only its own bit is saying no coredcc aspect changed; neither host posts one today.
- **The safety test,** which is what makes a tag trustworthy:
  - For every member of every struct coredcc registers whose `postedAspects()` isn't all: build a scene that
    uses it, write the member, evaluate incrementally, and compare the whole output (worlds, bounds,
    visibility, order) with a full pass on a second evaluator. The test walks the registry, so a member
    tagged later is covered without editing it.
  - The same for the direct calls of §4 that change: rename, locks, each custom-property edit.
  - Run with a data block shared by several objects, and with a driven object.

### 6. Scripts

- **A script-defined property is a custom property,** and those post `kOtherAspect` (§4). A script can't
  add members to a block's struct (`registerForeignObjectType` makes a struct with no members of its own),
  so there is nothing else for a script to tag.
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
| W0 | A benchmark and counters of the waste: rows in `tests/bench/bench_scene.cc` (see "What to measure"). No library change. | pre-commit |
| W1 | `kOtherAspect`, `ApiMember::posts`, the two write paths. No member is tagged, so nothing behaves differently. | pre-commit |
| W2 | The evaluator's rule (§5) and its safety test, run over an empty set of tags plus a test-only tagged member. | pre-commit, clang-debug |
| W3 | The tags of §4, the script constants (§6), the documents. | all four presets |

- W1 to W3 are one branch and one review. W0 goes first and alone, because its numbers decide whether the
  rest is worth building.

## What to measure

- **W0, before any change,** with `node tools/bench.mjs scene`:
  - A scene of 10,000 objects, 1,000 of them sharing one data block whose bounds cost a known amount (the
    bench's shape type with a counter and a loop).
  - Per write, then one evaluation: rename an object; set a custom property on an object; set a custom
    property on the shared data block; set a lock.
  - Recorded: time per write-and-evaluate, bounds calls, `Spatial` lookups, objects evaluated, and runs of a
    kernel that follows the data block with Positions only and of one that follows everything.
- **The bar to go on:** the counters are the criterion, since times depend on what a host's bounds cost.
  Go on if a non-geometry write on the shared data block makes at least one bounds call or `Spatial`
  lookup that W2 would remove. If it makes none (the evaluator already keeps them some other way), stop and
  report: the plan would then save only kernel runs, and no kernel asks for fewer aspects yet.
- **After W3:** the same rows. Expected: zero bounds calls, zero lookups and zero objects evaluated for the
  four writes; the Positions-only kernel doesn't run; the follow-everything kernel runs once per write.
- **Not slower:** the geometry rows of `bench_scene` and `bench_tool_drag`, within noise of before.

## Claims this plan depends on

1. **The two write paths are the only ones.** Every datapath write to a member posts through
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
11. **The waste is real** (W0 measures it; the pressure test may measure it first).
12. **Undo and redo of a tagged write post no less than the write did,** and at worst everything (a
    snapshot restore).

## Open questions for the owner

1. **On the member, not the def** (§2). The strategy says "a property def says". Recommended: the member,
   for the four reasons there.
2. **One bit now** (`kOtherAspect`, bit 14), finer ones later beside it. The alternative is to design the
   finer set now (transform, visibility, name), which needs kernels that would use them, and there are none.
3. **Only names, locks and custom properties are tagged in coredcc** (§4). Active attributes wait for row
   12d's plan; attachments' members are the kits' to tag.
4. **The evaluator ignores a change with only client bits** (§5). The cautious alternative is to ignore
   only `kOtherAspect` exactly and keep marking the block dirty for a client bit.

## Pressure test

Not yet run.

## Results

Not yet built.
