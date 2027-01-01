# A6: what shading networks need of `graph/`

Status: plan, revised after its pressure test (the last section but one), which found that a value is
converted at every group boundary it crosses and not once per link, and broke several smaller claims.
The owner answered the five open questions on 2026-12-13, each as recommended, and said to start building
at G1. **G1 is done** (`097b10e`, 2026-12-13, after one review; "Results"). **G2 is done** (`cb31dfd`,
2026-12-13, after one review; "Results"). **G3 is done** (`76232d8`, 2026-12-13, after one review, which made the
luminance a weighted mean; "Results"). **G4 is done** (`d287e7e`, 2026-12-13, after one review, which added
the group budget; "Results"). **G5 is done** (`8fc24a4`, 2026-12-13, after one review, which put
strings in the key; "Results"). G6, the upgrade hook, was put off then. **G6 is done in a smaller form,** which
the owner approved on 2026-12-30 (§7).
Track A, step 6 of [the host integration strategy](strategy/README.md) (§8,
"Shading networks"); row 12h of [the task list](../implementation-tasklist.md). forgedcc's step C4, the
shading-network compiler, waits on it, and with it milestone 3.

## Goal and non-goals

**Goal:** a host can keep a graph that is compiled and never evaluated in a `coredcc.GraphDef` block, and
read it in a form a compiler can use. forgedcc's shading network is the first such graph.

- A shading network gets what every graph block has: files, groups, undoable edits, pointer parameters as
  references, the script API.
- forgedcc registers the shader node types and writes the compiler. coredcc knows nothing of shading.

**Not in this plan**

- The compiler, the shader node types, what a closure means, Slang. Those are forgedcc's (C4).
- Evaluating a compiled graph, or folding its constant parts on the CPU.
- Node types of a compiled kind that a script defines. A script edits a network; it doesn't add node types
  to one.
- A schema in files for `coredcc.GraphDef`. Its payload stays bytes, at a new version.
- A function per group in the generated code. The view below expands groups; forgedcc asked for that first.

## What exists

Checked in the code on 2026-12-13 (`4c7199a`).

| The strategy's item | Today |
|---|---|
| A node type with no outputs | Refused: `graph/node_type.cc:399-401`. |
| A node type with no kernel | Refused: `node_type.cc:284-286`, and `validate` wants a kernel for every type of role Kernel (`:536`). The evaluator calls `n.type->kernel.get().evaluate` unchecked (`graph/evaluator.cc:933`). |
| List-valued parameters | **Already there.** A param may be a list, a struct or bytes; only a pointer inside one is refused (`node_type.cc:492-496`). `tests/graph/test_graph_io.cc:495` saves a list of structs named `stops`. |
| A literal socket type of the host's | Not possible. A socket type with a literal is one of nine built-ins, one per `GraphValue::Type` (`graph/socket_type.cc:105-115`). A host can add only payload types, which have no literal (`addPayloadType`). (Since 2026-12-24 it can add enum types too: [enum sockets](2026-12-24-enum-sockets.md).) |
| A kind on a definition | None. `core.driver.add` checks only that the block is a graph (`drive/commands.cc:49`). |
| An upgrade hook | None. A node stores `typeVersion`, written and read (`graph/def_io.cc:87`, `:323`), and nothing reads it otherwise. |
| Implicit conversion | A link is legal when a conversion is registered for the pair (`graph/def_edit.cc:568`, `def.cc:386`), and the evaluator applies it (`evaluator.cc:815`). Built in: bool, int and float to each other, float to vec2, vec3 and vec4 (`socket_type.cc:128-138`). A conversion is a C++ function over values and must be given (`:217`). |

Other facts the design leans on:

- **A link is checked for cycles when it is made** (`GraphDef::link`, `linkAll`); `insertLink` checks nothing
  (`graph/def.h:541-554`).
- **A node's sockets come in a fixed order,** its type's, and an input has at most one link.
- **Links may name a socket inside a group** (an interior key, `graph/interior.h`). The evaluator resolves
  them as it follows an input (`evaluator.cc`, `follow` and `feed`).
- **A def has versions:** `structureVersion` moves with nodes, links, groups and the interface;
  `contentVersion` with every edit but labels and positions (`def.h:398-407`).
- **A node of an unknown type is kept** with its sockets as last known, in memory and in files
  (`def_io.h:16-19`).
- **`GraphDef`'s payload has a version,** 1 (`def_io.h:13`). A payload of a later version than the build's
  is refused (`lib/block_io.cc:889`).
- **`PropSubtype::Color` exists** for vector properties (`props/kind.h:86`). A socket's type is taken from the
  property kind alone, so a color input is a `vec3` socket today (`node_type.cc:438`).
- **A 128-bit hash of bytes exists** (`base/sip_hash.h`).

## What forgedcc asked for

Its session's answer of 2026-12-13, before C4 has a plan and before the owner saw it. Kept here because the
design follows it.

- **A kind on node types too,** so a shader node is refused in a driver graph and an evaluated node in a
  network.
- **Code told from values:** for each parameter and each unlinked input, whether a change of it changes the
  program or only a number. A Slang compile is slow, so a value edit must not cause one.
- **A read-only view with groups expanded:** only what the output node reaches, in a stable order, each
  node with its path through the groups, each link with both socket types, each unlinked input's value and
  whether it is the default, unknown node types shown as unknown.
- **Two hashes:** one of the structure, which picks the compiled program, and the values apart from it.
- **Socket types it would register:** color (a literal, linear RGB; alpha is a float of its own) and
  closure (no literal, links only to a closure, group interfaces included).
- **A color ramp** is a list of structs with an interpolation enum. Images are pointer parameters.
- **A network attaches to its material** by an Optional pointer from `render.Material` to the graph block.
- **A cheap way to know the network changed,** structure apart from values.
- Slang or WGSL changes nothing coredcc provides.

## Decided by the owner

- **Blender's implicit casting** between value sockets (2026-12-13).
- **No conversion goes from a closure to another socket type, or from another socket type to a closure** (2026-12-13).
- **One rule for every graph,** drivers included (2026-12-13).
- **The luminance weights can be set,** with linear Rec. 709's as the default (2026-12-13). coredcc does not build
  color management now. The setting for the weights lets a color management system plug in later.

## The design

### 1. Kinds

A *kind* is a registered name that says what a graph is for. There is one built-in kind, the evaluated one,
whose name is empty.

- **`GraphKindRegistry`,** a Runtime extension in `graph/kind.h`. `add(name)` registers a compiled kind
  (`forge.shader`, say). A kind can't be removed. A kit owns it, as it owns its node types.
- **A node type has one kind:** `NodeTypeDef::kind(name)`, the evaluated kind unless set.
  - A node type of a compiled kind has **no kernel,** and coredcc returns an error if a caller registers such a type
    with a kernel. Such a type **may have no outputs.**
  - A type of the evaluated kind is as today: a kernel and at least one output.
  - `graph.input`, `graph.output` and `graph.group` belong to every kind. `graph.foreach` is evaluated only.
- **A def has one kind,** given when it is made (`newGraph(lib, name, kind)`, an optional `kind` input of
  `core.graph.new`) and never changed after.
- **What a def refuses:**
  - `addNode` and `insertNode` of a type of another kind (InvalidArgument, naming both kinds);
  - `setGroup` to a def of another kind.
  - **Paths that check nothing,** as today: `restoreNode`, `restoreRef`, a file, `relinkRef` on a
    placeholder's references, and `typeAdded`, which gives a node its type when a kit registers after the
    node was pasted. What they let in is reported, not trusted: see the view (§4) and the evaluator below.
- **What refuses a compiled def:**
  - `core.driver.add` (InvalidArgument). `SceneDrivers` reports one that a file's list names, as it reports
    a block that isn't a graph.
  - `GraphInstance`: preparing a socket of a compiled def fails with FailedPrecondition, "a graph of kind
    'forge.shader' is compiled, not evaluated".
  - The evaluator, for a node with no kernel that reached it anyway (a group written by `restoreRef`):
    the node fails with that error. It never calls a null kernel.
- **The registry's own checks:** `replaceKernel` and `checkReplace` refuse a compiled type,
  `NodeTypeDef::copy` keeps the kind, and `validate` wants a kernel exactly for an evaluated type of role
  Kernel.
- **In files:** the payload gets the kind's name, at payload version 2. Version 1 reads as the evaluated
  kind. A block type writes one payload version, so every graph is written at 2, driver graphs too: a build
  from before this stage loads any graph saved after it as a placeholder. No fixture in this repo holds a
  graph.
