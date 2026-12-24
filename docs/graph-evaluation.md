# Graph evaluation

How `GraphInstance` decides what to run, why, and what it costs. The rules a host must follow (what to notify, the
Busy list, kinds, conversions) are in [embedding.md](embedding.md), "Graphs". The design is
[the P5 plan](plans/2026-11-24-p5-graph.md); the code is `source/coredcc/graph/`.

## Pull and traces
- Nothing is pushed. An instance pulls the sockets it is asked for, and a def keeps no list of its instances.
- Each run of a node records a trace: its `paramVersion`, its node type's registration stamp, and for each input the
  resolved source. The source is a kernel's output (child frame serial, node, output), a literal, an external input or
  an error, with the conversions crossed and the source's `changedAt`. Also recorded: block dependencies and each
  `queryBlock` answer.
- A node runs if it has no trace, or any recorded entry differs now. Entries are compared for equality, never with `<`.
- The resolved source is compared, not only the stamps on the path. Removing an interface output, changing an
  interface type, or registering a conversion or node type late changes what an input resolves to without moving a
  stamp on its path. In the plan's model, stamps alone missed 17 of 300 runs; the recorded source missed none.
- Each literal has its own version, so editing one reruns only what reads it.
- Early cutoff: an output's `changedAt` moves only when its value differs, or it enters or leaves error, or its error
  changes.
- A failed node's outputs are in error, and `value()` is null. `lastGood()` keeps the old value for display only.
  A failed node isn't run again until its trace differs or `retry()`. Cancelled results are never kept.
- Every version comes from `Runtime::nextVersion()`. Undo and redo stamp fresh versions and never restore old ones, so
  equal versions mean the same state.

## Passes and keys
- Calls share a pass keyed by (`Runtime::lastEdit()`, the Library's epoch, the instance's own edit count), sampled when
  `evaluate` starts. Calls with the same key share its results: 10,000 calls cost one walk.
- `setInput` and `retry` move the instance's own count, not the Runtime's.

## Block dependencies
- A dependency records the canonical BlockId, its handle, its state, `stateChanges()` and the block's version. So a
  block that is absent then present, destroyed and recreated under its id, or destroyed and restored between pulls, is
  seen.
- `GraphSystem` keeps the versions. A ChangeBus listener stamps a block on `notify`; `notifyAll` stamps every block.
- `setValue` notifies before the member's `update` hook, so a hook that pulls sees the new value.
- `notify` takes `ChangeAspects`. A kernel that used `useBlock(id, aspects)` runs only when one of those aspects
  moved. A datapath member write carries all aspects, and nothing maps a member to aspects yet.

## Incremental evaluation
- An instance avoids a full walk with a journal of edit notes (`GraphEditNote`, a ring of 4096 in `GraphSystem`)
  and lists of what each input reads (`graph/dependents.h`): kernels by block, frames by def.
- The journal holds notes, not versions. Traces and early cutoff still decide what runs. A wrong note can only make an
  instance look at too little, so anything not known to be local falls back to a full walk.
- Links are local only while no reachable def has interior sockets. `graph.output` nodes coming or going, and node
  removals, force a full walk.
- Rule: what a block answers to `queryBlock` changes only with a notification of that block, or a move of the
  Library's epoch.
- `setIncremental(false)` forces the full walk. A different answer from the incremental one means a notification is
  missing.
- Prepared sockets (interior sockets an overridden link uses) are not seen by `forget` or `value(path)`.

## Cycles and recursion
- Each def has reach tables: for each interface output, the interface inputs it depends on. They are cached by the
  content versions of the defs below, so nested groups cost a table each, not an expansion. A def keeps up to 256
  tables, one per set of interior keys.
- `link` refuses a cycle within a def, treating plain nodes as all-inputs-to-all-outputs and groups by their reach
  tables. `setGroup` refuses recursion. The evaluator checks neither, since undo, remap and load bypass them.
- The evaluator runs Tarjan's algorithm over socket vertices, pass-through sockets (group outputs, interface inputs)
  included, so a cycle with no kernel in it is found. Every vertex on a cycle fails. The origin is the smallest
  (path, node, socket) in the component, and the message names at most 8 members, so neither depends on where the pull
  started.
- A node visits all its inputs even after one fails, so the set of failing sockets doesn't depend on order.
- A group whose def is among its ancestors fails as recursive.
- Budget: `maxFrames` child frames per root instance (`GraphInstance::kDefaultMaxFrames`, 262,144). Past it the whole
  `evaluate` fails with OutOfRange. Frames live on an explicit stack, so depth costs no native stack. A chain of defs
  that each hold two of the next hits the budget rather than doubling forever.

## Foreach
- A `graph.foreach` element is a frame of the same evaluator, walked as a pass of its own inside the outer walk.
- Admission: the first `maxCached` keys in table order (node param, default 4096) have cached state. The rest share one
  reused transient state. There is no LRU: a table-order scan over an LRU smaller than the table hits nothing.
- Two levels of staleness. (1) If the table, each broadcast input's source, the content version and serial of each def
  inside, and the block dependencies the elements recorded have not moved, no element is visited. (2) Otherwise each
  cached element is verified by its own trace, and each transient one runs again.
