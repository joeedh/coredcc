# What is wrong in a graph, without evaluating it

Status: plan, pressure-tested once and made smaller (2026-12-16). Both stages built (2026-12-16): see "T1
results" and "T2 results" at the end. The coredcc planner's own suggestion: no host has asked for it. It serves two readers that don't exist yet: UberTopo's planned bridge, which reads compiled
graphs one definition at a time (`C:\dev\forgedcc\docs\research\2026-12-16-repository-boundaries.md` §3, "How a
coredcc graph reaches UberTopo's evaluator"), and a node editor that marks what is wrong in a graph without choosing
roots.

The first draft planned `graphProblems(def)`, one list of six kinds of problem. The pressure test found that five of
the six are a few lines over today's public API, and that the draft's tests claimed more than is true. The plan is
now the one thing a reader can't do today (find a def's cycles), a tested example of the rest, and the tests of
`topology()`. "Pressure test" at the end has the record.

## Goal and non-goals

- **Goal 1:** `GraphDef::topology()` is tested properly on a def of a compiled kind, since the bridge reads defs
  through it.
- **Goal 2:** `graphCycles(def)` lists the inputs of one def that are on a cycle, by node, socket and link id. They
  are the cycles `linkAll` refuses, found by the same code (`cycles.cc`). It doesn't evaluate, flatten or expand
  groups.
- **Goal 3:** `docs/embedding.md` shows how a reader that doesn't flatten checks a def: the five other checks (a node
  of unknown type or of another kind; a group whose def is missing, of another kind, or contains this def), each a
  few lines over public API, and `graphCycles`. A test runs the example as written.
- **Not in this plan:**
  - A `graphProblems` list in the library. It waits for its first reader, who decides what the draft couldn't: how
    many problems one node gets, whether a nested def's cycle counts in a def that cuts it (§2), and what order
    means. The example of goal 3 is its starting point.
  - Refusing anything new in `insertLink`, `restoreNode`, `restoreRef` or `readGraphDef` (§4 says why).
  - A depth limit on nested groups. The evaluator's limit of 64 applies along what a pull reads, so a static depth
    would flag graphs that evaluate. A reader that walks groups knows its depth as it goes.
  - Interior links (`graph/interior.h`) as a problem. They are valid in every kind. The bridge may refuse them
    itself: `GraphTopology::Group::interior` lists them.
  - What the evaluator or `flattenGraph` fails on while converting values, and the group budget (`TooManyGroups`).
  - Links that don't work. `GraphDef::diagnostics()` already lists them.
  - Scripts, commands and the test app (§5).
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
- **The evaluator's message for a node of a compiled type** is FailedPrecondition, "node type 'x' is of kind 'a',
  which is compiled, not evaluated" (`evaluator.cc:859-864`). `def_edit.cc`'s `checkKind`, which `insertNode` uses,
  is InvalidArgument with other words. They are two messages, not one.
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
  builder's stack gets no table, so it adds no edges (`:77-78`). A table made in a walk that met a recursion isn't
  cached: "with a recursion, it depends on where the walk started" (`reach.cc:223`).
- **`Dependencies` is in an anonymous namespace** and `findCycle` is private (`def.h:671`): a host can't ask for a
  def's cycles today. It can only try a `linkAll` and see it refused.
- **A group's interior inputs are in `linksIn()` order** in the topology (`topology.cc:99-103`), and `detachLink`
  removes by swapping in the last link (`def.cc:624-637`). So the topology's input order changes when a link is
  removed and made again, and can differ after undo or a save and load.
- **Both are held to the expanded graph, for links made while there is no cycle.** `test_graph_interior_random`
  checks, against a naive evaluator of the expanded graph, that `link` refuses a link exactly when it makes a cycle
  there, and that `linkAll` succeeds only if no cycle results and is refused only if forcing the links in makes one
  (`tests/graph/test_graph_interior_random.cc:1-5`, `:296-311`, `:478-516`). It checks only from a state with no
  cycle (`:394-396`, `:497`). Its world has one typed node type, no kinds and no recursion.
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

### 1. `graphCycles`