- **A kind this build doesn't know** is kept by name. Such a def counts as compiled (`GraphInstance` and
  `core.driver.add` refuse it, saying the kind isn't registered), takes no new nodes but the three of every
  kind, and is saved back as it was.
- **Scripts:** the kind of a def and of a node type are readable, a graph can be made with a kind (the
  `newGraph` facade, `bind/graph_facades.cc:469`), and the node types of a kind can be listed, so an agent
  sees only what a network may hold.
- **A pointer can't say a kind.** Every graph block has the struct `coredcc.GraphDef`, so a material's
  pointer to its network accepts any graph. The host checks the kind when it reads the pointer.

Why one kind per node type, and not a set: a node type of two kinds would need a kernel for one and a body
in the host's shader language for the other, kept equal by hand. A host that wants `math` in both
registers two types.

### 2. Color, and a closure

- **`color` is a built-in socket type:** RGB over `vec3`, linear. It is the first socket type that shares a
  `GraphValue::Type` with another, so:
  - `SocketType` gets a subtype, `Color` for this one, and `literalDef` gives a def with it
    (`socket_type.cc:22-45` goes by the value type alone today);
  - `builtin(GraphValue::Type)` and `typeOf(value)` keep answering `vec3`, which is registered first;
  - `addGraphStructs` makes the datapath structs of sockets and interface sockets for `color` too. It makes
    them per `builtin(Type)` today (`graph/api.cc:644-649`), so a color socket would have no `value`,
    `isSet` or `default`;
  - there is a `value.color` constant node, as for the other built-ins.
- **coredcc turns an input given as a Vec3 property with subtype `Color` into a `color` socket.** When this plan was
  written, coredcc turned such an input into a `vec3` socket. No node type in `source/` has such an input.
- **A table column holds values, not socket types** (`elements.value.*`, foreach columns): a color put in a
  column is a `vec3` when it is read out, and converts as one.
- **A host can't add a value socket type.** Nothing needs it once `color` is coredcc's; it would have to
  register datapath structs per type as well. See open question 1 for the other way round.
- **A closure needs nothing new.** It is a payload type of an empty C++ struct, registered with
  `addPayloadType`: no literal, and no conversion unless one is registered. forgedcc registers it.

### 3. Conversions

One table, for every graph. Each row is a pair of types with a function, and the pair is its name: a
compiler that meets a link from `color` to `float` emits its own code for that pair, and the meaning of
each pair is fixed here.

| From | To | Meaning |
|---|---|---|
| bool, int, float | each other | as today: float to int truncates and saturates, NaN is 0 |
| bool, int, float | vec2, vec3, vec4, color | the number in every component (bool and int by way of float) |
| vec2, vec3, vec4 | float | the mean of the components |
| color | float | luminance: the mean weighted by (r, g, b), R + (g / s)(G - R) + (b / s)(B - R), s = r + g + b |
| a vector or color | int | that float, then as float to int |
| a vector or color | bool | whether any component isn't zero |
| vec3 | color, and back | component by component |
| vec2, vec3, vec4 | each other | components dropped from the end, or zeros added |
| vec2, vec4 | color, and back | by way of vec3 |

- **The luminance weights are a setting of the Runtime** (the owner, 2026-12-13), on the
  `SocketTypeRegistry`: `setLuminanceWeights(r, g, b)` and `luminanceWeights()`.
  - **The luminance is the weighted mean of the components** (the owner, 2026-12-13, after G3's review), computed from
    R as in the table. A gray input (R = G = B) gives a luminance of exactly R, whatever the weights are. When the
    weights add up to 1, the luminance equals the weighted sum of the components, up to rounding.
    - **Why:** the plain weighted sum broke grays. The default weights as doubles sum to a little under 1,
      so `color(5, 5, 5)` to a float gave 4.9999999999999991 and to an int 4, and for n in 1..100,000,
      23,979 grays gave n - 1 as an int.
  - **coredcc treats the weights as relative to their sum.** `setLuminanceWeights` returns InvalidArgument if a weight
    isn't finite, or if the sum of the weights isn't finite and greater than zero. One negative weight is allowed:
    ACES AP0's blue coefficient is about -0.0721. `luminanceWeights()` returns them as they were set, and setting the
    values already there changes nothing. A host that passes them to a shader divides them by their sum. The default's
    sum is 1.
  - **A color with an infinite component** makes the formula NaN (inf - inf); the registry then gives the
    plain weighted sum over s, so `color(inf, 0, 1)` is inf, as its limit is.
  - **The default is linear Rec. 709's,** the sRGB primaries: 0.2126, 0.7152, 0.0722. That is the space
    forgedcc's renderer works in (2026-12-13: linear colors in `rgba16float`, an ACES fit that takes linear
    sRGB, then sRGB encoding; its documents say "linear" and name no primaries, and its one luminance sum
    uses these weights, `host/render_api.cc:201`).
  - **Why a setting:** a document has one working color space, and a host may one day render in another (ACEScg, say).
    In coredcc's graphs, only the luminance weights depend on the working color space. Blender reads them from its
    color configuration.
  - **A `color` is RGB in the host's working space.** coredcc gives it no other meaning.
  - **Setting them is Busy while a graph evaluates, and counts as a registration:** the registry's stamp
    moves, so a flat view is out of date and evaluated graphs convert again.
  - **A conversion function gets no Runtime** (`SocketConvertFn`), so the rows from `color` to a number are
    applied by the registry itself.
  - **The weights are values, not structure:** a compiler passes them as a uniform, and they aren't in the
    structure key.
- **No conversion** for mat4, quat, string or any payload. A closure is a payload.
- **`addConversion` keeps asking for a function.** A conversion that only a compiler implements isn't
  needed while every type in the table can be evaluated. It is left out, not designed around.
- **What changes for graphs that exist:** links a def refuses today become legal (a `vec3` into a `float`).
  No link that works today stops working, and no conversion that exists changes its result.
- **A host that registers a pair of the table today gets AlreadyExists after it.** Neither forgedcc nor
  UberTopo calls `addConversion` (2026-12-13).
- **Tests to change:**
  - `tests/graph/random_world.h:182-183` registers `vec3` to `float` late and asserts success (`:334`); it
    takes a pair that stays free.
  - Its oracle (`tests/graph/naive_eval.h`) has its own copy of the table, which gets every new row.
  - `tests/graph/test_graph_values.cc:335` asserts that `int` to `vec2` is refused.

### 4. The view a compiler reads

`graph/flat.h`: `flattenGraph(def, roots)` gives a `FlatGraph`, a value that points at nothing in the def. **A single
rule covers all of the cases below. The view reports what the evaluator would use.** If this section and
`Evaluator::follow` disagree, treat the evaluator as correct and this section as wrong.

- **Roots** are nodes of `def`, in the order the caller gives, which is part of the result. A host with one
  material output passes that one. Only what the roots reach is in the view.
- **Groups are expanded.** A group node isn't in the view, and neither are its sockets; the nodes inside
  are, each with its **path**, the ids of the group nodes it sits under, so an error can name it.
- **The order is stable:** a depth-first walk from the roots that follows each node's inputs in the order
  its type gives, a node after everything it reads. It depends on the structure alone, not on ids, edit
  history, the order of a node's links or the order of a hash map.
- The view records **each input** of a node as linked or as one of the other states in this list:
  - *linked:* the node and output it reads, and the **chain** of socket types the value passes through:
    the output's type, the type of each group interface socket it crosses, the input's type, with
    neighbours that are equal merged. The evaluator converts at every hop (`evaluator.cc:753-821`), so a
    `color` that crosses a `float` interface socket into a `color` input is grey, and the chain says
    `color, float, color`. A compiler emits each cast in turn;
  - *a value:* what the input has while nothing feeds it, already converted along its chain, and whether it
    is the node's default. Inside a group, that is the group node's literal or the interface's default;
  - *the root's interface:* an input fed by the root def's `graph.input` node, with the interface socket's
    index, its default and the chain. The evaluator takes these from its caller; a network has no caller,
    so the host uses the default or makes it a parameter of the material;
  - *nothing:* an unlinked payload input, a closure for one.
- **Links that don't work are what the evaluator makes of them,** with a warning in the view's list:
  - a link that names a missing socket leaves its input unlinked, so the input is *a value*
    (`topology.cc:170-176`);
  - a group whose def has no `graph.output` node, and an interior key that names nothing, give the default
    of the source's socket type (`evaluator.cc:600-618`, `:793-795`).
