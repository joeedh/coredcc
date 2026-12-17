# What is wrong in a graph, without evaluating it

Status: plan, not pressure-tested, not built (2026-12-16). The coredcc planner's own suggestion: no host has asked for
it. It serves two readers that don't exist yet: UberTopo's planned bridge, which reads compiled graphs one definition
at a time (`C:\dev\forgedcc\docs\research\2026-12-16-repository-boundaries.md` §3, "How a coredcc graph reaches
UberTopo's evaluator"), and a node editor that marks what is wrong in a graph without choosing roots.

## Goal and non-goals

- **Goal 1:** `graphProblems(def)` lists what is wrong in one `GraphDef`, of any kind, by node, link and socket id:
  nodes of unknown type or of another kind, group nodes whose def is missing, of another kind or contains this def,
  and inputs on a cycle. It doesn't evaluate, flatten or expand groups.
- **Goal 2:** its cycles are the ones `linkAll` refuses, computed by the same code (`cycles.cc`), and tests hold it to
  `flattenGraph`, and through it to the evaluator.
- **Goal 3:** `GraphDef::topology()` is tested properly on a def of a compiled kind, since the bridge reads defs
  through it.
- **Not in this plan:**
  - Refusing anything new in `insertLink`, `restoreNode`, `restoreRef` or `readGraphDef` (§6 says why).
  - A depth limit on nested groups (§1 says why).
  - Interior links (`graph/interior.h`) as a problem. They are valid in every kind. The bridge may refuse them
    itself: `GraphTopology::Group::interior` lists them.
  - What the evaluator or `flattenGraph` fails on while converting values (a socket type that isn't registered, a
    constant whose conversion fails), and the group budget (`TooManyGroups`). They belong to expanding and
    converting, which a direct reader does its own way.
  - Links that don't work. `GraphDef::diagnostics()` already lists them; `graphProblems` doesn't repeat them.
  - Scripts, commands and the test app (§7).
  - Any change to forgedcc or UberTopo.

## What exists

Read for this plan: every file cited below, at the lines cited. Not read: what "Not checked" lists.

### What lets a wrong graph in

- **`insertLink`** checks that both nodes exist, the id, that the input is free, and the interior-link limit
  (`graph/def_edit.cc:701-727`). It doesn't check sockets, types or cycles (`graph/def.h:563-565`). The class comment
  says why: "instances check for cycles too, so a wrong graph gives errors and no more" (`def.h:357-361`).
- **`insertNode`** refuses a type of another kind and a group of another kind, and checks recursion
  (`def_edit.cc:150-163`). **`restoreNode`** checks neither (`def_edit.cc:165-253`), nor does `restoreRef`.
  A node of unknown type is taken by both (`def_edit.cc:153-155`).
- **`setGroup`** refuses a def of another kind and one that would contain this def (`def_edit.cc:537-552`), using
  `checkRecursion` (`graph/cycles.cc:390-416`).
- **`readGraphDef`** checks ids, one link per input, links between nodes that exist, one `graph.output` and unique
  names. "Cycles and recursions aren't: the evaluator reports them. Kinds aren't either" (`graph/def_io.h:26-36`).
- **A checked edit can make a cycle too.** An edit inside a group's def can create a cycle in a def that uses it:
  "It is allowed, and the evaluator reports it" (`docs/plans/2026-11-24-p5-graph.md:247-248`). `link`'s cycle search
  walks only its own def (`cycles.cc:205-221`). So no refusal at `insertLink` or at load could keep cycles out.
- **A type registered after its node was pasted** can be of another kind than the def (A6 plan,
  `docs/plans/2026-12-13-a6-compiled-graphs.md:110-112`).

### Kinds

- A def has one kind; it takes nodes of that kind and `graph.input`, `graph.output`, `graph.group`
  (`graph/kind.h:21-32`). `ofEveryKind` is exactly those three roles, so `graph.foreach` is evaluated only
  (`graph/node_type.cc:76-84`; `tests/graph/test_graph_kinds.cc:298`).
- A def of a kind that isn't registered counts as compiled (`kind.h:30-31`). The constructor doesn't check the kind
  (`def.h:374-375`).

### Who reports what today

- **The evaluator** fails a node of unknown type (`NodeTypeRegistry::unknown`, NotFound) and a node of a compiled
  type (FailedPrecondition) (`graph/evaluator.cc:854-866`). Its `checkGroup` fails a group with no def or a missing
  one (NotFound), a def of a compiled kind, a def among the frame's ancestors ("the graph contains itself"), and
  nesting past `kMaxGraphDepth` = 64 (`graph/frame.cc:236-257`, `graph/evaluator.h:57`). A foreach node goes
  through the same `checkGroup` (`graph/foreach.cc:155`). It never runs on a compiled def.
- **`flattenGraph`** mirrors the evaluator rule for rule (`graph/flat.cc:1-5`):
  - Roots are kernel, foreach or `graph.output` nodes of the def; group and input nodes are InvalidArgument
    (`flat.cc:138-157`, `graph/flat.h:418-433`).
  - A group is checked only when something reads one of its outputs: `child` is called from `feed`
    (`flat.cc:318-344`, `:445-487`). An unread group node is never checked.
  - `checkGroup` (`flat.cc:278-314`): GroupMissing, GroupKind against the *root* def's kind (`:290`),
    GroupRecursive by the frame chain (`:301-305`), GroupTooDeep (`:307`).
  - Inputs of a node of unknown type aren't followed (`flat.cc:543`, `n.type &&`), so "a cycle through it isn't one
    to the evaluator" (A6 plan, `:736-737`).
  - Marks, not errors: `unknownType`, and `otherKind` = `!type->belongsTo(root kind)` (`flat.cc:866`).
  - A foreach node is an error, Unsupported (`flat.cc:889-896`).
  - Past `maxFrames` (262,144 by default, `graph/instance.h:180`) the view is one `TooManyGroups` error and nothing
    else (`flat.h:215-219`). Groups are expanded per path, so a def used twice at each of 18 levels is over it.
  - **The view keeps ids and paths.** `FlatNode::at` and `FlatError::at` are `NodePath`s of node ids
    (`flat.h:172-173`, `:224-227`). Only the structure key leaves them out (`flat.h:318`). It has no link ids, no
    group nodes and no `graph.input` nodes (`flat.h:42-43`).
- **`GraphDef::diagnostics()`** lists links that name a missing socket, have a socket type that isn't registered, or
  have no conversion (`graph/def.cc:354-401`). Cached by topology serial (`def.cc:358-361`).
- **forgedcc's shading-network compiler** flattens from the one active output (`C:\dev\forgedcc\source\forgedcc\
  render\network\compile.cc:92-93`), refuses a view with any error (`:51-53`), and refuses `unknownType` and
  `otherKind` nodes (`:54-61`). That is the right scope for a compile: only what the drawn output reaches. It needs
  nothing more.
- **UberTopo** has no code that reads a `GraphDef` (a grep of `C:\dev\UberTopo\source` for `GraphDef`,
  `topology()` and `flattenGraph` finds nothing).

### The cycle code

`cycles.cc` says "Nothing here recurses natively: defs may nest deeply" (`:1-2`). It has two cycle searches:

- **`CycleWalk`** (`:27-201`), for `link`: walks from both ends of one new link (`wouldCycle`, `:205-221`).
- **`Dependencies`** (`:229-370`), for `linkAll`: one vertex per input socket of the def's topology and one per node.
  - A one-step node (Kernel or Foreach, `graph/node_type.h:92-95`) depends on all its inputs (`:240-245`). A node of
    unknown type has role Kernel in the topology (`graph/topology.cc:141`), so it counts as one step.
  - An input linked from a group depends, through the group def's reach table (`graphReach`, with the interior keys
    the node uses), on the group node's inputs (`:322-341`). A group with no live def adds nothing (`:328-332`). Its
    def's kind isn't looked at.
  - `cyclic()` is Tarjan's algorithm on an explicit stack and returns whether each vertex is on a cycle, a vertex
    with an edge to itself included (`:258-311`). `findCycle` maps a link's input to its vertex (`:374-386`).