```cpp
// graph/cycles.h (new; cycles.cc has the code)
/** An input of a def that is on a cycle. */
struct GraphCycleInput {
  NodeId node;
  /** The input's key; an interior key for a group node's interior input. */
  litestl::util::string socket;
  /** The link into it: all that an input depends on is its link. */
  LinkId link;
  /** Which cycle of this def, 0 up. Inputs with one number depend on each other. */
  int cycle = 0;
};

/** The inputs of `def` that depend on themselves, sorted by node id, then key. */
litestl::util::Vector<GraphCycleInput> graphCycles(const GraphDef &def);
```

- **The same code as `linkAll`.** `Dependencies` stays in `cycles.cc`, and `graphCycles` is defined beside
  `findCycle`. `cyclic()` becomes `components()`: each vertex gets the number of its strongly connected component,
  or -1 if it is on no cycle (a component of one with no edge to itself). `findCycle` tests `>= 0`. Nothing moves to
  a header, so `linkAll` can't change by accident.
- **A cyclic input always has a link.** An input vertex has an edge only from its working link (`Dependencies`'s
  constructor, `cycles.cc:234-239`).
- **The order is by id, not by the topology.** Sorted by node id, then by key as bytes; a cycle's number is the
  order in which its first input appears. The topology's input order changes when a link is removed and made again
  (What exists), and an answer that reorders under undo is worse for an editor than one that follows ids.
- **Not cached.** It costs one pass over the def's inputs and nodes, plus the reach tables of its groups. An editor
  calls it after an edit, the bridge once per translation. If an editor shows a cost, cache it then.
