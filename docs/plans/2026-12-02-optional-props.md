# Optional properties, one absence value, and typed script inputs (2026-12-02)

- **Status:** draft v1, not reviewed yet. Open questions in §8.
- **Origin:** the owner's decisions of 2026-12-02 (§2). §4.6 also answers OQ-R5 of
  `2026-12-02-rerun-determinism.md` (on branch `coredcc/rerun-reclaim-plan`): scripts get `fromContext`.
- **Verified against:** coredcc master `2aadbec`, and the re-run plan at `origin/coredcc/rerun-reclaim-plan`
  `20b3376`. Line numbers are from those commits. Paths without a prefix are under `source/coredcc/`.

## 1. Problem

- **Absence has two spellings,** `None` and the null pointer, and `coerce` turns one into the other on every
  Pointer (`props/def.cc:755-756`). So every Pointer accepts "nothing", whether or not it makes sense for it.
- **Nothing says which Pointers may be empty.** A command that needs a block finds out in `exec` that it got
  none, and `canRun` can't say so beforehand.
- **Only command inputs can be Optional,** and only by convention: `PropAccess::Optional` is documented as
  "a command input without a default" (`props/kind.h:99-100`).
- **Script commands can't take Pointers,** or say "the active object" (`bind/foreign_command.cc:297-338`), and
  their inputs are untyped (`commandInput`, `bind/ts/index.ts:228-230`).

## 2. Decisions (owner, 2026-12-02)

- **One absence value, `Undefined`.** Absence is explicit, and has one name.
- **Any property may be marked Optional, with no default.** That is `PropAccess::Optional`, extended to every
  kind and to struct members as well as inputs.
- **`coerce` refuses `Undefined` for a non-Optional property,** Pointers included.
- **A non-Optional Pointer without a default is a required input.**
- **Script commands get Pointer inputs and context-bound (`fromContext`) inputs,** type-checked in TS.

## 3. What exists today

### 3.1 The two absence values

- `PropValue::Type::None` is the default value (`props/value.h:43`, `:149`). 31 uses of `Type::None` in 11
  files, 87 of `isNone()` (`props/value.h:83-86`) in 35.
- `nullPointer()` is `ofPointer(StableRef())` (`props/value.h:74-77`). 55 uses in 27 files; in `source/`
  only `props/def.cc` (2), `props/value.h`, `lib/bag_refs.cc:79`, `bind/facades.cc:229` and
  `api/resolve.cc:616`. The rest are tests.
- A Pointer def's implicit default is the null pointer (`props/def.cc:164-167`).
- `coerce` on a Pointer takes a Pointer (checking the target type unless the ref is null), or `None` as the
  null pointer (`props/def.cc:744-757`; documented at `props/def.h:272-273`).
- `StableRef::isNull()` is "no owner" (`props/ref.h:85-88`). StableRefs are also undo addresses, prefixes and
  canonical paths (`props/ref.h:72-78`). In ref text, `""` is the null pointer (`api/ref_text.h:18-19`).
- **Files:** `ValueTag::None = 0` (`props/value_io.h:23-37`). A null ref is written as the owner form `Null`
  and read back as `StableRef()` (`props/value_io.cc:56-58`, `:99-100`). `writeBag` writes only set entries
  (`props/value_io.h:97-102`).
- **Scripts:** `toJs` gives `undefined` for `None` and `null` for a null pointer (`bind/ts/core.ts:321-322`,
  `:342-344`); `fromJs(null)` makes the null pointer (`:384`). `Writable` has no `undefined`
  (`bind/ts/core.ts:60-73`), and `run` drops `undefined` inputs (`bind/ts/run.ts:35`).
- **The datapath:** a Pointer getter returning nothing reads as `nullPointer()` (`api/resolve.cc:613-617`);
  walking through it is NotFound (`api/resolve.cc:246-250`). `setPointer` takes `None` or a null ref as
  "clear", and doesn't call `coerce` (`api/resolve.cc:705-745`).
- **UI metadata** writes both `None` and a null pointer as JSON null (`bind/meta.cc:90-92`, `:119-124`), and
  omits `default` when it is `None` (`bind/meta.cc:249-252`).

### 3.2 Optional today