- **Reach tables** (`graph/reach.cc`) don't recurse natively either (`:1`). A group whose def is already on the
  builder's stack gets no table, so it adds no edges (`:77-78`).
- **Both are held to the expanded graph.** `test_graph_interior_random` checks, against a naive evaluator of the
  expanded graph, that `link` refuses a link exactly when it makes a cycle there, and that `linkAll` succeeds only if
  no cycle results and is refused only if forcing the links in makes one (`tests/graph/test_graph_interior_random.cc:
  1-5`, `:296-311`, `:478-516`). Its world has one typed node type and no kinds.
- **They disagree with the evaluator on a node of unknown type:** `link` and `linkAll` refuse a cycle through one;
  the evaluator doesn't see a cycle there.

### Topology on a compiled kind

- `GraphTopology::build` reads no kind (`topology.cc:123-195`; the file never mentions kinds). A node with no
  outputs has `outCount` 0; groups and foreach nodes both get a `Group` entry (`hasGroup`, `topology.cc:159-170`).
- The only test on a compiled def is that `topology()` isn't null and `diagnostics()` is empty
  (`tests/graph/test_graph_kinds.cc:306-310`).

### Scripts

- `graphDiagnostics(ctx, path)` gives `diagnostics()` as JSON (`source/coredcc/bind/graph_facades.cc:631-649`), and a
  link's `error` member reads one entry (`graph/api.cc:506-512`). Nothing gives scripts `flattenGraph`.