- **Main thread, as `topology()` is.** It takes a const def but builds caches: this def's topology, and the topology
  and reach tables of the defs its groups reach. The doc comment says so, with whatever rule `topology()` and
  `graphReach` already have while a graph evaluates (the builder reads it and states it; it isn't a new rule).
- **Where:** `graph/cycles.h`, about 30 lines; `cycles.cc` grows from 12 KB by about 60 lines.

### 2. What "a cycle of this def" means

It is what `linkAll` would refuse in `def`: the def as a root, with nothing replaced from outside. The doc comment
and `docs/embedding.md` state where that differs from what the evaluator and `flattenGraph` report. In every case
`graphCycles` reports more, never less.

- **A def that uses this one can cut its cycle.** T has `k1.value → k2.a` and `k2.value → k1.a`. R has a group node
  on T and links into `@k1.a`, an interior input, which replaces what `k1.a` reads. T has a cycle; R evaluates, and
  `flattenGraph(R)` has no error. So a reader that translates R and refuses because T's list isn't empty refuses a
  graph that works. That is allowed and may be what the bridge wants; the docs say it plainly.
- **A node of unknown type** depends on all its inputs here. The evaluator fails the node and doesn't follow them.
- **A group whose def is of another kind,** or nested deeper than the evaluator's limit of 64, is followed here.
  The evaluator and `flattenGraph` report GroupKind or GroupTooDeep there and no cycle.
- **A cycle nothing reads** is listed. `flattenGraph` sees only what its roots reach.
- **A group that recurses** adds what its reach table gives, which depends on where the walk started (What
  exists). A def with a recursion is refused by the recursion check of §3 before its cycles matter.
- **The other way round holds:** a `Cycle` error of `flattenGraph` whose `at` is a node of the root def names an
  input that `graphCycles(root)` lists. The tests check that direction (T2).

### 3. The other five checks are an example, with a test

`docs/embedding.md` gets a section, "Checking a graph without evaluating or flattening it", with code a host copies:

| Problem | Of | The check |
|---|---|---|
| Unknown type | a node | `!node.type()` |
| Another kind | a node | `!node.type()->belongsTo(def.kind())`; a foreach in a compiled def is one |
| Group missing | a group or foreach node | `def.groupTarget(node)` is null |
| Group of another kind | a group or foreach node | `groupTarget(node)->kind() != def.kind()` |
| Group contains this def | a group or foreach node | its def is `def`, or reaches it: a walk over `topology()->groups` and `groupTarget`, with a seen set and an explicit stack, as `checkRecursion` does (`cycles.cc:390-416`) |
| Cycle | an input | `graphCycles(def)` |

- **One problem per node, in the evaluator's order:** unknown type, then another kind; for a group, missing, then
  kind, then recursion (`frame.cc:236-257`). A → B (another kind) → A is "another kind" in A, as the evaluator says.
- **Per def.** The example checks one def and ends with the loop over the defs it reaches. `flattenGraph` reports a
  nested problem once per path that reads it, and only if it is read.
- **The cost of the loop:** linear, but for a world with a recursion, where reach tables aren't cached and the loop
  over N defs is O(N²). The example checks recursion first and stops there.
- **A test holds the example to the code.** `tests/graph/test_graph_check.cc` has the example's functions, copied,
  and runs them on the graphs of T2's test list. The doc section names the test, and the test's header names the doc
  section, so one doesn't change without the other.

### 4. `insertLink` and loading keep refusing nothing new

- **A file from another build has to load.** It may hold node types and kinds this build doesn't know, and must be
  saved back as it was (`def_io.h:19-22`).
- **Undo puts back what was there** (`restoreNode`, `restoreRef`), checked or not.
- **Refusing at `insertLink` wouldn't make "no cycles" true:** an ordinary, checked `link` inside a group's def can
  close a cycle in every def that uses it (What exists). The check has to run on the result anyway.
- **It would cost:** a cycle search per inserted link makes pasting and reading O(n²), where `linkAll` searches once.
- **The evaluated kind relies on "errors and no more"** (`def.h:360-361`); a refusal would change what loads.

### 5. Scripts and commands: later

No script or command needs it now, and the test app has no editor that would mark problems. When one does, a facade
beside `graphDiagnostics` (`bind/graph_facades.cc:631`) gives the list as JSON, with the `wasm-st-debug` gate.

### 6. `topology()` on a compiled kind

The bridge reads each def through `topology()` (boundary report §3). Stage T1 tests it on a def of a compiled kind
and on a def of a kind that isn't registered, with what the bridge will meet: a node type with no outputs, a group
with an interface, an interior output, links from `graph.input`, a node of unknown type with its sockets as last
known, and when it is rebuilt. If any of it fails, T1 fixes it.

## Stages

| Stage | What | Gates |
|---|---|---|
| T1 | Tests of `topology()` on compiled kinds (§6); a sentence in `docs/embedding.md` that it works for any kind | pre-commit; `ci --only native-msvc-debug` |
| T2 | `graphCycles` (§1, §2); the example and its test (§3); the comparisons; docs | pre-commit; `ci --only native-msvc-debug` |

T2 after T1. Neither touches bindings, scripts or the test app, so neither needs `wasm-st-debug`.

### T1 tests

A new `tests/graph/test_graph_kind_topology.cc` (`test_graph_kinds.cc` is 31 KB), with a kinds fixture like
`test_graph_kinds.cc`'s, plus one compiled node type that has a param (`shader.mix` has none,
`test_graph_kinds.cc:68-75`).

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
- **Rebuilding:** `setParam` (on the type that has one) and `setLiteral` keep the same topology object. A new one
  comes after `link`, after `addInterface` on the group's def, after a node type is registered, and when an interior
  key starts or stops being found (`def.cc:672-709`).
- **Must fail without the change:** none; T1 changes no code. Every assertion should pass on master. One that fails
  is a defect, fixed in T1, with a `docs/debugging.md` entry.

### T2 tests

A new `tests/graph/test_graph_check.cc`: `graphCycles`, and the example of §3 copied in.

- **Clean:** the compiled def of T1, and an evaluated one: no cycles, and the example finds nothing.
- **Cycles:**
  - Two kernel nodes linked both ways with `insertLink`: two entries, one `cycle` number, each with its link.
  - A cycle made by an ordinary `link` inside a group's def, in the def that uses it: listed there, and
    `flattenGraph` reports it too.
  - A cycle of one through a group's interior output (`@<input node>.#a` into `#a`).
  - Two separate cycles, numbered 0 and 1 in id order.
  - **Order:** two cyclic interior inputs on one group; unlink the first and link it again. The list is the same.
  - **Each difference of §2, as a test that states it:**
    - the cut cycle (T and R above): `graphCycles(T)` has two entries, `graphCycles(R)` none, `flattenGraph(R)`
      no error;
    - a cycle through a node of unknown type: listed; `flattenGraph` reports none;
    - a cycle through 66 nested defs: listed; `flattenGraph` gives GroupTooDeep and no Cycle;
    - a cycle nothing reads, in a def with a `graph.output` fed by something else: listed; `flattenGraph` from the
      output has no error.
  - `linkAll` of a link is refused exactly when `graphCycles` lists its input after `insertLink` forces it in, on
    each graph above (one code path, so this pins the refactor of `cyclic()`).
