# Kits

A kit is a unit of code that registers things with a Runtime under one id (`base/kit.h`). coredcc records
which kit registered each block type, attachment type, transform type, node type, socket type, graph kind,
struct, command, tool and stroke brush, so that a product can later show one kit's things and not another's.
The plan is A1: kits.

## Loading
- **A host loads a kit** with `rt.kits().add(def)`. The `KitDef` is the kit's manifest: an id, a version, a
  name to show, the kits it depends on, the host features it needs, and a function that registers everything.
  ```cpp
  KitDef def("forgedcc.scene");
  def.version(2)
      .uiName("Scene")
      .dependency("ubertopo", 1) // id, least version
      .needs("forgedcc.gpu")     // a host feature
      .registerFn([](Runtime &rt) { return registerSceneKit(rt); });
  Result<const Kit *> kit = rt.kits().add(std::move(def));
  ```
- **The id** is dotted lower case, each part `[a-z][a-z0-9_]*`. `core` and ids under `core.` are coredcc's.
- **A kit's version** is a single number that only grows. A dependency names the least version it works with.
- **Order is the host's.** `add` doesn't sort: add a kit's dependencies before it.
- **A library hands out its `KitDef`,** and the host adds it. A kit doesn't call another kit's registration
  function: the other's things would become its own.
- **What `add` returns:**
  - `InvalidArgument` or `AlreadyExists` for a manifest that is malformed, or whose id is taken;
  - `FailedPrecondition` when a dependency is missing, failed, or too old;
  - `Unsupported` when the host lacks a feature the kit needs;
  - the function's own error when it fails.
- **A kit that can't load on this host registers nothing.** The Runtime records the last two kinds of refusal
  above, with their reasons, in `rt.kits().refusedAt(i)`, and the refused kit's id stays free. This is how a
  host goes on without a part it can't serve: a sculpting kit's renderer part is the kit `sculpt.forgedcc`,
  which depends on `sculpt` and needs `forgedcc.gpu`, and a host without a GPU never runs it.
- **Declare host features first:** `rt.kits().addHostFeature("forgedcc.gpu")`, before loading kits.
- **A kit whose function fails stays, as `Failed`,** with what it had registered, because most registries
  can't remove an entry. Its id stays taken, a kit that depends on it is refused, and `validateAll()` fails. Stop the host.

## Who owns what
- **While a kit's function runs, a scope is open,** and whatever is added to a registry belongs to the kit.
  Registration functions and defs don't name the kit.