## The design

### 1. What it covers

`graphProblems(def)` looks at one def. It reads the topology of the defs its groups reach, and the reach tables
`link` uses, but it reports only what is in `def`: each problem names a node of `def`, and an input of it for a
cycle. To check everything a def uses, check each def it reaches; `docs/embedding.md` gets the loop, a walk over
`topology()->groups` and `groupTarget` with a seen set and an explicit stack.

| Problem | Of | When |
|---|---|---|
| `UnknownType` | a node | its type isn't registered (`!node.type()`) |
| `OtherKind` | a node | its type doesn't belong to `def.kind()` (`!type->belongsTo(kind)`); a foreach in a compiled def is one |
| `GroupMissing` | a group or foreach node | no def set, or its block isn't a Live graph (`groupTarget` is null) |
| `GroupKind` | a group or foreach node | its def's kind isn't `def.kind()` |
| `GroupRecursive` | a group or foreach node | its def is `def`, or reaches `def` through group nodes |
| `Cycle` | an input of a node | it is on a cycle, as `linkAll` finds cycles in `def` |

- **Per def, not per path.** `flattenGraph` reports a problem of a nested def once per path that reads it, and only
  if it is read. `graphProblems` reports it once, in the def it is in, read or not. That is what both readers want:
  the bridge translates each def once, and an editor shows one def.
- **Recursion is reported in every def on the loop.** For A → B → A, A's list has A's group node and B's has B's.
  For A → B → B, only B's list has it: A doesn't contain itself, and a reader of A meets it when it checks B.
- **Cycles follow `linkAll`:** a node of unknown type depends on all its inputs, a group goes through its def's
  reach table whatever the def's kind, and a group that recurses adds what the reach table gives. So where the
  evaluator would fail a node of unknown type or a group, `graphProblems` may report a cycle as well. Where a def
  and the defs it reaches have no other problem, its cycles are the evaluator's (§2).
- **Left out: nesting depth.** The evaluator's limit of 64 applies along what a pull reads, so a static depth would
  flag graphs that evaluate. A reader that walks groups knows its depth as it goes, and a host that flattens gets
  GroupTooDeep from `flattenGraph`.
- **Left out: foreach.** In a compiled def a foreach node is `OtherKind`. In an evaluated def it is valid; its def
  gets the group checks above, as the evaluator gives it.

### 2. How it agrees with what exists

- **Cycles share code with `linkAll`.** `Dependencies` moves from `cycles.cc`'s anonymous namespace to an internal
  header, `graph/dependencies.h` (internal to `graph/`, as `evaluator.h` is). `cyclic()` becomes `components()`,
  which gives each vertex its strongly connected component, or -1 if it is on no cycle; `findCycle` tests `>= 0`.
  `graphProblems` reads the input vertices. One cycle algorithm, already held to the expanded graph by
  `test_graph_interior_random`.