- An absent key is evicted after a successful run, not before. A failed run keeps the caches, except that states of
  absent keys are dropped once there are more than twice `maxCached`, so a table that always fails can't grow forever.
- Results don't depend on what is cached: each element has its own `maxFrames` budget.

## Interior sockets
- A group's socket key `@<node path>.<socket>` (`@7.value`, `@3/7.value`) is an interior socket. As an output it reads
  that socket. As an input it replaces the interior input's link or literal, for that group node only.
- Cycle checks extend the reach tables by the keys a group uses, and the evaluator does the same per frame.
- Of several links that replace one input, the outermost counts. A group's input may be its own source (a cycle of one).
- Only the direct API takes them. Undoable edits refuse them (InvalidArgument), and so do user defs in commands.

## Enum sockets
- The value of an enum socket is a String that holds the key of an item, such as `LEFT`. There is no value type of its
  own, so the evaluator, its traces and the structure key treat it as text. The key never depends on the order of the
  items or on their numbers.
- They were rejected at first, for two reasons that have answers (2026-12-24,
  [the plan](plans/2026-12-24-enum-sockets.md)):
  - *A socket has no place for items.* The items belong to the socket's type (`SocketTypeRegistry::addEnumType`).
  - *A link between two enums would have to compare them.* The items are compared once, when a type is registered again
    under its name. A link compares the two types by address.
- A socket's type decides which texts fit. A kernel's output, an instance's input and a foreach column are checked where
  they are set, and a wrong key is an error that lists the keys.
- A table column has no socket type, so an enum's column is text. It feeds an enum input if each value is a key of it.

## Payloads, pins and ids
- `GraphValue` holds up to 16 doubles inline (136 bytes). A Mat4 `PropValue` copy allocates: 120 ns against 3.5 ns for
  an inline value, Release.
- An aliasing payload (`makeAlias`) holds views and a Host `LibraryPin` per aliased block. `get()` is null once the
  Library is gone or the block is no longer Live or InHistory. `mutate()` is null, since it would hand out the original
  data. Two aliasing payloads are equal only if they are the same object, because both may read memory edited in between.
- An instance whose aliasing payload aliases the block that owns the instance pins itself and is never collected. The
  client must `clear()` the instance.
- Evaluation holds a no-collect scope and Host pins on the def blocks it visits, so a native destroy in a kernel can't
  free a def being walked.
- A graph edit takes History pins on every block that a removed, added or replaced ref names, until the command is
  discarded.
- Node, link and interface-socket ids are random 52-bit integers from the Runtime's GUID source, retried on a collision
  inside the def. A counter would roll back on load, and a reused id would make an old StableRef name another node. 52
  bits fit a JS number.
- Interface ids are unique across defs. Repointing a group at an unrelated def can't reconnect links by accident;
  repointing it at a copy does.

## Rejected
- A def-to-instances list with an `updateGeneration`, for push. Pulling with traces needs neither.
- An LRU for foreach (above).
- Parallel evaluation in v1: serial, on the main thread. A later version would need atomic payload counts, releases
  queued to the main thread and per-node error slots; the API would not change.
- Content-addressed caches, from UberTopo's survey: out of scope.
- `setOverride`: cut, since interior sockets cover the scene evaluator's need.
- Staleness by stamps on the path alone (see "Pull and traces").

## Measured
Recorded 2026-11-25: native-clang RelWithDebInfo, Core Ultra 9 386H, code of `80c9e6a`, best time, 10,000 nodes or
elements unless it says otherwise. The target is for one edit.

| Case | ms | Target |
|---|---|---|
| chain, unchanged | 0.0001 | 0.001 |
| chain, an edit at its end | 0.0006 | 2 |
| tree, unchanged, or a leaf's block by handles | 0.19 | 2 |
| tree, a leaf's block by paths | 0.42 | 2 |
| 100 blocks of 1 to 73 nodes | 0.30 | 2 |
| another graph's edit | 0.19 | 2 |
| tree, everything verified (`Runtime::touch`) | 2.8 | 2, missed |
| chain, everything verified | 3.7 | 2, missed |
| structural edit (a leaf put under the root) | 7.2 | 2, missed |
| chain, full evaluation | 8.3 | |
| tree of 100,000: full, a leaf's block, everything verified | 111, 4.8, 57 | |
| 1,000 instances of a 100-node group: full, an edit elsewhere | 39, 24 | |
| foreach, cached: full, one element, an edit elsewhere | 38, 0.21, 0.0006 | |

- Edits that the journal follows meet the target. A full walk (after a plain `touch`, or an epoch move) and a structural
  edit do not.
- `node tools/bench.mjs graph` builds and runs the benchmark (`tests/bench/bench_graph.cc`).

## Tests
- `test_graph_random`, `test_graph_foreach_random` and `test_graph_interior_random`: random edits checked against a
  naive evaluator in the test (`naive_eval.h`) that shares no code with the engine. The runs are checked exactly: a
  kernel runs if and only if what it recorded reading moved.

## Not built
- `Pending`: a kernel that can't answer yet would return a Pending status and be retried by
  `GraphInstance::retry(NodePath)`. There is no such StatusCode.
- Incremental topology when the structure changes (the plan's M7): deferred to the scene evaluator.
- Inputs pulled only when needed, such as a switch: no date.
- Script instances have no monitor, so they report no progress. A time limit is their only stop.