- **Each parameter** with its effective value, the one set or the default; for a pointer, its target's id
  and type.
- **A node of an unknown type** is in the view, marked unknown, with its sockets as last known. So is a node
  of another kind than the def's, marked so. A compiler falls back and reports; the view doesn't fail.
- **Errors** are a list, not a failure: a cycle (`insertLink` can make one), a group whose def is missing,
  of another kind or recursive, a foreach node.
- **It works for any def,** evaluated ones too, with no foreach nodes. Because the view works for an evaluated def, a
  test can compare the view with the evaluator (see "Tests").

### 5. Code and values

- **A parameter is *structural* or a *value*.** `NodeTypeDef::param(def)` is structural, as an enum mode or
  an attribute's name is. `NodeTypeDef::valueParam(def)` is a value, as a color is.
- **An unlinked input's value is always a value.** Whether an input is linked is structure.
- **But a string is structure** (added after G5's review): a program can't take one as a uniform. A `Value`
  input's string and a `RootInterface`'s string default go in the key, written as a param's value is, and
  have no entry in `values()`. Every other literal (bool, int, float, vectors, color, mat4, quat) stays a value;
  payloads have none. A value param is trusted whatever its type.
- **`FlatGraph::structureKey`:** bytes that are equal for two networks that compile to the same program, on
  any machine and in any session. In them, in the view's order:
  - how many roots there are, and each one's place in the view;
  - each node's type name and type version, and its mark if it is unknown or of another kind. So a kit
    that registers late changes the key, and a host's fallback program is replaced;
  - each input's state and its chain: linked (to which node of the view, which output), a value, the
    root's interface (which socket), nothing;
  - every structural parameter's effective value, in the type's order and in the bytes values have in
    files. A param left at its default and one set to the default give the same bytes;
  - each pointer parameter's name, whether it has a target, and the target's type. Not which block.
- **Not in the key:** ids, paths, labels, positions. Nodes moved into a group give the same key when the
  chains are the same.
- **`FlatGraph::structureHash`:** the 128-bit hash of those bytes, with a fixed key.
- **`FlatGraph::values`:** the rest, in the view's order: each value parameter, each unlinked input's value
  and each root interface default. Two networks with one structure key have the same entries, of the same
  types. **A list's length is not fixed by the key:** a host that sizes a buffer by a list's length (a
  ramp's stops) makes that param structural, or fixes a largest length.
- **forgedcc adds its compiler's version** to the hash itself.

### 6. Knowing that a network changed

- **`FlatGraph::current(lib)`** says whether the view is still what `flattenGraph` would give. It compares
  what the view was made from: the `contentVersion` of the def and of every group def it expanded, the
  stamps of the node type, socket type and kind registries, and the Library's epoch.
- **A host's loop** is then: when `current` is false, flatten again (cheap), compare `structureHash` with the
  program it has, recompile only if it differs, and refill the values otherwise.
- **A block a pointer parameter names** (an image) changes without the network changing. The host hears that
  as it hears any block's change, on the ChangeBus. Not this plan's.

### 7. The upgrade hook

**Built on 2026-12-30 in another, smaller form,** approved by the owner that day: `graph/upgrade.h`, described in
[embedding](../embedding.md), "Upgrading old graphs". Against the proposal below:

- The function belongs to a graph kind, not to a node type, and gets the whole graph when it has been read. How
  it finds what to change (a table of steps, say) is the host's.
- It can add nodes and links. A node type may be gone, or split into two.
- There is no `upgradeNodes(def)`: a type registered after the file was read upgrades nothing.
- The function records anything it couldn't upgrade in a note on the def (`GraphDef::upgradeReport`). The view carries
  no mark for it.
- The evaluated kind has no such function.

The proposal of 2026-12-13, put off then (open question 4):

- **`NodeTypeDef::upgrade(fn)`:** `fn` gets a node's state as stored at an older version of the type and
  changes it to the type's version: params, literals, extras, and renames of socket keys, which its links
  follow.
- **It runs when a graph is read from a file,** for a node whose type is registered and newer than the
  node. The node is then at the type's version.
- **A type registered after the file was read** upgrades nothing by itself: undo may hold states of the old
  version. `upgradeNodes(def)` does it on request and reports what it changed; a host calls it when it
  loads a kit late, as one undoable edit.
- **A hook that fails** leaves the node at its old version, reported in the view as out of date.
- **It can't add or remove nodes.**

### 8. Sizes

- `NodeType`, `NodeParamDef` and `GraphDef` each grow by a field. None is on a deep stack; the pressure test
  checks that and the six guarded sizes (`PropertyDef` 680, `PropertyBag` 3,200, `Object` 328, `BlockPayload`
  240, `BlockEntry` 208, `Context` 496).

## Stages

| Stage | What | Gates |
|---|---|---|
| G1 | Kinds (§1): the registry, a kind on node types and defs, compiled types with no kernel and no outputs, every refusal, the registry's own checks, payload version 2. | all four |
| G2 | Kinds for scripts and commands (§1): `core.graph.new` and the facade with a kind, the datapath and script reads, the node types of a kind listed. | all four |
| G3 | `color` and the conversion table (§2, §3), with the tests it changes. | all four |
| G4 | The view (§4), with the comparison against the evaluator. | pre-commit, clang-debug, wasm |
| G5 | Code and values, the key, the hash, `current` (§5, §6). | pre-commit, clang-debug, wasm |
| G6 | The upgrade hook (§7). Put off by the owner on 2026-12-13; **a smaller form is built** (2026-12-30). | all four |

- **The payload is in G1** (changed 2026-12-13, before building). A duplicate of a block is made by writing
  and reading its payload, so a kind that isn't in the payload is lost by a duplicate, which would give an
  evaluated def full of compiled nodes.
- **One after another.** G1 and G3 both change `NodeTypeRegistry::build` (`node_type.cc`), `graph/api.cc`
  and `bind/graph_facades.cc`, so they aren't built side by side.
- **`graph/def_edit.cc` is 30.7 KB** and G1 adds checks to it. It is split if it passes 35 KB.
- **Each stage:** a builder, an independent review, the gates, a merge. forgedcc is told after each merge
  what it can pin.
- **forgedcc can start C4 after G4:** it can register its kind, its types and a closure after G1, save a
  network after G2, cast after G3 and walk a network after G4. G5 saves compiles; it doesn't block a first
  picture.

## Tests

- **G1:**
  - each refusal, with its error;
  - each path that checks nothing (`restoreNode`, `restoreRef`, `relinkRef`, a type registered after its
    node was pasted) putting in a node or a group of another kind: the node fails when evaluated and
    nothing crashes;
  - `replaceKernel` of a compiled type;
  - `core.driver.add` of a compiled def;
  - a compiled def saved and loaded, and duplicated;
  - a version 1 payload read as evaluated;
  - a def of an unknown kind kept, refused by `GraphInstance`, and saved back byte for byte;
  - a driver list in a file that names a compiled def.
- **G2:**
  - `core.graph.new` with a kind, with its undo and redo, and with a kind that isn't registered;
  - a script that makes a network, reads its kind and lists the node types it may hold.
- **G3:**
  - every row of the table, each value checked;
  - a link legal today that still gives the same value;
  - a closure payload that links to nothing but itself, on a node and on a group's interface;
  - a color literal set through the datapath, saved and read; a color socket's `value`, `isSet` and
    `default` members;
  - the random-graph test and its oracle with the whole table;
  - the luminance weights set to others: a `color` into a `float` gives the new luminance in a graph that was
    evaluated before, and setting them during an evaluation is Busy.
- **G4, the comparison with the evaluator:** the random graphs of `tests/graph/random_world.h`, which
  already have groups, nested groups, interior keys and late registrations, with these added where
  missing: interface sockets whose type differs from both ends of what crosses them, pass-through groups,
  a group def with no output node, a link to a missing socket. Each graph is evaluated by the evaluator,
  and by an interpreter over the flat view that calls the same kernels and applies each chain in turn
  (`tests/graph/naive_eval.h` expands groups already and is the place to start). The two must agree on
  every output.
- **G4, what the comparison can't see,** as directed tests: a compiled def with a no-output root, a
  closure left unlinked, a node of unknown type, a node of another kind, each error in the list.
- **G4, the order:** one structure built in two orders of edits, with other ids and with each node's links
  made in another order, with two roots and with interior keys, gives the same view.
- **G5:**
  - two networks that differ in a value have one structure hash; in a structural param, two; in an
    interface socket's type that a link crosses, two;
  - a param set to its default and one never set: one hash;
  - a node of unknown type, then its kit registered: `current` is false and the hash differs;
  - the hash of a fixed network is a constant in the test, so it can't drift between builds or platforms;
  - `current` after each sort of edit, in the def and in a group's def.
- **G6:** a file with a node at version 1 read by a build whose type is at 2, with a renamed socket whose
  link survives. (`tests/graph/test_graph_upgrade.cc` and `test_graph_upgrade_edits.cc`.)

## Claims this plan depends on

As written for the pressure test, before it ran. The pressure test broke claims 3, 5 and 6. "Pressure test" explains
each of those three failures. I revised the design, and the sections above describe the revised version.

1. A param may already be a list of structs, set through the datapath and through `setParam`, saved and
   loaded; nothing in step 6 is needed for a color ramp.
2. A node type with no outputs breaks nothing in `GraphTopology`, the cycle search, the reach tables, the
   datapath structs of nodes (`detail::addNodeStructs`) or the script facades.
3. A second socket type over one `GraphValue::Type` breaks no caller of `SocketTypeRegistry::builtin` or
   `typeOf`, and no code that assumes a value's type names its socket type.
4. Making an input with subtype `Color` a `color` socket breaks no existing node type, test or file: a file
   stores a node's socket type names, and a `vec3` stored there for what is now `color` still links.
5. The new conversions change no existing link's result, and the only tests that break are those that use a
   newly legal pair as their example of a refused one.
6. A depth-first walk in the type's input order is the same for two defs of one structure, whatever their
   edit history and ids. Nodes of unknown type and group nodes have a socket order that is as stable.
7. What an unlinked input of a node inside a group evaluates to can be found without evaluating, by the
   rule the evaluator uses, interior keys included.
8. `contentVersion` moves with every edit that can change the view, and nothing else can change it but the
   registries' stamps, the Library's epoch and a group def's own `contentVersion`.
9. Values have bytes in files that are the same on every platform and build, so the structure key is.
10. A def's kind can be immutable: nothing duplicates, assigns or converts a def in a way that needs to
    change it. `assignGraphDef` from a payload of another kind is refused, or is a case to design.
11. A payload version 2 for `coredcc.GraphDef` costs hosts nothing but files that an older build can't
    read; no host writes that payload by hand.
12. An upgrade that runs at file read can't be undone into an inconsistent state, because nothing in undo
    exists for a def before it is read.
13. forgedcc can find its output node with `NodeTypeFlags::OutputAdapter`, and that flag means nothing to
    a compiled def otherwise.
14. Nothing forgedcc asked for needs more than this: a kind on node types, code told from values, the
    expanded view, two hashes, color and closure, the ramp, the pointer from the material, the cheap check.

## Open questions for the owner

**Answered on 2026-12-13: "start building G1 with your recommendations".** So: `color` is coredcc's
built-in type; the table's lossy rows stand as listed; a node type has one kind; the upgrade hook is put
off; an evaluated node type keeps needing an output. The questions as they were asked:

1. **Is `color` coredcc's built-in type?** Recommended: yes, RGB over `vec3`. The other way, coredcc
   lets a host add a value socket type, with its datapath structs, and forgedcc registers `color` and its
   conversions: more to build, and a driver graph then has color sockets only where forgedcc's kit is
   loaded.
2. **The conversion table has rows that lose information.** I wrote those rows from my memory of Blender. Converting a
   vector to a float takes the mean, converting a color to a float takes the luminance, and converting between vectors
   of different sizes drops or adds components. Say if any row should be refused instead.
3. **One kind per node type.** Recommended. The other way is a set of kinds per type.
4. **The upgrade hook: now or later?** Recommended: later. Nothing can use it until a node type has a second
   version, and files already store what it needs. It is G6 so that it can be dropped without touching
   G1 to G5.
5. **Should an evaluated node type be allowed no outputs?** I recommend that coredcc refuse such a type, because the
   evaluator would never run a node of that type.

## Pressure test

Run on 2026-12-13 by a fresh agent with the plan and the code, and without the author's reasoning. It read
the code and ran nothing. Its verdict: sound only with changes. I checked its four main findings in the
code before changing the plan.

**Survived**

- Claim 1: a param is already a list of structs, set and saved (`tests/graph/test_graph_io.cc:487-530`).
- Claim 2: `topology.cc`, `cycles.cc`, `exec_context.cc:16` and `api.cc:670` handle a node with no outputs.
- Claim 4: no node type in `source/` has a `Color` input, and a kernel node's sockets come from its type and
  not from the file (`def_io.cc:355`).
- Claim 8, with the kind registry's stamp added to what `current` compares.
- Claim 9: enums are written by key and floats as f64. Field order and -0.0 can make two keys differ
  needlessly, never collide.
- Claim 10: a duplicate writes and reads the payload, and a snapshot is of the same block
  (`assignPayload` is reached only from `block_snapshot.cc:229`).
- Claim 13: only `forEachNode` reads the `OutputAdapter` flag.
- Every citation in "What exists".

**Broke, and what changed**

- **§4 and §5 of the plan wrongly gave each link only one pair of socket types.** A value is converted at each group
  boundary it crosses. The view now gives a chain of types per input, the key holds it, and unlinked values are
  converted along it by coredcc.
- **The evaluator does not do what the plan called "Failed, with its diagnostic"** (§4). A link to a missing socket
  leaves the input unlinked; a group without an output node gives the source type's default. The view now follows the
  evaluator in each case, and the diagnostic is a warning beside it.
- **The plan did not say what the view reports for a `graph.input` node in a root def** (§4). The view now reports a
  separate state for such a node, with the interface's default.
- **Claim 6, the order:** a group node's interior sockets are in link order, which is no order
  (`topology.cc:103-108`, `def.h:222`), and several roots found by node order follow edit history. The view
  now never lists a group node's sockets, and the roots' order is the caller's.
- **Claim 5, the tests:** `random_world.h` registers `vec3` to `float` late and asserts success, its oracle
  has its own table, and `test_graph_values.cc:335` asserts a pair refused. All three are listed in §3.
- **Claim 3, a second type over one value type:** the datapath structs are made per value type, and
  `literalDef` has no subtype. Both are in §2 now. A public `addValueType` would have needed structs per
  registered type as well, and is dropped: `color` is coredcc's, and nothing else needs one.
- **"Lists of the same shape"** (§5): a list's length isn't fixed by the key. Said so, with what a host does.
- **The key** (§5): it had no mark for an unknown type, so a kit that registers late left the key equal
  over a fallback program; it wrote "set" params, so a default set and a default unset differed; and it had
  the path's length, which changed it for the same program. All three changed.
- **"G1 and G2 touch different files"** was false. The stages are in sequence now, and kinds in files and
  scripts are a stage of their own, so the first stage is reviewable.

**Added from what it found unwritten**

- `typeAdded`, `relinkRef`, `replaceKernel`, `checkReplace`, `NodeTypeDef::copy` and `validate` in §1.
- A def of an unknown kind counts as compiled.
- Payload version 2 is for every graph, since a block type writes one version.
- A pointer can't be limited to a kind.

**Not checked by anything yet**

- Whether the view's walk can reuse the evaluator's `follow`, or has to repeat its rules. The comparison
  test is what holds the two together either way.
- Blender's table: the rows are from memory, not from its source.
- The luminance setting was added after the pressure test. Whether moving the registry's stamp is enough
  to make an evaluated graph convert again is for G3's test to show.

## Results

### G1 (2026-12-13, branch `a6-g1`)

**Built**

- `graph/kind.h`: `GraphKindRegistry`, a Runtime extension. `add`, `has`, `unknown` with suggestions, `stamp`,
  `validate`, and `notEvaluated(kind)`, the one FailedPrecondition that the evaluator, `GraphInstance` and
  `SceneDrivers` give. Kits own kinds (`test_bind_kits` needed nothing: coredcc registers no kind).
- `NodeTypeDef::kind`, `NodeType::kind`, `NodeType::belongsTo(defKind)`. A compiled type has no kernel and
  may have no outputs; `replaceKernel` and `checkReplace` refuse it; `copy` keeps the kind; `validate` wants a
  kernel exactly for an evaluated type of role Kernel.
- `GraphDef::kind()`, a `kind` argument on its constructor and on `newGraph` (NotFound for a kind that isn't
  registered). `addNode`, `insertNode` and `setGroup` refuse another kind (InvalidArgument, both kinds named),
  after Busy, as every edit does.
- The evaluator fails a node with no kernel, and a group (or foreach) whose def isn't of the evaluated kind
  (`checkGroup`). `GraphInstance::evaluate` and `prepare` refuse a def that isn't evaluated.
- `core.driver.add` refuses such a def; `SceneDrivers` reports one that a list names and drives the rest.
- Payload version 2: the kind's name first. Version 1 reads as the evaluated kind. A kind's name is either
  empty or dotted identifiers; anything else is InvalidArgument. A kind's name has no length limit, as no
  other registered name has one. `assignGraphDef` from another kind is FailedPrecondition,
  with nothing changed.
- `tests/graph/test_graph_kinds.cc`, with version 1 bytes written by the code before G1. Its pass-through
  case (a compiled def of only `graph.input` -> `graph.output` behind an evaluated def's group) is the one
  that fails if `checkGroup` stops checking the kind: no node in it would refuse.

**Where it differs from the plan**

- `insertNode` also refuses a group node whose def is of another kind. It is the pasted form of `setGroup`,
  which the plan has refuse it.
- `GraphInstance::prepare` refuses as `evaluate` does, where the def is there when it is called.
- The three node types of every kind keep the empty kind in `NodeType::kind`; `belongsTo` is what says they
  belong to every kind. G2's script reads should show that, not the empty string alone.
- `NodeTypeDef`'s getter is `kindName()`, since `kind(name)` is the setter.
- `NodeTypeRegistry`'s constructor makes the kind registry, so that its `validate` reads it without making
  an extension during `validateAll`.

**Existing tests changed**

- `test_graph_io_hostile`: its `Fields` writes payloads by hand at `kGraphDefPayload`, and now writes the
  empty kind first.

**Left for later stages**

- G2: `core.graph.new`'s `kind` input, the facades, the datapath and script reads, listing the node types of
  a kind.
- Nothing reads `GraphKindRegistry::stamp` yet; G5's `current` does.
- `bind/graph_facades.cc`'s `replaceWith` reads a type's kernel after `checkReplace`; it is safe for a
  compiled type only because `checkReplace` refuses it first. Keep that order in G2.

### G2 (2026-12-13, branch `a6-g2`)

**Built**

- `core.graph.new` has an optional String input `kind`, default "": absent or empty is the evaluated kind.
  A kind that isn't registered is NotFound with the registry's suggestions, from `newGraph(lib, name, kind)`,
  before any block is made; nothing goes into the history. Undo and redo keep the def, and so its kind.
- **The input is `NotRemembered`.** `LastUsedStore` remembers every String input of a top-level run, and
  `invoke` applies what it remembers to inputs a run doesn't give. With `kind` remembered, one compiled
  graph made by `invoke` made the next plain `core.graph.new(name='b')` compiled too; the test saw that
  before the flag was set. `name` is still remembered, as before.
- `coredcc.GraphDef` has a read-only String member `kind`, made with `api.cc`'s `readOnly` helper as the
  node's `id` and `type` are. A write is FailedPrecondition ("is read-only").
- Scripts:
  - `newGraph(ctx, name, kind = '')`; the C++ facade has `kind` with a default too, so existing callers are
    unchanged.
  - `nodeTypes(ctx, kind?)` (facade `nodeTypeList`): the node types in registration order, each with `id`,
    `uiName`, `kind`, and `everyKind: true` on `graph.input`, `graph.output` and `graph.group`. With a kind,
    only what a graph of it may hold, by `NodeType::belongsTo`; a kind that isn't registered is NotFound.
  - `graphKinds(ctx)` (facade `graphKindList`): "" first, then the compiled kinds.
- `NodeType::ofEveryKind()`, which `belongsTo` now uses: the listing needs to say which types belong to every
  kind without asking about each kind.
- `replaceWith` is unchanged; `test_bind_graph_kinds` and the wasm test replace a compiled type's kernel
  from a script and get FailedPrecondition, with the kernel's handle released.
- The test app registers a compiled kind, `testapp.shader`, with `testapp.shader.mix` and
  `testapp.shader.out`, so that the script tests have one.
- Tests: `test_graph_kind_commands` (the command, its memory, the member), `test_bind_graph_kinds` (the
  facades), a case in `tests/wasm/graphs.ts`, and type checks in `tests/wasm/paths.types.ts`.

**How the built code differs from the plan and from the brief**

- Node types weren't listed anywhere for scripts before (`apiCatalog` has structs and commands only), so
  the listing is a facade of its own, in the style of `kitList`, and not a part of `apiCatalog`. That keeps
  the catalog's text, which tests compare, as it was.
- `nodeTypes` with a kind that isn't registered is NotFound rather than the three types of every kind, so a
  typo is caught. A def whose kind this build doesn't know therefore can't be listed by its own kind.
- `apiCatalog` still doesn't name node types or kinds.

**Existing tests changed:** none.

**After the review** (no behaviour bugs found; one commit of fixes)

- The docs say that `nodeTypes` is NotFound for an unregistered kind, and what a host does for a def of
  such a kind: list with no kind and keep the `everyKind` entries.
- `nodeTypes(ctx, null)` lists everything, as `undefined` does; `test_bind_graph_kinds` checks the order of
  four entries and of three kinds on its own terms; `paths.types.ts` checks `graphKinds`.

### G3 (2026-12-13, branch `a6-g3`)

**Built**

- `color`, a built-in socket type registered after the nine others: a Vec3 with `SocketType::subtype` Color
  (reusing `PropSubtype`); `literalDef` gives a def with the subtype. `builtin(Vec3)` and `typeOf` answer
  `vec3`. `value.color` is its constant node.
- `SocketTypeRegistry::literalType(def)`: `color` for a Vec3 of subtype Color, else `builtin` of the kind.
  `NodeTypeRegistry::build` uses it, so such an input is a `color` socket.
- `addGraphStructs` makes the socket and interface structs for every type with a literal
  (`forEachType`), so a color socket has `value`, `isSet` and `default`, with the subtype.
- The table: one function per target value type (`convertTo<To>`), registered for the 42 pairs. The rows
  from `color` to `float` and `int` are marked, and `convert` gives them the luminance as a float. Every
  existing pair gives what it gave; `addConversion` of a pair of the table is AlreadyExists.
- `setLuminanceWeights(r, g, b)` and `luminanceWeights()` were added. `setLuminanceWeights` returns Busy while a graph
  evaluates and InvalidArgument for a weight that isn't finite. Setting the weights to the values they already have
  changes nothing, and any other change moves the stamp (`rt.touch()`). **After the review** we made the luminance the
  weighted mean, and `setLuminanceWeights` returns InvalidArgument if the sum of the weights isn't finite and above
  zero (§3). For the two marked rows, `conversionStamp(from, to)` returns the stamp of the last change to the weights.
  For the other rows it returns 0.
- `validate` checks that only `color` has a subtype, that it comes after `vec3`, that every pair of the table
  has its function and mark, and that the weights are finite.
- Scripts: a node type spec's `colors: ['tint']` names the Vec3 inputs (or params) that are colors; the facade
  is `nodeTypeDefColor` (NotFound, or TypeMismatch for one that isn't a Vec3).
- Tests: `test_graph_conversions` (the 42 pairs with edge values, every refused pair, links of before, the
  closure on nodes and on a group's interface), `test_graph_color` (the type, node types, datapaths, files and
  duplicates, a socket type a build doesn't know, the weights), `test_drive_color` (a driver through a color
  into a float, before and after the weights change), cases in `test_bind_graph_results`, `tests/wasm/graphs.ts`
  and `paths.types.ts`.

**What the weights test found**

- **Moving the stamp was not enough.** The test was written first, and a graph evaluated before kept the old
  sums, at a kernel's input and at an interface output alike. The pass was a full one and the topology was
  built again (both follow the stamp), but the evaluator reuses an input's converted value while its
  `TraceInput` (origin and chain of socket types) is equal, and runs a kernel again only when one it read
  changed. A late `addConversion` never met this: it can't change a conversion that exists, only make one
  that failed work, and a failure isn't kept that way.
- **The fix:** `TypeChains::extend` takes the conversion's stamp, so a chain through `color` to a number is
  another chain after a change. Only the kernels such a conversion fed run again: the random test changes the
  weights among its rare edits, and its oracle says which kernels may run.
- **What a change costs:** `rt.touch()` makes every instance do a full pass when it next evaluates, every def
  rebuild its topology, and every foreach count its world as moved (`foreach.cc:207`) and visit all its
  elements again. Only the kernels fed by a color-to-number conversion run again (`testLuminanceWeights` in
  `test_graph_foreach`).
- **`TypeChains` grows:** each change adds an entry per chain through a color-to-number link, the next time it
  is evaluated, and nothing prunes them: cached inputs hold the numbers, so none can be reused.
  `GraphInstance::clear` frees them. This matters only for a host that changes the weights often.
- Drivers needed nothing more (`test_drive_color`).

**After the review** (2026-12-13, in new commits on `a6-g3`)

- **Converting a gray color to a number now gives the gray's value.** coredcc computes the luminance as the weighted
  mean and treats the weights as relative to their sum (§3 says why). New tests: grays 1..100,000 to float and int,
  exactly, by the default weights and by ACES AP0's (one negative); weights (2, 2, 2) give the plain mean; a sum of
  zero, below zero or infinite is refused and moves nothing. The random test's oracle computes the mean with its own
  code, and one of its three sets of weights is (3, 2, -1).
- `test_graph_conversions` also covers ±inf (to int, to bool, in a vector's mean, in a color), INT64_MAX and
  INT64_MIN through float to a vector and back, and -0.0 in a color.
- `test_graph_foreach`'s `testLuminanceWeights`: a foreach whose body converts a color to a number gives the
  new value after a change of the weights, with only that kernel run again in each element.

**How the built code differs from the plan and from the brief**

- Scripts could not say that an input is a color (a script input is typed by its default), so `colors` and
  `nodeTypeDefColor` are new.
- The plan is silent on other subtypes: a Vec3 of `ColorGamma` stays `vec3`, a Vec4 of `Color` stays `vec4`.
- `validate` can't be shown to catch a broken color entry: nothing public can break one.
- `test_graph_random` runs 30 worlds by default, not 20, and fails unless all 42 pairs were converted and a
  color was converted to a number after a change of the weights. With 20, three pairs were never met.
  Its world has two more node types (`r.mix`: vec2, vec4, color and bool; `r.all`: one input and output of
  each type of the table), a third `graph.group` in its choices so groups stay about as common, and
  `setWeights` among its rare edits.

**Files:** no payload change. A socket's type is a name in the payload, and this build reads `color` as any
other. An older build keeps a socket of a type it doesn't know by name, with its links; what it feeds fails
as "a socket's type isn't registered", and the def is saved back as it was (`test_graph_color`, with a
payload type standing in for `color`). Kernel nodes take their sockets from their type, not the file, so a
`Color` input saved as `vec3` before G3 is a `color` socket when read.

**Seen failing before the code:** `test_graph_conversions`, "reg.find(name) != nullptr failed" (no `color`);
`test_graph_color`'s weights case, "f: 2.858400, not 4" and the same for `i`, `k` and `g`, before the chain
took the stamp.

**Existing tests changed**

- `test_graph_values`: its refused examples are `vec3` to `quat` and `int` to `mat4` now.
- `random_world.h`: the late conversion `vec3` to `float` is `string` to `vec3`; its table is the whole one,
  written again, and its values tell `color` from `vec3` by the socket. `naive_eval.h`: Vec2 and Vec4 values,
  a Vec3 relabelled for the socket that takes it, and the weights' changes in the chain.
- `test_graph_random`: the count of pairs, and `changedAt` compared as the engine does (a `vec3` and a
  `color` of the same numbers are one value).
- `tests/wasm/graphs.ts`: its `makeGraph` also returns the output node.

**For G4**

- A color is told from a vec3 only by its `SocketType`: the view's chains must hold socket types, never value
  types, and nothing may find a socket's type with `typeOf`.
- Converting an unlinked value along its chain with `SocketTypeRegistry::convert` uses the current weights,
  so such a value changes when they do. `current` compares the socket registry's stamp, which the weights
  move, and the structure key must leave them out.


### G4 (2026-12-13, branch `a6-g4`)

**Built**

- `graph/flat.h`: `flattenGraph(def, roots)` gives a `FlatGraph`, a value.
  - `nodes`: `FlatNode`s, each with its path (`at`, a `NodePath`), type name, stored type version, type
    (null if unknown), role (Kernel, Output for a root `graph.output`, Foreach), the marks `unknownType`
    and `otherKind`, `cycle`, and its inputs, outputs and params in the type's order.
  - `FlatInput`: key, socket type, a state (`Linked`, `Value`, `RootInterface`, `Nothing`, `Error`,
    `NotFollowed`), the source node and output, the `chain` of `const SocketType *`, `luminance` (a step is
    `color` to a number), the value with `from` (`Literal`, `NodeDefault`, `InterfaceDefault`,
    `TypeDefault`) and `origin` (the node whose literal or group interface it is), `interfaceId`,
    `interfaceIndex`, and `error`.
  - `FlatParam`: the effective value and `isSet`; a pointer's target and its block's type.
  - `roots`, `errors` (`FlatError`: kind, status, node, socket), `warnings` (`FlatWarning`), and what it was
    made from: `sources` (the root def and each group def expanded, once each, with `contentVersion`), the
    stamps of the node type, socket type and kind registries, the Library's epoch, the kind, and `groups`,
    the count of group expansions.
- `flat.cc` walks the def by the evaluator's rules: Tarjan's components on an explicit stack over the same
  vertices (kernel nodes and input sockets per frame), `follow`, `feed`, `child`, `checkGroup`,
  `setReplaced` and `computeInput`, each with its twin in `evaluator.cc` and `frame.cc`, and the same
  `GraphTopology` (`def.topology()`), so missing sockets and interior keys resolve as they do there.
- **The view shares the following code with the evaluator:** the topology, `SocketTypeRegistry::convert`, and the rule
  for a usable interface default, which we moved out of `evaluator.cc` into `usableInterfaceDefault` (`topology.h`).
  **The view does not share the evaluator's graph walk.** The evaluator's `follow`, `feed` and `computeInput` are
  members over its frames, kernel states, traces, dependents, budget and pins, and compute values as they go; sharing
  them would mean templating the hot path. `flat.cc` repeats them rule for rule, and the comparison test holds the two
  together.
- Tests: `test_graph_flat_random` (the comparison) and `test_graph_flat` (directed cases and the order).
- Docs: `flat.h`'s doc comments, "Flattening a network for a compiler" in `docs/embedding.md`,
  `docs/modules.md`, two entries in `docs/debugging.md`.

**Where the evaluator differed from §4, and the view follows the evaluator**

- **An interior key that names nothing** is a link to a missing socket: the topology lists only interior keys
  that `findInterior` finds, and is rebuilt when one stops being found (`GraphDef::topologyCurrent`). So the
  input is unlinked (its literal or default), not the type's default. Only an output of a group whose def has
  no `graph.output` gives the type's default. `feed`'s case of a key that names nothing is kept, with its own
  warning, but no test reaches it.
- **A node of unknown type:** the evaluator doesn't follow its inputs (`walk` needs a type), so its inputs
  are `NotFollowed` and nothing they read is in the view. A cycle through it isn't one to the evaluator.
- **Two more states:** `Error` (a cycle, a group that fails, a socket type that isn't registered, a constant
  whose conversion fails) and `NotFollowed`.
- **A cycle** is a strongly connected component, as the evaluator finds it: its nodes are in the view with
  `cycle`, their inputs on it are Errors, and a node that only reads one isn't marked (it fails with the
  cycle's error, as an input does). "A node after everything it reads" holds but on a cycle.
- **A chain step with no conversion** (an unchecked link, an interface type changed): a `Linked` or
  `RootInterface` input keeps its chain, with a warning, because the evaluator reports a failure of the node
  it reads before the conversion's. A constant fails at once: an Error.
- **The root's interface:** `value` is the interface default if it is a value of its type, else the type's
  default, before the chain (the evaluator's `external` with nothing set).
- **"Whether it is the node's default"** is `from`, with `origin`: a literal on a group node around the input
  counts as set (`Literal`, `origin` the group node), the group's interface default as a default.
- **A group of another kind** is a group whose kind differs from the root def's kind. For an evaluated root, a group
  of a compiled kind gets the same error that the evaluator gives. For a compiled root, a group of the evaluated kind
  also counts as a group of another kind. Groups nested deeper than 64 are an error as well.
- **A foreach node** is in the view (role Foreach, inputs followed) with an error, Unsupported.
- **A root** may be a kernel node, a foreach node or `graph.output`. The call returns InvalidArgument for a root that
  isn't a node of the def (or is a group or input node). The caller made that mistake, and the graph is not at fault.

**What the comparison covered** (the default run, 40 worlds of 100 batches)

- `seeds 1 to 40: 7513 graphs flattened, 26950 view nodes, 2578 group expansions, 115669 sockets compared
  (5489 failed in both), 8016 chain steps converted`
- `met: 490 chains of three or more types, 30 pass-throughs, 4156 links to a missing socket, 606 outputs of a
  group with no output node, 1255 interior outputs read, 44 inputs replaced by interior links, 405 cycles,
  332 group errors, 866 unknown nodes, 2860 root interface inputs`
- It fails if a long chain, a pass-through, a missing socket, a no-output group, an interior output or a
  replaced input never occurred.

**Mutations** (each made a test fail; run by hand, not kept)

- A kernel chain's last step dropped; constants not converted; literals ignored; cycles not found: the
  comparison.
- Interior inputs ignored (`replacedBy`): **survived at first**, as the comparison met no replaced input. Its
  interior edit now picks a group node, it counts replaced inputs and needs one; then it failed.
- The path dropped: both tests.
- Inputs followed in link order: **survived the order test at first** (see `docs/debugging.md`); with the
  structure changed, the order test failed. The comparison can't see the order.
- The tests were written after the code; none failed against it except as above.

**After the review**

- **The group budget** was missing. The evaluator counts group frames against `maxFrames` (now
  `GraphInstance::kDefaultMaxFrames`, 262,144, which `Evaluator` and `flattenGraph` both use); at the
  limit `child` sets `overBudget_`, the walk stops, and `endCall` fails **the whole call**: every socket asked
  for gets OutOfRange "the graph needs more than N groups, at node <path>", and results are dropped. The
  view does the same: a new kind `TooManyGroups` with that status is its only error, with no nodes, roots or
  warnings. `flattenGraph` takes the budget as a third argument, for an instance that set its own.
  - Test: a root with two groups of D16 (each Dk two groups of D(k-1)) needs 262,142 frames and agrees with
    the evaluator; D17's 524,286 give the evaluator's message exactly. A budget of 30 and 31 against
    `setMaxFrames` too.
  - 0.3 s in release, 1.2 s in debug (2.5 s before the frames used litestl `Vector`s; `docs/debugging.md`).
- **An unknown node's params** are sorted by name (they were in the order set).
- **Directed tests for each kind**, in a new `test_graph_flat_errors` (the fixture moved to
  `tests/graph/flat_fixture.h`): GroupTooDeep (64 nested fine, 65 an error, as the evaluator's), NoConversion
  (a closure linked into a float), Conversion (a group's null closure into a float), UnknownType (an
  interface input of an unregistered type, against the evaluator). **InteriorKeyNamesNothing has none:** it
  can't be reached through the API (see "Where the evaluator differed"); its doc says so.
- **A test pins the input order** (`testInputOrder`). The view lists three chains into a, b and c in that order, each
  node after its inputs, and it lists two roots in the order the caller gave.
- **The comparison** now compares the message, and the node and input where the view knows them. A cycle's
  origin is checked as the first member its message names. Failures along a chain (which hop fails, the
  view doesn't say) are counted apart: 504 of 5,489.
- **Ids:** a cycle's `at` is the node of its input the walk met first, while the text keeps the evaluator's
  sorted list. Warnings were already in the walk's order, de-duplicated by path, socket and kind; the links
  into one node are sorted by input key alone (the text had the source's id). The order test compares
  errors and warnings too (kind, socket, place in the view) and has a cycle.
- **Nits:** the `interior` and `replaced` counters count resolved reads (570 and 42 in the default run,
  where links gave 1,255 and 44); `checkGroup` gives the kind with the status, so no `strstr`; `find` says
  it is linear; `isDefault()` is false but for Value, Nothing and RootInterface (always true there: the
  value stands for what the host gives).
- **Mutations**, each failing a test: no NoConversion warning; inputs walked last to first; the cycle's `at`
  by sorted path; no budget; unknown params unsorted; the depth limit off by one; a group error's message
  changed (the comparison); GroupKind given as GroupMissing; `isDefault()` true for Linked.

**For G5**

- The key and `values` can be computed from the view alone: roots' indices, each node's type name, stored
  type version, marks and `cycle`, each input's state, chain (by type name), source node and output, and
  interface index; Errors are structure. Values: `Value` inputs (`value`, `from`, `origin`), `RootInterface`
  defaults, value params. `luminance` says which values the weights change.
- `FlatParam` is in the type's order, one per param, so a `structural` flag fits it; an unknown type lists what
  is stored (its params and pointers, sorted by name).
- `current(lib)` needs the defs again: `sources` has each one's `BlockId` and serial; a standalone root def has
  no block, so `current` will want the def (or the caller passes it). A def used by two group nodes is in
  `sources` once.

### G5 (2026-12-13, branch `a6-g5`)

**Built**

- `NodeTypeDef::valueParam(def)`: a param a program takes as a number. `NodeParamDef::value` is the flag (in
  padding: the struct's size is the same); `replaceKernel` wants it unchanged; a Pointer param can't be one
  (InvalidArgument). `FlatParam::structural`: true for `param`'s and for every stored param of an unknown
  type, false for value params and pointers.
- On `FlatGraph`, computed on demand (`graph/flat_key.cc`), so `flattenGraph` does no more for them:
  - `Vector<uint8_t> structureKey() const`;
  - `Hash128 structureHash() const`: `sipHash128` of the key with a fixed key; the caller doesn't hold the
    bytes;
  - `Vector<FlatValue> values() const`: entries of kind `ValueParam` (node, param index, the value), `Input`
    (node, input index, the converted value, `luminance`), `RootInterface` (and the interface index, the
    default before the chain), `Pointer` (the target block);
  - `bool current(const GraphDef &root) const`.
  - New fields: `runtime` (the key writes values through `props/value_io.h`, whose codec wants it) and
    `maxFrames`, so a host flattens again with the same budget.
- **The key's format,** version 1, in the view's order: a format byte; the kind; the roots by index; per node
  (tag `N`) its type name, stored and registered version (0 if unknown), a byte of marks, its role, its cycle
  by order among the view's cycles; per input (`I`) key, socket type, state, then a Linked's node, output and
  chain, a RootInterface's index and chain, an Error's kind and cycle order; per output (`O`) key and socket
  type; per param `S` (name, effective value as files write it: `storedValue`, then `writeValue`), `V` (name,
  value tag), `P` (name, has a target, target's block type); last the TooManyGroups errors (`E`). A socket type
  is a byte (registered or not) and a name (the name it had, empty in a chain). Strings and lists are
  length-first, numbers little-endian.
- Docs: `flat.h`'s doc comments (what equal keys promise), "Compiling again only when the program would
  differ" in `docs/embedding.md`, `docs/modules.md`, two entries in `docs/debugging.md`.

**What I found**

- **A bug in the view's sources, fixed.** `current` could say true while a fresh view differed. The view leaves an
  input unlinked, and does not expand the group, when the input's link comes from a group node's socket that the
  group's def doesn't have (or goes through an interior key that names nothing). When that def later got the socket or
  node, nothing that the view had recorded changed. The def's `contentVersion` and the ChangeBus's epoch changed, but
  the Library's epoch did not. `flattenGraph` now adds to `sources` every Live def a frame's group nodes point at and
  each def along an interior key's path (`addConsulted`). Shown failing first by `test_graph_flat_current`.
- **What moves what.** `contentVersion` moves with every edit of a def but labels, positions and extras (an
  extra moves nothing at all), including a group pointed at another def (`setGroup`, which also moves the
  epoch, as any reference written does), a pointer param's target, and an undo that restores the def's state
  (`assignGraphDef` stamps). The Library's epoch moves with a block made, deleted, restored, renamed, its data
  replaced, and any reference written anywhere. So `current` is false, with the same hash, after a rename, a
  delete of a pointer's target (the record stays, with its type) or an edit of a def the view never read.
  After a position, label or extra, `current` stays true (nothing in the view changed).
- **Registering a type late** moves the node type registry's stamp, so `current` is false; the unknown mark
  and `NotFollowed` inputs leave the key, so it differs (`testMarks`).
- **Type versions.** A node made by `addNode` has its type's version; one read from a file or put in by
  `insertNode` keeps the version it has, so the two differ only for nodes made before a type's version was
  raised. Both are in the key, so such a network compiles separately from a fresh one; G6 would upgrade them.
- **Values in files** are a tag and a body, numbers as f64 bits and i64 little-endian (`base/bytes.h` swaps on
  a big-endian host), enums and flags by key (`storedValue`): so one structure gives one key in two Runtimes
  whose enum items have other numbers (`testSameStructure`), and on wasm (the constants below run there).

**How the built code differs from §5, §6 and the brief**

- **Value inputs' luminance:** two views with one key may differ in an Input entry's `luminance` (a constant
  made through `color` to `float` and one given directly have one key). The promise covers it for
  RootInterface entries only. The luminance weights are in no key: a host that bakes them into code hashes
  them in.
- **An Error input's key** has its cycle's order too, and the input's socket type is written for every state
  (not only Value and Nothing): redundant for a known type, and it tells apart two unknown nodes' sockets.
- **"Errors that belong to no node"** are TooManyGroups only: every other error is named by an input or a
  node (a cycle, a foreach), which the key holds.
- **`sources`** holds more defs than "each def a group expanded" (above).
- **`values()`** lists a pointer whether or not it has a target, so its place is fixed by the key.

**Tests**

- `test_graph_flat_key`: the flags and their refusals; one key with other values (an unlinked input, a value
  param, a pointer's block, a list's length); other keys (a structural enum and string, which output is
  linked, an input linked, a pointer's presence and its target's type, an interface socket's type a link
  crosses, the kind, the roots' order); one key for a param set to its default, a constant through a converting
  group socket, nodes moved into a group, a duplicate and another Runtime; marks, a cycle, the budget; every
  field of a view with every record kind changed in turn, in the key (29) or not (16); injectivity (prefix
  names, a value whose bytes are the next record's, empty and unregistered chains); three hashes written down:
  `35d5bf517eccfdaac171f2adf7f72f35` (mix with a = 3 into an output), `77a14b207e7a8a4ce635edb8655e15cf`
  (every record kind), `6ce2214c639065ef2f75c7371ff86f0e` (over the budget). It runs in the wasm gate.
- `test_graph_flat_current`: 28 edits of the def, a group's def, the Library and the registries, each with
  what `current` must say and whether the key must change, and that a fresh view is identical when it says
  true.
- `test_graph_flat_key_random`: the random worlds (odd seeds by undoable commands, even ones with
  `test_graph_flat_random`'s extra edits, now in `flat_edits.h`), each def flattened after every batch. The
  default run (20 worlds of 100 batches): 7,720 views; `current` true 5,761 times, each compared with a fresh
  view, false 1,862 times; 27,491 pairs with one key, 3,084 of them with other values; values met: 2,380 value
  params, 747 pointers, 23,046 inputs, 547 root interface inputs. It writes the program a compiler would make from the view, apart from the key,
  and fails on two views with one key and two programs, with one program and two keys, with one key and values
  of two shapes, or with one key and one set of values but a difference a compiler reads.
- `test_graph_flat`'s order test: the two orders give one key and the same values. `r.sum`'s `gain` is a value
  param in the random world.

**Mutations** (each run by hand, not kept)

- Caught: no consulted defs (`test_graph_flat_current`); no chain in the key (`_key`, `_current`); structural
  values left out, enums by number, a value param's value in the key, no value type, no registered version, no
  marks, no input type, no TooManyGroups record, the flag ignored (`_key`, and most of them the random test);
  pointers left out of the values (`_key`, random); group sources not compared, the epoch not compared
  (`_current`, random); RootInterface entries left out (`_key` once it checked each kind, random).
- **Survived at first:** an Error's kind left out, as the field test changed a cycle's kind and so its order
  too; it now changes a group error's. The random test catches neither a missing chain nor the consulted defs:
  its edits make no chain that differs by an interface socket alone with the rest equal, nor a link to a socket
  a def gets later.

**For G6 or forgedcc**

- A node whose stored version is older than its type's has its own key until it is upgraded: G6 lets a kind do
  that (§7).
- forgedcc hashes in its compiler's version and, if it bakes them, the luminance weights.

**After the review** (2026-12-13)

The review couldn't break the key's encoding or `current` (15 mutations, each caught by some test). It found
one gap in §5 and gaps in the docs and tests.

- **Strings are structure.** Two nets that differed only in an unlinked `string` input's literal shared a key,
  and so did two that differed in a string RootInterface default; a program can't take a string as a uniform.
  Now each `Value` and `RootInterface` input writes a byte (whether its value is a string) and then the
  string, written as a param's value is; `values()` leaves such inputs out. The test is the value's type,
  after conversion, so a constant converted to a string is keyed by the string it became, and a string
  converted to a number is a value. `test_graph_flat_key_strings`: "uv" and "Col" give two keys; set to the
  default and never set give one; two string root defaults give two; a float made a string through a group
  has the key of that string given directly; a string made a float has the same key with other values. The
  random test asserts that no entry of `values()` is a string (283 strings met in the key).
- **The format stayed 1**, because no hash has been stored anywhere yet. Two constants changed, because
  every Value and RootInterface input gained a byte: `824d7c2459ed60abee788ad7278b3985` (the fixed net) and
  `8fa3ac7ad22394378e6d316df3da6c0f` (every record). `6ce2214c639065ef2f75c7371ff86f0e` (over the budget,
  no inputs) is unchanged.
- **Docs.** `node_type.h` and `embedding.md` say that the key trusts `valueParam`: a param a program can't
  take as a number (a string, an enum that selects code) should be a plain `param`, and the key fixes neither
  a struct value param's fields nor a list value param's length. `flat.h` and `embedding.md` say that a host
  that folds a value into its code must add that value to its own hash. The host loop in `embedding.md` now
  handles `flattenGraph` failing (the root node deleted: InvalidArgument) by drawing the fallback.
  `structureHash`'s doc gives its cost: it builds the whole key, about 117 bytes a node, 34 ms for 100,000
  nodes in release.
- **The registered version's field test** used to null the node's type, which also made enums be written by
  number, so the key differed even with the version left out. It now gives the ramp a copy of its type with
  only the version raised. Leaving the registered version out now fails that field test.
- **Injectivity of type names.** A pair of views whose names run into the bytes after them can't be built:
  after a name come versions and counts with zero bytes, which no name can hold (names stop at a NUL), and the
  records' tags don't line up again. So `test_graph_flat_key_bytes` (the injectivity cases, moved out of
  `test_graph_flat_key`) reads the name's length where it is written. Writing the name without its length
  fails it.
- **The random test checks less than its pair counts suggest.** Its `program()` reads the same fields the key
  writer does, so it can't show that a field is missing from both. And most of its equal-key pairs are a def
  flattened again with nothing changed. So the directed field tests carry the claim that each field is in the
  key. What the random test adds is pairs built on purpose. Every 10th batch, each def is copied (other block
  ids; node and socket ids are kept, as `duplicateBlocks` keeps them), and the copy must give the same key and
  the same values. The copy then gets value-only edits: a literal on its own node, a root interface default, a
  value param, and a pointer moved to another live thing. It must then give the same key, values of the same
  shape, and other values. A def whose view has a GroupRecursive error isn't copied, because the copy meets
  itself a level later and so gives another view. The test fails if any of these categories never occurs.
- **The default run now:**
  - 7,720 views;
  - `current` true 5,249 times and false 2,374, since each copy moves the Library's epoch;
  - 27,491 key-equal pairs, 3,084 of them with other values;
  - 770 copies, 2 not copied (recursive);
  - 447 copies with value-only edits: 428 literals, 41 root defaults, 182 value params, 11 pointers;
  - values met: 2,380 value params, 747 pointers, 22,763 inputs, 547 root interface inputs.
- **Mutations:**
  - Each failed a test: no registered version (`_key`'s field test); no string bytes (`_strings`); strings
    left in `values()` (`_strings`, random); a type name without its length (`_bytes`, the constants); a
    value param's value in the key (random).
  - The random test doesn't catch the missing string bytes: none of the two-view pairs it keeps differs
    only in a string.
- **-0.0 and 0.0** in a structural float param give two keys, because files keep the sign. This is left as
  it is: a shader can tell them apart.