- **Group messages share code with `flattenGraph`.** The two checks of `flat.cc`'s `checkGroup` that don't need
  frames (missing, kind) move into one function that both call. Recursion and depth stay in `flat.cc`. The
  messages are the evaluator's, which `test_graph_flat_random` already compares.
- **Recursion is a walk over defs, iterative,** in the style of `checkRecursion`: from `def`, collect the defs its
  groups reach and their group edges, then walk the edges backward from `def`. A group node of `def` is recursive if
  its def is among those that reach `def`. Linear in the group nodes of the defs reached.
- **Tests hold it to `flattenGraph`** (stage 3). `test_graph_flat_random` already flattens each def from every node
  that can be a root (`tests/graph/test_graph_flat_random.cc:351-366`), so every kernel node of the root def is in
  the view. On that view:
  1. A root-level node (no groups in its path) has `unknownType` exactly when `graphProblems` has `UnknownType` for
     it. The same for `otherKind` and `OtherKind`.
  2. A root-level node with `cycle >= 0` has an input with a `Cycle` problem.
  3. A `Cycle` error whose `at` is root-level names an input with a `Cycle` problem.
  4. A group error at a path whose last group node `g` is in def D (D the root for a root-level `at`) is a problem of
     the same kind for `g` in `graphProblems(D)`, with the same status.
  5. Where `graphProblems` of the root def and of every def it reaches lists nothing but cycles: (2) holds both ways
     for kernel nodes, and the view has a Cycle error exactly when some list has a Cycle problem.
  - It counts how often each relation was met, and fails if (2), (3), (4) or (5) never were.
- **And to the naive evaluator** in `test_graph_interior_random`: after every edit, some def reachable from the edited
  one has a `Cycle` problem exactly when `Naive(d).hasCycle()`. Its world has no unknown types, kinds or recursion,
  so the two must agree.

### 3. Its form

```cpp
// graph/check.h
struct GraphProblem {
  enum class Kind : uint8_t { UnknownType, OtherKind, GroupMissing, GroupKind, GroupRecursive, Cycle };
  Kind kind = Kind::UnknownType;
  NodeId node;
  /** Cycle: the input's key (an interior key for a group's interior input), and the link into it. */
  litestl::util::string socket;
  LinkId link;
  /** Cycle: which cycle of this def, 0 up, numbered by its first input in the order below. */
  int cycle = -1;
  Status status;
};

/** What is wrong in `def`, in node order; per node its own problems, then its inputs on a cycle in the type's
 * order. Computed on each call. */
litestl::util::Vector<GraphProblem> graphProblems(const GraphDef &def);
```

- **A list by id, not a `Status`.** An editor marks nodes, links and sockets; a reader that wants to refuse takes
  the first entry's status.
- **The statuses:** UnknownType, `NodeTypeRegistry::unknown(name)` (NotFound, with suggestions), as the evaluator
  gives it. OtherKind, FailedPrecondition, worded as `def_edit.cc`'s `checkKind` ("node type 'x' is of kind 'a', and
  the graph is of kind 'b'"). The group kinds, the evaluator's messages (§2). Cycle, FailedPrecondition, "input 'a'
  of node N is on a cycle".
- **A cyclic input always has a link.** Within one def an input vertex has an edge only from its link
  (`Dependencies`'s constructor), so `link` is never null for a Cycle.
- **The order depends on the def alone:** node order, then the topology's input order. Not on hash maps.
- **Not cached.** It costs one pass over the def's nodes and inputs, the reach tables of its groups (cached by
  `graphReach`), and the walk over the defs it reaches. An editor calls it after an edit, the bridge once per
  translation. `diagnostics()` is cached because a link's `error` member asks for one entry at a time; nothing asks
  for one problem at a time. A cache would need a key that covers other defs (recursion, reach tables), which
  `GraphPassKey` gives, and a member of `GraphDef`. If an editor shows a cost, add one then.
