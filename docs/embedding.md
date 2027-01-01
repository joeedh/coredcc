# Embedding coredcc

Rules for hosting coredcc inside another process: an Unreal editor module, Maya, a
Node/NW.js addon, or a WASM page. The requirement is in architecture §2: coredcc owns no
global mutable state. Every registry lives in a `coredcc::Runtime`, and several Runtimes
may coexist in one process. The one exception is the N-API addon's env guard (see
[script-hosts.md](script-hosts.md), "Node and NW.js").

## litestl's process globals
coredcc accepts these. They exist once per copy of litestl linked into the process. In
Unreal, coredcc is exactly one module, so they exist once.

| Global | Where | Notes |
|---|---|---|
| Allocation tracker | `util/alloc.cc` (`getMemList()`, guarded by a mutex; a `thread_local` list for some paths) | Every `alloc::New`/`alloc` block is recorded, so leak reports cover the whole process, not one Runtime. `PermanentGuard` counts for each thread. |
| Task pool | `util/task.cc` (`TaskPool pool`) | Shared by every `parallel_for` caller. coredcc never calls `task::run` and never raises `ScopedBandCount` above 1. Calling `parallel_for` from inside a worker can starve the pool. |
| String keys | `util/string.cc` (`keymap`, `stringkey_idgen`) | `get_stringkey` interns into a global map with no lock. coredcc never calls it from worker threads. Interned strings are never freed. |
| Binding descriptors | `binding/` | Allocated with `new` and never freed, by design. coredcc builds its cached interface descriptors under `alloc::PermanentGuard`, on the main thread only. |

coredcc adds one global of its own, in N-API addons only:

| Global | Where | Notes |
|---|---|---|
| The addon's env | `bind/napi/addon.cc` (`g_env`, atomic) | The `napi_env` that the addon serves, one per copy of the addon. It guards litestl's globals above and its per-thread foreign host, which one env at a time may use. A failed `install` leaves it free; an env's cleanup hook frees it. |

## Host build flags
- coredcc builds with exceptions and RTTI off. When coredcc is the top-level project it
  turns them off for litestl too, so `_HAS_EXCEPTIONS` agrees in every translation unit.
  A host project decides its own flags.
- `/WX` is on by default only when coredcc is the top-level project (`COREDCC_WERROR`). A host
  may turn it on in any layout.
  - coredcc's own targets take litestl's include roots as system include directories, whoever
    added litestl (`coredcc_target_flags`). litestl's headers warn at `/W4`: built without
    this, `coredcc_command` and what it links fail with 998 errors (the `host_litestl_werror`
    test builds that layout).
  - A host whose litestl sits beside coredcc's sources under one include root would lose
    coredcc's own warnings that way. The `warning_probe` test catches it.
  - `COREDCC_LITESTL_SYSTEM` (default on) is for the host's targets: it marks a host-supplied
    litestl's targets `SYSTEM`. A host whose own include root is litestl's parent turns it
    off. ubertopo is one: its litestl targets export ubertopo's `source/`, so `SYSTEM` on
    them would hide warnings in every ubertopo header.
- **N-API when the host adds litestl first:** coredcc points litestl's `binding_napi` at the
  node-api headers (`LITESTL_NODE_API_HEADERS`) before it adds litestl. A host that adds
  litestl itself, as ubertopo does, must set that cache variable before it does, or litestl
  configures no `binding_napi` and `COREDCC_NAPI` is refused.
- **Tests that read litestl's sources** (`host_litestl_werror`, `spike_napi`, `testapp_napi`)
  take them from the litestl the build uses, so coredcc's `extern/litestl` can stay
  uninitialized in a host that supplies its own.
- coredcc's benchmarks are configured only when coredcc is the top-level project. A host
  has its own targets, and ubertopo has a `bench_bvh` too.
- coredcc's public headers use `__VA_OPT__`. An MSVC host that includes them needs
  `/Zc:preprocessor` on its own targets. coredcc sets it only on its own targets, and
  clang-cl rejects it.
- coredcc sets one floating-point flag, on one file: `bvh/kernels.cc` is built with
  `-ffp-contract=off` (`/fp:precise` under cl), because its triangle test needs unfused
  products. It is a source property, so it doesn't reach the host.
  - A host's `/fp:precise` means contraction on to clang-cl, and clang warns that the file's
    flag overrides it. coredcc turns that one warning off on that file
    (`-Wno-overriding-option`), since overriding the host there is the purpose. litestl's `attr` target
  has a PUBLIC `/fp:precise`, so linking `attr` would pass that to coredcc; coredcc
  doesn't link it.
- When the host already has litestl (ubertopo does, at `source/litestl`), coredcc uses
  that copy (`if(NOT TARGET util)`). The two pins must be compatible, and the host's pin
  wins.

- coredcc links litestl's `io` target, and through it the lz4 that litestl vendors. A host
  that has its own lz4 gets two copies of its symbols when both are linked statically.

## Files
- **What is saved:** the blocks that strong references lead to from the save roots. Those are Root
  and FakeUser blocks, blocks with Host pins, Detached blocks, and placeholders that were records in
  a file. A block that nothing leads to isn't saved, and neither are deleted ones.
- **A host checks `SaveReport` after each save.** It lists what a load won't give back:
  - issues: references that a provider's `serialize` and `forEachRef` disagree about;
  - blocks that only Host pins keep. Pins aren't saved, so set FakeUser on what must last;
  - Transient and Detached blocks, and what only Transient blocks lead to;
  - what loading it takes, to compare with `LoadLimits`: the limits of a 32-bit process are lower.
- A save fails, naming the types, when a block's or an attachment's type neither serializes nor says
  that it is Transient.
- `loadLibrary` takes damaged and hostile input. It is bounded by `LoadLimits`: 2 GiB and 1,048,576
  blocks by default, 128 MiB in a 32-bit process. The limits cover the library's own structures, the
  decompressed payloads, and the entries that providers read through `BlockReader`. Other memory
  that providers allocate in `deserialize` is theirs to bound.
- **File format version 2** (`lib/io/format.h`): a block's or an attachment's payload may carry a
  schema, and a file keeps each distinct schema once. A file without one is still read by a build that
  knows only version 1; a file with one isn't (Unsupported, "needs a newer build").
  [schemas.md](schemas.md) has the format, what each build reads, and the detail of the next three points.
  - **To write a type's payloads as fields of a schema** (names once per file, migrators, readable without
    the kit): keep a `FieldLayout`, change `out.bag` and `in.bag` to `out.fields` and `in.fields` (or give
    a `FieldView` when there is no bag per block), and raise the type's `payloadVersion`. `in.fields`
    still reads the named entries the type wrote before. Fields are then the payload's only content.
  - **A renamed field:** a type without migrators calls `layout.formerly("roughness", "rough")` after
    `FieldLayout::make` and checks `layout.status()`. A type that has migrators renames in the migrator of
    the version that renamed the field (`fieldedit::renameField`); `fields()` refuses a layout with former
    names for a type that has migrators (FailedPrecondition).
  - **Changes a rename can't say** (a split field, a new unit, a field inside a struct value) go in a
    migrator, one per older version, registered with
    `rt.ext<PayloadMigrators>().add(PayloadKind::Block, "acme.Light", 1, fn)` in the kit's registration
    function. Its input is untrusted, and read from the file alone. Once a type has one, every version from
    its lowest migrator up needs one, even one that changes nothing; older payloads enter at the lowest.
  - **Unread fields** are an `UnreadFields`, which the provider keeps and gives back to `out.fields`.
- A load isn't undoable and needs a library without records: clear the history first.
  `resolvePlaceholders` isn't undoable either: clear the history before it too.
- `appendLibrary` adds a file's blocks to a library that has some, with new ids. `appendUndo` is the
  same as an undo step. Blocks of a client other than coredcc need its provider's `rekey`, which may
  answer the id of a missing block to fill it.