- `PropAccess::Optional` (`props/kind.h:99-100`). Uses in `source/`:
  - **Bags:** an unset Optional entry holds `None`, whatever its default (`props/bag.cc:9-12`); setting
    `None` unsets it (`props/bag.cc:95-99`). Documented at `props/bag.h:15-17`.
  - **Graph params:** an unset Optional param reads `None` (`graph/def.cc:350`). Node-type *inputs* can't be
    Optional, since sockets carry values (`graph/node_type.cc:434-437`).
  - **Command inputs:** `gesture` (`scene/apply_delta.cc:65`) and `objects` (`scene/membership_commands.cc:37`).
    Readers test `isNone()` (`scene/membership_commands.cc:330`).
  - **Metadata:** listed as "Optional" in `access` (`bind/meta.cc:36`), and `Maybe<M>` adds `| undefined` to
    the TS type (`bind/ts/typed.ts:54`; emitted by `bind/ts/gen_paths.ts:85`).
- **`validate()` doesn't look at Optional** (`props/def.cc:403-488`). It requires the default's type to be the
  kind's (`props/def.cc:473-476`) and to pass `coerce` unchanged.
- **Struct members** can't be unset: a value getter returning another type is Internal
  (`api/resolve.cc:582-593`). `ValueAccessor::save` serves members where "`get` gives a default"
  (`api/struct.h:39-45`).
- **LastUsedStore** keeps the set inputs of a top-level run, except Pointer, Collection and NotRemembered ones
  (`command/last_used.cc:18-19`, `command/last_used.h:21-22`).

### 3.3 Readers that assume a Pointer is a Pointer

- **By the def's kind, then `as*`:** `formatLiteral` (`command/literal.cc:84-86`), `parsePointer` after a read
  through a null pointer member (`command/literal.cc:269`), a graph pointer param after `coerce`
  (`graph/def_edit.cc:357`). Each aborts on a `None`.
- **By the value's type:** `bind/meta.cc:119-124`, `bind/path_reader.cc:225-231`, `layout/layout.cc:22-23`.
  Their null branches would go dead, which is harmless.
- **`layout/layout.cc:39`, `containerIsThere`,** returns true for anything that isn't a Pointer. A missing
  container that reads `None` instead of a null pointer would count as present.
- **Null checks that mean "optional":** `blocksInput` (`command/block_edits.cc:36-48`), and `blockOf`'s empty
  handle (`scene/membership_commands.cc:143-147`), which callers branch on (`scene/duplicate_commands.cc:204`).
- **`*tryPointer()` on `pointerTo(lib, h)`** of a live handle (`bind/scene_facades.cc:219`, `:318`,
  `tool/stroke_command.cc:103`, `bind/drive_facades.cc:57`, `bind/foreign_object.cc:80`). Safe as long as
  `pointerTo` of a live block never gives a null ref.

### 3.4 Where Pointer defs are made

- **119 `pointerProp(` calls:** 33 in `source/`, 2 in `apps/`, 84 in `tests/`, and the declaration and
  definition (`props/def.h:133`, `props/def.cc:183`).
- **Helpers hide more defs than the count shows:**
  - `blockInputDef` (`scene/membership_commands.cc:836-839`) makes seven inputs and outputs (`:854-905`);
  - `graphCommand` (`graph/commands.cc:215-221`) gives every graph edit command its `graph` input;
  - `objectParam` (`drive/node_types.cc:71-74`) is used by three node types;
  - `addPart` (`graph/api.cc:621-628`) adds fixed sub-structs;
  - scripts make graph Pointer params through `pointerParam` (`bind/ts/graph.ts:182-189`,
    `bind/graph_facades.cc:151`).
