# Script hosts

Rules for a host that drives coredcc from TypeScript: a page on the WASM module, or Node and NW.js on an N-API
addon. They add to [embedding.md](embedding.md), whose rules hold for every host; these were split out of it
(P6b review, 2026-11-30). The TS layer is `source/coredcc/bind/ts/`, and the facades it calls are in
`source/coredcc/bind/`.

## Node and NW.js
coredcc's TS layer runs on an N-API addon as it does on the WASM module: `load(addon)` takes the addon's exports
(P6a, retired plan 2026-11-28-p6a-napi-addon).
- **Build your own addon** with `coredcc_napi_addon(<target> OUTPUT_NAME <name> SOURCES ... DEPS ...)`
  (`cmake/CoredccNapi.cmake`), and register your types in it, so that they share coredcc's image (see
  embedding.md, "Interfaces across binary images"). It can be called from the host's own project. A host that
  adds litestl before coredcc sets `LITESTL_NODE_API_HEADERS` itself (embedding.md, "Host build flags"). Its init calls
  `coredcc::script::napi::install(env, exports, manager)` (`bind/napi/addon.h`). `coredcc.node` is coredcc's
  bindings alone; a host with no native types of its own uses it as it is (see "A document of coredcc's own").
- **Loading:** `require()` the `.node` file, then `load(require(path))`. The same binary loads in Node and in
  NW.js: `/DELAYLOAD:node.exe` and a hook (`bind/napi/delay_load.cc`) resolve the node-api calls against
  NW.js's `node.dll`, a shared-library Node's `libnode.dll`, or the host exe. An addon without the hook dies
  silently at the `require` in NW.js.