- **Transient blocks** (the host's data, such as actors) aren't in the file. References to them
  load as MissingBlock records. Create them again with `createWithId` under the same ids, so ids
  must be stable across sessions. One that has slots or attachments of its own is a record without
  data, which keeps them until then. A command that does it uses `CreatedBlocks`, whose undo
  makes the record a missing one again.
- A type that was registered after a load reads its blocks with `resolvePlaceholders`.
- **Destroying a block that Host pins keep** (`destroyFromHistory`) makes it Doomed, not destroyed: it leaves the id
  index at once, `get` still works, and its data goes when the last Host pin does. History pins don't doom a block.
  `LibraryPin` holds a block with a pin, and `LibraryRef` is a weak handle to its Library (null once the Library is
  being destroyed). Both are main-thread only.
- **Not built:** choosing which blocks an append takes, and listing a file without loading it; `ignoreChecksum`, which
  would read on past a bad checksum; aliases for renamed structs, runtime owners and slot namespaces. Each waits for a
  host that needs it.
- **Custom properties are saved,** on any block whose struct has `custom`, a Transient block's record
  included. `coredcc.CustomProperties` is coredcc's type, so a host can't register a provider for it.
  - **Data that differs per block goes in a property's value, never in its default.** A default is part of
    the definition, and blocks share definitions: a default of each block's own makes a set and a file
    schema per block (about 8.5 KB each for 5 definitions, and a load about five times slower).
    [custom-properties.md](custom-properties.md), "In files", has the rest.
- **Kits in files:** a save names in a `KITS` chunk the kit and version of each block and attachment type
  it writes whose owner isn't `core`. A load without that kit keeps its blocks as placeholders whose
  messages name it; their fields can be read without the kit (`lib/read_fields.h`), and adding the kit and
  calling `resolvePlaceholders` reads them for real ([schemas.md](schemas.md)).
- **Copies in memory after each change:** save them with `SaveOptions::repeated` (`{repeated: true}` in TypeScript). It
  compresses several times faster, for somewhat more bytes, and providers may keep what they wrote for the next such save
  (`BlockWriter::repeated`).
- **From TypeScript:** `saveLibrary`, `loadLibrary` and `appendLibrary` (`bind/ts/library.ts`). Block and
  attachment providers can't be written in TS. `listPlaceholders`, `readFields` and `fieldDefs` list and
  read placeholders ([schemas.md](schemas.md), "Reading without the kit").
- **Several libraries** can share an executor and a history. A command is undone through a Context of
  the library it was done in; through another one, or when its library is gone, the undo fails.

## Graphs
- **Destroy order:** GraphInstances, then standalone GraphDefs, then the Library, then the Runtime. An
  instance of a block may outlive the block: it evaluates to errors then, until it is back.
- Payloads that a kernel made may outlive the Library. One that aliases a block's data is null then, so
  `get()` can be null even for a value that was there.
- A host that changes block data itself must call `ChangeBus::notify` with its owner, or graphs that read
  it aren't evaluated again. It may say which aspects of the data changed (`ChangeAspects`), so that
  kernels that don't use those don't run.
- **What a block answers to a query** (`Library::query`, and `NodeExecContext::queryBlock` in a kernel) may
  change only with a notification of the block, or a move of the Library's epoch: an override does move
  it. That holds for providers' `queryInterface` too. Otherwise a graph keeps the old answer, and calls a
  table or `self` that may be gone.
- **Kernels are pure:** what they give depends on their inputs and params, and on blocks they got with
  `useBlock`, `paramBlock` and `queryBlock`. One that reads anything else (a file, a clock, its own state,
  `userData` that changes) keeps its old outputs until `GraphInstance::clear`, `drop` or an edit.
- **An error is kept as a value is,** until something the kernel read changes, or `retry`. Cancelled isn't
  kept: the node runs again in the next evaluation that needs it.
- **Stopping and progress:** `GraphInstance::setMonitor`. Its functions are called while a graph evaluates,
  so they can't edit or evaluate.
- **Threads:** kernels run one at a time, on the main thread. `NodeTypeFlags::ThreadSafe` says that a kernel
  wouldn't mind otherwise; nothing uses it yet.
- **Memory:** every kernel that was needed keeps its outputs, and every element of a foreach with a state of
  its own keeps a graph's worth of them (`maxCached` of the node, `setMaxCachedKernels` of the instance).
  `memory` and `report` say how much, `drop` gives up a node's, and `clear` everything.
- **Values pin blocks:** a payload that aliases a block's data keeps the block, deleted or not, for as long
  as a socket or a client has the payload. `clear` lets go of the instance's.
- **Reloading code:** `NodeTypeRegistry::replaceKernel` (`replaceNodeType` in TS). Sockets, params and the
  version must be as they were. Types of a compiled kind can be [replaced and removed](replacing-node-types.md) whole.
- A program that evaluates graphs for the user's objects builds a standalone GraphDef around theirs, and
  connects with interior sockets (`graph/interior.h`). `tests/graph/test_graph_scene.cc` is an example.
- **Kinds** (`graph/kind.h`): a graph is of the evaluated kind, or of a compiled kind that a host registers
  with `GraphKindRegistry::add` (`forge.shader`, say), from a kit. coredcc evaluates only the first; a host
  compiles the other into something of its own.
  - **A node type has one kind:** `NodeTypeDef::kind`. A type of a compiled kind has no kernel, and may have
    no outputs.
  - **A def has one kind,** given when it is made (`newGraph(lib, name, kind)`) and never changed. It takes
    nodes of that kind, and `graph.input`, `graph.output` and `graph.group`, which belong to every kind.
    `addNode`, `insertNode` and `setGroup` refuse the rest (InvalidArgument).
  - **Commands, datapaths and scripts:**
    - `core.graph.new` takes an optional `kind`: absent or empty is the evaluated kind, one that isn't
      registered is NotFound with nothing made. It isn't remembered between runs, so a run without one is
      always evaluated.
    - A graph's `kind` member (of `coredcc.GraphDef`) reads it, and is read-only.
    - Scripts: `newGraph(ctx, name, kind)`, `nodeTypes(ctx, kind)` (what a graph of the kind may hold) and
      `graphKinds(ctx)`. A script's own node types are always of the evaluated kind.
    - `nodeTypes(ctx, kind)` is NotFound for a kind that isn't registered, so a typo is caught. So a def
      from a file whose kind this build doesn't know can't be listed by its own kind, though it still takes
      `graph.input`, `graph.output` and `graph.group`. For such a def, call `nodeTypes(ctx)` with no kind
      and keep the entries with `everyKind`.
  - **What checks no kinds:** undo (`restoreNode`, `restoreRef`), files, and a node type registered after
    its node was pasted. What they let in fails when it is evaluated (FailedPrecondition); nothing calls a
    missing kernel.
  - **A compiled def isn't evaluated:** `GraphInstance` refuses it (FailedPrecondition), and so does a group
    node that evaluates one. `core.driver.add` refuses it, and `SceneDrivers` reports one that a list names.
  - **A reader of a compiled def may use `GraphDef::topology()`** as the evaluator does. It reads no kind,
    so it works for a def of any kind, a kind that isn't registered included; a node type with no outputs
    has `outCount` 0. `tests/graph/test_graph_kind_topology.cc` holds it to that.
  - **A kind this build doesn't know** is kept by name. The def counts as compiled, takes no nodes but the
    three of every kind, and is saved back as it was.
  - **In files** the kind is in the graph's payload, at version 2. A build from before kinds loads any graph
    saved after them as a placeholder.
  - **A pointer can't say a kind:** a pointer param that names a graph accepts a graph of any kind. Check
    the kind where the pointer is read.
- **Upgrading old graphs** (`graph/upgrade.h`): a compiled kind may have a function that brings old nodes up
  to date, given as `GraphKindRegistry::add(name, upgrade)` where the host or kit registers the kind.
  - The upgrade function receives a `GraphUpgrade`, which holds the graph that coredcc just read and offers the
    edits that are safe at that point:

    ```cpp
    void upgradeMine(GraphUpgrade &u)
    {
      litestl::util::Vector<NodeId> old; /* first the ids: a replaced node is another object */
      u.def().forEachNode([&](const GraphNode &n) {
        if (strcmp(n.typeName().c_str(), "my.sweep") == 0 && n.typeVersion() == 1) {
          old.append(n.id());
        }
      });
      for (NodeId id : old) {
        GraphNodeChange c = std::move(u.changeOf(id)).value();
        c.node.typeVersion = 2;
        for (LinkState &l : c.links) {
          if (l.to == id && strcmp(l.toKey.c_str(), "curve") == 0) {
            l.toKey = "path"; /* and so for c.node.literals */
          }
        }
        if (Status s = u.replace(c); !s.ok()) {
          u.fail(id, s.message());
        }
      }
    }
    ```

  - **When it runs:** whenever a graph of the kind is read: a load, an append, a duplicate,
    `resolvePlaceholders`, and a restored payload (the undo of a `BlockSnapshot`). The undo of a graph command
    doesn't read, so it doesn't run then. A node type that is registered later upgrades nothing by itself,
    and neither does pasting an old node: that node is upgraded the next time its graph is read.
  - **It may** read the graph, look things up in the registries, replace nodes (`changeOf`, `replace`), add
    nodes and links with ids from `freeId`, set the defaults of interface inputs, and leave notes.
  - **It may not** touch the library or another block, not even to look at one (the library is loading, and
    the block may not be there yet), register anything, run commands, evaluate, keep pointers to what it was
    given, or use anything random: the same file must give the same graph each time.
  - **A node changes completely or not at all.** `replace` refuses what would make a file that can't be read
    again, and then changes nothing. The node keeps its id, its place and the blocks it refers to.
  - **It must leave a graph that is up to date alone,** since graphs are read far more often than files are.
  - **It can't make a load fail.** A node that it can't upgrade stays as it is, with a note from `fail`.
  - **What it did** is `GraphDef::upgradeReport()`: how many of the file's nodes were replaced and how many
    defaults were set, and the notes. It is of the last time the graph was read, and isn't saved. The load's
    own report doesn't mention it. Notes name nodes that may be gone since.
  - A kind without a function, and the evaluated kind, which can't have one, are read as they are.
- **Socket types and conversions** (`graph/socket_type.h`, `SocketTypeRegistry`; its doc comment has the
  table):
  - Built in: `bool`, `int`, `float`, `vec2`, `vec3`, `vec4`, `mat4`, `quat`, `string`, and `color`. A host
    adds payload types and enum types, and no other type with a literal.
  - **Payload types** are added by C++ type (`addPayloadType<T>`), or by name (`addNamedPayloadType("my.list")`)
    for graphs whose values are never made in coredcc, as those of a compiled kind. Both under one name, in either
    order, are one type.
  - **Enum types** (`addEnumType(name, items)`) take their items and default from an Enum `PropertyDef`:
    `addEnumType("proc.side", PropertyDef::enumProp("item").item("LEFT", 0).item("RIGHT", 1))`.
    - **A value is the item's key,** a String such as `LEFT`. `SocketType::enumMeta()` has the items, and
      `checkValue(value)` says why a value doesn't fit. `builtin(String)` and `typeOf` of a value answer `string`.
    - **At a path** a value reads as the item's number, as an Enum property's does. `SocketType::fromProp` and
      `toProp` translate between the two.
    - **It links only to itself,** not to `string`, `int` or another enum, unless a host adds a conversion.
    - If you register an enum type's name a second time, the registration succeeds when the keys, numbers, order
      and default all match. Otherwise it returns AlreadyExists.
    - **A node type's input** of an enum type is `NodeTypeDef::enumInput(name, socketType, defaultKey, uiName)`; its
      output is `output(name, socketType)`, as for any type. The enum type has to be registered first.
    - **Setting a value** (`setLiteral`, `setInterfaceDefault`, or a write to a path) takes the key or the number,
      and stores the key.
    - **A stored key that isn't an item** (the item is gone, or a group's input has another type now) isn't used: the
      input has its default. `GraphDef::checkLiteral(node, key)` and `checkInterfaceDefault(id)` say why, and a host
      that refuses such graphs calls them for its unlinked inputs. `useLiteral(on)` of one is FailedPrecondition.
    - **`string` and all enums share one stored text for each input.** A value that is set after the input's type
      changed takes the place of the old text, and only undo brings that back.
    - **A kernel** reads the key, and sets an output to a key. One that isn't an item is an error in `setOutput`, as in
      `GraphInstance::setInput`: a TypeMismatch that names the socket and lists the keys. A kernel that has to be
      fast converts the key to an integer or a bool of its own before its loop.
    - **A script** gives an instance's input, or its kernel's output, the key or the number. It always reads the key.
      Scripts can't register enum types or enum inputs.
    - **A table** stores an enum's column as text. A text column of a foreach feeds an enum input if every value
      is a key of it; an element whose value isn't one fails, with the column and the keys in the message. A
      conversion from `string` that a host added gets the texts that aren't keys instead.
  - **`color`** is linear RGB in the host's working color space, a Vec3 as `vec3` is. Alpha is a float of its
    own. A node type's input given as a Vec3 property with subtype `Color` is a `color` socket (in TS: the
    spec's `colors`); `ColorGamma`, and a Vec4 of subtype `Color`, stay `vec3` and `vec4`. `value.color` is
    its constant node.
  - **Only the socket says it is a color.** `builtin(Vec3)` and `typeOf` of a value answer `vec3`, so a
    color put in a table column (`elements.value.*`, foreach columns) is a `vec3` when it is read out.
  - **One table for every graph,** drivers and compiled kinds included: bool, int, float, vec2, vec3, vec4
    and color convert to each other; mat4, quat, string, enums and payloads to nothing unless a host adds a
    conversion. `addConversion` of a pair of the table is AlreadyExists. A link between two types that
    don't convert is refused (TypeMismatch).
  - A host defines **a closure type** (such as forgedcc's) as a payload type whose struct is empty. A closure
    socket has no literal and links only to sockets of its own type, both on nodes and on groups' interfaces.
  - **The luminance weights** (`setLuminanceWeights(r, g, b)`, `luminanceWeights()`): a `color` into a
    `float` or an `int` is the mean of its components weighted by them, computed as
    R + (g / s)(G - R) + (b / s)(B - R) with s = r + g + b, so a gray gives its own value exactly.
    - **Only the ratios between the luminance weights matter.** coredcc uses the linear Rec.709 weights (0.2126,
      0.7152, 0.0722) by default, and those three weights add up to 1. A host that passes them to a shader
      divides them by their sum. One weight may be negative (ACES AP0's blue). Setting the weights returns
      InvalidArgument if a weight isn't finite (or if their sum isn't finite and above zero).
      `luminanceWeights()` returns them as they were set.
    - **A host that works in another color space** (such as ACEScg) sets its own luminance weights at startup.
      The Runtime holds the weights as a setting, and **no file saves the weights.** A compiler should pass the
      weights as a uniform, because they are values that can change without changing the structure of the graph.
    - **Setting them** is Busy while a graph evaluates. Setting the values they already have changes nothing.
      A change costs a full pass: when next asked, every graph instance walks its whole graph and rebuilds
      its topology, and every foreach visits all its elements. Only the kernels fed by a color-to-number
      conversion run again.
  - **An older build** keeps a socket of a type it doesn't know (a `color` one, for a build from before it) by
    name, with its links; what it feeds fails as "a socket's type isn't registered", and the def is saved
    back as it was.

### Flattening a network for a compiler
`flattenGraph(def, roots)` (`graph/flat.h`) gives a `FlatGraph`: what the roots reach, with groups
expanded, as a value that points at nothing in the def. A host that compiles a graph (a shading network)
walks it and emits code. **It says what the evaluator would use**, case by case; it works for any def, and
`test_graph_flat_random` holds it to the evaluator.

- **Roots** are nodes of the def, in your order: kernel nodes (a material output with no outputs, say), a
  foreach node, or `graph.output`. The call returns InvalidArgument for a group node, an input node (or a node
  of another def). `roots[i]` holds the index in `nodes` of the i-th root. If you pass a root twice, `roots`
  lists that root twice.
- **`nodes`** come depth first from the roots, each after every node it reads (but for nodes on a cycle),
  following each node's inputs in its type's order. The order depends on the structure only: not on ids, the
  order of edits or links, or a hash map. Emit them in that order.
- **Groups are expanded.** No group node, `graph.input`, or `graph.output` inside a group is in the view. A
  node inside has its path in `at`: the group nodes it sits under, outermost first, then its own id. A def
  used by two group nodes gives two sets of nodes, each with its own path and inputs.
- **Each input is in one state:**
  - `Linked`: read output `output` of node `node`, then convert along `chain`, one step at a time. The chain
    is the output's type, each group interface socket the value crossed, and the input's type, with equal
    neighbours merged: the evaluator converts at every boundary, so a `color` through a `float` interface
    socket into a `color` input is `color, float, color`, and arrives grey.
  - `Value`: a constant, converted already. `from` says where it is from: a `Literal` set on the node at
    `origin` (this node, or a group node around it whose input feeds this one), or a default (`NodeDefault`,
    `InterfaceDefault` of a group's def, `TypeDefault`); `isDefault()` is true for the defaults (and for a
    `RootInterface`, false for the states with no value).
  - `RootInterface`: fed by the root def's own `graph.input`, which nothing fills when a graph is compiled.
    `value` is the interface socket's default (or its type's), before the chain; use it, or make the socket a
    parameter of the material, and convert along `chain`.
  - `Nothing`: unlinked, and its type has no literal (a closure). `value` is the null payload.
  - `Error`: the evaluator would fail here; `errors[error]` says why.
  - `NotFollowed`: an input of a node of unknown type. The evaluator doesn't follow them, since the node fails.