- **Outside this repo:** UberTopo has 11 `pointerProp(` calls in `C:\dev\UberTopo\source\ubertopo\dcc\` and
  its tests.

### 3.5 Script inputs, and the precedents for input specs

- `scriptProp` accepts Bool, Int, Float, String and Vec2-4 defaults only (`bind/foreign_command.cc:311-334`);
  `CommandSpec.inputs` is `Record<string, Writable>` (`bind/ts/index.ts:292`, `:427-429`).
- **Existing spec helpers,** small classes recognized by `instanceof` or shape: `payload`, `enumParam`,
  `pointerParam` (`bind/ts/graph.ts:156-189`), and tool settings' `{keys}` (`bind/ts/tool.ts:248-261`).

### 3.6 Context and type checking

- **`canRun` goes through `start`** (`command/executor/executor.cc:331-352`). `start` runs `conformInputs`, then
  makes the instance, then calls the `canRun` slot (`command/executor/executor.cc:139-210`).
- **`StaticResolver`** resolves a path to member *definitions* from a struct type, with no instance
  (`api/static_resolve.h:40-65`).
- **`.active`:** a collection's `active` accessor, and optionally an `activeMember`, the Pointer member that
  holds it (`api/struct.h:104-111`). The scene's `objects.active` has `activeMember = "activeObject"`
  (`scene/scene.cc:592-595`). `resolveForWrite` maps a trailing `.active` to that member
  (`api/resolve.cc:274-293`).
- **Typed paths:** `At<Root, P>` parses literal paths at the type level (`bind/ts/typed.ts:173`); `PathArg`
  turns a bad path into an error text (`bind/ts/typed.ts:178-182`); Pointers are `RefOf<T> | null`
  (`bind/ts/typed.ts:48-49`, `:72-73`); `InputsOf` makes every input optional (`bind/ts/typed.ts:81-82`).
  Relative paths are typed from `Root`, though at run time they resolve from the context's prefix.
- **path.ux** (`C:\dev\path.ux`, read-only): `DataPathRegistry` by declaration merging and `PathsUnderPrefix`
  (`scripts/core/datapath_registry.ts:23-55`); `withDataPrefix<'...'>()` (`scripts/core/ui.ts:322`); the ESLint
  rule `valid-datapath` against a generated catalog (`buildtools/eslint-rules/valid-datapath.mjs:1-16`);
  `ToolDef<InputSlots, OutputSlots>` with typed `getInputs()`
  (`scripts/path-controller/toolsys/toolop.ts:283-296`, `:564-570`); `LockedContext`
  (`scripts/path-controller/controller/context.ts:198-217`).
- **coredcc has no ESLint** in any `package.json`. TypeScript is 5.9 (`tests/wasm/package.json:9`).
- **`fromContext` doesn't exist yet.** The re-run plan defines it for C++ Pointer inputs (its §4.3), in its
  stage C2.

## 4. Design

### 4.1 `Undefined`, and no null pointer

- **Rename** `PropValue::Type::None` to `Undefined` and `isNone()` to `isUndefined()`; add
  `PropValue::undefined()`. TS sees `PropValueType.Undefined`. `ValueTag::None` becomes `ValueTag::Undefined`
  and stays 0, so the file format doesn't change.
- **`ofPointer(ref)` with a null `ref` returns `Undefined`.** `nullPointer()` is deleted, and its 55 uses become
  `PropValue()`.
  - So a Pointer-typed value never holds a null ref. The def's default, `BagRefs::value`, the resolver,
    `makePointer("")` and `readRef` all go through `ofPointer`. A null ref's `type` is dropped.
- **`StableRef::isNull()` stays,** for addresses (undo, prefix, canonical paths). Only its comment about
  Pointer values changes (`props/ref.h:76-77`). Ref text keeps `""` for a null ref, which as a value is
  `Undefined`: in an invocation, `""` for a Pointer input means "unset".
- **Readers that switch on the def's kind check `isUndefined()` first** (§3.3): `formatLiteral`,
  `parsePointer`, `graph/def_edit.cc:357`. `containerIsThere` treats `Undefined` as absent. The dead null
  branches in `meta.cc` and `path_reader.cc` go.
- **Scripts:**
  - **Reads give `undefined`** for every absent value, Pointers included. Today a null pointer reads `null`
    (OQ-O1).
  - **Writes accept `null` as `Undefined`,** for any property, so `set(path, null)` still clears a pointer. In
    `run`'s inputs, `undefined` keeps meaning "not given", and `null` means "given as unset".
  - `fromJs(undefined)` stays a TypeError: an undefined variable is more often a bug than a choice.
  - The `toJs` branch for `text === ''` goes. The `Value` type keeps `null` until OQ-O1 is decided.

### 4.2 Optional on any kind

- **`validate()` adds:**
  - Optional on a Collection is refused ("a Collection has no value");
  - Optional with an explicit `defaultValue` is refused ("an Optional property has no default"; OQ-O2). The
    check uses `defaultSet_`, so the implicit defaults of other kinds don't count;
  - a Pointer's default is `Undefined` (none) or a Pointer;
  - `fromContext` (§4.6) only on Pointer inputs.
- **`coerce(def, v)`:**
  - `Undefined` and an Optional def give `Undefined`;
  - `Undefined` and a non-Optional def is InvalidArgument: "'x' needs a value (it isn't Optional)". In
    stages O1-O3 a non-Optional *Pointer* still accepts it (§4.4);
  - the `None` → null pointer branch (`props/def.cc:755-756`) goes.
  - The doc comment at `props/def.h:262-278` says this.
- **PropertyBag** keeps its rules (`props/bag.h:15-17`): an unset Optional entry holds `Undefined`, and
  setting `Undefined` unsets it. An unset non-Optional Pointer without a default also holds `Undefined`: that
  is the "required and missing" state (§4.3). New: `isRequired(i)` and `missingRequired()`, which names the
  first required entry that is unset.
- **Struct members:**
  - **A value getter may return `Undefined` only for an Optional member.** `readMember`
    (`api/resolve.cc:582-593`) accepts it then. For a non-Optional member it stays Internal, as for any other
    wrong type.
  - **A Pointer getter's null `PointerRef`** reads as `Undefined`. For a non-Optional member it is Internal from
    O4 on: "the getter of 'x' returned nothing, and 'x' isn't Optional". Walking *through* a null pointer stays
    NotFound (`api/resolve.cc:246-250`), whatever the flag.
  - **`setPointer` checks Optional,** since it doesn't call `coerce` (`api/resolve.cc:705-745`).
  - **A value setter may receive `Undefined`** for an Optional member (its doc says so); then `set(get())`
    restores it, and it needs no `save` for undo.
  - **A component or enum-key write to an `Undefined` member** is FailedPrecondition, "'location' has no value
    to change a part of" (`widen`, `api/resolve.cc:747-790`). A component *read* is NotFound, not an abort in
    `component()`.
- **C++ readers:** `asX` on a non-Optional input or member is safe: the executor and the resolver guarantee a
  value (§4.3). An Optional one is read with `tryX`, or after `isUndefined()`. The rule goes into `PropValue`'s
  doc comment (`props/value.h:37-38`).
- **LastUsedStore:** no change. Pointers aren't kept. An unset Optional value input isn't remembered, and
  doesn't erase what is remembered (OQ-O10).
- **Files,** with no version bump:
  - an old Pointer with owner form `Null` reads as `Undefined`, through `ofPointer`;
  - `Undefined` is written as tag 0, which an older build's `coerce` turns into its null pointer
    (`props/def.cc:755-756`);
  - in `readBag`, an `Undefined` for a non-Optional entry is a `BagIssue`, and the entry stays unset
    (`props/value_io.h:103-104`). Graph params from files already fall back after `coerce`
    (`graph/def.cc:342-350`).
- **History:** `SetProperty` writes old values back through `setValue`, so an Optional member undoes to
  `Undefined`.
- **UI metadata:** `writeProperty` (`bind/meta.cc:222-253`) adds `"required": true` and `"fromContext"`, and the
  catalog carries them (`bind/catalog.cc:43`, `:83`). A Pointer without a default already has no `default`.
  Widgets that unset an Optional value are each host's work.
- **Graph params:** Pointer params made by `pointerParam` (`bind/graph_facades.cc:151`) and `objectParam`
  (`drive/node_types.cc:71-74`) become Optional: a param nobody set has no block. Node-type inputs stay
  non-Optional.

### 4.3 Required Pointer inputs

- **Required** means a Pointer input that isn't Optional and has no explicit default. A `fromContext` input is
  filled first (§4.6), so it is missing only when nothing could be captured.
- **Checked in `start`,** after `conformInputs` and the `fromContext` capture, before the instance is made and
  before the `canRun` slot. A missing one is FailedPrecondition, "'core.stroke.apply' needs input 'object'".
  - So `canRun` answers no and `invoke` refuses, without the command's own code. Sub-commands, `rerunHead`
    and `rerunLast` go through `start` too. The `canRun` slot and `exec` can then use `asPointer()`.
- **Outputs:** a Pointer output without a default that `exec` leaves unset holds `Undefined`. Such outputs are
  marked Optional in the audit, where they can be unset (duplicate's `block` when it duplicated several).
  Whether the executor checks the rest after `exec` is OQ-O3.

### 4.4 The audit, and staying working in between

**Why tests alone won't find them:** a Pointer that is empty only on a path no test takes passes them all, and
an input every test gives would stay required until a user runs without it.

**The inventory comes from the registries, not from grep,** since helpers hide defs (§3.4).
- A native test, `test_optional_inventory`, registers everything the document and the test app register. It
  writes one line per Pointer def: struct members (`ApiRegistry`), command inputs and outputs
  (`CommandRegistry`), node-type params, and tool settings. Each line has the owner, the name, Optional, and
  whether a default is set.
- The audit checks the list in, as `docs/optional-audit.md`, with one decision per line and its evidence. Later
  runs of the test compare against it, so a new Pointer def without a decision fails the test.

**Each def gets a decision, from the code that uses it.** Its evidence is one of:
1. **a reader that branches on null:** `blocksInput`'s `hasBlock` (`command/block_edits.cc:40`), `blockOf`'s
   callers that use an empty handle (`scene/duplicate_commands.cc:204`), a getter that can return a null
   `PointerRef` (`scene/object_struct.cc:144-148`, `:152-158`), or a setter that clears on null
   (`scene/scene.cc:607-609`). → **Optional**;
2. **a reader that fails on null,** in `canRun` or `exec` ("no such block", "no object"). → **required**, and
   that failure moves to `start`;
3. **a getter that always returns a target** (a fixed sub-struct, `graph/api.cc:621-628`). → **non-Optional**.

The sites to read: grep `blockOf(ctx, "<name>")`, `inputs()->get("<name>")`, `tryPointer()`, `asPointer()`
and `isNull()` near each def's name.

**A preliminary pass over `source/`** (to be confirmed in O3):

| Def | Evidence | Decision |
|---|---|---|
| `block` of block delete and duplicate (`command/block_commands.cc:440`, `command/library_commands.cc:223`) | `block` or `blocks` (`command/block_edits.cc:36-48`) | Optional |
| duplicate's `block` output (`command/library_commands.cc:225`) | unset when several were duplicated | Optional |
| `block` of rename, unlink-ref, attachment commands (`command/block_edits.cc:236`, `:241`, `command/attachment_commands.cc:346`) | `blockInput` fails on null (`command/block_edits.cc:27-31`) | required |
| `graph` of graph edits (`graph/commands.cc:219`) and the driver commands (`drive/commands.cc:318`, `:322`) | "no such graph" in `canRun` (`graph/commands.cc:47-49`); InvalidArgument (`drive/commands.cc:45-50`) | required |
| `scene` of scene duplicate (`scene/duplicate_commands.cc:277`) | null means the active scene (`:204`) | Optional |
| `parent` of set-parent (`scene/transform_commands.cc:575`) | null clears (`:139-141`) | Optional |
| `object` of the stroke command (`tool/stroke_command.cc:289`) | "no object" in exec (`:79-83`) | required |
| `blockInputDef` inputs (`scene/membership_commands.cc:860-903`) | `object` or `objects`; `parent` and `data` may be absent | Optional, per input |
| `scene` (`bind/document.cc:47`, `testapp/host.cc:226`), `activeObject` (`scene/scene.cc:619`), `parent`, `data`, `transform` (`scene/object_struct.cc:140-161`, `:216-238`), `group` (`graph/api.cc:693`), test app `other` and `activeItem` (`testapp/items.cc:143`, `:203`) | getters that can return nothing | Optional |
| `units` (`api/format.cc:354`), `addPart` members (`graph/api.cc:627`), `evaluated` (`scene/evaluated.cc:208`) | always a target (`evaluated` to be confirmed) | non-Optional |
| `object` param (`drive/node_types.cc:73`), script `pointerParam` | a param nobody set | Optional (§4.2) |

**Staying working in between (the transitional mode).**
- From O2 to O3, `coerce` still accepts `Undefined` on a non-Optional Pointer, as it accepts `None` today, and
  `start` doesn't refuse a missing required input.
- **A compile-time option, `COREDCC_OPTIONAL_AUDIT`** (CMake, off by default), makes those places print one line
  to stderr: `optional-audit: command 'core.stroke.apply' input 'object'`. It is a compile-time option and not a
  Runtime setting because `coerce` has no Runtime (OQ-O11).
  - The print happens where the owner is known: `start` (command and input), `setPointer` and `readMember`
    (struct and member), the graph param read (node type and param), and `readBag`.
  - O3 runs the native tests, the WASM tests and the test app's `pnpm test` with it on. The audit is done when
    they print nothing, and every inventory line has a decision.
- **O4 removes the lenience and the option.** Hosts outside the repo (UberTopo) run the audit build against
  O3 before they take O4. `docs/embedding.md` gets a migration note: mark empty-able Pointers Optional, and
  read Optional values with `tryX`.

### 4.5 Script input specs

```ts
import {defineCommand, float, optional, pointer, fromContext} from 'coredcc-script'