- **Where:** `graph/check.h` and `graph/check.cc`, about 200 lines; `graph/dependencies.h`, the class moved
  from `cycles.cc`. `def.h` (26 KB) and `def_edit.cc` (32 KB) don't grow beyond doc comments.

### 4. For every def

`graphProblems` takes a def of any kind. The rules don't depend on the kind but through `belongsTo` and the group
kind check. For an evaluated def it is redundant with the evaluator but useful to an editor, and it costs nothing
to allow. The doc comment says that for an evaluated def the evaluator stays the authority.

### 5. Nothing new without a Library

A def without a Library can't point a group at a def (`restoreNode` refuses references without one,
`def_edit.cc:192-195`), so each of its group nodes is GroupMissing, "the group has no graph". That is the
evaluator's answer too. Its cycles and node checks work as for any def.

### 6. `insertLink` and loading keep refusing nothing new

- **A file from another build has to load.** It may hold node types and kinds this build doesn't know, and must be
  saved back as it was (`def_io.h:19-22`).
- **Undo puts back what was there** (`restoreNode`, `restoreRef`), checked or not.
- **Refusing at `insertLink` wouldn't make "no cycles" true:** an ordinary, checked `link` inside a group's def can
  close a cycle in every def that uses it (What exists). The check has to run on the result anyway.
- **It would cost:** a cycle search per inserted link makes pasting and reading O(n²), where `linkAll` searches once.
- **The evaluated kind relies on "errors and no more"** (`def.h:360-361`); a refusal would change what loads.

### 7. Scripts and commands: later

No script or command needs it now, and the test app has no editor that would mark problems. When one does, a facade
`graphProblems(ctx, path)` beside `graphDiagnostics` (`bind/graph_facades.cc:631`) gives the list as JSON, with the
`wasm-st-debug` gate. It is about 30 lines and doesn't change §3. Commands edit graphs and don't need it.

### 8. `topology()` on a compiled kind

The bridge reads each def through `topology()` (boundary report §3). Stage 1 tests it on a def of a compiled kind and
on a def of a kind that isn't registered, with what the bridge will meet: a node type with no outputs, a group with
an interface, an interior output, links from `graph.input`, a node of unknown type with its sockets as last known,
and when it is rebuilt. If any of it fails, stage 1 fixes it.

## Stages

| Stage | What | Gates |
|---|---|---|
| T1 | Tests of `topology()` on compiled kinds (§8); a sentence in `docs/embedding.md` that it works for any kind | pre-commit; `ci --only native-msvc-debug` |
| T2 | `Dependencies` to `graph/dependencies.h` with `components()`; the shared group messages; `graphProblems`; directed tests; docs | pre-commit; `ci --only native-msvc-debug` |
| T3 | The comparison with `flattenGraph` and the naive evaluator (§2); a growth test | pre-commit; `ci --only native-msvc-debug` |

T2 after T1; T3 after T2. No stage touches bindings, scripts or the test app, so none needs `wasm-st-debug`.
`node tools/gate.mjs pre-commit` and `node tools/gate.mjs ci --only native-msvc-debug` for each.

### T1 tests

A new `tests/graph/test_graph_kind_topology.cc` (`test_graph_kinds.cc` is 31 KB), with the kinds fixture of
`test_graph_kinds.cc`.

- **A compiled def:** `graph.input` → `shader.mix.a`; `shader.mix` → `shader.out.surface` (no outputs); a group node
  whose compiled def has an interface input and output and a `graph.output`; the group's output into a second mix;
  an interior output of the group (`@<mix inside>.value`) into a third.
  - Node count and order are node order; roles; `type` non-null; `find(id)` for each.
  - `shader.out`: `outCount` 0, `inCount` 1, its input's `fromNode` and `fromOutput` point at the mix.
  - The input fed by `graph.input` is in `fromInterface`, with the interface index as `fromOutput`.
  - The group: a `Group` entry with `targetInterface` equal to its def's `interfaceVersion()`; `interfaceIns` and
    `interfaceOuts` equal to the def's interface; one `Interior` entry, `found`, with its index after the interface
    outputs; the second mix's input reads it.
  - `outputNode` is the index of `graph.output`, or -1 without one.
  - `diagnostics()` is empty; `graphReach(def)` says the interface output depends on the interface input.
  - `link` refuses a link that closes a cycle through the group (InvalidArgument).