- **For a registration made later,** open the kit's scope again: `KitScope scope(rt, kit);`.
- **Outside every scope a registration has no owner.** That is allowed, unless the host is strict.
- **Ask with** `rt.kits().ownerOf<CommandRegistry>("mesh.extrude")`, which is null for an entry with no owner,
  and `forEachOwned(kit, fn)` for everything a kit has. Entries are named by the registry's `kExtName` and
  the name they were registered with (a node type's without the `node:` of its id).
- **The first registration decides.** A payload or enum socket type that two kits add belongs to
  the first; put a shared type in a kit both depend on. Replacing a node type's kernel doesn't change its owner.
- **A loaded [C++ plugin](plugins.md) is the kit `plugin.<id>`,** and its commands and what its [parts](plugins.md#parts) register are the kit's.
- **Only these can be replaced or removed:** commands (`CommandRegistry`; [embedding](embedding.md#replacing-and-removing-commands)), node types
  of compiled kinds (`NodeTypeRegistry`) and API structs (`ApiRegistry`; [both](replacing-node-types.md)). Only the owner can, with
  its scope open. With no scope open, only an entry that nobody owns can be.
  Replacing it keeps the owner. Removing it gives the id up, and the next registration decides again.
- **coredcc's own things belong to the kit `core`,** which every Runtime has. That includes what coredcc
  registers late: `core.property.set` on the first property edit, `core.graph.edit` on the first graph edit,
  `core.graph.node.setValue` on the first write by path to a node's param or input,
  and `coredcc.CommandDefaults` when a host puts the last-used collection on its root.
- **What coredcc derives from an entry belongs to that entry's owner:** a command's
  `coredcc.CommandDefaults:<id>` struct, a tool's `coredcc.ToolSettings:<id>` struct, an enum
  socket type's `coredcc.GraphSocket:<type>` and `coredcc.GraphInterface:<type>` structs, and the
  `scene.transform.<type>` node type of a transform type, with its structs.
- **Payload migrators** (`lib/payload_migrators.h`) are recorded as `<kind>:<type>:<fromVersion>`, such as
  `block:acme.Light:1`, under `coredcc.PayloadMigrators`.
- **Not recorded:** interface implementations, names, clients, aliases, snapshot providers, runtime owners,
  socket conversions and the luminance weights (`SocketTypeRegistry::setLuminanceWeights`, a setting).
- **Only a Runtime's registries are covered.** A registry that a library keeps for the whole process is
  outside kits: UberTopo's column types (`topo::register_column_types`) are one.

## Strict mode
For a host that ships. `rt.kits().setStrict()` turns it on, for good.
- **A registration with no kit in scope is refused where it is made,** with `FailedPrecondition` naming the
  registry and the entry.
- **Before turning it on,** `rt.kits().forEachUnowned(fn)` lists what the host registers outside a kit.
- A host registers its own root struct, block types and commands as a kit of its own, as the test app does
  (`testapp/host.cc`, the kit `testapp`).
- `validateAll()` also fails, strict or not, while a kit scope is open or a kit is loading or failed.

## From scripts
`bind/ts/kit.ts`, over the facades in `bind/kit_facades.h`:
- **`defineKit(ctx, spec, body)`** loads a kit whose body is a function: what the body defines is the kit's.
  The body is synchronous. If the body throws (or returns a promise), the kit fails to load.
- **`withKit(ctx, id, body)`** opens a loaded kit's scope for what it defines later. A script that is run
  again uses it, because a second `defineKit` of a loaded id is refused with its body not run.
- **`kits(ctx)`** lists the kits, the refused ones with their reasons, the host's features, and whether the
  host is strict.
- **`addHostFeature(ctx, name)` and `setStrictKits(ctx)`** are for a host that is only a script.
- **`apiCatalog(ctx)`** has `kits`, and `kit` on each struct and command: the owner's id, absent when there is
  none.

## In files
- A save records which kit each block and attachment type came from, and that kit's version, in the
  file's `KITS` chunk. The save doesn't list types of `core` (or types that no kit registered), so a file that
  holds only such types has no `KITS` chunk.
- A load without the kit keeps its blocks as placeholders, and their messages name the kit. A script
  lists them with `listPlaceholders`, and reads their fields with `readFields` and `fieldDefs` when their
  payloads have schemas.
- Adding the kit and calling `resolvePlaceholders` then reads them.
- [schemas.md](schemas.md) has the chunk's rules: what a build that doesn't know it does, a damaged one,
  and why a file can't relabel a registered type.

## Why it is built this way
- **coredcc takes a registration's owner from the surrounding scope, and the defs have no owner field.** With a
  field, every call site for fourteen def types would have to set the field, and nothing would report a call
  site that forgot. Nested registrations (a transform type adds a struct) get their owner from the scope without
  being told.
- **Names are not checked against the id.** coredcc's own names are not uniform (`core.`, `coredcc.`, `math.`), so a kit
  `ubertopo` may register other prefixes.
- **All coredcc modules share the single kit `core`.** coredcc doesn't need a kit for each module, because hosts
  already choose which functions to call, and a profile picks commands one by one. Splitting `core` later
  doesn't change the API.
- **Derived entries pass strict mode** whatever their owner: the sites that make them can't fail (they check the
  registration). Strict mode guards the parent's registration, so a host that turns it on after registering a
  command outside a kit is told at that registration, not at a later last-used path.
- **Strict mode refuses at registration,** not in `validateAll()`, which no host calls at startup. The ledger is keyed by
  registry and name, since a node type's key can't be formed by a caller and a stroke brush has no id.
- **Public `register*` functions may be called twice** in a strict Runtime (twelve are tested in
  `tests/bind/test_bind_kits.cc`). `drive::registerNodeTypes` is the exception, and `registerDriveTypes` calls it once.

## Not there yet
- A load doesn't compare a kit's version with the one a file names (KITS, above): a block of a type
  that is registered is read whatever the kit's version. The type's payload version says what it can
  read.
- Nothing filters by kit: profiles are a later step, and will read the owners.
- A kit can't be unloaded. It can remove its commands, its node types of compiled kinds and its API structs, but
  nothing else that it registered. Removing a [C++ plugin](plugins.md) does that, and its kit stays.