- `luminance` says a step of the chain is `color` to `float` or `int`, which depends on the luminance
  weights.
- **Params** are listed in the type's order with their effective value (`isSet` says whether one was set).
  A pointer has its target's `BlockId` and the block's type; not its data. A node of unknown type has what is
  stored, sorted by name, since the def keeps them in the order they were set.
- **Marks, not errors:** a node of an unknown type (`unknownType`, sockets as last known) and a node of
  another kind than the def's (`otherKind`). Fall back and report.
- **`errors`:** a cycle (nodes on it have `cycle`, and their inputs on it are Errors); a group with no def, a
  missing one, one of another kind than the root def's, one that contains itself, or nested deeper than 64; a
  foreach node (not expanded); a socket type that isn't registered, or a constant whose conversion fails,
  where a value is converted. A cycle's `at` is the node of its input the walk met first; the status's text
  lists them by path, as the evaluator's does.
- The evaluator limits the number of group frames. It stops at `maxFrames` frames (262,144 by default,
  `GraphInstance::kDefaultMaxFrames`) and fails the whole call. Every socket that you asked for then gets the
  same OutOfRange error, which names the group node where the evaluator ran out of frames. The view does the
  same: past the budget it has one `TooManyGroups` error with that status, and no nodes, roots or warnings. Pass
  an instance's own budget as `flattenGraph`'s third argument if it set one. 262,144 frames flatten in about 0.3
  s (release).
- **`warnings`:** what the evaluator works around, in the order the walk met them, once per node, socket and
  kind. A link that names a missing socket is ignored, and its
  input is unlinked (an interior key that names nothing is one of these). An output of a group whose def has
  no `graph.output` is its type's default. A step of a chain with no conversion fails when a value comes.