- **N-API version 8:** the addon is built with `NAPI_VERSION=8` (litestl's `binding/napi/CMakeLists.txt`), below the
  version that NW.js and Node both have (10). Building against version 8 lets one binary load in both NW.js and Node.
- **`load(module, opts)`:** `opts.getManager` names a WASM module's manager export (default `CDCC_GetManager`);
  an addon ignores it. `opts.replace` switches from the loaded module to another, and invalidates everything
  made through the first; without it, a second module is refused. `load(module, getManager, opts)` is the
  older form, and still works.
- **One thread and one env per process.** A second env, such as a `process.dlopen` of the loaded file or a
  worker thread that requires it, is refused with "already in use by another environment".
- **litestl deliberately leaks one N-API `Runtime` for each env,** because the env's wrappers and finalizers
  point at that `Runtime` until the env is gone. A process that runs a series of workers, each loading the addon
  after the last one ended, leaks one per worker.
- **An NW.js page reload keeps the env.** The new page's `require` returns the same exports, and `load()` takes
  them again. Nothing closes the Sessions the old page left open.
- **`install` checks the bindings** for parameter, return and field types the N-API runtime can't pass
  (`scan.h`), and throws a list of them. The refusal doesn't claim the env, so a second `require` gives the
  same list, not "already in use".
- **Teardown at Node exit:** Node runs cleanup hooks first and finalizers after, when litestl's foreign host is
  already gone. So the TS layer closes the open `Session`s on `process.once('exit')`, newest first. A host that no
  Session owns is left to its finalizer, which runs after the hooks; the teardown test covers that path too.
  NW.js runs neither at a quit: the renderer is ended.
- **DrawList bytes are copied** out of C++ by `readDrawList`, through a span. That is cheap: about 0.06 ms for 240 KB.
  - **Zero-copy was not built.** After litestl #21 the read of a 10k-line frame is 1.7% of coredcc's frame time;
    `decodeDrawList` (2.5 ms for 10k lines, on both backends) costs more. WASM's read is now the slower one, at
    0.86 ms per 64 KB. `readDrawList(list, {view: true})` avoids that copy, but the bytes `drawTools` returns can't
    keep a view valid.
- **External ArrayBuffers** (`napi_create_external_arraybuffer`) work in NW.js 0.112 and in Node, as measured on
  2026-11-28. Electron isn't tested.
- **A failed `CDCC_CHECK` or `abort()` ends the process**, as it does natively. In NW.js that is the renderer: the
  CDP socket closes, and nw.exe still exits 0. Its stderr reaches no one, so a host that wants the message must
  send stderr to a file (the test app's `testapp::redirectStderr`, which with the shared CRT redirects the
  whole process's stderr).
- **Nesting:** each level of a script command that runs another uses about 17 KB of the thread's stack in
  RelWithDebInfo and 21 KB in Debug, which V8 counts against its own limit of about 984 KB. The executor's 32
  levels fit, so a command that nests too deep gets the cap's error. Two tests keep a level that small
  (`tests/command/test_command_stack_frames.cc`, and a step of the test app's `ta1.test.ts`).
- **The stack guard:** a call into a script is refused when too little stack is left for it.
  - **The floor** is the lowest stack address at which V8 still runs JS on the thread. litestl's N-API host
    measures it when it is installed, by recursing in JS until V8 refuses (0.2 to 0.6 ms). It follows Node's
    `--stack-size`, and each thread has its own. There is none under WASM, and none on Linux without glibc.
  - **coredcc refuses a call from less than 64 KB above the floor** (`kScriptStackReserve`,
    `bind/stack_guard.h`), without calling: `OutOfRange`, "too little stack left to call into a script (N
    calls deep)". coredcc keeps the reserve so that a script sees coredcc's error (and not V8's "Maximum call
    stack size exceeded"). A script can still get V8's error when the script's own JavaScript uses up the stack
    first.
  - **Cleanup slots get no reserve:** a command's `discard` and `byteSize`, a tool's `deactivate`, a modal's
    `end`, a stroke brush's `byteSize` and an object model's `release`. What they follow has already taken
    effect, so a refusal would make a command that worked report failure. They are called down to the
    floor. Below it they are skipped and count as done (`byteSize` gives 0), so a script's `discard` is not
    told at that depth.
  - **litestl also refuses a call that starts below the floor.** litestl returns `Internal` with the same
    message as coredcc. litestl's check keeps V8 from aborting the process at that depth
    (`docs/debugging/test-app.md`, "Nested script commands"). Seeing it means a call reached litestl without
    passing coredcc's guard.
  - **Measuring commits the stack:** the thread's committed stack grows from about 90 KB to about 1 MB, for
    good.

## A document of coredcc's own
A host with only scripts has no C++ of its own to make a Runtime, a Library and a history. `openDocument()`
(`bind/ts/library.ts`) makes one, through the facades `newScriptDocument` and `scriptDocumentContext`
(`bind/document.h`). It has the shape the test app's `create` and `context` have.
- **What it has:** a Runtime with coredcc's scene types and commands, the graph commands, the drivers and the
  built-in tools; a Library; a `LinearHistory`, a `CommandExecutor` and a `ToolManager`.
  - It has no compiled kind of graph. Only C++ registers kinds and their node types; a script makes graphs of
    them (`newGraph(ctx, name, kind)`) and lists what they may hold (`nodeTypes(ctx, kind)`). The test app
    registers one, `testapp.shader`, for the tests.
  - `nodeTypes(ctx, kind)` is NotFound for a kind that isn't registered. A graph from a file whose kind isn't
    registered here still takes the three types of every kind: list with no kind and keep those with
    `everyKind` (embedding.md, "Graphs").
- **Its root** is the runtime owner `document`, of the struct `coredcc.Document`, with the members `scene` (the
  Context's scene), `commandDefaults`, `toolSettings`, `evaluated` and `driverGraphs`. There is no scene at
  first: `setScene(ctx, newScene(ctx, 'Scene'))`.
- **Closing:** `session[Symbol.dispose]()` closes it, as any Session, and at Node exit the TS layer does.
- A host that needs members of its own in the root, or block types in C++, builds its own addon instead.
- **Kits:** everything this document registers is the kit `core`'s. A script host defines its own things in
  `defineKit` bodies, declares what it provides with `addHostFeature`, and turns strict mode on with
  `setStrictKits` ([kits.md](kits.md)).

## Watching paths from scripts
- **A `PathReader` that watches holds the Context.** Dispose of it, or `unwatch`, before the Context
  goes; a `Session` does that for its readers.
- **Nothing is called back.** `flushChanges` runs the ChangeBus, and `takeChanges` gives the paths of
  a reader that changed since they were last taken, with their values or errors, in one call. Call
  them as often as the UI should follow. After `watch`, `takeAll` gives them all.
- **Widgets may need to be made again.** A change's `metaChanged` says that its path leads to another
  struct or member, or to a dynamic def that is another now (its range, its items). `meta` marks such defs with
  `dynamic`. Their watchers are read at every flush that has changes, so a hook should be cheap.
- **Pending changes are merged.** Past 4,096 distinct ones the next flush reads every watcher. A host
  that never flushes holds no more than that.
- **Types.** `generatePaths(apiCatalog(ctx))` is a file of types, for `typed<Root, Commands>(ctx)`. Make
  it again when structs or commands change. It describes what is registered at that time.
- **`resolvePlaceholders` needs an empty history;** `clearHistory` first.

## Absent values
coredcc has one absent value, `Undefined`: an empty pointer, an unset Optional property, a path read that has
no value. There is no null pointer (plan `retired plan 2026-12-02-optional-props`, stage O1).
- **Reads give `undefined`** for every absent value, an empty pointer included. `Value` has no `null`, and a
  typed Optional Pointer reads as `RefOf<T> | undefined`; one that isn't Optional reads as `RefOf<T>` (O3).
  tsc still accepts `x === null` on such a type, and it is never true: compare with `undefined`.
- **Writes take `null` as `Undefined`,** for any property: `set(path, null)` empties a pointer, and a property
  that can't be absent refuses it. `fromJs(undefined)` is a TypeError, since an undefined variable is more
  often a mistake than a choice.
- **In `run`'s inputs,** `undefined` means "not given" and `null` "given as unset".
- **What changed for consumers (O1):**
  - a `PathReader` gives an empty pointer the type `'Undefined'` (it was `'Pointer'` with `null`), and
    `PathChange.type`'s `'None'` is now `'Undefined'`;
  - Pointer metadata has no `default` (it was `default: null`);
  - `setScene`, `sceneChildren`, `sceneObjects`, `DriverDiagnostic.graph` and the object type's `setParent`
    use `undefined` where they used `null`.
- **What changed for consumers (O2):**
  - `apiCatalog` writes `required: true` for an input that must be given (not Optional, no explicit default),
    and an input's `default` only when it is explicit: an implicit one (`""`, `0`, an enum's first item) is no
    value anyone chose. Path metadata keeps its defaults.
  - inside an array, `undefined` is an absent item; a struct value's absent Optional field isn't a property
    of the object read, and a property that is `undefined` is a field not given;
  - `null` for an Optional input is "given as unset" and stays so: a remembered value doesn't fill it;
  - an unset Optional member reads `undefined`, and a graph node's unset Optional param too (it read the
    param's default);
  - an Optional List or Bytes that is `undefined` isn't an empty one: `core.list.insert` refuses it.
- **What changed for consumers (O3):** Pointers follow the same rules as every other kind.
  - Only an Optional Pointer may be empty. `null` for one that isn't, as an input, a member write or an
    output, is refused, and `""` for one in an invocation too. The typed reads narrow with it.
  - A `required` input that isn't given refuses the run before the command's `canRun`, and `canRun` answers
    "'core.stroke.apply' needs input 'object'". So does a struct value given without a required field
    ("'testapp.echo' needs 'stops[1].mode'"). A remembered value counts as given.
  - A run whose command leaves an output that isn't Optional unset, or writes it `undefined`, fails, and the
    command's edits are undone. A script command writes all of its outputs that aren't Optional.
  - The audit's marks are in `docs/optional-audit.md`: `core.object.setParent`'s `parent=""` clears the
    parent, `core.scene.duplicate`'s `scene=""` copies the active scene, and so on.
- **Layout conditions:** an `Undefined` value doesn't hold, so `!activeItem` is true without an active item;
  `!activeItem.locked` is false then, since the path names nothing. A container whose path reads `Undefined`
  isn't there.
- **Text has no literal for "unset" but `""` on a Pointer.** An Optional input of another kind is unset in an
  invocation by leaving it out, and `parseValue`, which reads what a person typed into a field, can't clear an
  Optional value member: a widget does that with `set(path, null)`. A literal can come later if a case needs
  one.
- **An explicit `null` on an Optional input isn't remembered.** `lastCommand().inputs` reads it back as
  `undefined`, which `run` takes as "not given", so `run(id, lastCommand().inputs)` gets the remembered value
  where the original run had none. To repeat such a run exactly, pass `null` for the inputs that read
  `undefined`.

## Inputs of script commands
`defineCommand`'s `inputs` and `outputs` take a default, whose kind is the input's, or a spec
(`bind/ts/inputs.ts`; plan `retired plan 2026-12-02-script-inputs`, stage O5).
- **Specs:**
  - `pointer('coredcc.SceneObject')`: a Pointer to that struct or one that inherits from it. A struct that
    isn't registered is NotFound when the command is defined, with suggestions.
  - `required('Int')`: a value of a kind (Bool, Int, Float, String, Vec2-4, Quat, Mat4) without a default.
  - `optional(x)`: `x` (a kind or a spec without a default) that reads `undefined` when not given.
  - `listOf(item, {min, max, default})`, `structOf({field: ..., ...}, {default})` and
    `bytes({maxSize, format, default})`. A list's item is a kind, `pointer(...)` or a spec; a struct
    value's field is any of those or a default. A Pointer item or field is made Optional, since its target
    can go; `listOf(optional('Int'))` is refused, as only a Pointer item can be absent.
- **Required:** a spec without a default that isn't `optional(...)` must be given; so must a struct value's
  field without one. `canRun` says which is missing, as for C++ commands. As an output, `exec` must set it.
- **A default means what the same value means when written** (`values.md`, "From a script"):
  - an array of 2, 3, 4 or 16 numbers or booleans is a vector or a Mat4;
  - any other array is a List. Numbers are Floats: `[0, 0, 0, 0, 0]` takes 0.5, and a List of Ints is
    `listOf('Int', {default: [...]})`. Strings or booleans make a List of those; other items are refused;
  - a plain object is a struct value whose fields are inferred the same way, each with its value as its
    default, so a run may leave any of them out;
  - a `Uint8Array` is Bytes;
  - the empty array and `{}` say nothing of their items or fields, and are refused, naming `listOf` or
    `structOf`. `listOf('Int', {default: []})` is an empty default.
  - Transform channels and node params take the defaults they took: no lists, struct values or bytes.
- **Reading:** `commandInput(ctx, name)`, or all of them at once with `inputsOf(ctx, spec)`, typed by the
  spec.
- **Types:** `inputSpecs<Root, Structs, StructFamilies>()` (gen-paths' types) gives the same helpers with
  `pointer`'s struct name checked, and a `run(ctx, spec, inputs)` that requires what the spec does.
  - A Pointer's value is `RefOf<StructFamilies[T]>`: the struct or any that inherits from it, as a typed
    `get` gives it. `RefOf<Structs[T]>` wouldn't take a subtype's ref.
  - `commandSpec(spec)` keeps a spec's literal types for `inputsOf`; a default's type widens to what it reads
    as (`3` to an Int, `[1, 2, 3]` to a 3-tuple, `[0, 0, 0, 0, 0]` to `number[]`).
  - gen-paths marks an input a run must give `'Required'`: `typed(...).run(id)` doesn't compile without its
    inputs then, and a required Pointer input doesn't take `null`. `canRun` takes any of them.
  - `typed(...).rerunLast(id, inputs)` reruns the last command, which must be `id`.
- **What changed for scripts that worked:** a default of an array other than a vector's, or of an object, was
  refused and is now a List or a struct value input; a Mat4 or Quat default was refused and is now one.

## Inputs captured from the context
`fromContext(path, {required, optional})` makes an input that a run captures from the context at `path`
when it isn't given (plan `retired plan 2026-12-02-script-inputs` §4.2, stage O6). C++ commands declare one
with `PropertyDef::fromContext(path)`.
- **The def comes from the member** the path names from the context root, checked when the command is
  defined: kind, unit, range, items and Optional. An item or `.active` is a Pointer to the collection's
  item struct. `required: true` makes it required even where the member is Optional; `optional: true` the
  other way. The catalog and the metadata give the path as `fromContext`.
- **Refused when defined:** a path the root can't have (a typo, `toolSettings["typo"]`), a collection, a
  path into a list or struct value (`weights[0]`: an index is a place, not an identity), a dynamic Enum or
  Flags member (its items depend on the instance), members of one name that differ in kind across
  subtypes, and `fromContext` on an output, a struct member, a tool setting or a node param.
- **At run time:** given, then captured, then nothing. Nothing there (an empty pointer, `.active` with no
  active item, a member the active object's struct lacks) refuses a required input, naming the path, and
  runs an Optional one with `undefined`. A missing collection key, a value that `coerce` would clamp or
  broadcast, a change of kind or unit, or a getter that fails fails the run. An explicit `null` on an
  Optional input means unset, and isn't captured.
- **Through a block's attachments** (`scene.activeObject.attachments["render.MaterialSlot"].material`): checked
  against the attachment type's data struct, so it is refused while no kit has registered that type. Define
  the command after the kit that registers it ([embedding.md](embedding.md), "Attachments on the datapath").
  Generated TS paths type `attachments` items as `unknown`.
- **Not remembered:** LastUsedStore never keeps a `fromContext` input, so each fresh run captures again.
- **A saved line for a command that isn't registered** (an add-on that is off) is kept as text and written back at the
  next save, unless the store has a value of its own for that command by then (an alias counts). `unknownCommands()`
  lists them.
- **The catalog writes `required: true` for a required `fromContext` input,** though a run needn't give it, since it
  captures. A host that reads the catalog reads `fromContext` beside it.
- **`lastCommand()` gives `captured: string[]`** when some input was captured, and has no `captured` key
  otherwise. Repeat a command with `run(id, lastCommand().inputs)` and the captured ones are passed as
  given. Leave them out to capture again.
- **`rerunLast(ctx, inputs, {recapture: [...]})`** keeps what the run captured, but for the names in
  `recapture`. Those are captured from the context as it is after the undo of the head, not as a redo panel
  showed it before. A name in both `inputs` and `recapture` is refused, and so is a name that isn't a
  `fromContext` input. An Optional input that captured nothing stays so, unless it is recaptured.
- **The stroke tool:** `core.stroke.apply`'s seven settings capture `toolSettings["core.tool.stroke"].<name>`,
  so a script that begins `core.stroke.apply` itself and leaves a setting out gets the tool's setting, not a
  default. A host root needs `ToolSettingsStore::addCollectionTo` for it; without it, the stroke fails,
  saying the root has no `toolSettings`.
- **The transform gizmo keeps passing `domain` and `symmetry` rather than capturing them** (decision of
  2026-12-05): its source depends on the caller, and interactive commands are never re-run, so a capture would
  gain nothing.
- **Don't bind an input to a member its own exec changes.** Such a command reads the member itself, for its
  undo (the test app's `AddCount` and `Weigh`, `apps/testapp/src/backend/methods.ts`), so the input adds
  nothing, and on a re-run it holds the value from before the first run, not the one the command reads.
- **Cost:** one path resolve per `fromContext` input each time a run starts, so per `canRun` too. That is
  about a short `get`, or one JS call for a script object's member. A whole List member is read, coerced and
  compared each time: about 1.4 ms for a list of 100,000 items, per button per poll when a layout polls
  `canInvoke`. Bind such an input with care in a command that a button shows.
- **A sub-command bound to state that isn't undone** (tool settings, anything written with NoUndo) captures
  again whenever its parent re-runs, so a redo may see another value.
- **Types:** `inputSpecs<Root, ...>().fromContext(path, opts)` checks the path against `Root` and types the
  value with `ContextValue`. `ContextAt<Root, P>` says what the path names and whether it may be empty.
  gen-paths marks such an input `'FromContext'`, so `typed(...).run` doesn't require it, and
  `rerunLast(id, inputs, {recapture})` takes only those names (`ContextInputsOf`). `typedAt<Root, Commands,
  Prefix>(ctx)` types relative paths from what the prefix names.
  - The limits: an Enum reads as its number; a path that isn't a literal isn't checked; the type of a member
    that only some subtypes have can't say it may be empty, and the run captures nothing there.

## Objects of a script host
A script host whose objects are its own (faberforge's `SceneObject`s) gives coredcc one object type for them,
with `defineObjectType(ctx, spec)` (`bind/foreign_object.h`, `bind/ts/object.ts`; P6b step 5).
- **The type:** `id` (dotted, not `core.`), `transformType` (which may be a script's, `defineTransformType`),
  and the slots `read(key)` and `writeChannels(key, channels)`. Optional: `localBounds(key)`, `release(key)`,
  `setParent(key, parent, parentKey)`, `setFlags(key, flags)`, `setLocks(key, locks)`, and `save(key)` with
  `load(bytes, version)` and `version` (below, "Saving").
- **Keys:** the host's whole numbers, one per object. A key names one object of its type in a Runtime, across all
  of its Libraries, because the slots get only the key. `newForeignObject` refuses a key that has an object
  (AlreadyExists); the key is free again after that object's `release`.
- **The objects:** `newForeignObject(ctx, type, key, name)` makes the block, not undoably (the host's object is
  there already); link it into the scene as embedding.md's "A host's own scenes" says. `foreignObjectKey(ctx, ref)`
  gives the key back, for a pick.
- **Bounds are local,** the data's own box untransformed: coredcc applies the world matrix. The scene evaluator
  keeps them, as for any type with Invalidation, until one of these asks again:
  - `notifyChanged` on the object;
  - a coredcc change of the object, such as a command that moves it: its notice covers every aspect;
  - a notice of everything, or a move of the Library's epoch (a block made or deleted). Script object types
    keep this (`BlockTypeInfo::askOnEpoch`); for coredcc's and a C++ host's types, only a move that names the
    block asks again (embedding.md, "The narrowed rule").

  Without `localBounds` the object can't be picked.
- **Parent, flags and locks are coredcc's,** kept by the block's record. Each change (a command such as
  `core.object.setParent`, its undo and its redo) calls `setParent`, `setFlags` or `setLocks` first, so the host
  can follow it: a host that draws its objects with its own matrices must, or they part from coredcc's.
  `setParent` gets the parent as a Ref (undefined for none) and, when the parent is a script's object too, its key.
- **Triangles for a renderer** come from the optional `renderGeometry`: `version(key)`, `fill(key, sink)` and
  optionally `changes(key, since, sink)`. [render-geometry.md](render-geometry.md), "From a script", has the
  rules.
  A throw refuses the change: the command fails and coredcc keeps what it had.
- **Which named set a bare `uv` means for an object** (its active attributes) is coredcc's to keep, and the
  host's to save with its objects: `activeAttribute` to read, `setActiveAttribute` to put back
  ([render-geometry.md](render-geometry.md), "Active attributes").
- **Inside a slot,** every coredcc call that takes a Context is Busy. A host whose own change listeners call
  coredcc must keep `writeChannels` from reaching them.
- **Saving:** a type with `save` and `load` (both or neither) is saved with the document:
  - `save(key)` gives the object's own state as a Uint8Array. coredcc saves the rest: the parent, flags, locks
    and channels (read through `read`).
  - `load(bytes, version)` makes an object from those bytes alone, and returns its key, a whole number no object
    of the type has. `version` is the one the file was written with: the spec's `version` (1 by default) or an
    older one. A file of a newer version than the spec's doesn't load its objects: they stay placeholders.
  - A load and a duplicate (`core.object.duplicate`, which copies a block through its saved form) call `load`,
    then write the channels back with `writeChannels`. The parent, flags and locks are coredcc's: `setParent`
    and the like aren't called, so a host that needs them saves them too. A duplicate is `load(save(key))`.
  - Both run as slots, so coredcc calls are Busy inside them. A duplicate fails if `load` throws (or if the
    payload has a key that an object already has). During a file load, the same problem leaves the object as a
    placeholder, and a save writes the placeholder back unchanged.
  - A document loaded before the kit that defines its types has placeholders for their objects.
    `resolvePlaceholders` makes them objects once the type is defined, while the history is empty
    (`clearHistory`).
  - A type without the slots says nothing about storage: a save of a document holding one fails with
    FailedPrecondition, naming the type and "(its spec has no save and load)", and a duplicate fails with
    Unsupported. The host saves and duplicates those objects.
- **When the host removes an object** with its own undo (faberforge's delete), it calls
  `markHostDestroyed(ctx, ref)`, and on its undo `markHostRestored(ctx, ref)` (the facades `blockHostDestroyed`
  and `blockHostRestored`, Library::onHostDestroyed and onHostRestored). coredcc pushes no undo for either. The
  block stays, Detached: scenes skip it, and what undo, redo or a drag would write to it is written when it is
  back (embedding.md, "Objects and geometry of a host"). They work for any block a host owns. Not from a slot.
  Its place in `sceneResults` stays, vacant (`EvalStatus.Vacant`, member 0), and it takes the place again when
  it is back: count the objects with `members` or `status`, not `placeCount`.
- **`release`** runs once per key, when coredcc destroys the block for good:
  - when the document closes;
  - when the record of the command that deleted it leaves the history: `clearHistory`, or eviction, which a new
    command past the memory budget or a smaller budget causes.
  So it can run inside `invoke`, `clearHistory` and the like, where every coredcc call is Busy. A throw in it is
  dropped; the first one per type is written to stderr. At Node exit it runs only in the sessions teardown mode:
  on WASM, and with finalizers, nothing does.
- **A throwing slot** gives a Status, not a crash. During `updateDrag` the error is returned; coredcc's own tools
  then cancel the drag, which leaves no record.
- **Cost** (1,000 objects, RelWithDebInfo N-API; WASM is two to seven times slower): one moved then
  `evaluateScene` 0.26 ms against 0.14 ms for C++ boxes; all moved 149 ms against 7.7 ms, which is
  `writeChannels` and `read` per object; a pick 0.05 ms against 0.06 ms.

## A host's own facades
A host such as forgedcc gives scripts facades of its own: a render, or its commands. coredcc's facades refuse
calls from slots where they would break an evaluation or a read in progress. A host's facades need the same, so
they call `script::hostGate(ctx, what, kind)` first (`bind/foreign_command.h`).
- **It looks at every script call in progress, not only the innermost.** For example, `fill` calls an ungated
  facade, which runs a tool's slot, which calls the render. The gate still sees `fill` under the tool's slot.
- **`HostGate::Read`** (a render, a query) is Busy while any slot of `ObjectModel`, `TransformModel` or
  `GraphKernel` is running. These run in the middle of an evaluation or a read. It passes in every other slot.
- **`HostGate::Write`** (a host's command) is Busy in the same slots. It is also Busy under a `StrokeBrush` slot,
  or under a `Command` slot other than `exec`, however deep.
  - Otherwise it passes outside every slot, in a tool's event slots, and in a command's `exec`. In `exec` it runs
    as a sub-command.
- **The refusal's error message** has the form `<what>: not from inside a script's <Interface>.<slot>` and names
  the outermost frame that refused the call.
- **It is per Runtime.** A render that starts during another render through another document isn't seen. A host
  that has several documents counts its renders itself.
- A render that reads script geometry also needs the rules for failures in
  [render-geometry.md](render-geometry.md), "From a script".

## One undo step for several commands
`cdcc.undoGroup(ctx, label, body)` runs `body` with every command it runs recorded as one undo step under `label`
(`bind/ts/run.ts`; the facades `beginGroup`, `endGroup`, `rewindGroup` and `groupDepth`, over
`CommandExecutor::beginGroup`).
- Groups nest; only the outermost records, under its label. A group of no commands records nothing, and a group of
  one records that command alone.
- **If the body throws, coredcc rewinds the undo group.** coredcc undoes and drops the body's commands, so the
  user has nothing to redo, and then the exception propagates to the caller. An interactive command the body
  left open is cancelled first. If the rewind fails, coredcc throws a `SuppressedError`. Its `error` property
  holds the rewind's error, and its `suppressed` property holds the body's error.
- **Top-level script code only.** Inside a command's exec that command is one step already, and coredcc refuses it
  as it refuses any call from a slot: Busy, "beginGroup: not from a script's coredcc::Command.exec (only outside
  script slots)". A native command's exec gets the executor's FailedPrecondition, "beginGroup inside a command".
- While a group is open, `undo` and `redo` are refused. The body is synchronous; one that returns a promise is
  rewound and refused, since what runs after an `await` would land outside the group.

## Script commands without `redo`
A script command without a `redo` method is redone by running its `exec` again, which makes its sub-commands
anew. The old ones are discarded after that `exec`, so what they pin lasts through it. So its `exec` may run only
commands without `redo` and those flagged `CommandFlags.RerunSafe` (architecture §6, "Redo"); any other is refused,
naming both commands.
- `cdcc.set` runs the member's set command. For coredcc's members that is `core.property.set`, or
  `core.graph.node.setValue` for a graph node's params and inputs. Both are RerunSafe, but a block type
  may give its own (`BlockTypeInfo::setUndo`): an UberTopo complex's members run
  `ubertopo.complex.set`, which isn't. So a command without `redo` may `cdcc.set` only members whose set command
  is RerunSafe; a `redo` that does nothing lifts the limit. To make several commands one step from top-level
  script code, no script command is needed: `cdcc.undoGroup` ("One undo step for several commands").
- The built-ins that only change or remove what exists are RerunSafe: scene, object and element edits, graph
  removals, `core.block.detach`, `core.driver.remove` (`tests/scene/test_scene_rerun.cc` lists every built-in's
  decision).
- Commands that make blocks or ids (`core.object.new`, `core.block.duplicate`, graph edits that add nodes) need a
  parent with `redo`. A no-op `redo` is enough when the sub-commands hold all of the work.
- **A script may flag its own command RerunSafe** (`flags: CommandFlags.RerunSafe`). It then promises what
  RerunSafe's doc comment says (`command/command.h`):
  - its `exec` reads only its inputs, the document and the context;
  - it makes no blocks;
  - its `discard` of an undone run changes nothing in the document, nor anything the new run keeps. It runs after
    the new run's `exec`: a `discard` that deletes JS state by a key the new run reuses deletes the new run's
    state. An error it throws becomes a warning of the redo.

  Nothing checks the promise. A re-run warns when what the exec read of the context changed (see "Re-running a
  script command"), but nothing sees the JS state the command keeps.
- A `NoUndo` command is exempt: nothing redoes it.
- An Interactive script command can take the writes of `cdcc.writeInteractive` with a `writeInteractive(ctx, path,
  value)` method, so its undo covers them; `cdcc.write` is allowed there.

## Script commands that undo by snapshot
With `snapshotUndo: true`, coredcc keeps the bytes of the blocks a command changes, and puts them back on undo and
redo. The class then needs no `undo` or `redo` (type `SnapshotCommand`):

```ts
cdcc.defineCommand(ctx, {id: 'my.jitter', snapshotUndo: true, inputs: {amount: 1}}, class {
  exec(ctx: Context) {
    cdcc.willChange(ctx, 'scene.objects["a"]') // every block, before any change
    cdcc.write(ctx, 'scene.objects["a"].transform.location', [1, 2, 3])
  }
})
```

- **Name every block with `willChange(ctx, path)`** before the first change and before the first `set` or `invoke`.
  A block that isn't named stays changed after an undo. A test finds those with `SnapshotAudit`
  (`docs/embedding.md`), which judges these commands also when they name nothing.
- **`path` names the block it is in:** `scene.objects["a"]` and `scene.objects["a"].transform.location` are object a's. A member
  that points to another block is in the block that has the member. A path in no block (tool settings) throws.
- **`write` needs `willChange`; `set` and `invoke` don't.** They are sub-commands, which undo themselves.
- **`undo` and `redo` are for other state,** such as JS state. They run once the blocks are restored. If one throws,
  the blocks go back as they were and the undo (or redo) fails.
- **An `exec` that throws** has its blocks put back.
- **Interactive:** name the blocks in `exec`. The drag then changes them with `write` or `cdcc.writeInteractive`, and
  commit and cancel need no code.
- **In a command without `redo`,** it can run only with `CommandFlags.RerunSafe`, since it has a redo of its own.
- The blocks' types need an `assign` slot. coredcc's own types have one; script object types and UberTopo's
  complexes don't, so a snapshot command can't name them.

## Script commands that changed nothing
A run that finds its work already done can say so with `cdcc.changedNothing(ctx)`. It succeeds, but adds no undo step
and leaves what could be redone:

```ts
exec(ctx: Context) {
  if (cdcc.get(ctx, path) === wanted) {
    cdcc.changedNothing(ctx)
    return
  }
  cdcc.willChange(ctx, path)
  cdcc.write(ctx, path, wanted)
}
```

- **Only in `exec`,** or in `finishInteractive` for an interactive command. It throws elsewhere, and an interactive
  command's `exec` can't claim for the drag that follows: there it is ignored.
- **A script should claim that a run changed nothing only when that claim is true.** The user can't undo a
  change that the run made despite the claim. With `snapshotUndo`, coredcc notices a named block that did
  change, warns, and records the step.
- **`set`, `invoke` and `run` in the command keep their own undo:** if any of them is recorded, so is the command.
- The rules are those of C++ commands (`docs/embedding.md`, "Runs that changed nothing").

## Script commands that fold
A command defined with `folds: true` makes runs of one gesture one undo step: a nudge repeated by a held key, say
(`docs/plans/2026-12-17-script-command-folding.md`). The host gives each run the gesture; the script writes no key
and no fold code.

```ts
cdcc.defineCommand(ctx, {id: 'my.nudge', snapshotUndo: true, folds: true, inputs: {x: cdcc.float(1)}}, class {
  exec(ctx: Context) {
    const x = cdcc.commandInput(ctx, 'x') as number
    cdcc.willChange(ctx, path)
    cdcc.write(ctx, path, (cdcc.get(ctx, path) as number) + x)
  }
})

const gesture = cdcc.beginGesture(ctx)          // at the first key press
cdcc.run(ctx, 'my.nudge', {x: 1}, {gesture})    // at each repeat
```

- **`run(ctx, id, inputs, {gesture})`** takes an id from `beginGesture`, as `set` does, for any command, native
  ones too. `cancelGesture(ctx, gesture)` then takes the gesture's runs back (Escape), whether or not they folded.
  A gesture that isn't a positive whole number (`1.5`, `NaN`, `null`) is a TypeError; one that `beginGesture`
  didn't give is InvalidArgument. `beginInteractive` refuses a gesture, and `canRun` ignores it.
- **The gesture isn't an input:** it isn't remembered, and `lastCommand().inputs` doesn't have it.
- **Runs fold** when they are of the same command and gesture, and nothing else was recorded between them.
  Without a gesture a run never folds. Records of different gestures never fold, for native commands too.
- **The step** undoes to the blocks as the first run found them and redoes to the last run's, without running
  `exec` again. Its history id stays and the serial moves (the table below).
- **Needs `snapshotUndo`,** and isn't for `NoUndo`, `UndoBarrier` or `Interactive` commands: registration throws
  InvalidArgument.
- **No `undo`, `redo`, `checkUndo` or `checkRedo` in the class:** the step keeps the first run's instance, so its
  code would act on the first run's state. `defineCommand` throws a TypeError for one as a method, own or
  inherited. As a field, or assigned in `exec`, the run fails, and its blocks are put back. One assigned later is
  never called. The types don't refuse them.
- **What doesn't fold:**
  - a run that had sub-commands (`set`, `invoke`, `run`), as for native commands;
  - a run that changes a block the host changed outside the history since the step's last run. Only blocks both
    runs change are checked: a host's write to a block only the earlier run changed is undone with the step;
  - a run after an undo and a redo, or across the start of an undo group's level. A run may fold across a level's
    end, and a group of one may fold into the history's head.
- **Memory use stays constant across folded steps,** because coredcc releases the images between the first image
  and the last image.
- **`lastCommand()` gives `folded: true`** for a folded step, and has no `folded` key otherwise. `rerunLast`
  refuses such a step (FailedPrecondition), for native commands too: undoing the step and running the last
  inputs once would undo every run but one. Repeat a command with `run(id, lastCommand().inputs)` instead; that
  run has no gesture, so it is a step of its own.

## Script commands that make blocks
A script can't undo a block it makes directly, through a host binding that calls `Library::create`: nothing
records it for redo. So a script command whose run makes one fails, whatever its slots: "'X' makes blocks
directly: make them through sub-commands, and give it a redo slot that does nothing". Its sub-commands are rolled
back, its `undo` runs, and the blocks are destroyed (`retired plan 2026-12-02-rerun-determinism` §4.1).
- **Make blocks through sub-commands** (`core.block.duplicate`, `core.object.new`). Each one's block is that
  command's, and its undo and redo keep the block's id.
- **Give the command a `redo` that does nothing.** Without one, redo would discard the sub-commands and run `exec`
  again, which the re-run rule refuses for these (the section before). With it, coredcc redoes the sub-commands.
  It covers commands whose work is all in sub-commands: an `exec` that also writes with `cdcc.write`
  needs a `redo` that writes again.
- **Exempt:** `NoUndo` commands, and documents without a history. Nothing redoes them.

```ts
/** `my.copy(path="...")`: copies the block at `path`. All of its work is in a sub-command, which coredcc undoes
 * and redoes with the copy's id. */
class Copy implements ScriptCommand {
  exec(ctx: Context) {
    const path = cdcc.commandInput(ctx, 'path') as string
    cdcc.invoke(ctx, `core.block.duplicate(block="${path}")`)
  }
  undo(_ctx: Context) {}
  redo(_ctx: Context) {}
}
```
`tests/bind/test_bind_made_blocks.cc` runs both cases.

## Re-running a script command
A script command without a `redo` slot is redone by running its `exec` again. It runs in the scene it first ran in
(`docs/embedding.md`, "Re-run commands and the context"). If what it reads of the context differs from its first
run, the redo proceeds and warns "redo of 'X' ran in a changed context"; `historyNotice` returns the warning.
Several kinds of read count:
- `.active` items;
- the host root's own members;
- `fromContext` captures;
- the sub-commands it runs.

An input that the exec doesn't give a sub-command is filled with its last-used value, which may have changed by the
redo. Give every input that matters, or pass `lastUsed: false`.

The JS state it keeps doesn't count. A command that must act on what its first run acted on takes that as a
`fromContext` input, or has a `redo` slot.

## Following coredcc's history
A host with an undo stack of its own (faberforge's tool stack) keeps one entry per coredcc record by reading
`historyState(ctx)`, `{serial, undoId, redoId, oldestId}`, after each call that can change the history (P6b step 4).
- `serial` moves on every change. `undoId` and `redoId` are the ids of the records an undo or a redo would act
  on, or 0. `oldestId` is the oldest record an undo can still reach, or 0.
- Ids grow along the history. A record keeps its id through folds, undo, redo and `rerunLast`.
- So the records alive after a call are those alive before it whose ids are from `oldestId` to `undoId` and, if
  `redoId` isn't 0, from `redoId` on; plus a new `undoId`, which is one new record. A host that reads after each
  call can drop every entry outside that.
- An entry's undo checks that `undoId` is its own before calling coredcc's `undo`, and its redo that `redoId` is.
- `LinearHistory` gives ids. Another `UndoHistory` may report 0 for all four, which means "can't follow".

Every transition, what `historyState` shows after it, and what the host does:

| Transition | `historyState` after it | The host |
|---|---|---|
| A command pushes a record | a new `undoId`, above every id before; `redoId` 0 | adds one entry; its own redo side goes, as coredcc's did |
| A command folds into the head (the sets of one gesture, the runs of one gesture of a command with `folds`) | the same `undoId`, a new serial | nothing |
| A command that says it changed nothing (`cdcc.changedNothing`, `Context::setChangedNothing`) | nothing changes, the serial included | nothing |
| `undo` | `undoId` is the record before; `redoId` the one undone | nothing (its entry's undo made the call) |
| `redo` | the reverse | nothing |
| An `undo` or `redo` that a command's `checkUndo` or `checkRedo` refuses | nothing changes, the serial included | nothing: the error says which command refused and why |
| An `undo` that finds a lost history (a `checkUndo` threw `StatusCode.HistoryLost`, or a `cdcc.set`'s Library is gone) | returns without an error; that record and every older one are dropped: `undoId` and `oldestId` 0 if nothing is left to redo, else `oldestId` is `redoId`; `historyNotice` says why | drops every entry up to the old `undoId` |
| A `redo` that finds a lost history | the record and the redo side above it are dropped: `redoId` 0; `historyNotice` says why | drops the entries of its redo side |
| A failed `undo` that rolled forward (what it undid was redone), when the failing command has a `checkUndo` | a new serial, nothing else: the record is applied again; the error ends "undo can try again" | nothing |
| A failed `undo` that rolled forward, when the failing command has no `checkUndo`, or when the same record rolls forward on the next undo too | as for a lost history: that record and every older one are dropped; the error ends "nothing before it can be undone", and `historyNotice` says why | drops every entry up to the old `undoId` |
| A failed `undo` that couldn't roll forward | the record and those after it are dropped: `undoId` is the one before, `redoId` 0 | drops that entry and those after it |
| A failed `redo` that rolled back (what it redid was undone) | a new serial, nothing else | nothing |
| A failed `redo` that couldn't roll back | the redo side is dropped: `redoId` 0 | drops the entries of its redo side |
| `rerunLast` that works | the same `undoId`, a new serial | nothing: the entry stands for the new run |
| `rerunLast` of a folded step (`lastCommand().folded`), refused | nothing changes, the serial included | nothing |
| `rerunLast` that fails, the old run put back | the same `undoId` | nothing |
| `rerunLast` whose undo of the old run fails and rolls forward | nothing changes | nothing |
| `rerunLast` whose undo of the old run fails and can't roll forward | that record is dropped: `undoId` is the one before, `redoId` 0 | drops the entry |
| `cancelGesture` (the gesture's records at the head are undone and dropped) | `undoId` is the last record before them, `redoId` 0 | drops the entries above `undoId` |
| `cancelGesture` where one record's undo fails and rolls forward | the records above it are dropped as above; `undoId` is that record, still applied | drops the entries above `undoId` |
| Eviction (a push past the memory budget, or a smaller budget) | `oldestId` moves up; nothing else changes | drops the entries below `oldestId` |
| A barrier (an `UndoBarrier` command) | `undoId` and `oldestId` 0, the redo side dropped | drops every entry |
| `clearHistory` | all 0 but the serial | drops every entry |
| Commands recorded while an undo group is open (`cdcc.undoGroup`, `CommandExecutor::beginGroup`) | nothing: the history sees them at the outermost `endGroup` | nothing |
| `rewindGroup` (a throw in `undoGroup`'s body): the open group's newest level is undone and dropped | nothing: those commands never reached the history | nothing |
| The outermost `endGroup` | as one push for all its commands (a group of one is pushed alone, and may fold); a group of none changes nothing | as for a push |
| A coredcc command run behind the host's back (a script, a coredcc hotkey) | a new `undoId` the host didn't add | the next entry's undo finds another `undoId` and refuses; the host may add an entry when it notices |