defineCommand(ctx, {
  id: 'my.nudge',
  inputs: {
    amount: float(0.1),                               // as today: kind from the default
    target: pointer('coredcc.SceneObject'),           // required: no default, not Optional
    pivot: optional(pointer('coredcc.SceneObject')),  // Optional Pointer: undefined when unset
    label: optional('String'),                        // Optional String: undefined when unset
    active: fromContext('scene.objects.active'),      // §4.6
  },
  outputs: {made: optional(pointer('coredcc.SceneObject'))},
}, Nudge)
```

- **Helpers, each a small class as `payload` and `pointerParam` are** (`bind/ts/graph.ts:156-189`):
  - `pointer(target)` → `PointerInput`: a required Pointer input to the struct named `target`.
  - `optional(x)` → `OptionalInput`: `x` is a `PointerInput`, or a kind name (`'Bool' | 'Int' | 'Float' |
    'String' | 'Vec2' | 'Vec3' | 'Vec4'`, what `scriptProp` takes). It has no default (§4.2).
  - `fromContext(path, {required?})` → `ContextInput` (§4.6). Inputs only.
- **C++ facades** beside `commandDefInput` (`bind/foreign_command.cc:340-349`):
  `commandDefPointerInput(def, name, target, optional)`, `commandDefOptionalInput(def, name, kind)`, and
  `commandDefContextInput(ctx, def, name, path, required)`. The outputs get the first two. `scriptProp`'s error
  text names the helpers.
- **An unknown target struct** is refused at define time (NotFound, with suggestions from `ApiRegistry`).
- **Reading:** `commandInput(ctx, name)` gives `undefined` for an unset Optional, and a `Ref` for a Pointer.
  Typed reading is §4.7.

### 4.6 `fromContext`

**One mechanism, for C++ and for scripts.** This plan owns it. The re-run plan's drift hash then hashes its
captures, as that plan's §4.3 already lists (OQ-O8).

- **C++:** `PropertyDef::pointerProp("object", target).fromContext("scene.objects.active")`. Registering the
  command checks the path with `StaticResolver` from the root struct: it must be able to name a struct of
  `target`, or of a type that inherits from it.
- **Scripts:** `fromContext(path)` names no struct. `commandDefContextInput` resolves the path's *definition*,
  not its value, at define time, with `StaticResolver` from the type of `ctx`'s root
  (`api/static_resolve.h:56-58`):
  - **a Pointer member** (`scene.activeObject`): the input's target is the member's target, and it is Optional
    if the member is;
  - **`.active` of a collection** (`scene.objects.active`): the target is the collection's item struct. It is
    Optional if the collection's `activeMember` is, or if it has none, since a collection may have no active
    item;
  - **a value member, several possible targets, or an unknown struct:** refused at define time, naming them.
    Value kinds are OQ-O9.
  - `{required: true}` overrides the derived Optional. Most commands will want it: "nudge the active object"
    can't run without one (OQ-O4).
- **Captured in `start`,** after `conformInputs`, before the required check and the `canRun` slot. So `canRun`
  can look at what was captured, and a required input with nothing to capture makes `canRun` answer no.
  - **Only when the run didn't give the input.** The bag can't tell "not given" from "given as `Undefined`", so
    an explicit `null` is captured over too (§5).
  - **The path resolves from the context root,** not the prefix (OQ-O5). The define-time check needs a known
    starting struct, and the prefix isn't known until a run.
  - `resolve` then `getValue` give the canonical `StableRef` (`api/resolve.cc:600-601`). Its type is checked
    with `ApiRegistry::isA`, as `coercePointer` does (`command/literal.cc:272-279`).
  - **NotFound** (through a null pointer, or no active item) means nothing to capture: the input stays
    `Undefined`. Required, the run is refused: "'my.nudge' needs input 'active' (scene.objects.active: no such
    item)". Optional, it runs with `Undefined`.
  - **Any other error** (Unsupported, Internal, a type mismatch from a host whose root differs) fails the run
    with that error. It is never quietly `Undefined`.
  - A capture marks the input as set, so `conformInputs`, the record and `rerunLast` keep it (re-run plan §4.3).
- **Cost:** one `resolve` per `fromContext` input per `start`, so per `canRun` too: about a short `get`. No
  cache; one keyed on the ChangeBus epoch can come if a profile asks.
- **Sub-commands** capture in their own `start`, in the context at that time. On a re-run that is the redo-time
  context, which the drift check covers (re-run plan §4.3).

### 4.7 Type checking

- **gen-paths** (`bind/ts/gen_paths.ts:74-90`) adds `'Required'` and a `$context` path to `Prop` for inputs.
  `InputsOf` makes required inputs non-optional keys. `fromContext` inputs stay optional: the context fills
  them.
- **Typed spec helpers** need the root's type. TS can't infer one type argument and take another explicitly, so
  they come from a factory, as `typed<Root, Commands>(ctx)` does:

  ```ts
  const {fromContext, pointer} = inputSpecs<Root, Structs>()
  const spec = commandSpec({
    id: 'my.nudge',
    inputs: {active: fromContext('scene.objects.active', {required: true}), amount: float(0.1)},
  })
  defineCommand(ctx, spec, class {
    exec(ctx: Context) {
      const {active, amount} = inputsOf(ctx, spec) // active: RefTo<'coredcc.SceneObject'>, amount: number
    }
    undo() {}
  })
  ```

  - `commandSpec` is an identity function with a `const` type parameter, so the literal types survive.
  - `fromContext<const P extends string>(path: PathArg<Root, P>, ...)` reuses `PathArg`'s error text for a bad
    path (`bind/ts/typed.ts:178-182`).
  - Its value type comes from `At<Root, P>`: for a Pointer prop, `RefOf<$target>`, plus `| undefined` when the
    prop is Optional and `required` isn't set; for a struct (`.active`), `RefOf<struct> | undefined` unless
    `required`.
  - `pointer<const T extends keyof Structs & string>(target: T)` checks the struct name.
  - `inputsOf(ctx, spec)` reads each input with `commandInput` and returns
    `{[K in keyof Inputs]: SpecValue<Inputs[K]>}`: `boolean`, `number | bigint` for an Int, `number` for
    `float()`, tuples for vectors, `RefTo<T>`, and `| undefined` for Optional.
  - The untyped helpers (§4.5) stay, for scripts without generated types.
  - Declaration merging (path.ux's `DataPathRegistry`) would drop the factory, at the cost of one root per
    program (OQ-O6).
- **Paths under a prefix:** `typedAt<Root, Commands, Prefix>(ctx)` types relative paths from
  `At<Root, Prefix>` and `/`-paths from `Root`, as path.ux's `withDataPrefix` does. Today's `typed` types
  relative paths from `Root`, which is wrong when the context has a prefix. That gets a doc line.
- **An ESLint rule** like path.ux's would check paths at untyped call sites (`cdcc.get(ctx, '...')`, layout XML)
  against the `apiCatalog` JSON. coredcc has no ESLint, so it isn't in the stages (OQ-O7).
- **Limits, stated in `docs/script-hosts.md`:** non-literal paths aren't checked (`bind/ts/typed.ts:9`);
  dynamic members are typed by their static def; generated types go stale when a kit or script registers
  later; collection keys are any string; a root other than `Root`, or a prefix other than `Prefix`, isn't
  checked at run time; editors can't complete whole paths, since there is no union of them
  (`bind/ts/gen_paths.ts:4-5`).

## 5. Edge cases

Beyond those §4 already answers (`.active` with nothing active, component writes, sub-command captures):

1. **An explicit `null` on a `fromContext` input** is captured over, since the bag can't tell it from "not
   given". A script that wants "none" uses an Optional input without `fromContext`.
2. **A document whose root isn't the one the command was defined against:** the path is resolved again at
   capture, and a wrong struct type fails the run rather than storing `Undefined`.
3. **A required input given as `""` in an invocation** reads `Undefined`, and is refused in `start`.
4. **An old file's null pointer in a bag entry that is now required** is a `BagIssue`; the entry stays unset.
5. **Equality and hashing:** a null pointer with a `type` and one without used to differ; both are now
   `Undefined`.
6. **TS tests that compare a pointer with `null`** use `node:assert/strict`, so `assert.equal(x, null)` fails
   on `undefined` (`tests/wasm/scene.test.ts:5`, `:93`; `tests/wasm/spike.test.ts:12`, `:93`). They change in
   O1 with the type tests (`tests/wasm/paths.types.ts:85-107`), if OQ-O1 goes as proposed.

## 6. Stages

| Stage | What | Tests |
|---|---|---|
| O1 | §4.1: the rename; `ofPointer` of a null ref is `Undefined`; `nullPointer` gone; the readers of §3.3 check `isUndefined()`; `containerIsThere`; TS reads `undefined`, writes take `null`. `coerce` still accepts `Undefined` on every Pointer | `ofPointer(StableRef())` is `Undefined`; old `Null` pointers read `Undefined`, which writes tag 0; an empty pointer member reads `Undefined`; `formatLiteral` and `parsePointer` don't abort on it; a missing layout container is absent; TS `get` gives `undefined`, `set(path, null)` clears |
| O2 | §4.2-4.3 with the lenience of §4.4: `validate`, `coerce` for Optional, bag `isRequired`, struct members (`readMember`, `setPointer`, `widen`), the required check in `start` (audit print only), metadata `required`, `COREDCC_OPTIONAL_AUDIT`, `test_optional_inventory` | Optional on each kind round-trips `Undefined` through a bag, a member, `setValue` and undo; Optional on a Collection or with a default is refused; a component write to `Undefined` fails; the audit build prints for a missing required input and a null non-Optional getter; the inventory has `blockInputDef`'s defs |
| O3 | §4.4: the audit. Each def decided in `docs/optional-audit.md`, marked Optional where it can be empty; the audit build run over native, WASM and test-app tests | The audit build prints nothing over all suites; the inventory test fails on a Pointer def that has no decision; per changed command, a run without the input either works (Optional) or is refused by `canRun` (required) |
| O4 | Strict: `coerce` refuses `Undefined` on non-Optional Pointers; `start` refuses missing required inputs; a null non-Optional Pointer getter is Internal; the option and lenience go; `docs/embedding.md` migration note | `canRun` of the stroke command without `object` is no, with the message; `setValue` of `Undefined` on a non-Optional member is InvalidArgument; invoking with `object=""` is refused |
| O5 | §4.5, §4.7 without `fromContext`: `pointer`, `optional`, their facades; catalog and gen-paths `Required`; `commandSpec`, `inputsOf`, `inputSpecs`, `typedAt` | A script command with a required Pointer input is refused by `canRun` without it, and runs with it; an Optional input reads `undefined`; type tests: `InputsOf` requires the required input, `inputsOf` gives `RefTo<'coredcc.SceneObject'>` and `string \| undefined`; a bad struct name and a bad path don't compile |
| O6 | §4.6: `fromContext` for C++ and scripts, define-time resolution, capture in `start`, typed `fromContext` | Captured when not given, and an explicit input wins; `.active` with nothing active: required refuses in `canRun`, Optional runs with `Undefined`; a capture is marked set and kept by `rerunLast`; a value-member path and an ambiguous path are refused at define time; a path through an Unsupported member fails the run; type tests for `RefTo` with and without `undefined` |

O5 can start after O2, but its refusal tests need O4. O6 needs O4's required check.

## 7. Claims this design depends on

1. Nothing treats a null pointer and `None` differently on purpose. Every reader either maps both to "absent"
   or only meets one of them.
2. Every null Pointer value is made through `ofPointer`, so normalizing there catches all of them.
3. The readers that would abort on `Undefined` are found by grepping `asPointer()`, `*tryPointer()`,
   `case PropKind::Pointer` and `Type::Pointer` (§3.3).
4. `pointerTo(lib, h)` of a live block never gives a null ref.
5. Every Pointer def that exists at run time can be listed from the registries: structs, commands, node types
   and tools.
6. Old files read unchanged, and an older build reads tag 0 into a Pointer as the null pointer.
7. `canRun` goes through `start`, so capture and the required check there make `canRun` answer for them.
8. `StaticResolver` can name the member definition behind a path, `.active` included, from the root's type.
9. One `resolve` per `fromContext` input per `canRun` is cheap enough for graying out buttons.
10. TypeScript 5.9 keeps literal types through a `const` type parameter, and `At` can type every path the
    runtime accepts as a literal.

## 8. Open questions

- **OQ-O1:** should scripts read an absent Pointer as `undefined` (proposed: one absence value in JS too), or
  keep `null` for Pointers? Writes take both either way.
- **OQ-O2:** refuse Optional with an explicit default (proposed), or allow it as the value a UI starts from?
- **OQ-O3:** should the executor check, after `exec`, that a non-Optional Pointer output without a default was
  set? Proposed: no runtime check; the audit marks the outputs that can be unset.
- **OQ-O4:** should a script's `fromContext` take Optional from the member (the owner's idea, proposed with
  `{required: true}`), or be required unless it says `optional`?
- **OQ-O5:** do `fromContext` paths resolve from the root (proposed) or from the run's prefix?
- **OQ-O6:** typed spec helpers from a factory, `inputSpecs<Root, Structs>()` (proposed), or through
  declaration merging, as path.ux does?
- **OQ-O7:** port path.ux's `valid-datapath` ESLint rule against `apiCatalog`? Proposed: not now.
- **OQ-O8:** does this plan's O6 own `fromContext` (proposed), with the re-run plan's C2 hashing it, or does C2
  own both?
- **OQ-O9:** `fromContext` for value members (`scene.frame`)?
- **OQ-O10:** should an explicitly unset Optional value input erase its remembered value? The bag can't tell
  "unset" from "not given" today.
- **OQ-O11:** the transitional mode as a compile-time option (proposed), or a Runtime setting, which would need
  `coerce` to take a Runtime?
- **OQ-O12:** required inputs of other kinds, such as a String without a default? Not proposed.

## 9. Pressure test record

Not yet run.