- **What it was made from:** `sources` (the root def, then each def a group expanded or whose interface or
  nodes a group's sockets were found in, with its `contentVersion`), the stamps of the node type, socket
  type and kind registries, the Library's epoch, and the group budget (`maxFrames`).

```cpp
const NodeId roots[] = {materialOutput};
Result<FlatGraph> flat = flattenGraph(def, roots);
CDCC_TRY(flat.status());
for (const FlatError &e : flat->errors) {
  report(e.at.toString(), e.status.message());
}
for (const FlatNode &n : flat->nodes) {
  if (n.unknownType || n.otherKind) {
    emitFallback(n);
    continue;
  }
  for (const FlatInput &in : n.inputs) {
    switch (in.state) {
    case FlatInput::State::Linked:
      emitRead(in.node, in.output, in.chain); /* a cast per step of the chain */
      break;
    case FlatInput::State::Value:
      emitUniform(in.value);
      break;
    default:
      break; /* RootInterface, Nothing, Error, NotFollowed */
    }
  }
  emitNode(n.typeName, n.params);
}
```

### Compiling again only when the program would differ
A compile is slow; most edits change a number, not the program. A view tells the two apart.

- **Params are structural or values.** `NodeTypeDef::param(def)` is structural: its value picks the program
  (an enum mode, an attribute's name). `NodeTypeDef::valueParam(def)` is a value: the program takes it as a
  uniform (a color, a factor). An evaluator treats both alike. A pointer param is neither (a value param can't
  be one): whether it has a target and the target's block type are structure, which block is a value. A
  node of unknown type has all its stored params structural. `FlatParam::structural` says which.
- **The key trusts `valueParam`, whatever the param's type.** A param that a program can't take as a number,
  such as a string or an enum that selects code, should be a plain `param`. The key doesn't fix the fields of
  a struct value param or the length of a list value param.
- **An unlinked input's value is a value;** whether it is linked, and its chain, are structure. A string is
  the exception: a program can't take one as a uniform. So a `Value` input's string, and a `RootInterface`'s
  string default, are in the key and not in `values()`. Every other literal (bool, int, float, vectors,
  color, mat4, quat) is a value.
- **A host that folds a value into its code** (multiplies a constant out, drops a branch on a bool) has a
  program that depends on that value, which the key leaves out. It hashes the folded values in with the key,
  or it doesn't fold.
- **`structureKey()`** is bytes equal for two views a compiler makes one program of, on any machine and in
  any session; `structureHash()` is their SipHash-128 with a fixed key. Not in it: ids, paths, labels,
  positions, where a value came from (`from`, `origin`, `isDefault()`), warnings, errors' texts, the stamps,
  and the values. A structural param set to its default and one left at it give one key, and so do nodes
  moved into a group with the same chains, and a constant reached through a converting group socket or given
  directly.
- **`values()`** is the rest, in the view's order: per node its `Value` inputs (converted) and `RootInterface`
  inputs (the default, before the chain), then its value params and pointers (the target block). Each names
  its node and input or param by index. Two views with equal keys have lists of one length, whose entries
  match in kind, place and type: a program built for one is filled from the other's list.
- **A list's length isn't in the key.** A host that sizes a buffer by a list param (a ramp's stops) makes it
  structural, or fixes a largest length.
- **The luminance weights aren't in the key.** A `Value` that crossed `color` to a number has them applied
  (`luminance` is set on its entry); a `Linked` or `RootInterface` input with such a step is converted by the
  program, so a host that bakes the weights into its code hashes them in, with its compiler's version.
- **`current(rootDef)`** says whether `flattenGraph` with the same roots and budget would give this view
  again. It compares what the view was made from: the root's and each source's serial and `contentVersion`,
  the registries' stamps, the Library's epoch. It is never true when a fresh view would differ; it is false
  for some changes no compiler sees (a block renamed or deleted elsewhere, a node added that nothing reads,
  a param set to what it was): the hash settles those. Positions, labels and extras move nothing, so after
  them it stays true.
- **A block a pointer names** (an image) changes without the network changing: hear it on the `ChangeBus`, as
  any block's change.

The host's loop:

```cpp
if (!flat.current(def)) {
  Result<FlatGraph> fresh = flattenGraph(def, roots, flat.maxFrames);
  if (!fresh.ok()) {
    /* A root is gone (the output node deleted): InvalidArgument. The material has no
     * output now, so draw the fallback until the user gives it one. */
    program = fallbackProgram();
    return;
  }
  flat = std::move(fresh).value();
  Hash128 h = combine(flat.structureHash(), myCompilerVersion, myWeights);
  if (!(h == program.hash)) {
    program = compile(flat); /* slow */
    program.hash = h;
  }
  program.fill(flat.values()); /* uniforms, textures */
}
```

### Checking a graph without evaluating or flattening it
A reader that translates defs one at a time (a bridge to another evaluator, say), or an editor that marks what is
wrong without choosing roots, can't use what the evaluator or `flattenGraph` report: both see only what a pull or a
root reaches. It checks each def itself. Edits that check nothing let each of these problems in: undo
(`restoreNode`, `restoreRef`), `insertLink`, files, and a node type registered after its node was pasted. An
ordinary `link` inside a group's def can also close a cycle in every def that uses it.

| Problem | Of | The check |
|---|---|---|
| Unknown type | a node | `!node.type()` |
| Another kind | a node | `!node.type()->belongsTo(def.kind())`; a foreach in a compiled def is one |
| Group missing | a group or foreach node | `def.groupTarget(node)` is null: no def, a deleted one, or a block that isn't a graph |
| Group of another kind | a group or foreach node | `groupTarget(node)->kind() != def.kind()` |
| Group contains this def | a group or foreach node | its def is `def`, or reaches it through groups |
| Cycle | an input | `graphCycles(def)` (`graph/cycles.h`) |

- The library has no `graphProblems` function that lists all six kinds of problem. Each reader would shape it
  (how many problems a node gets, what a nested def's cycle means), so it waits for the first one. Interior
  links stay valid in compiled kinds: refusing them would change what `link` accepts, for no reader yet.
- **One problem per node, in the evaluator's order:** unknown type, then another kind; for a group, missing,
  then kind, then recursion. So in A → B (another kind) → A, both groups are "another kind", as the evaluator
  says.
- **Per def.** A problem inside a group's def is that def's, listed once. `flattenGraph` reports it once per
  path that reads it, and only if something reads it.
- **Check recursion first.** In a world where a def contains itself, reach tables aren't cached, so
  `graphCycles` over N defs costs O(N²), and what it lists depends on where its walk started. The example
  looks for cycles only when no def contains itself.
- **`graphCycles` can list more than the evaluator reports.** A `Cycle` error of `flattenGraph` whose `at` is a
  node of the def names an input that `graphCycles` lists; `test_graph_flat_random` checks it. Its doc comment
  lists what else it lists:
  - a cycle that a def using this one cuts: with def T's cycle through `k.a`, a group node on T whose
    interior input `@k.a` is linked replaces what `k.a` reads, and the def it is in evaluates. A reader that
    refuses that def because T has cycles refuses a graph that works;
  - a cycle through a node of unknown type, or through a group of another kind or nested deeper than 64;
  - a cycle that nothing reads.
- **Its order follows ids:** by node id, then key. It doesn't change when a link is removed and made again,
  by undo or by a save and load.
- **Cost:** the walk over the defs and `graphCycles` are linear in what they visit; `contains` walks the defs
  below a group, so a chain of N nested defs costs O(N²) to check.
- **A test runs this code as written:** `tests/graph/test_graph_check.cc` has the functions below, copied.
  Change one with the other.

```cpp
enum class Problem { UnknownType, OtherKind, GroupMissing, GroupKind, GroupRecursive };

/* Whether `from` is `def`, or contains it through groups. */
bool contains(const GraphDef &from, const GraphDef &def)
{
  std::vector<const GraphDef *> stack{&from};
  std::unordered_set<const GraphDef *> seen{&from};
  while (!stack.empty()) {
    const GraphDef *d = stack.back();
    stack.pop_back();
    if (d == &def) {
      return true;
    }
    for (const GraphTopology::Group &g : d->topology()->groups) {
      const GraphDef *target = d->groupTarget(*g.node);
      if (target && seen.insert(target).second) {
        stack.push_back(target);
      }
    }
  }
  return false;
}

/* A node's first problem, in the order the evaluator checks them. */
std::optional<Problem> problemOf(const GraphDef &def, const GraphNode &node)
{
  const NodeType *type = node.type();
  if (!type) {
    return Problem::UnknownType;
  }
  if (!type->belongsTo(def.kind().c_str())) {
    return Problem::OtherKind; /* a foreach in a compiled def is one */
  }
  if (!hasGroup(type->role)) {
    return std::nullopt;
  }
  const GraphDef *target = def.groupTarget(node);
  if (!target) {
    return Problem::GroupMissing;
  }
  if (strcmp(target->kind().c_str(), def.kind().c_str()) != 0) {
    return Problem::GroupKind;
  }
  if (contains(*target, def)) {
    return Problem::GroupRecursive;
  }
  return std::nullopt;
}

struct NodeProblem {
  const GraphDef *def;
  NodeId node;
  Problem problem;
};

struct Check {
  std::vector<NodeProblem> nodes;
  /* The defs with cycles, and theirs. Not looked for when a def contains itself. */
  std::vector<std::pair<const GraphDef *, litestl::util::Vector<GraphCycleInput>>> cycles;
};

/* The problems of `root` and of every def it reaches. */
Check check(const GraphDef &root)
{
  std::vector<const GraphDef *> defs{&root}, stack{&root};
  std::unordered_set<const GraphDef *> seen{&root};
  while (!stack.empty()) {
    const GraphDef *d = stack.back();
    stack.pop_back();
    for (const GraphTopology::Group &g : d->topology()->groups) {
      const GraphDef *target = d->groupTarget(*g.node);
      if (target && seen.insert(target).second) {
        defs.push_back(target);
        stack.push_back(target);
      }
    }
  }
  Check out;
  bool recursive = false;
  for (const GraphDef *d : defs) {
    d->forEachNode([&](const GraphNode &n) {
      if (const std::optional<Problem> p = problemOf(*d, n)) {
        out.nodes.push_back({d, n.id(), *p});
        recursive = recursive || *p == Problem::GroupRecursive;
      }
    });
  }
  if (recursive) {
    return out; /* fix that first: the cycles depend on where a walk starts */
  }
  for (const GraphDef *d : defs) {
    litestl::util::Vector<GraphCycleInput> cycles = graphCycles(*d);
    if (cycles.size() > 0) {
      out.cycles.emplace_back(d, std::move(cycles));
    }
  }
  return out;
}
```

## Layouts
- **Text is untrusted.** `parseLayout` is linear in it and refuses what is over `LayoutLimits`. A Layout
  is well formed, but may name what doesn't exist.
- **Call `validateLayout` once everything is registered,** with the struct of the Context's root. A
  struct that is registered later only gives warnings.
- **It knows static defs only.** An enum key that only a dynamic hook adds is a warning, and a path that
  it accepts can still fail in a given document.
- **`commandOptions` needs the last-used inputs at the root:** `LastUsedStore::addCollectionTo`, with its
  default name. Its members are at the JSON's `optionsPath`.
- **A `command` element of an Interactive command** is a warning: the frontend begins the command with
  `beginInteractive` under the element's prefix, and changes it with `updateInteractive`.
- **`CollectionAccessor::staticItem`** lets it see the struct of one item by its key, for collections
  whose items have structs of their own.
- **coredcc resolves a node's own paths against the prefix of the node's parent.** A path with a leading `/`
  starts at the Context's root instead. The paths that a Layout and its JSON give start with `/`, so a Context's
  own prefix doesn't change them.
- **The JSON** (`layoutToJson` in C++, the `parseLayout` facade, and `parseLayout` in TS) has `version`, 1,
  at its root: fields are only added under it. Each node has its `kind` and what was written, and the joined
  `effectivePath`, `prefix` (a `command` element's, with its own `path`), `optionsPath` and condition paths,
  so a frontend joins nothing. `attrs` has the host's `data-` attributes, and all of a `custom` node's.
- **The kinds `command` and `commandOptions` were `tool` and `toolOptions`** until the naming pass
  (2026-11-26). The version stayed 1, because no frontend outside the tree read them.
- **Versions.** `<layout version="2">` in a coredcc that knows 1: elements and attributes that it doesn't
  know are skipped, and `validateLayout` warns of each. Without a version, or with 1, they are errors.
  `list`, `menu`, `include` and `slot` are reserved, also inside a `custom` node.
- **`<tool>` and `<toolOptions>` are errors** that name `<command>` and `<commandOptions>`, in a file of
  any version and also inside a `custom` node, where another unknown name would be the custom node's own
  child.
- **Conditions** are of a Bool, an enum's key, a pointer (it points to something), a collection's
  length (it isn't 0) or a String (it isn't empty). One without a value is false, also if it is
  negated. `conditionHolds` is the rule, in C++ and in TS.
- **Missing data.** coredcc hides a container whose own `path` currently names nothing (`containerIsThere`),
  unless `validateLayout` reports an Error about that container. A prop shows why it has no value, and a
  `command` element is disabled when `canInvokeAt` gives a reason.
- **`canInvokeAt` and `InvocationChecks`** ask each command's `canRun`, so keep those cheap. While an
  interactive command is open (or a stray error is pending), `canInvokeAt` gives every `command` element a
  reason.
- **The active item as a prop** is the collection's own pointer member (`activeItem`), not
  `items.active`, which can't be null.
- **`invokeAt` runs a `command` element's invocation under its prefix,** which is resolved when it starts: undo and redo run where
  it ran, also if the prefix's path leads elsewhere by then. The command's own paths are under the prefix
  too, unless they start with `/`.
- **One `beginGesture` for each drag,** and `cancelGesture` for Escape. It takes back the gesture's sets
  as far as they are the last commands, and the runs given the gesture (`run(ctx, id, inputs, {gesture})`,
  `runInputsGesture`). Runs of a script command with `folds` under one gesture are one undo step
  (`docs/script-hosts.md`, "Script commands that fold").

- **Not built:** a registry of layouts by name (`include` and `slot`), list templates and menus (reserved, and refused by
  this version), localization (a host translates `label` and `description` by node id), and a unit per host (a host
  passes its own unit to `formatNumber`). Each waits for a frontend that needs it.

## Threading
- The public API is single-threaded, on the host's main thread.
- Foreign (JS) interface implementations are thread-affine. Parallel algorithms check
  the `threadAffine` flag and either run serially or gather foreign data on the main
  thread first.
  - **Under N-API, a foreign call from another thread fails at once** with "no foreign host": litestl's host is
    per thread, and only the thread that loaded the addon has one. The slot's Status is Internal. Nothing waits
    for the main thread.
- **Queries of a `GeometryBvh`, `Bvh` or `AnyBvh` are const.** Several threads may query one BVH at once, but no
  thread may query a BVH while it is being built or refitted.
- **coredcc uses litestl's task pool** (`parallel_for`) in these places, and nowhere else so far:
  - BVH builds of more than 4,096 primitives and refits of more than 16,384 (a partial refit by the
    leaves it touches). `BvhOptions::parallel = false` keeps one on the calling thread. A build that
    already runs on a worker is serial.
  - `evaluateScene`, for the scene's BVH only. `rt.ext<SceneSettings>().bvh.parallel = false` keeps it
    off the pool; `leafSize` and `bins` are there too.

## Objects and geometry of a host
- A block type that implements `Transformable` is an object, and one that implements `Spatial` has
  geometry. coredcc asks them when it evaluates or picks, and keeps nothing that it can't ask again.
- A block type that implements `RenderGeometry` can be drawn by a renderer ([render-geometry.md](render-geometry.md)).
  Its struct gets the member `activeAttributes` from `coredcc.ObjectData`, so it must not have one of its
  own: nothing checks this yet, and a member of that name would hide coredcc's. `custom` and `attachments`
  are reserved too ("Attachments on the datapath").
- **Graphs and `evaluateScene` don't ask again** unless they hear of a change. What a block answers to `queryBlock` (whether it
  implements an interface, and everything the interface's slots return) may change only with one of:
  - a notification of the block: what `setValue` and the commands do, `writeTransform`, `writeParent`, and
    `ChangeBus::notify` with its owner after the host moved the object itself;
  - `invalidateData` after the host changed its geometry (also for the data block of an object: notify
    the block that has the Spatial). Its kinds are the change's aspects, so a kernel that asked for the
    positions doesn't run for a selection: name all that changed;
  - a move of the Library's epoch that names the block: creating, deleting and restoring it,
    `onHostDestroyed` and `onHostRestored`, a report of its references (`writeRef(owner, …)`,
    `noteRefAdded`, `noteRefRemoved`, `noteRefsChanged(owner)`; see "References between blocks"), an
    override, an attachment, `adoptData`. A block's data pointer may change only with one of these, or
    with a notification of the block.
- **The narrowed rule** (the evaluator plan, OQ1): an epoch
  move means that the blocks it names changed, not that anything did. `evaluateScene` reads which blocks those
  were from the Library's change log and looks up only them again (`Scene::Counters::patches`). Only a report
  that names no block means anything changed: two-argument `writeRef`, `noteRefsChanged()`, a report with a null
  owner, loading a file. So a block whose answers depend on another block (its bounds on a shared buffer, its
  parent on a lookup in a table of the host's) must be notified, or named, when that other block changes.
  - A type that can't say so sets `BlockTypeInfo::askOnEpoch`: its kept bounds are then asked for again at
    every move of the epoch, as before. Script object types (`defineObjectType`) have it.
  - Places are stable (the evaluator plan's S3): an object that leaves (deleted, unlinked, taken away by its
    host, a parent that no member needs any more) leaves its place vacant, and one that comes takes its old
    place back, a vacant one, or a new one at the end. None of these looks every object up again. A rescan of
    the scene's member cells (16 or more linked at once, `setValue` of a pointer of the scene) still does, and so
    do more than max(64, places / 4) vacant places, which lays the places out again (`Changes::all`).
  - `SceneSettings::patchLookups = false` looks every object up after each epoch move, as before: a reference
    for differential tests.
  - `SceneSettings::auditLookups = true` checks each patched evaluation against a fresh lookup, and fails it
    with Internal, naming the block and what differs: a host can run its tests with it on to find answers that
    change without a notification or a report naming them. It doubles the foreign `read` calls; its own calls
    aren't counted. coredcc's native test documents turn it on in debug builds. Reading a failure:
    [debugging/scene-and-graphs.md](debugging/scene-and-graphs.md#scene-evaluatescenes-lookup-audit-fails).
- If a graph's result is old, `GraphInstance::setIncremental(false)` says whether a notification is missing.
  If a scene's is, `SceneSettings::incremental = false` does the same: evaluateScene then evaluates every
  object each time. The scene's time is compared in each evaluation, so writing `Scene::frame` needs no
  notification.
- **An object that the host takes away** (`onHostDestroyed`) isn't an error for undo, redo or a drag. What
  they would have written to it is written when it is back: `onHostRestored` calls its `writeChannels`, so
  its data must be there by then. If it can't be written just then (an evaluation is going on, an error is
  pending), the next `evaluateScene` does it.
- **Bounds are kept** for a data block (or an object) whose type implements Invalidation. Its bounds are asked for
  again after `invalidateData` with Topology or Positions, another notification of the block, a move of the
  Library's epoch that names the block, or one that names nothing; for a type with `askOnEpoch`, after any move of
  the epoch. Without Invalidation they are asked for in each evaluation.
- **Flags and locks** are written with the optional slots `setFlags` and `setLocks` of Transformable. The commands
  for them leave out objects that don't have the slot.
- **Paths to a host's object** (`scene.objects[0].transform.location`) go through `coredcc.SceneObject`: they read a
  copy of its channels, one for each block that was asked for, and write with `writeChannels`.
- **Channels that something else drives** (animation, a rig): implement `OverrideProvider` and give it to the
  Library with `setOverrideProvider`. Evaluation and all commands ask it. The stored values stay. Post a
  notification when its answers change. Clear it before it ends.
- **Parents are kept alive** by their children, and saved with them, also when they are in no scene.

## A host's own scenes
- The Context's scene may be of any type for paths and layouts: `scene.x` goes through its struct.
- `evaluateScene`, `pickScene` and the commands need a `coredcc.Scene`. There is no interface for another type's
  membership yet.
- **To mirror a scene of the host's:**
  - make one `coredcc.Scene` for each of them (`newScene`), not a GC root if it shouldn't be saved as one;
  - give the host's objects blocks whose type implements Transformable, as above;
  - when the host adds or removes objects, call `Scene::addMany` and `Scene::removeMany` with the scene, outside
    of undo (the host's own undo does it again). The Scene methods that change members or the selection take the
    scene's block, so that they report each cell to the relations index (see "References between blocks");
  - leave out `core.scene.link`, `core.scene.unlink` and `core.object.delete`, or give them the host's commands'
    work: they change the mirror only;
  - the selection is the mirror's. Listen to `selectedObjects` and `activeObject` of the scene, and set them with
    `setSelection` and `writeRef(scene, activeCell(), id)` when the host's change.
- **For drawing:** `Scene::results()`, with `lastChanges` for what is different. Scripts have `sceneResults`.
  - Results are by place, and a place keeps its object while the object stays, so a renderer can keep per-place
    state. A place listed in `lastChanges().places` may hold another object than before, or none: compare the
    handle in `evaluatedObjects()`, and drop what was kept for the old one.
  - A vacant place has a null handle and `EvalStatus::Vacant`: skip it. Places past the last count are new, and
    are listed. `Changes::all` comes only when the places were laid out again.
  - `lastChanges().places` has parents before children, and no other order. Compare it as a set.
  - **What a step costs:** after a command, its undo or a notification, `evaluateScene` visits the blocks that
    changed and what is below them, whatever the size of the scene. These still cost time that grows with it:
    - a build of the BVH, when an object is added past the last place or first gets bounds (about 0.1 ms at
      6400 objects);
    - a full lookup: an unnamed report, a rescan of the scene's member cells, or a compaction (above);
    - a long chain of parents: a reparent walks up it, and a change in it reaches everything below.
  - The places aren't in the scene's order and members aren't first; nor are `children()` and the BVH's region
    queries. Compare them as sets, or sort.
  - **Why places are stable.** Rejected: dense places with a remap. A removal that renumbers later places costs O(n)
    (about 0.3-0.5 ms at 6400 objects) and reports `Changes::all`. A vacant place costs O(1); a compaction lays
    places out again above max(64, places / 4) vacancies.
  - **Measured** (`node tools/bench.mjs scene_commands`, clang RelWithDebInfo, ms at 400 / 1600 / 6400, medians of four
    runs, 2026-12-16): an evaluated delete 0.030 / 0.024 / 0.030, from 0.090 / 0.342 / 1.391 before the patches; its
    evaluation alone 0.0030 / 0.0026 / 0.0037; a reparent 0.017 / 0.013 / 0.015; a selection click 0.009 / 0.010 / 0.011.
    The bar was that the evaluation's share at 6400 stays within 1.5x of its share at 400: met. Set data and add
    still grow with the scene, because they build the BVH.


## Graphs that drive objects
- `registerDriveTypes(rt)`, after the scene's and the graph's types and commands. Then one `SceneDrivers` per
  Library that should be driven: `SceneDrivers::make(lib)` makes it the Library's `OverrideProvider`.
- **Destroy it before the Library,** as any graph instance. If the Library goes first, it does nothing more.
- **The document's list of drivers** (`drive/driver_list.h`, a block named "Drivers") names the graph blocks
  that drive the document's objects. `core.driver.add` makes it when there is none;
  `core.driver.remove` takes a graph out of every list. Scenes don't list graphs, so a duplicated scene
  drives nothing twice. An appended file may bring a second list: every list drives, each graph once.
- **For paths,** give the root struct `addDriverGraphsMember(root)`: the collection `driverGraphs`.
- In them: `scene.drive.<kind>` drives a channel of an object, `scene.object.state` reads an object's evaluated
  state, `scene.time` gives the time. A graph evaluated by itself has no states to read.
- **Another provider** (animation) goes through `SceneDrivers::setInner`. It is asked first; the graphs win where
  both drive a channel.
- What can't work is in `SceneDrivers::diagnostics()`; the objects concerned are ModelFailed, and so is what
  a graph computes from them.

## Scenes in files
- Objects and scenes are saved with the library. The Context's scene isn't: set it after a load.
- Register transform types before loading, or after: the objects of a type that isn't there stand where
  their parents are; their channels are kept, and read when it is registered, by the same rule either way.
  Each type and version has a layout of its own in files (`docs/schemas.md`, "Objects"). Objects saved
  before 2026-12-12 load as placeholders (`docs/debugging.md`).
- **A transform type in TS** has all of it: `defineTransformType` takes full channel specs, `version`, `upgrade`,
  `pivot` and `evaluateMany`. With thousands of objects, give it `evaluateMany`: a call into a script for each
  object costs more than the work in it.
- **A transform type that changes its channels** raises `TransformTypeInfo::version`, and has an `upgrade`
  slot that changes what older files have. A newer file's channels are kept whole (`unreadFields()`). A
  value no channel takes is kept whole too, with the def it came with, and saved before the object's own
  channels: a reader takes the last value of a name that its channel accepts. From an older version,
  `upgrade` sees every kept field (plain ones as values); one it leaves alone stays kept whole.
- What a newer build put into an object or a scene is kept, and saved again. `dataMatrix` and `parentKey`
  are reserved. `ObjectEval::dataWorld` is what to draw an object's data with.
- **A pointer field an object keeps keeps its target alive for the object's life,** also while another
  transform type hides the field (an undo can bring it back). Before 2026-12-12 a change of type let the
  target go.
- A duplicated or appended scene isn't a GC root (`BlockFlags::Root`); an appended one has FakeUser.

## Units and frames
- Values are stored in base units (meters, radians, seconds). A scene's `units` say how they are shown,
  and hold the frame rate. `Context::units()` gives those of the active scene.
- `formatValue` and `parseValue` (`api/format.h`; `cdcc.format` and `cdcc.parse`) turn a path's value into
  text and back.
- `formatValueAs` (`cdcc.formatAs(ctx, path, value)`) is the text `formatValue` would give if `value` were
  stored at the path, for a value that isn't written yet, such as a slider's while it is dragged. The value
  is coerced and clamped as `setValue` would, and a value of the wrong kind is `setValue`'s error. Nothing is
  written, recorded or notified, and a read-only member can be formatted too. `cdcc.formatUnit` differs: it
  takes any number, but shows it in the property's own display unit, not the scene's.
- **Light families:** `Illuminance` (lux; footcandle, `fc`, is the literal 10.763910416709722 lx), `LuminousIntensity` (candela), `Luminance` (nit, printed `cd/m²`; `nt` and `cd/m2` parse) and `Exposure` (EV). EV is a base-2 logarithm, so its family has one unit that only labels and stores the number. A unit's name must be an identifier: it is an item key of a settings enum.
- **Scene setting:** only `Illuminance` has one, `illuminanceUnit` (`lx` by default), written on every save. A family with one unit has no setting.
- **Adding a family:** `kUnitFamilyCount` in `props/units.h` is one past the last enumerator. The doc comment there lists the other places that name each family by hand; `tests/scene/test_unit_families.cc` fails for one that misses it.
- A host's own scene type has units when its struct calls `addUnitSettings`.

## Picking
- **Positions are in device pixels** (x and y of `rayFromPixel`, `regionFromRect` and `pickScene`), y
  down. **Sizes are in logical pixels** (`PickOptions::radius`, `PickHit::distance`, the pixel radii of
  a sink's points and segments), which are `View::dpiScale` device pixels. A size field that holds device pixels
  has `DevicePixels` in its name (`radiusDevicePixels`).
- `pickScene` answers for the last `evaluateScene`. A `pick` slot is called while nothing may change.
- To find the first hit only, as a hover does, set `maxHits` to 1: objects behind it aren't asked.
- **A hit on an instance** has `PickHit::instanceKey`. Store the key, not `instance`, which is a place in a list that
  changes. `pickRegion` with `ElementDomain::Instance` gives places and keys
  ([render-instances.md](render-instances.md), "Picking").

## UberTopo face BVHs
UberTopo is the first host with its own spatial trees. Its `FaceBvh` is specialized and
exact, and it works alongside coredcc's `bvh/` without replacing it. The UberTopo side is
its DEC-023, which builds on DEC-020.
- **One `AnyBvhSource` primitive per face tree.** A scene object may own several trees, so its
  `AnyBvh` holds one box per tree.
- **coredcc does the broad phase; UberTopo answers.** `AnyBvh` queries return candidate tree
  indices. The object's `Spatial` slots run UberTopo's exact face queries on those trees and
  report faces. coredcc never sees UberTopo's triangles.
- **`SceneBvh` stays the scene-level tree.** It holds the object's `localBounds`, as it does
  for any host object.
- **The bounds use the object's local frame**, whose coordinates are the complex's tile-local metres. The
  tile origin is part of the object's transform.
- **An empty tree reports min above max.** The source drops it rather than adding a point box
  at the origin.
- **Updates:** a tree whose bounds changed is refitted with `refit(rt, src, i, 1)`. A change in
  the number of trees calls `build`. Both happen on the main thread, after the host's
  `invalidateData`.

## UberTopo's Editor as coredcc commands
UberTopo runs coredcc commands over its `Editor<double>` journal in its own repository: `source/ubertopo/dcc/`,
built when its `UBERTOPO_COREDCC` option is on. Read that code for a working adapter.
- **The build:** UberTopo is added first and supplies litestl and its flags; coredcc is added after it with
  `COREDCC_LITESTL_SYSTEM=OFF`. coredcc's `host_litestl_werror` test builds that layout in every gate.
- **The adapter:** a block type holding a `Complex<double>`, its journal and its editor, and commands that undo
  and redo through the journal. A command holds a `{generation, id}` handle for each transaction it committed,
  and an undo checks that the journal's top is its own before undoing it.
- **A failed undo is rolled forward:** the executor redoes what it undid and sets a barrier (since `26a6f59`). A
  host whose journal was written from outside answers that in `checkUndo`.
- **History:** coredcc had a spike of this, `apps/ubertopo-spike` (P6b steps 6 and 7), on UberTopo's API before
  it had transaction ids. coredcc retired the spike on 2026-12-06, after UberTopo's own layer had replaced the
  spike. `9349aa1` is the last commit that contains `apps/ubertopo-spike`.
- **What the journal API couldn't do, as the spike found it:** `Journal` has only `clear()`, so discarding a record frees
  nothing, and the journal keeps what coredcc's budget has evicted. `byteSize` is an estimate from the transaction's
  public fields. A barrier can't carry a label, so one undone after a `clear()` at the same position looks like the
  one before it. A failed undo has to drop the history. UberTopo's plan needs ids and `release` for each of these.

## Tools and the viewport
- **One `ToolManager` per viewport**, given to the Context with `Context::setTools`. Call `shutdown` with a
  Context before destroying it, then destroy it before the Runtime.
- **Events:** `dispatch(ctx, view, event)` for each one, with the View of the viewport the pointer is in.
  - Positions are device pixels, y down, as for picking.
  - A move carries the positions the host coalesced into it (`addSample`), oldest first. Strokes use them.
  - It returns `EventResult::Handled` when coredcc used the event. Otherwise the host's own navigation may
    have it.
  - A modal grabs every event until its gesture ends. Send `Cancel` when the host wants a gesture stopped,
    and `FocusLost` when the window loses the focus.
- **Evaluate the scene after each event, as a frame would** (`evaluateScene`). Gizmos and `pickScene` see
  the last evaluation, so without one they place themselves and pick against old matrices.
- **Draw:** `draw(ctx, view, list)` gives a DrawList of the tool's, the gizmos' and the modals' overlays.
  The host renders it after its own scene, with its depth buffer. [drawlist-format.md](drawlist-format.md)
  is the format, and `DrawListReader` reads it in C++.
  - Positions are relative to the list's origin, and the origin is the camera's position. Compute them in
    double, then convert to float for the GPU.
  - `DepthMode::Test` is drawn with the scene's depth, `Always` over it, and `XRay` twice: tested, and then
    with the hidden part at a third of the alpha.
  - Screen-space records (`Line2D`, `Circle2D`) are in device pixels. Their radii and widths are in logical
    pixels.
- **Undo during a gesture** cancels it (`CommandExecutor::undo`). A host with its own undo stack should
  refuse its own undo while `interactiveOpen()` is true, or cancel the gesture first. Unreal's adapter holds a
  transaction open for that.
- **Who may call what:** `detail::slotGate` (`bind/`) lets a tool's `onEvent`, a modal's `onEvent` and a gizmo's `beginDrag` run what a script's top level runs, including `runCommand`. Draw, hit-test and placement slots may only read; each facade that reads the scene is marked as a read.
- **Slot errors:** a script's exception in a tool slot becomes the Runtime's sticky error and a default result, not a Status. The manager takes it after each slot call: an error in an event slot cancels the modal, one in a draw slot is reported and the drag goes on.
- **Gizmos are a list of parts, and modals are pushed:** a script can't return an interface, so `beginDrag` returns a Status and pushes its own modal with `pushModal`. Hover is a move that `onEvent` gets; there is no hover slot.
- **Drags change objects only through `core.object.dragDelta`.** Element drags have their own command with the same delta. The gizmos add no transform math of their own.
- **Gestures ended behind the manager's back** (an undo, a slot's commit, the host's cancel) are noticed through a serial the executor moves on every begin, commit and cancel. The manager checks it before each event and draw, and after every slot call.
- **Cost:** `bench_tool_drag` (clang, RelWithDebInfo), per move: one object 0.002 ms (target 0.2); 1,000 objects 0.77 ms, nearly all ApplyDelta; 100,000 objects 117 ms, nearly all ApplyDelta, so the manager and gizmo add 0.8 ms (target 1).
- We measured **drag precision** with doubles in all 48 conventions. The largest error relative to the length of
  the move was 2.4e-13 at offset 0, 7e-9 at offset 1e6 and 3.6e-6 at offset 1e9.
- **Gizmo look** copies Blender's transform gizmo (size 75 logical pixels, axis colors, fade angles). It has not been reviewed with the user yet.
- **The test app** (`apps/testapp/src/overlay/`) is a WebGPU renderer of DrawLists, and
  `apps/unreal-spike/Source/CoredccSpike/Private/DrawListPdi.cpp` draws one through Unreal's PDI and canvas.

## Keys
The key code of a printable key is the code point that the key types without Shift. For example, both g and G
give 'g', and both 1 and ! give '1'. The others are `keys::*` in `tool/input.h` (`Keys` in TS):

| coredcc | DOM `KeyboardEvent.key` | Unreal `EKeys` |
|---|---|---|
| `kEscape`, `kEnter`, `kTab` | `Escape`, `Enter`, `Tab` | `Escape`, `Enter`, `Tab` |
| `kBackspace`, `kDelete` | `Backspace`, `Delete` | `BackSpace`, `Delete` |
| `kLeft`, `kRight`, `kUp`, `kDown` | `ArrowLeft`, `ArrowRight`, `ArrowUp`, `ArrowDown` | `Left`, `Right`, `Up`, `Down` |
| `kHome`, `kEnd`, `kPageUp`, `kPageDown` | `Home`, `End`, `PageUp`, `PageDown` | `Home`, `End`, `PageUp`, `PageDown` |
| `kShift`, `kCtrl`, `kAlt`, `kMeta` | `Shift`, `Control`, `Alt`, `Meta` | `LeftShift`/`RightShift`, `LeftControl`/`RightControl`, `LeftAlt`/`RightAlt`, `LeftCommand`/`RightCommand` |
| `kF1` + n | `F1` to `F12` | `F1` to `F12` |

- DOM's `key` is the shifted character. For a printable key, take the lower case of a letter, and the digit
  or symbol from `KeyboardEvent.code` (`Digit1` is '1').
- Modifiers go in `InputEvent::modifiers` as well as in key events of their own.

## Strokes
- **A brush is the client's:** a `StrokeBrush`, registered by name (`addNativeStrokeBrush`, or
  `registerForeignStrokeBrush` and TS `defineStrokeBrush`). `core.tool.stroke`'s `brush` setting names it.
- **One brush instance per stroke**, and the stroke's undo step owns it. Its `undo` puts back what its
  `begin` and `apply` wrote. On redo, `begin` runs again and the recorded samples are applied again, so a
  brush must give the same result from the same samples.
- **`apply` may only write values.** It runs inside the open gesture, where commands can't run.
- **Notify what a brush changes:** values notify by themselves; geometry needs `invalidateData`, and any other
  write `ChangeBus::notify` (`notifyChanged` in scripts, allowed in a brush's slots). `evaluateScene` is
  incremental since P5c, so an unnotified block keeps its old result.
- **Rays hit the stroke's object only**, through `pickScene`, so the scene must have been evaluated, as for
  any pick. Off the object, samples lie on the plane through the last hit.
- **Symmetry** of the object's data block (or of the object) mirrors the samples when the `symmetry` setting
  is on. Each copy has `mirror` set.
- **`begin(ctx, target)`** gets a `StrokeTarget`: the object (by name), its world matrix at the start and the mirror axes, so a brush can tell which object it paints.
- **The ray** is a callback that `core.stroke` supplies as `pickScene` limited to the target, so the sampler needs no scene. Spacing is in device pixels; the world radius is `radiusPixels × ViewMath::pixelSizeAt`.
- **A release adds no sample:** a repeated last point would change the last segment's tangent, and the result would no longer match sculptcore's.
- **Mirrored copies** are recorded as they were applied; redo replays them and does not reflect again.
- **Goldens:** `tests/tool/gen_stroke_golden.mjs` builds sculptcore's `brush/stroke_driver.cc` with clang-cl and writes `tests/tool/stroke_golden.inc` (5 strokes, 219 samples). The sampler matches it within 1e-3 px; with the spline's alpha at 0.4 instead of 0.5 the goldens fail.

## Commands that make blocks
- **A command that makes blocks in its own `exec`** (`Library::create`, `createWithId`, `addPlaceholder`, or filling
  a MissingBlock) needs a `redo` slot. `CreatedBlocks` undoes and redoes the blocks with their ids. Without a
  `redo` slot, the run fails: "'X' makes blocks in its own exec: give it a redo slot (CreatedBlocks)".
  - Before it fails, its sub-commands are rolled back, its own `undo` runs, and the blocks are destroyed.
  - Exempt: an executor without a history, and a top-level `NoUndo` or `UndoBarrier` command with its sub-commands.
  - A block that a sub-command makes is the sub-command's.
  - Script commands are refused whatever their slots (`docs/script-hosts.md`).
- **Hooks must not make blocks.** A provider's `duplicate` or an attachment's `copy` that makes a companion block
  isn't recorded by any `CreatedBlocks`. Undo would leave the companion behind, and redo would make another. Make
  companions in the command, with `CreatedBlocks` or a sub-command. Nothing checks this rule.

## Runs that changed nothing
A command can succeed with nothing to do: its result was there already. Recorded, such a run gives the user an undo
that seems to do nothing, and it drops what could be redone. So a command says it with `ctx.setChangedNothing(true)`:

```cpp
Status exec(Context &ctx)
{
  const int64_t to = ctx.inputs()->get("to")->asInt();
  before = tool->count;
  ctx.setChangedNothing(to == before);
  tool->count = to;
  return ctx.outputs()->set("was", PropValue::ofInt(before));
}
```

- **The run succeeds** and returns its outputs, which must be written as always. Its inputs are remembered as last
  used, and the command is discarded. The history doesn't change: no step, the same serial, the redo side kept.
- **A run should claim that it changed nothing only when that claim is true.** The executor trusts the claim, so
  the user can't undo a change that the run made anyway. In tests, `SnapshotAudit` names each block that such a
  run changed.
- **With a `BlockSnapshot`,** pass `snap.size() == 0` after `end(ctx)`, if the command changes nothing but the blocks it
  lists. When a listed block changed, `end` takes back an earlier claim, with a warning.
- **Sub-commands make claims of their own.** One that claims isn't kept in its parent's record. If another one is kept,
  the parent's own claim is ignored and the run is a step, so no sub-command's change loses its undo.
- **A command that made blocks in its `exec`** is recorded whatever it claims, with a warning.
- **An interactive command** makes the claim in `finishInteractive`, and the claim covers the whole drag. A
  claim in its `exec` is ignored.
- **In an undo group** the run adds nothing, and a group of only such runs is a group of no commands.
- **Runs that fold** still do when such a run comes between them.
- **`UndoBarrier`:** no barrier is set. `NoUndo`: the claim makes no difference.
- **`rerunHead` keeps its step,** with the same history id and the new inputs, also when the new run claims. If it
  dropped the step, the last-command panel's next adjustment would change the step before.

The full contract is in `command/command.h` ("A run that changed nothing"); `tests/command/test_command_changed_nothing.cc`
has each case. Scripts call `cdcc.changedNothing(ctx)` (`docs/script-hosts.md`).

## Commands that change blocks: `BlockSnapshot`
`command/block_snapshot.h` undoes a command's changes to existing blocks by their bytes, so the command needs no
undo code of its own (`retired plan 2026-12-02-block-snapshot-undo`).
- **Use:** make a `BlockSnapshot` a member of the command.
  - In `exec`, call `willChange(ctx, h)` for every block it will change, before its first sub-command, and
    `end(ctx)` last. If `exec` fails after a `willChange`, call `rollback(ctx)` and return the error.
  - Forward `undo`, `redo`, `checkUndo`, `checkRedo`, `byteSize` and `discard` to it, and `putBack` if
    the command runs sub-commands (it is called when an undo or redo failed). The checks say before an undo
    acts whether a block is gone for good (history lost) or has no data for now (refused).
  - Undo code of the command's own is for state outside blocks: pass it as `undo(ctx, then)` and `redo(ctx, then)`.
    It runs once the blocks are restored, and if it fails they are put back.
- **An interactive command** calls `end` again in `finishInteractive`, and may call it during the drag. It may list more
  blocks during the drag, unless its `exec` ran a sub-command.
- **A command that folds** (`foldKey`, `foldFrom`) calls `BlockSnapshot::foldFrom`. A block keeps the first before image
  and takes the last after image. Ask `continuedBy(next)` first: it is false when the host changed a block both runs
  list between them, and a fold would then make one undo take the host's change back too. A script command with
  `folds` gets both from its wrapper (`bind/snapshot_command.cc`).
- **Folding and gestures:** `CommandRecord::tryFold` refuses records of different gestures (`CommandRecord::gesture`,
  0 for none), whatever their fold keys say, so `cancelGesture` finds every run it was given. It also refuses a
  step of a command that was replaced or removed (`CommandRecord::retiredFold`), whose object may have another
  layout. A history of its own that folds (the Unreal spike's `UnrealHistory`) checks both too.
- **`rerunHead` refuses a folded record** (`CommandRecord::folded`, set by `adoptBags`) with FailedPrecondition:
  undoing the step and running the last inputs once would undo every run but one.
- **`SnapshotAudit` finds blocks that a command changes and doesn't list** (`command/snapshot_audit.h`). Turn it on in
  tests: `rt.ext<SnapshotAudit>().setEnabled(true)`. It warns, and counts what it found (`findings()`). It serializes the
  whole Library at each step, so it isn't for release builds.
- **Memory:** images are split into chunks, and equal chunks are stored once, so a small edit of a large block costs a
  few chunks. `LinearHistory` counts its store in `memoryUsed()`. A custom `UndoHistory` that overrides `snapshotStore`
  adds its store's `total()` to its own budget; one that doesn't needs nothing, since each record's `byteSize` then
  counts its chunks in full.
- **A block type must have `assign`** (`BlockProvider::assign`): it reads a payload into the block's existing data,
  in place, atomically, and invalidates its caches as a real edit would. Object, Scene, graph and the list of drivers
  have it. A persistent attachment type needs `AttachmentProvider::assign` too.
- **Every record pins what its undo restores.** A record whose undo puts back a block that its run took out of the
  document needs a History pin on that block until it is discarded. Without one, a purge between the run and the undo
  frees the block, and the undo puts back a reference to nothing. `ElementsDelta` and `ObjectChanges` lost data this way
  until 2026-12-17 (`retired plan 2026-12-02-rerun-determinism` §13).
- **Blocks the command makes** aren't listed: `CreatedBlocks` undoes those. A block a sub-command makes or changes
  is edited in a later sub-command, not by the parent.
- **Equal bytes are stored once**, in the history's `SnapshotStore` (`UndoHistory::snapshotStore`); a custom history
  that doesn't override it shares one store per Runtime.
- **A restore is all or nothing** for undo and redo: when a block fails, the blocks restored in that call get back
  the state they had just before it. Under `UndoMode::BestEffort` (a cancel, the executor's destructor) each block is
  restored on its own.
- **A change made outside the history** (a `NoUndo` command, the host) to a listed block is lost when an earlier
  step is undone, as with `SnapshotUndo`.
- **Why the restore goes through `assign`, not a swap:** replacing a block's data object breaks live users. Graph
  payloads alias block data, and a Scene's data owns its evaluator, so `assign` keeps the top-level object and rebuilds
  what is under it. A per-block change bus was rejected as too big a change.
- **Equal images are not "nothing to undo" once a record has sub-commands:** `end` drops a block only when the record
  has none. After `write(x, 2)` and then `set(x, 1)` from 1, the before and after images match, but the sub-command's
  undo still puts 2 back.
- **Chunks** are content-defined (a gear hash), 2 KB to 32 KB, about 10 KB on average; a payload under 2 KB is one chunk.
- **A changed attachment set is not HistoryLost in the checks:** another history on the Library, or the host, may put the
  attachment back, so the restore decides. Checks must not read state an earlier step changes, or a group whose later
  step detaches an attachment would be dropped.
- **The audit misses** blocks a command deletes directly and record-level changes (name, attachment set), and skips
  objects that wait for their transform type.
- **Open:** no built-in command uses `BlockSnapshot` yet. Building `SnapshotUndo` on `SnapshotStore` is undecided.

## Replacing and removing commands
`CommandRegistry::replace(def)` and `remove(id)` change what is registered while the host runs, for code that is
compiled and loaded again. `replaceNativeCommand<Impl>(rt, def)` is `addNativeCommand` for a replacement.
[C++ plugins](plugins.md) do all of this for code that a host compiles while it runs.
- **Refused, changing nothing:**
  - `Busy` while a command runs, a group or an interactive command is open in any executor of the Runtime, or a
    graph evaluates;
  - `FailedPrecondition` unless the kit in scope owns the command ([kits](kits.md#who-owns-what));
  - `NotFound` for an id that isn't registered, and `InvalidArgument` for an alias.
- coredcc retires the old def (`CommandDef::retired`) and keeps the old def until the Runtime ends. Look a
  command up by its id each time: running a retired def is refused. `CommandDef::generation` counts the defs of
  an id, across removals too.
- **The code of a retired command must stay loaded.** The history still calls its slots, its `discard` and the
  callbacks of its inputs.
- **A changed class needs another C++ name,** such as a namespace of its own, because types are told apart by name.
- **What a step of a retired command can do:**
  - undo, and redo through its `redo` slot, with the old code;
  - redo by running its old `exec` again, unless a sub-command that this would run was replaced or removed too. Then
    the redo is refused before anything changes. A sub-command that failed or was refused in the first run counts;
  - no `rerunHead`, and no folding. `rerunHead` is also refused when a failed run couldn't be put back, because a
    sub-command of the head would have to run again and was replaced or removed.
- **Last-used values** go to the new def by name. What its inputs can't take is dropped. After a removal the store
  keeps them as a line of text until the id is registered again.
- **Names:** the implementation is `<id>#impl@<generation>` and the struct of the last-used values
  `coredcc.CommandDefaults:<id>@<generation>`, both from generation 2 on. A path that was resolved before
  the change gives an error; resolve it again.
- **Node types and structs** have their own calls: [replacing node types](replacing-node-types.md).
- **Not replaced by this:** the typed commands generated for scripts. Generate them again from `apiCatalog`.

## Lists of pointers that a block keeps
A block type may keep a list or struct with pointers to other blocks inside, as a property of a bag
(`docs/values.md`, "Pointers a block keeps"). What the host does:
- **Keep a `BagRefs` beside the bag,** for as long as the bag lives, and report it from `forEachRef`
  (`refs.forEachRef(visitor)`). A `BagRefs` made for one `serialize` call has no cells to keep the links in.
- **Set the property only through the `BagRefs`.** If other code sets the bag without going through the
  `BagRefs`, saving the block fails.
- **Give the member three accessors:** `get` is `BagRefs::liveValue`, `getStored` is `BagRefs::value`, and
  `set` is `BagRefs::setAt` with the Runtime, which takes a pointer typed as a subtype of the target.
- **Call `Library::noteRefsChanged(block)`** after a write that doesn't go through `setValue`, which calls it.
- **Read and write the block** with `BlockReader::bag` and `BlockWriter::bag`. `BlockReader::entries` hands
  out an entry with pointers inside as bytes.
- **In an undo handler of the host's own,** read the value with `getStoredValue` and put it back with
  `setStoredValue`: the live view has lost the links to deleted blocks.
- **A member of an owner that isn't a block** (a tool) has no cells: its links are weak, and its getter
  leaves out what doesn't resolve.

## A pointer to any block
A Pointer member whose target struct is known only per instance sets `PointerAccessor::anyBlock`
(`api/struct.h`); `coredcc.CustomPointer.value` is one. What changes against a fixed Pointer member:
- **No `target`, `candidates`, `refine` or `address`:** the registry refuses one that has any.
- **The target is the effective def's:** the member's `dynamic` hook gives a def with `TargetMeta`. A
  resolve through it, a read and a write check the pointer's struct against that target and fail with
  TypeMismatch (the def is made on the heap, in `checkAnyBlock`, not in the walk's frame).
- **`get` returns a block's root, with the block as owner.** A path through it always restarts at that
  block, also when it is the holder's own, so a pointer to the block itself needs no `address`. A write
  refuses a struct that isn't a block's root.
- **Statically it can't be told:** `StaticResolver` sets `unknown` for a path through it, so a layout through
  it is accepted and checked only when it runs. The catalog lists it with `targets: []`, which the TS path
  types read as `unknown`. A command input can't be derived from it (`fromContext`, `bind/input_spec.cc`).
- **Give it `cell`** when the pointer is a cell, so that `core.property.set` undoes it through the cell and
  puts back a link to a block deleted since.

## Attachments on the datapath
A block's attachments are reached by path through its `attachments` collection:
`objects["Cube"].attachments["render.MaterialSlot"].material`. The API is `api/attachments.h`; the design is
the attachments plan.
- **Where it is:** on `coredcc.SceneObject` (so on `coredcc.Object` and a script's object types), `coredcc.Scene`
  and `coredcc.ObjectData`, beside `custom`. The name `attachments` (`kAttachmentsMember`) is reserved on them
  and on every struct that inherits one of them: the registry refuses an override of another kind or with
  another item struct.
- **A host's own roots** that inherit none of the three call `addAttachments(st, rt)` themselves, as they call
  `addCustomProperties`. `rt` is the Runtime whose ApiRegistry the struct goes into.
- **Static checks** (layouts, a script command's `fromContext` input) look the key up in the
  AttachmentTypeRegistry when they run: `attachments["render.MaterialSlot"].material` is checked exactly once
  the type is registered, a type without a data struct is an error, and a name no kit has registered (yet), a
  handle or an index can't be told: a layout gets a warning, and a `fromContext` input is refused.
  **So a kit registers its attachment types before its layouts and commands.**
- **What is listed:** the attachments whose type has a data struct (`AttachmentTypeInfo::dataStruct`), keyed by
  the type's name. coredcc's own two (`coredcc.ActiveAttributes`, `coredcc.CustomProperties`) have none, and keep
  their one address (`activeAttributes`, `custom`). An attachment the block holds unread isn't listed.
- **`coredcc.ActiveAttributes` has one address** (`activeAttributes`), because two would differ: with no names set, `attachments` can't make a first name, and clearing the last name stops its path. It has no data struct, so `attachments` doesn't list it.
- **`coredcc.Attachment` is unregistered on purpose:** an empty base struct would make the static checker reject `attachments[0].material`, which resolves at run time.
- **A miss must stay NotFound:** `core.property.set` treats only NotFound as "the member is gone". Any other code loses the redo side of a group that swaps an attachment.
- **A miss is NotFound,** with the reason: a type without a data struct, an attachment that isn't loaded, or
  no such item.
- **An attachment's members are members of its block:** a write posts the block, `setPointer` checks a
  pointer's target type and reports the block's references, and watchers re-read when an attachment comes or
  goes.
- **Undo:** `setValueUndo` of a path through `attachments` is a `core.property.set` with
  `SetPropertyFlags::MemberMayBeMissing`, so a group that attaches and writes, or writes and detaches, undoes
  and redoes whole. The block type's `setUndo` isn't asked: an attachment isn't the block type's data.
  - Cost: when an attachment was detached outside the history, undo of such a write fails when it acts, with NotFound, and keeps the step. Without the flag it would have failed at the check.
  - A member's own `undoHandler` still wins; give `runSetProperty` the flag from it.
  - A host root with a collection of its own named `attachments` keeps its `setUndo`: only the collection
    `addAttachments` makes is recognised.
  - A pointer with an `address` callback inside an attachment's struct restarts the canonical path. A write
    below it goes to the block type's handler unless the address spells `[attachments, "<type>", ...]`.

## What a write to a member posts
A datapath write (`setValue`, and `core.property.set` with its undo and redo) tells change listeners which
aspects of the owner changed (`ChangeAspects`, `api/aspects.h`). The member says which:
`.posts(aspects)` on the `ApiMember&` that `add`, `addField`, `addPointer` and `addCollection` return.
- By default a member posts every aspect (`kAllAspects`), so a member that you don't tag posts the same aspects
  as it did before.
- **`kOtherAspect`** is for stored data that is none of the `InvalidateKinds` and that no capability is made
  from: a name, a lock, a material's roughness. A graph kernel that follows the block with every aspect
  still runs again after such a write; one that follows only Positions doesn't.
- **Tag a member `kOtherAspect` only if no capability of its owner's type is computed from it:** not
  `Spatial`, `RenderGeometry` or `Transformable`, nor anything the scene evaluator reads. A wrong tag
  leaves boxes, the BVH and picking stale, with no error. Finer bits will be added beside `kOtherAspect`,
  never in place of it.
- **Bits 16 to 31 are the client's,** for its own listeners and kernels.
- **Zero is allowed, but use `kOtherAspect` instead.** A graph kernel that follows the block with every
  aspect doesn't run again after a write of zero aspects (graphs move a version only when the change
  shares a bit with what the kernel follows), so a kernel that read the member keeps an old result.
  `kOtherAspect` exists so that such kernels still run.
- **Only the write itself posts the member's aspects.** An `update` hook that calls `notify` itself adds a
  post of every aspect, so tagging such a member gains nothing; the custom property's `value` member is
  one (`scene/custom/api.cc`). A block type's `setUndo` handler, and an undo by block snapshot, post what
  they post: every aspect for a snapshot, not the member's.
- **A write below a member** (a component, a field, an item of a list) posts the member's aspects. A
  member of a struct reached through a pointer or a collection says for itself; the owner is still the
  block. A dynamic hook doesn't change them.
- **Watchers don't go by aspects:** a watcher of a member hears every write to it.
- **The scene evaluator doesn't go by them yet** (the A7 plan's W2): a write to a tagged member still
  makes it evaluate the owner again. What it saves today is a kernel's run.

## References between blocks
The Library keeps an index of who references whom, which deleting, the garbage collector and the history
read. It is kept current from reports, not rebuilt, so every change of a cell that a block's `forEachRef`
reports is reported, naming that block (its owner):
- **`writeRef(owner, cell, target)`** for a cell the owner reports now. O(1).
- **A cell that joins a list:** set it with `initRef(cell, target)`, which reports nothing, and once it is in the
  list, `noteRefAdded(owner, cell)`. When one leaves, `noteRefRemoved(owner, cell)` with the target and kind it
  had. O(1) each.
- **`noteRefsChanged(owner)`** (or a span of owners) when the owner's cells changed in ways you don't itemize:
  written directly, or restored by your own undo. The owner's references are enumerated again at the next read,
  which costs as many as it has.
- **A null owner** says that no block reports the cell (a struct of a runtime owner, a graph that isn't a
  block's data): the cell is written and the index is left alone.
- Every report but `initRef` moves the epoch.
- **Without an owner,** `writeRef(cell, target)` and `noteRefsChanged()` still work, but the whole index is
  rebuilt at its next read: O(every reference in the library). Move to the owner forms: the two-argument
  `writeRef` will be removed once hosts have moved. `SnapshotUndo` still calls `noteRefsChanged()` after a
  restore, since a snapshot doesn't say what it touched. A `DelegatedUndo` that changes references reports them.
- **What the Library does itself is reported already:** slots, ref tables, attachments, creating, loading,
  appending and duplicating blocks, and the commands and datapaths of coredcc's own types.
- **The `Scene` methods that change members, the selection or the active cell take the scene's block** after
  the Library (`add(lib, scene, h)`, `removeMany`, `putBack`, `prune`, `setSelection`, ...), and report each cell
  they change. A handle that isn't the scene's own block counts as a null owner, which the audit reports.
- **A new block is enumerated once,** at the index's next read. A host that creates or loads many blocks pays
  O(their references) in the first command that reads the index (a delete, a collect) and nothing after.
  Call `auditRelations()` after such a setup to move that cost out of what is timed, as the benchmarks do.
- **A Transformable's parent** should be a reference that `forEachRef` reports, as coredcc's Object's is.
  Say so with `declareParentReported(rt, blockType)` (`scene/capabilities.h`) after registering the type's
  Transformable. The commands that look for an object's children (delete, and setParent and setTransformType
  when they keep the world of the objects below) then find that type's children through the index.
  Without the declaration they still find them, by reading every block of the type on each such command:
  correct, but O(those blocks). Blocks whose Transformable comes from an override or a provider's
  `queryInterface` are always read that way.
- **Rejected:** a separate epoch for references. The epoch has other readers (`Scene::objects`, `evaluateScene`) that
  must see every change, so the index keeps its own counts. Per-block rescans alone were rejected too: a Scene is one
  block holding every member, so each add or select would cost O(members), and a delete loop O(n²).
- **Still O(n), outside the index:** `scanLists` walks the placeholders when removals were counted; `Scene::pruneRemoved`
  runs on the next add, link or unlink after a destroy; `DuplicateObjects` with children walks the scene; `setValue`'s
  safety-net rescan after a Pointer set (`scene.activeObject`) costs the scene's size (commands don't go through it).
- **Callers of `duplicate`, save and fill** take a pending sticky error when an enumeration fails behind it, not their
  own provider's Status. Reporting the returned Status would name the right provider.
- **Still to move:** the two-argument `writeRef` and `noteRefsChanged()` are used by forgedcc (five `writeRef` calls)
  and UberTopo (two), and by tests and benches in coredcc (`test_resolve`, `test_block_io`, `random_edits.h`, the graph
  tests, `bench_files`, `bench_objects`, `bench_values_kept`). Each such call makes the next read rebuild the whole index.
- **To find a missing report,** call `Library::auditRelations()`: it compares the index with a fresh
  enumeration, and names a block whose report was missing. `collect()` runs it while `auditsRelations()`,
  which is on by default in debug builds; tests turn it on with `setAuditRelations(true)`.

## Optional properties (migrating to optional-props O3)
coredcc has one absent value, `Undefined`, and only a property marked `PropAccess::Optional` may hold it
(`retired plan 2026-12-02-optional-props`). O3 applies that to Pointers too, and enforces required inputs and
outputs. It lands with A2's P1a and P2 (lists of pointers as inputs and outputs), so a host changes once. Its
own known cases are in `docs/optional-audit.md`, "Hosts: known cases".
- **Pointer defs.** Mark every Pointer that may be empty in a valid state `.access(PropAccess::Optional)`:
  a member whose getter can return `PointerRef()`, an input that may be left out or given as `""`, a bag entry
  whose cell can be unlinked. Left unmarked, such a pointer is refused:
  - an input: `""` in an invocation and `null` from a script are InvalidArgument, and leaving it out is refused
    in `start` ("'X' needs input 'y'");
  - a member: a getter returning `PointerRef()` reads an Internal error, and `setValue(path, Undefined)` is
    InvalidArgument;
  - a bag read from a file: an `Undefined` for it is a `BagIssue`, and the entry stays unset.
  A member with a `PointerAccessor::cell` must be Optional already (O2), and so must an override whose parent
  struct's member is. A node type's Pointer params become Optional when it registers.
- **Required inputs.** An input without an explicit `defaultValue` that isn't Optional must be given, whatever
  its kind: `start` refuses the run before the command's `canRun`, so `canRun` answers no, and an instance
  handed to `runInstance` or `runSub` is discarded. A remembered value counts as given. Give an explicit
  default where the implicit one (`0`, `""`, an enum's first item, an empty list) is meant. Watch sub-runs of
  an instance, which pass `def.newInputs()`, and `rerunHead` with fresh inputs: both are checked. A struct
  value given as an input must have every required field ("'X' needs 'ramp.stops[1].position'").
- **Outputs.** An output that isn't Optional and has no explicit default must be written by every exec that
  returns ok, and never with `Undefined` (that write is refused, and the refusal is kept even if exec ignores
  it). Otherwise the run fails: the sub-commands are rolled back and the command's own `undo` runs once. A
  redo that runs exec again is checked the same way, and an interactive command at commit, which cancels it.
  - So `undo` must cope with an exec that returned ok but stopped part-way. In practice, write outputs last,
    after the edits they describe and their undo state (`command/command.h`). `BlockSnapshot` copes already.
  - A `NoUndo` or `UndoBarrier` command's undo isn't called for its outputs: such a run fails and undoes
    nothing, so write its outputs on every path.
- **Why one absent value.** Two spellings (`None` and the null pointer) let every Pointer accept "nothing". Now only a
  property marked Optional may be absent, and no switch, build option or Runtime setting turns the rules off (OQ-O11).
- **Optional on a Collection, Optional with an explicit default, and an explicit `Undefined` default on a non-Optional
  def** are refused by `validate`. The last would make an Optional under another name.
- **A struct's absent Optional field is left out** of the struct, never held as `Undefined`, so a struct has one form and
  equality, hashing and watchers agree. A struct def's own default leaves Optional fields out.
- **Finding them.** Run the host's tests: each rule fails loudly. `tests/bind/test_optional_inventory.cc`
  lists a Runtime's Pointer defs and inputs without a default, and can be copied for a host's registries.

## Re-run commands and the context
A command without a `redo` slot is redone by running its `exec` again
(`retired plan 2026-12-02-rerun-determinism` §4.2–4.4).
- **It runs in the scene it first ran in.** Each record keeps the Context's scene when it started.
  - The re-run sets that scene, and puts the outer one back after, unless the exec chose another with
    `setScene`.
  - Both switches bump the ChangeBus's epoch.
  - The redo is refused when it can't run where the first run did:
    - the Context is another document's, or has no Library (FailedPrecondition). This is checked for a command
      that ran without a scene too;
    - the scene is in another state than when the command first ran, such as deleted now and live then
      (FailedPrecondition);
    - the scene is gone from its library, which is HistoryLost: the redo side is dropped.
  - `rerunHead` runs the new run in the head's scene too.
- **A redo that read another context warns, and proceeds.** Each record hashes what its exec read of the context
  that undo doesn't put back:
  - the item an `.active` step reached;
  - each read of a runtime owner's member, and each step out of one;
  - each def a dynamic hook gave;
  - each `fromContext` capture;
  - each sub-command it ran, with the inputs it gave it.
  
  A re-run whose hash differs from its first run's warns "redo of 'X' ran in a changed context: …". The warning
  goes to the history's `lastNotice()` and to `Runtime::warn`.
  - **Debug builds** name the first read that differs.
  - **The ChangeBus's listeners and `flush`** don't count: what they read depends on which panels are open.
- **`Runtime::warn`** reports a warning that doesn't fail a call. By default it writes to stderr; a host routes
  warnings to its own log with `setWarningHandler`.
- **What the hash can't see** is a command's own state: a C++ exec that reads host state directly or reads
  `ctx.tools()`, or a script's JS state. Such a command should have a `redo` slot, or take what it acts on as a
  `fromContext` input.
- **The scene's time** (`scene->time()`, read by the delta commands) isn't hashed. A frame changed without undo gives
  another result, with no warning.
- **A folded record isn't compared.** Folding clears its first run's reads, so a drift between the fold and the first
  redo goes unnoticed.
- **A purge in a re-run may free other blocks** than its first run did: what held a block then (a Host pin, a record the
  budget dropped) may be gone. The count can differ. coredcc intends this behaviour, so don't report a different
  count as a bug.
- **Rejected for re-runs:** seeded id streams, which made ids repeat (three reviews broke each version), and a recording
  resolver that replays the first run's answers (it depends on call order, and a replayed answer can name something gone).

## Kits
A kit is a unit of code that registers things with a Runtime under one id, and coredcc records which kit
registered each thing. A host loads its kits with `rt.kits().add(def)`, registers its own things as a kit, and
can refuse whatever is registered outside one. [kits.md](kits.md) has the rules.

## Script hosts
A host that drives coredcc from TypeScript (a WASM page, Node or NW.js) has rules of its own in
[script-hosts.md](script-hosts.md): loading an N-API addon, a document made by `openDocument`, watching
paths, objects whose data is the script's (`defineObjectType`), and following coredcc's history with
`historyState`.

## Unreal
`apps/unreal-spike/` is an Editor module that hosts coredcc's history and tools (`node tools/unreal-spike.mjs`;
the plan's U-A and U-B notes have the findings). What a real integration takes from it:
- **Build coredcc as Unreal builds:** `/EHsc /GR- /MD`, release CRT, `_ITERATOR_DEBUG_LEVEL=0`
  (`apps/unreal-spike/coredcc/CMakeLists.txt`). The include roots are `source/` and `extern/`. litestl includes its own
  headers, and Eigen, by relative path, so don't put `extern/litestl/` on the path: on Windows its root
  answers engine headers' `"Math/Vector.h"` with litestl's `math/vector.h`.
- **A host must not treat warning C4668 as an error while it includes coredcc's headers,** because Eigen tests
  GCC's macros in `#if`. Push and disable it around coredcc's includes (`CoredccIncludesBegin.h`,
  `CoredccIncludesEnd.h`).
- **History:** each coredcc command is one Unreal transaction holding an `FCommandChange` on a transactional
  UObject (`UnrealHistory.cpp`). Expire the changes before the Runtime goes, and root the document object.
  - A failed undo or redo from Unreal expires that change and every newer one; their transactions stay in UE's
    buffer and do nothing.
  - Two documents can share UE's buffer: a history's `undo` and `redo` refuse unless UE's next step holds one of
    its own changes, so coredcc's Ctrl+Z never undoes the other document's command.
  - UE's buffer may outlive the Runtime (S14), and UE's own eviction discards the records it drops (S15).
  - A gesture's transaction is the tools adapter's, not the history's: a drag's record joins it at `commit`, and a
    failing `finishInteractive` leaves an empty transaction that undoes to nothing (S16).
- **Tools:** one `UInteractiveTool` adapter forwards ITF's click-drag and hover behaviors as InputEvents, holds
  one transaction open while a coredcc gesture is open, and draws the DrawList in `Render` and `DrawHUD`.
- **The View from an `FSceneView`:** `UnscaledViewRect`, the view matrix, and
  `ComputeProjectionNoAAMatrix()`, with depth 0 to 1, reversed Z, an infinite far plane, left-handed and z
  up. `GetProjectionNoAAMatrix()` is the identity until the renderer adds jitter.
  `ViewFromSceneView.cpp` is the conversion.
- **Exceptions:** UE editor builds on Win64 have exceptions on. A coredcc library built with `_HAS_EXCEPTIONS=0` would disagree with UE's headers on the STL's inline functions, so the spike builds coredcc with UE's flags.
- **Undo that expires:** `popHead` expires the change rather than calling UE's undo, which would undo whatever UE has on top. `head()` is null unless UE's newest transaction is this history's and nothing was undone since.
- **Undo from Unreal during a drag:** with the tools adapter's open transaction, UE refuses it (`CanUndo` is false) and the drag goes on. Without the adapter, `OnBeforeRedoUndo` cancels the drag, and UE then also undoes its own last step, which coredcc's history would not.
- **Toolchain:** UE 5.9 prefers MSVC 14.50 (or 14.44). The spike built with 14.52 and a warning, and nothing failed.
- **Precision:** UE computes `WorldToPixel` in float, so the spike checks the View against a double reimplementation to 1e-6 px and against UE's own to 1e-3 px.

## Interfaces across binary images
- **Declaring and registering:** the rules and the registration check are in `base/iface/iface.h` and `base/iface/registry.h`. `CDCC_CALL` and `CDCC_HAS` are the calling side.
- **Binding cost:** 50 bound methods cost about 14 ms each with MSVC and 24 ms each with clang-cl (`/O2`, measured 2026-11-20). The bar was 40 to 80 ms per method.

Interface identity is per binary image. These are all statics or addresses inside the
image that compiled them:
- `typeKeyOf<T>`;
- every `defineBindings()` cache;
- `CDCC_INTERFACE`'s descriptor.

Declare interfaces and register their implementations inside the image that links
coredcc. In Unreal, that's the one coredcc module. A second DLL that registers an
implementation builds its own copy of the interface descriptor. It is then rejected
("registered twice"), or its struct parameters fail as "different C++ types with the
same name". Stable, name-based keys are tracked for the Unreal spike (P4).

A DLL that links to the image that has coredcc, uses its exported symbols and is never unloaded may register
implementations. [C++ plugins](plugins.md) are such DLLs.