- **A def of a kind that isn't registered** (a standalone `GraphDef(&rt, &lib, {}, "late.kind")`), with a node of
  unknown type inserted with `NodeState::inputs` and `outputs`: its topology node has a null type, role Kernel, and
  those sockets, with their socket types found.
- **Rebuilding:** `setParam` and `setLiteral` keep the same topology object; `link` and `addInterface` on the group's
  def give a new one (the boundary report §7 relies on this).
- **Must fail without the change:** none; T1 changes no code. Every assertion should pass on master. One that fails
  is a defect, fixed in T1, with a `docs/debugging.md` entry.

### T2 tests

A new `tests/graph/test_graph_problems.cc`.

- **Clean:** the compiled def of T1, and an evaluated one, give an empty list.
- **UnknownType:** a node inserted with `late.unknown`, in a compiled def and in an evaluated one. Then register
  `late.unknown` with the compiled kind: the compiled def's entry is gone, and the evaluated def's becomes
  `OtherKind`.
- **OtherKind:** `restoreNode` of `math.float` into a compiled def, and of `shader.mix` into an evaluated one; a
  `graph.foreach` restored into a compiled def is `OtherKind`.
- **Groups**, on the graphs of `test_graph_flat_errors`'s `testGroupErrors` (`tests/graph/test_graph_flat_errors.cc:
  76-146`): no def, a deleted def, a def of another kind by `restoreRef`, and A ↔ B by `restoreRef`. Each in its own
  def's list, with the status `flattenGraph` gives. A's and B's lists both have recursion; `net`'s has none for
  `rec`. A → A, and A → B → B (only B's list). A group nobody reads, with a missing def: reported, and
  `flattenGraph` from every root has no error for it.
- **Cycles:**
  - Two kernel nodes linked both ways with `insertLink`: two Cycle entries, one `cycle` number, each with its link.
  - A cycle made by an ordinary `link` inside a group's def, in the def that uses it: reported there, and
    `flattenGraph` reports it too.
  - A cycle of one through a group's interior output (`@<input node>.#a` into `#a`).
  - A cycle through a node of unknown type: reported; `flattenGraph` reports none (the documented difference).
  - Two separate cycles, numbered 0 and 1 in node order.
- **Order:** one graph built twice with other ids gives the same kinds and sockets in the same order.
- **Deep:** a chain of 2,000 nested defs with a recursion at the bottom: the walk finishes and reports it (no native
  recursion).
- **Must fail without the change:** all of them (the API is new). Mutations, run by hand and recorded in the results:
  `Dependencies` skipping groups (the group cycle test fails); recursion found only for a def's own groups (A → B → A);
  GroupKind given as GroupMissing; cycles numbered in id order (the order test); `components()` not marking a vertex
  with an edge to itself (the cycle of one). Existing tests must still pass unchanged, `test_graph_links` and
  `test_graph_interior_random` included, which shows that moving `Dependencies` changed nothing for `linkAll`.
- **Docs:** `graph/check.h`'s doc comment; "Checking a graph without evaluating it" in `docs/embedding.md`, with the
  loop over reachable defs; `docs/modules.md`; a pointer from `def.h`'s class comment and `def_io.h`.

### T3 tests

- **`test_graph_flat_random`:** relations 1 to 5 of §2 on every view `compare` makes, with counts printed beside the
  existing totals. It must fail if, by mutation, `graphProblems` ignores groups in cycles, or ignores unknown types.
- **`test_graph_interior_random`:** after every edit, a Cycle problem in some def reachable from the edited one exactly
  when `Naive(d).hasCycle()`. It must fail if interior keys are ignored in `Dependencies`.
- **`test_graph_growth`:** `graphProblems` on a chain and on a wide def grows linearly, as the `linkAll` cases do.
- **Must fail without the change:** the relations are new; the mutations above must each make one fail.

## What hosts change