- **The example's five checks,** on the graphs of `test_graph_flat_errors`'s `testGroupErrors`
  (`tests/graph/test_graph_flat_errors.cc:76-146`) and a few more:
  - a node of `late.unknown` in a compiled def and in an evaluated one; then `late.unknown` registered with the
    compiled kind: the compiled def is clean, and the evaluated def's node is "another kind";
  - `restoreNode` of `math.float` into a compiled def, of `shader.mix` into an evaluated one, and of
    `graph.foreach` into a compiled def: "another kind";
  - a group with no def, with a deleted def, and with a block that isn't a graph (by `restoreRef`): missing. This
    also settles what `groupTarget` gives for a block that isn't Live, which the pressure test didn't read;
  - a def of another kind by `restoreRef`; A ↔ B by `restoreRef` (both lists); A → A; A → B → B (only B's list);
    A → B (another kind) → A: "another kind", not recursion;
  - a group nobody reads, with a missing def: found, and `flattenGraph` from every root has no error for it;
  - a chain of 2,000 nested defs with a recursion at the bottom: the walk finishes and finds it.
- **`test_graph_flat_random`:** on every view `compare` makes, a `Cycle` error whose `at` is a node of the root def
  names an input `graphCycles(root)` lists, and a root-level node with `cycle >= 0` has a listed input. It counts
  how often each was met and fails on zero.
- **`test_graph_interior_random`:** after every edit, if `Naive(d).hasCycle()`, then `graphCycles` isn't empty for
  `d` or for a def it reaches. One direction only (§2).
- **`test_graph_growth`:** `graphCycles` on a chain and on a wide def grows linearly, as the `linkAll` cases do.
- **Must fail without the change:** the API is new. Mutations, run by hand and recorded in the results:
  `Dependencies` skipping groups (the group cycle test); `components()` not marking a vertex with an edge to itself
  (the cycle of one); the list in topology order (the order test); the example's recursion looking only at a def's
  own groups (A → B → A); the example checking recursion before kind (A → B (another kind) → A). Existing tests must
  pass unchanged, `test_graph_links` and `test_graph_interior_random` included.
- **Docs:** `graph/cycles.h`'s doc comment, with §2's differences; the section in `docs/embedding.md`;
  `docs/modules.md`; a pointer from `def.h`'s class comment (beside "insertLink, which checks nothing") and from
  `def_io.h`.

## What hosts change

- **forgedcc:** nothing. Its compiler gets what it needs from `flattenGraph`, scoped to the drawn output.
- **UberTopo:** nothing now. When the bridge is built, it starts from the example in `docs/embedding.md`.

## Claims this plan depends on

Numbered as in the first draft, which the pressure test's verdicts refer to. Claims 11 to 13 supported the draft's
comparison with `flattenGraph` in both directions; the plan no longer needs them, and they are kept for the record.

1. `insertLink` doesn't check sockets, types or cycles (`def_edit.cc:701-727`), and `readGraphDef` doesn't check
   cycles, recursion or kinds (`def_io.h:26-36`).
2. `restoreNode` and `restoreRef` check neither kinds nor recursion.
3. An ordinary `link` inside def T can make a cycle in a def that uses T, with no refusal.
4. `Dependencies` (`cycles.cc:229-370`) needs only public reads of the def (`topology()`, `groupTarget`,
   `interfaceSockets`, `graphReach`). (The draft moved it to a header; it now stays where it is.)
5. `cyclic()` marks exactly the vertices in a strongly connected component of more than one, or with an edge to
   itself; replacing it with component numbers changes no answer of `findCycle`.
6. In `Dependencies`, an input vertex has edges only from its own working link, so a cyclic input always has a link.
7. `Dependencies` gives a node of unknown type edges to all its inputs, while the evaluator and `flattenGraph` don't
   follow them (`flat.cc:543`).
8. `Dependencies` goes through a group whose def is of another kind; the evaluator and `flattenGraph` fail it as
   GroupKind instead.
9. (Narrowed.) `test_graph_interior_random` holds `link` and `linkAll` to the expanded graph for links made from a
   state with no cycle. It doesn't show that every cycle `Dependencies` finds is one of the expanded graph, and that
   isn't true (§2).
10. Every cycle `flattenGraph` reports is found by `Dependencies` in some def the root reaches: in the root def if it
    has a root-level member.
11. `flattenGraph` from every node that can be a root has every kernel and foreach node of the root def in its view,
    at a root-level path, unless the view is `TooManyGroups`.
12. If `flattenGraph` reports GroupRecursive at a path whose last group node `g` is in def D, then `g`'s def reaches D.
13. `flattenGraph`'s GroupKind compares with the root's kind, and every def on a frame chain without an earlier
    GroupKind has the root's kind, so the per-def comparison gives the same answer.
14. `GraphTopology::build` reads no kind; a node type with no outputs gives `outCount` 0 and breaks no index.
15. `topology()` keeps its object through `setParam` and `setLiteral`, and rebuilds after `link`, a change of a
    group def's interface, a node type registered, and an interior key starting or ceasing to be found
    (`def.cc:672-709`).
16. `graph.foreach` belongs to the evaluated kind only, and the evaluator applies `checkGroup` to a foreach's def
    (`foreach.cc:155`).
17. `test_graph_flat_random`'s worlds produce root-level cycles often enough for T2's counts (A6 G4 reports 405
    cycles in the default run). They have no kinds and no recursion, so they say nothing about the example's group
    checks; the directed tests do.
18. The walk over reachable defs can be done without native recursion and without a `Library` beyond what
    `groupTarget` uses.
19. (New.) Sorting by node id and key gives an order that doesn't change when a link is removed and made again with
    the same id, nor after undo or a save and load.
20. (New.) `groupTarget` is null for a group node with no def, with a def that was deleted, and with a block that
    isn't a graph. T2 tests each.

## Open questions for the owner

**Answered (owner, 2026-12-16), after the build: both as recommended.** The full list waits for its first reader,
and interior links stay valid in compiled kinds.

1. **Whether to build the full list (`graphProblems`) now.** The pressure test recommended against it, and so did
   the draft's author. *Recommendation, which the plan now follows:* build T1 and T2 as above, and leave the list
   until the bridge or an editor exists to shape it.
2. **Interior links in compiled kinds.** They are valid in every kind today, and the bridge would have to refuse
   them. *Recommendation:* leave them valid. Refusing them in compiled kinds would change what `link` accepts, for
   a reader that doesn't exist yet.

## Not checked

- The line numbers are from master at `06025b3`.
- The cost of `graphCycles` on large defs; only that it is linear by construction where no def recurses.
- `evaluator.cc`'s walk beyond `computeKernel`; `GraphKindRegistry::describe`; how `Library::get` treats a block
  that isn't Live (claim 20 is a test in T2 for that reason).
- The rule for calling `topology()` and `graphReach` while a graph evaluates. T2 reads it and states it.
- UberTopo's design documents beyond the boundary report; whether its evaluator has a nesting limit or finds cycles
  itself when it sorts, in which case the bridge needs none of this.
- Whether an editor host (faberforge, forgedcc's UI) would rather have a list cached on the def.

## Pressure test

A fresh agent got the first draft and the code, not the author's reasoning (2026-12-16). The first draft is in git
at `7c7d367`. The agent read the cited code and ran a temporary test for two scenarios (the cut cycle, and the cycle
through 66 nested defs), then removed it. The planner checked the findings on order, reach tables and the
evaluator's message in the code before changing the plan.

### Survived

- Claims 1 to 8, 10 to 14 and 16, as worded. Notes:
  - 2: `restoreRef` doesn't check that the block is a graph either.
  - 4: true, but a class in an anonymous namespace can't move to a header as it is.
  - 15: true, with two more causes of a rebuild (now in the claim).
- T1's assertions other than the one below: `fromInterface`, the interior output's index, an interior link in a
  compiled def (`checkLink` checks no kinds), InvalidArgument for a cycle, and a standalone def with a Library
  holding a group.

### Broke, and what changed

- **"Its cycles are the evaluator's where nothing else is wrong"** (the draft's relation 5, and the "exactly when"
  against the naive evaluator). Four counterexamples, two of them run:
  - a def that uses a cyclic def and cuts the cycle with an interior link evaluates with no error;
  - a cycle through more than 64 nested defs is GroupTooDeep to `flattenGraph`, not a cycle;
  - a cycle nothing reads isn't in any view;
  - `TooManyGroups` hides everything.

  The plan now claims one direction only, states each difference (§2), and tests each (T2).
- **"The order depends on the def alone."** A group's interior inputs follow `linksIn()`, which a removed link
  reorders. The list is now sorted by node id and key (§1, claim 19).
- **T1's `setParam` assertion** couldn't be written on the fixture: `shader.mix` has no param. T1 adds a type that
  has one.
- **The scope.** Five of the six problem kinds are a few lines over public API. Only cycles need new code. The plan
  dropped `graphProblems`, the header for `Dependencies`, the shared group messages and the third stage, and kept
  `graphCycles`, a tested example of the rest, and T1.

### Bent

- **Claim 9:** `test_graph_interior_random` checks only links made from a state with no cycle. Narrowed.
- **Claim 17:** the "332 group errors" of the A6 results are every error that isn't a cycle, and the random worlds
  have no kinds or recursion. So the draft's relations for group problems would have met only missing groups. The
  plan's random checks are now about cycles only.
- **Claim 18:** nothing recurses natively, but reach tables aren't cached in a world with a recursion, so the loop
  over N defs is O(N²) there. The example checks recursion first (§3).
- **The message for a node of another kind:** the draft named `checkKind`'s words with the evaluator's status code.
  They are two messages (What exists). The example gives no status at all; a host words its own.

### Added from its omissions

- One problem per node, in the evaluator's order (§3): A → B (another kind) → A is "another kind".
- A foreach in a compiled def is "another kind" and nothing more.
- Main thread, and the caches a const call builds (§1).
- The cut cycle stated in the docs, since the bridge would otherwise refuse a parent because of a child (§2).
- The growth test covers `graphCycles`; the loop's cost with a recursion is documented, not tested.

## T1 results

Built 2026-12-16 on branch `graph-cycles`.

- **What was built:**
  - `tests/graph/test_graph_kind_topology.cc`: a compiled def, a def of a kind that isn't registered, and when the
    topology is rebuilt, as "T1 tests" lists them.
  - `tests/graph/compiled_doc.h`: the compiled def, for T1 and T2.
  - A bullet in `docs/embedding.md` ("Kinds"): `topology()` works for a def of any kind.
- **No assertion failed on master.** T1 changes no library code and adds no `docs/debugging.md` entry.
- **Where it differs from the plan:**
  - **The fixture is `flat_fixture.h`'s World,** not a copy of `test_graph_kinds.cc`'s. It already has the
    compiled kind and a compiled type with a param (`shader.image`, param `mode`), and T2 needs its
    `flattenGraph` helpers and the evaluated `t.sum`. `test_graph_kinds.cc`'s World needs `coredcc_drive`.
  - **The def of a kind that isn't registered** also has a group node with no def and a `graph.input` with no
    interface, and its unknown node has an input of a socket type that isn't registered (its `type` is null).
  - **"A new topology after a link"** links `mix2` into `mix3.b`: `shader.image` has no inputs.
  - **"When an interior key stops being found"** removes the node inside the group's def and inserts it back from
    `stateOf`: the topology is rebuilt each time, the interior entry is `found` = false with index -1 and then found
    again, and the input that reads it loses and regains its source.
- **Gates:** `node tools/gate.mjs pre-commit`: passed, 281 tests. `node tools/gate.mjs ci --only native-msvc-debug`:
  passed, 280 tests.
- **Not checked:** the other four CI presets (CI runs them); a node of unknown type inside a group's def.

## T2 results

Built 2026-12-16 on branch `graph-cycles`.

- **What was built:**
  - `graph/cycles.h`: `GraphCycleInput` and `graphCycles(def)`, with §2's differences and the threading rule in
    the doc comment.
  - `graph/cycles.cc`: `Dependencies::cyclic()` became `components()` (a component number per vertex, -1 off a
    cycle); `findCycle` tests `>= 0`; `graphCycles` sits beside it. `Dependencies` stays in the anonymous
    namespace. The file is 14 KB.
  - `docs/embedding.md`: the section "Checking a graph without evaluating or flattening it", with the table, the
    rules and the example code (`contains`, `problemOf`, `check`).
  - `tests/graph/test_graph_check.cc`: `graphCycles` held to the test list, and the example's functions, copied
    as the docs have them.
  - Checks added to `test_graph_flat_random`, `test_graph_interior_random` and `test_graph_growth`.
  - Pointers from `def.h`'s class comment and `readGraphDef`'s doc comment; an entry in `docs/modules.md`.
- **Threading, as the builder found it:** the evaluator calls `topology()` while a graph evaluates
  (`Evaluator::sync`, `frame.cc`), and nothing but `link`, `linkAll` and `graphCycles` reads reach tables. So
  `graphCycles` is main thread only. By that reading it could run while a graph evaluates, since it edits nothing,
  but no test calls it from a kernel. The planner's review changed the doc comment to say "call it between
  evaluations" and that the other case isn't tested.
- **Where it differs from the plan:**
  - **The example stops before cycles if any reachable def has a recursion,** rather than per def: `check` first
    lists node problems in every def `root` reaches, and calls `graphCycles` only if none is GroupRecursive.
  - **The example's recursion check walks from the group's def** (`contains(target, def)`), so it is O(N²) on a
    chain of N nested defs. The docs say so. `test_graph_check`, the 2,000-def chain included, runs in about a second in release.
  - **A → B (another kind) → A** gives "another kind" in both defs, A's group and B's: each group's def is of
    the other kind. The plan named only A's.
  - **"Two separate cycles, numbered 0 and 1 in id order"** is checked against the ids the defs gave (they are
    random), not against a fixed order.
  - **The cycle of one** uses a group with an interface input `#a` and the interior output `@<graph.input>.#a`, as
    planned. `link` refuses it (InvalidArgument), so the test forces it with `insertLink`.
  - **The cut cycle** links into `@k1.a` with an ordinary `link`, which accepts it.
  - **The order test** uses two interior inputs, `@ta.a` and `@tb.a`, each on a cycle of one through `@ta.value`
    and `@tb.value`. It checks that the topology's order did change after the link was removed and made again.
  - **"`linkAll` refused exactly when `graphCycles` lists"** is checked for every link of each graph in the cycle
    tests (31 links): unlink it, `linkAll` it alone, put it back with `insertLink`, compare. Only the root def's
    links are checked, not those inside the 66 nested defs.
  - **`test_graph_flat_random`** counts both relations and fails on zero in the default run: 395 Cycle errors and
    395 root-level nodes on cycles met (seeds 1 to 40).
  - **`test_graph_interior_random`** checks all four defs after every edit, not only the edited one: 294 times a
    def had a cycle, all listed (seeds 1 to 20). It fails on zero in the default run.
  - **`test_graph_growth`:** "graphCycles of a chain that is a cycle" (every input listed), and "graphCycles" on
    both wide defs.
  - **The fixture** is `flat_fixture.h`'s World and T1's `compiled_doc.h`.
- **Mutations,** each built and run against `test_graph_check` by hand, then restored (a clean run before and
  after; `git diff` shows none left):

  | Mutation | What failed |
  |---|---|
  | `Dependencies` skips groups (`addSource` takes no target) | the group cycle (`testCycleInGroup`: its list and the flattenGraph relation), the cycle of one, the order test, the 66-def cycle |
  | `components()` doesn't mark a vertex with an edge to itself | the cycle of one; the order test (its cycles are of one) |
  | the list left in topology order | the two-kernel test's id order, and the order test |
  | the example's recursion looks only at the group's own def | A ↔ B, and the 2,000-def chain (A → A and A → B → B still pass) |
  | the example checks recursion before kind | A → B (another kind) → A |

  Every mutation leaves `linkAll`'s agreement intact: both use the same code, which is the point of that check.
- **Gates:** `node tools/gate.mjs pre-commit`: passed, 282 tests. `node tools/gate.mjs ci --only
  native-msvc-debug`: passed, 281 tests.
- **Not checked:** the other four CI presets (CI runs them); `graphCycles` called from a kernel while a graph
  evaluates; the cost on large real defs.