- **forgedcc:** nothing. Its compiler gets what it needs from `flattenGraph`, scoped to the drawn output.
- **UberTopo:** nothing now. When the bridge is built, it calls `graphProblems` on each def it translates and refuses
  on any entry; it still refuses interior links itself, if it wants to, and picks its own nesting limit.

## Claims this plan depends on

1. `insertLink` doesn't check sockets, types or cycles (`def_edit.cc:701-727`), and `readGraphDef` doesn't check
   cycles, recursion or kinds (`def_io.h:26-36`).
2. `restoreNode` and `restoreRef` check neither kinds nor recursion.
3. An ordinary `link` inside def T can make a cycle in a def that uses T, with no refusal.
4. `Dependencies` (`cycles.cc:229-370`) needs only public reads of the def (`topology()`, `groupTarget`,
   `interfaceSockets`, `graphReach`), so it can move to a header without friendship.
5. `cyclic()` marks exactly the vertices in a strongly connected component of more than one, or with an edge to
   itself; replacing it with component numbers changes no answer of `findCycle`.
6. In `Dependencies`, an input vertex has edges only from its own working link, so a cyclic input always has a link
   (`linkInto(key)` non-null).
7. `Dependencies` gives a node of unknown type edges to all its inputs, while the evaluator and `flattenGraph` don't
   follow them (`flat.cc:543`).
8. `Dependencies` goes through a group whose def is of another kind; the evaluator and `flattenGraph` fail it as
   GroupKind instead.
9. On a world with no unknown types, kinds or recursion, the cycles `Dependencies` finds in each reachable def are
   exactly the cycles of the expanded graph (what `test_graph_interior_random` already checks for `linkAll`).
10. Every cycle `flattenGraph` reports is found by `Dependencies` in some def the root reaches: in the root def if it
    has a root-level member.
11. `flattenGraph` from every node that can be a root has every kernel and foreach node of the root def in its view,
    at a root-level path, unless the view is `TooManyGroups`.
12. If `flattenGraph` reports GroupRecursive at a path whose last group node `g` is in def D, then `g`'s def reaches D.
13. `flattenGraph`'s GroupKind compares with the root's kind, and every def on a frame chain without an earlier
    GroupKind has the root's kind, so the per-def comparison gives the same answer.
14. `GraphTopology::build` reads no kind; a node type with no outputs gives `outCount` 0 and breaks no index.
15. `topology()` keeps its object through `setParam` and `setLiteral`, and rebuilds after `link` or a change of a
    group def's interface (`def.cc:672-709`).
16. `graph.foreach` belongs to the evaluated kind only, and the evaluator applies `checkGroup` to a foreach's def
    (`foreach.cc:155`).
17. `test_graph_flat_random`'s worlds produce root-level cycles, missing groups and unknown nodes often enough for
    the counts of §2 (A6 G4 reports 405 cycles, 332 group errors and 866 unknown nodes in the default run).
18. The walk over reachable defs can be done without native recursion and without a `Library` beyond what
    `groupTarget` uses.

## Open questions for the owner

1. **When to build T2 and T3.** No host has asked. *Recommendation:* build T1 now (cheap, and the bridge depends on
   it); build T2 and T3 when UberTopo schedules the bridge spike or an editor wants to mark problems, so that the
   first user shapes the details.
2. **Interior links in compiled kinds.** They are valid in every kind today, and the bridge would have to refuse
   them. *Recommendation:* leave them valid and out of `graphProblems`. Refusing them in compiled kinds would be a
   change of what `link` accepts, for a reader that doesn't exist yet.

## Not checked

- Nothing was built or run. The line numbers are from master at `06025b3`.
- That relation 5 of §2 holds on every random world: claims 9 and 10 are argued from the code, not run.
- How often `test_graph_flat_random`'s worlds meet a cyclic graph whose only problems are cycles (relation 5 needs
  some).
- The cost of `graphProblems` on large defs; only that it is linear by construction.
- `evaluator.cc`'s walk itself (its unknown-type rule is taken from the A6 results and `flat.cc`'s twin).
- UberTopo's design documents beyond the boundary report; whether its evaluator has a nesting limit.
- Whether an editor host (faberforge, forgedcc's UI) would rather have the list cached on the def.
