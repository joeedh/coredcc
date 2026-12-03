# Optional properties, one absence value, and typed script inputs (2026-12-02)

- **Status:** draft v4, after three fresh-context reviews (§9). The owner has decided every open question
  (2026-12-02), OQ-O10 for now. There is no lenient mode, and no transition code or build support stays in the
  final code (§4.4), so O4 was folded into O3. The audit's method, its decisions and the host checklist are in
  `docs/optional-audit.md`.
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
- **An input is required unless it has a default or is marked Optional,** whatever its kind (OQ-O12). This
  replaces "every non-Optional property needs a default".
- **Script commands get Pointer inputs and context-bound (`fromContext`) inputs,** type-checked in TS.

## 3. What exists today

### 3.1 The two absence values

- `PropValue::Type::None` is the default value (`props/value.h:43`, `:149`). 31 uses of `Type::None` in 11
  files, 87 of `isNone()` (`props/value.h:83-86`) in 35.
- `nullPointer()` is `ofPointer(StableRef())` (`props/value.h:74-77`): 55 uses, 5 of them in `source/`. It is
  a Pointer def's implicit default (`props/def.cc:164-167`).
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

### 3.2 Optional today

- `PropAccess::Optional` (`props/kind.h:99-100`) is used by:
  - **bags:** an unset Optional entry holds `None`, whatever its default, and setting `None` unsets it
    (`props/bag.cc:9-12`, `:95-99`);
  - **graph params** (`graph/def.cc:350`); node-type *inputs* can't be Optional (`graph/node_type.cc:434-437`);
  - **two command inputs,** `gesture` and `objects` (`scene/apply_delta.cc:65`,
    `scene/membership_commands.cc:37`, read with `isNone()` at `:330`);
  - **metadata and TS:** `access` lists it (`bind/meta.cc:36`), and `Maybe<M>` adds `| undefined`
    (`bind/ts/typed.ts:54`, `bind/ts/gen_paths.ts:85`).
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
- **`*tryPointer()` without a check:** `bind/graph_instance_facades.cc:66`, after `getValue` of a Pointer
  member, reached from `bind/graph_facades.cc:451` and `:552`. An empty member would be a null dereference. The
  others (`bind/scene_facades.cc:219`, `:318`, `tool/stroke_command.cc:103`) take `pointerTo(lib, h)` of a
  live handle, which never gives a null ref.
- **By the value's type:** `bind/meta.cc:119-124`, `bind/path_reader.cc:225-231`, `layout/layout.cc:22-23`.
  Their null branches would go dead.
- **Absence as "not a Pointer":** `containerIsThere`, in C++ (`layout/layout.cc:39`) and TS
  (`bind/ts/layout.ts:84`), returns true for anything that isn't a Pointer. A missing container reading `None`
  would count as present.
- **Consumers see a type change, not only a value change:** the path reader writes an empty pointer as `"p"`
  with null but `None` as `"n"`, which `bind/ts/reader.ts:24`, `:53` reports as type `'None'`. And metadata
  has `default: null` for every Pointer today (`bind/meta.cc:249-252`), since its default is the null pointer.
- **TS `=== null`:** the test app's widget shows `v === null ? '' : String(v)`
  (`apps/testapp/src/panel/widgets.ts:288`). `undefined` would show "undefined", and committing that makes
  `new Ref("undefined")`, which is NotFound.
- **Null checks that mean "optional":** `blocksInput` (`command/block_edits.cc:36-48`), and `blockOf`'s empty
  handle (`scene/membership_commands.cc:143-147`), which callers branch on (`scene/duplicate_commands.cc:204`).

### 3.4 Where Pointer defs are made

- 119 `pointerProp(` calls, 33 of them in `source/`. Helpers such as `blockInputDef` and `graphCommand` make
  more defs than the count shows, and scripts, kits and UberTopo make others. `docs/optional-audit.md` lists
  them.

### 3.5 Script inputs, and the precedents for input specs

- `scriptProp` accepts Bool, Int, Float, String and Vec2-4 defaults only (`bind/foreign_command.cc:311-334`);
  `CommandSpec.inputs` is `Record<string, Writable>` (`bind/ts/index.ts:292`, `:427-429`).
- **Existing spec helpers,** small classes recognized by `instanceof` or shape: `payload`, `enumParam`,
  `pointerParam` (`bind/ts/graph.ts:156-189`), and tool settings' `{keys}` (`bind/ts/tool.ts:248-261`).

### 3.6 Context and type checking

- **`canRun` goes through `start`** (`command/executor/executor.cc:331-352`). `start` runs `conformInputs`, then
  makes the instance, then calls the `canRun` slot (`command/executor/executor.cc:139-210`).
- **`StaticResolver`** resolves a path to member *definitions* from a struct type, with no instance
  (`api/static_resolve.h:40-65`). Through a Pointer or a collection item it goes on with the declared struct
  *and every struct that inherits from it* (`api/static_resolve.cc:73-77`, `:157`, `:254`). Script object types
  inherit from `coredcc.SceneObject` (`bind/foreign_object.cc:304`), so `scene.objects.active` can name several
  structs, depending on what was registered first.
- **There is no Runtime-level root struct.** Each Context has its own (`api/context.h:74`), the test app's
  isn't the Document's, and the Document registers its commands before its root (`bind/document.cc:36-53`).
- **`.active`:** a collection's `active` accessor, and optionally an `activeMember`, the Pointer member that
  holds it (`api/struct.h:104-111`). The scene's `objects.active` has `activeMember = "activeObject"`
  (`scene/scene.cc:592-595`). `resolveForWrite` maps a trailing `.active` to that member
  (`api/resolve.cc:274-293`).
- **Typed paths:** `At<Root, P>` parses literal paths (`bind/ts/typed.ts:173`), `PathArg` explains a bad one
  (`:178-182`), Pointers are `RefOf<T> | null` (`:48-49`), and every input is optional (`:81-82`).
- **path.ux** (`C:\dev\path.ux`, read-only): `DataPathRegistry` and `PathsUnderPrefix`
  (`scripts/core/datapath_registry.ts:23-55`), `withDataPrefix` (`scripts/core/ui.ts:322`), the ESLint rule
  `buildtools/eslint-rules/valid-datapath.mjs`, typed `ToolDef` inputs
  (`scripts/path-controller/toolsys/toolop.ts:283-296`), and `LockedContext`
  (`scripts/path-controller/controller/context.ts:198`).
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
    `makePointer("")` and `readRef` all go through `ofPointer`, which already keeps one null form
    (`props/value.cc:249-255`).
- **`StableRef::isNull()` stays,** for addresses (undo, prefix, canonical paths). Only its comment about
  Pointer values changes (`props/ref.h:76-77`). Ref text keeps `""` for a null ref, which as a value is
  `Undefined`: in an invocation, `""` for a Pointer input means "unset".
- **`validate()`'s Pointer clause is in O1:** a Pointer's default is `Undefined` (none) or a Pointer, and an
  `Undefined` default skips the `coerce` round trip. Without
  it every `pointerProp` fails `validate` (`props/def.cc:473-476`), so `PropertyBag::add` (`props/bag.cc:16`)
  and struct registration (`api/struct.cc:124`) refuse it, and the Document aborts (`bind/document.cc:53`).
- **`parsePointer` returns `Undefined` for empty text before any `coerce`** (today it coerces `""` against a
  fresh non-Optional `pointerProp`, `command/literal.cc:251-253`), and leaves the decision to `setAt`. Otherwise,
  from O3, `parent=""` couldn't clear an Optional `parent`, nor `scene=""` or `block=""` theirs.
- **The readers of §3.3 handle `Undefined`:** `formatLiteral`, `parsePointer`, `graph/def_edit.cc:357` and
  `bind/graph_instance_facades.cc:66` check it first; both `containerIsThere` treat it as absent; the test
  app's widget shows `''`. The dead null branches go. The search covers `asPointer()`, `*…tryPointer()`,
  `case PropKind::Pointer`, `Type::Pointer`, and TS `=== null` and `!== null`.
- **Consumers see two changes,** noted in O1's commit and `docs/script-hosts.md`: an empty pointer's
  path-reader type is `'None'`, and Pointer metadata has no `default: null`.
- **Scripts.** Once null pointers are gone, `toJs` can't tell an absent Pointer from any other absent value, so
  OQ-O1 had to be answered before O1. The owner chose `undefined` (2026-12-02):
  - **Reads give `undefined`** for every absent value. O1 changes the types with the reads: `Value` loses
    `null`, and `typed.ts` gives every Pointer `RefOf<T> | undefined` (O3 narrows that to Optional ones). tsc
    still accepts `x === null` on such a type, so the `=== null` search above is what finds those branches.
  - **Writes accept `null` as `Undefined`,** for any property, so `set(path, null)` still clears a pointer. In
    `run`'s inputs, `undefined` keeps meaning "not given", and `null` means "given as unset".
  - `fromJs(undefined)` stays a TypeError: an undefined variable is more often a bug than a choice.
  - **The text-based helpers move with it:** `setScene`, `sceneObjects`, `sceneChildren`,
    `DriverDiagnostic.graph` (`bind/ts/scene.ts:369`, `:421`, `:427`, `:716`) and the `setParent` callback
    (`bind/ts/object.ts:45`) use `undefined` where they use `null` today.

### 4.2 Optional on any kind

- **`validate()` refuses** Optional on a Collection, Optional with an explicit `defaultValue` (by
  `defaultSet_`, so implicit defaults don't count; OQ-O2), `fromContext` on a Collection input, and an
  explicit default on a `fromContext` input, which would otherwise stand in when nothing can be captured.
- **`coerce(def, v)`:** `Undefined` gives `Undefined` for an Optional def, and InvalidArgument otherwise: "'x'
  needs a value (it isn't Optional)". Pointers keep today's behaviour, accepting it, until O3, which marks the
  Optional ones and applies the rule to Pointers in the same change (§4.4). The `None` →
  null pointer branch (`props/def.cc:755-756`) goes, and the doc comment (`props/def.h:262-278`) changes.
- **PropertyBag keeps today's unset values** (`props/bag.h:15-17`, `props/bag.cc:9-12`): an unset Optional
  entry holds `Undefined`, any other the def's default, implicit ones included (`0`, `""`, the first item). A
  Pointer's implicit default is `Undefined`. **"Missing" is `isRequired(i) && !wasSet(i)`,** not a value.
  New: `isRequired(i)` and `missingRequired()`. Holding `Undefined` instead would reach
  `LastUsedStore::itemStruct`, which exposes copies of the input defs as non-Optional `commandDefaults`
  members (`command/last_used.cc:303-317`), and every layout `optionsPath` would read an Internal error for a
  command nobody has run.
- **Struct members:**
  - **A value getter may return `Undefined` only for an Optional member** (`readMember`,
    `api/resolve.cc:582-593`); otherwise it stays Internal.
  - **A Pointer getter's null `PointerRef`** reads as `Undefined`; for a non-Optional member it is Internal from
    O3. Walking *through* one stays NotFound (`api/resolve.cc:246-250`).
  - **`setPointer` checks Optional,** since it doesn't call `coerce` (`api/resolve.cc:705-745`).
  - **A value setter may receive `Undefined`** for an Optional member (its doc says so); then `set(get())`
    restores it, and it needs no `save` for undo. The graph param getter maps an unset param to the def's
    default (`graph/api.cc:580-583`); O2 makes it return `Undefined` for an Optional param.
  - **A component or enum-key write to an `Undefined` member** is FailedPrecondition, "'location' has no value
    to change a part of" (`widen`, `api/resolve.cc:747-790`). A component *read* is NotFound, not an abort in
    `component()`.
- **C++ readers** use `asX` on non-Optional inputs and members, which always hold a value from O3, and `tryX`
  or `isUndefined()` on Optional ones. `PropValue`'s doc comment says so (`props/value.h:37-38`).
- **LastUsedStore:** `fromContext` inputs aren't storable, whether given or captured: a remembered value would
  be applied as given (`command/last_used.cc:112-121`) and stop the capture on every later run. So `storable()`
  (`:16`) returns false for them, which also keeps them out of `commandDefaults` (`:322`).
- **LastUsedStore, otherwise:** no change. Pointers aren't kept, and an unset Optional input isn't recorded, so its
  earlier remembered value stays (OQ-O10). The next fresh run that doesn't give the input gets that value
  back. The code that skips it in `LastUsedStore` gets a comment saying this may become a configurable policy
  (erase on an explicit unset), which needs the bag to tell "unset" from "not given".
- **Files,** with no version bump (`readBag` has only test callers today):
  - an old Pointer with owner form `Null` reads as `Undefined`, through `ofPointer`;
  - `Undefined` is written as tag 0, which an older build's `coerce` turns into its null pointer
    (`props/def.cc:755-756`);
  - in `readBag`, an `Undefined` for a non-Optional entry is a `BagIssue`, and the entry stays unset
    (`props/value_io.h:103-104`). Graph params from files already fall back after `coerce`
    (`graph/def.cc:342-350`);
  - in a block payload, `isRefField` takes a `None` value to mean "a ref field" (`scene/payload_fields.cc:38-41`),
    so an old Pointer-tagged `Null` field would read as a ref field with no refs. Only old or malformed
    payloads have one; O1 tests that it fails the read cleanly.
- **History:** `SetProperty` writes old values back through `setValue`, so `Undefined` undoes too.
- **UI metadata:** `writeProperty` (`bind/meta.cc:222-253`) adds `"required": true` and `"fromContext"`, and the
  catalog carries them (`bind/catalog.cc:43`, `:83`). A Pointer without a default has none from O1 on.
  Widgets that unset an Optional value are each host's work.
- **Pointer targets narrow through `isA`.** `coerce` compares a Pointer's struct exactly (`props/def.cc:747`);
  only invocations narrow first (`coercePointer`, `command/literal.cc:272-279`). An object's Ref is typed
  `coredcc.Object` (`scene/object_struct.cc:21`, `scene/object.cc:570`, `api/ref_text.cc:370-372`), so an input
  targeting `coredcc.SceneObject` would refuse every real object through `setInputs`
  (`bind/run_facades.cc:93`). That is why inputs target `StructId()`, except `graphCommand`'s `graph`, which targets
  `kGraphDefType` (`graph/commands.cc:219-220`) and works because graph refs are typed exactly
  (`bind/graph_facades.cc:423`). O2 adds a Runtime-aware
  `coerce(rt, def, v)` that narrows as `coercePointer` does, and `PropertyBag::set`/`setAt` overloads taking the
  Runtime; `setInputs`, `rerunLast`, `conformInputs` and `coercePointer` use them.
- **An overriding member keeps its parent's kind, target (or a subtype) and Optional.** `coredcc.Object`
  redeclares `parent`, `data` and `transform` (`scene/object_struct.cc:140-161`, `:216-238`); if the audit gave
  a pair different flags, `fromContext('scene.activeObject.data')` would be ambiguous. `ApiRegistry::validate()`
  (`api/struct.cc:295`) checks it.
- **Graph params:** Pointer params made by `pointerParam` (`bind/graph_facades.cc:151`) and `objectParam`
  (`drive/node_types.cc:71-74`) become Optional: a param nobody set has no block. Node-type inputs stay
  non-Optional.

### 4.3 Required inputs

- **The rule (owner, OQ-O12):** a command input is required unless it has an explicit default or is marked
  Optional, whatever its kind: a Pointer, a String, an Int, an Enum. "Has a default" means `defaultSet_`: the
  implicit defaults that `stringProp` and the like give (`""`, `0`, an enum's first item) don't count for
  inputs, though the bag still holds them (§4.2). A `fromContext` input is filled first (§4.6), so it is missing
  only when nothing could be captured.
- **Struct members and node-type params** aren't affected. A member's value comes from its getter, and a param
  still falls back to its implicit default (`graph/def.cc:350`).
- **A remembered value fills a required input.** `LastUsedStore::apply` sets it as given
  (`command/last_used.cc:112-121`), so the input isn't missing. Only `fromContext` inputs are never remembered
  (§4.2).
- **Existing value inputs without an explicit default** become required under the rule. There are many: every
  `enumProp` and `boolProp` input without `defaultValue`, such as the delta commands' `kind`
  (`scene/apply_delta.cc:49-52`), the select `mode`, the stroke command's `brush`, `space`, `method`,
  `radiusIsWorld` and `symmetry` (`tool/stroke_command.cc:288-300`), and `core.block.rename`'s `name`
  (`command/block_edits.cc:237`). Each one is decided like a Pointer (§4.4): an explicit default that keeps
  today's behaviour, or required with a negative test. The stroke tool passes its settings only when the store
  has them (`tool/stroke_tool.cc:189-193`), so those get explicit defaults until O6 makes them `fromContext`.
  `test_optional_inventory` lists them, since `defaultSet_` alone finds them.
- **Scripts** type an input from its default (`bind/foreign_command.cc:297-338`), so every script input has
  one today. A required script value input comes from O5's `required(kind)` helper (§4.5).
- **Checked in `start`,** after `conformInputs` and the `fromContext` capture, before the instance is made and
  before the `canRun` slot. A missing one is FailedPrecondition, "'core.stroke.apply' needs input 'object'".
  - So `canRun` answers no and `invoke` refuses, without the command's own code. Sub-commands, `rerunHead`
    and `rerunLast` go through `start` too. The `canRun` slot and `exec` can then use `asX()` on every
    required input, and needn't check for an empty name or path.
- **Outputs:** a Pointer output without a default that `exec` leaves unset holds `Undefined`, and the audit
  marks those that can be unset Optional.
- **Writing `Undefined` to a non-Optional output fails the run, and the command's own `undo` runs** (OQ-O3,
  decided 2026-12-02).
  - The write returns InvalidArgument. C++ writes outputs straight to the bag, often with `.ignore()`
    (`scene/membership_commands.cc:140`), so the refusal is latched on the bag: a refused `Undefined` write
    records its Status in the bag, and `execRecord` reads the outputs bag's latch after `exec`. The run fails
    even if `exec` ignored the error.
  - Today a failed exec gets only its sub-commands rolled back (`command/command.h:31-33`,
    `command/executor/executor.cc:223-234`), which would leave the exec's direct edits with nothing to undo
    them. So for this failure the executor rolls back the sub-commands, then calls the command's own `undo`
    with RollForward::Off, then discards the record. If that `undo` fails, the run's error names both.
  - **A new contract for command authors,** written in `command.h`: `undo` may be called after an `exec` that
    failed on an output write, so it must cope with an exec that stopped part-way. In practice: write outputs
    last, after the edits they describe. This applies to existing commands too, so O3's audit checks, for each
    command with a non-Optional output, that it writes the output after capturing its undo state.
  - The re-run plan's §4.1 needs the same cleanup for a block made directly by a re-run command. Both use one
    executor path: "a run that fails after its edits were applied".
  - UberTopo's complex-object command writes such an output (`source/ubertopo/dcc/complex_object.h:79` there).
    Its work is in a sub-command, so the cleanup is the sub-command's rollback.
  - No check for outputs that are never written.

### 4.4 The audit, and staying working in between

- **Why tests alone won't find them:** a Pointer that is empty only on a path no test takes passes them all.
- **The method, the inventory and the decisions are in `docs/optional-audit.md`.** A native
  `test_optional_inventory` lists every Pointer def from the registries, since helpers hide defs (§3.4), and
  each gets a decision from the code that reads it, outputs included.
- **No lenient mode** (owner, 2026-12-02). Optional is opt-in, and a def that doesn't opt in refuses
  `Undefined`. There is no switch, build option or Runtime setting that turns the rules off, at any stage.
- **Staying working in between:** O2 adds the rules for the kinds that refuse `Undefined` today and leaves
  Pointers as they are. O3 marks every Pointer def that may be empty and turns the rules on for Pointers in
  the same change, so master never has a Pointer that is refused before it is marked.
- **The audit's tooling is never merged.** To find the Pointers that are empty only at run time, and the value
  inputs that runs leave unset, the auditor instruments a throwaway branch: one print where the owner is
  known (`start`, `setPointer`, `readMember`, the graph param read, `readBag`, output writes), completed
  with the run's outcome, for example
  `OPTIONAL_AUDIT_PRINT command 'core.stroke.apply' input 'object' missing; run succeeded`. They run the
  native tests, the WASM tests and the test app with it (the test app's harness collects the NW.js console
  over CDP), and only the decisions land, in `docs/optional-audit.md` and as `Optional` marks.
  - **The audit is done** when no print comes from a run that succeeded, every inventory line has a decision,
    and each input decided required has a test that runs without it and expects the refusal. A label alone
    isn't enough: a run that succeeds without a "required" input would fail once O3 lands.
- **No transition code is left at the end.** Each stage's commit leaves nothing that a later stage removes:
  no audit macro, preset, CMake option, test registration or lenient branch in `source/`, `tests/`, `cmake/`,
  `CMakePresets.json` or `tools/`. O3's review checks this with `git grep -n OPTIONAL_AUDIT_PRINT` over those
  paths, which must find nothing. (`optional-audit` itself appears in docs and the inventory's file names.)
- **The test fixtures are part of the work.** Commands that `tests/` register have about 90 value inputs
  without a default (for example `tests/command/command_fixture.h:385`, `:422-429`), and tests run them with
  `newInputs()` (`tests/command/test_command_review.cc:690-691`). The inventory doesn't see them; the throwaway
  prints do, and each gets an explicit default or a test change in O2 or O3.
- **Hosts outside the repo** (UberTopo) decide their own Pointer defs *and* their value inputs without an
  explicit default before they take O2 and O3, using the throwaway branch or reading their code. UberTopo's
  known cases are in `docs/optional-audit.md`. `docs/embedding.md` gets a migration note covering both.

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
    count: required('Int'),                           // required Int: no default
    active: fromContext('scene.objects.active'),      // §4.6
  },
  outputs: {made: optional(pointer('coredcc.SceneObject'))},
}, Nudge)
```

- **Helpers, each a small class as `payload` and `pointerParam` are** (`bind/ts/graph.ts:156-189`):
  - `pointer(target)` → `PointerInput`: a required Pointer input to the struct named `target`.
  - `optional(x)` → `OptionalInput`: `x` is a `PointerInput`, or a kind name (`'Bool' | 'Int' | 'Float' |
    'String' | 'Vec2' | 'Vec3' | 'Vec4'`, what `scriptProp` takes). It has no default (§4.2).
  - `required(kind)` → `RequiredInput`: a required value input of that kind, with no default.
  - `fromContext(path, {required?})` → `ContextInput` (§4.6). Inputs only.
- **C++ facades** beside `commandDefInput` (`bind/foreign_command.cc:340-349`): `commandDefPointerInput`,
  `commandDefOptionalInput` (also for outputs) and `commandDefContextInput`. An unknown target struct is
  NotFound at define time, with suggestions.
- **Reading:** `commandInput` gives `undefined` for an unset Optional; typed reading is §4.7.

### 4.6 `fromContext`

**One mechanism, for C++ and for scripts.** This plan owns it. The re-run plan's drift hash then hashes its
captures, as that plan's §4.3 already lists (OQ-O8).

- **C++:** `PropertyDef::pointerProp("object", target).fromContext("scene.objects.active")`. Registration
  checks only the path's syntax. There is no root to check it against: roots are each Context's own, and the
  Document registers its commands before its root (§3.6). The capture checks the type (below).
- **Scripts:** `fromContext(path)` names no struct. `commandDefContextInput` resolves the path's *definition*
  at define time from `ctx`'s root type. `StaticResolver` widens to subtypes, which a script object type would
  make ambiguous (§3.6), so `StaticTarget` gains the *declared* target of the member or collection the path
  ended in, and the collection a trailing `.active` went through:
  - **a Pointer member** (`scene.activeObject`): the input's target is the member's declared target, Optional
    if the member is;
  - **`.active` of a collection** (`scene.objects.active`): the target is the collection's `itemStruct`,
    Optional if its `activeMember` is, or if it has none;
  - **a value member:** see "Value members" below;
  - **a Pointer member with `refine` and `candidates` but no `target`** (`api/struct.h:57-62`,
    `api/static_resolve.cc:155-162`): the single candidate if there is one, else refused. Nothing in `source/`
    has one today;
  - **members of the same name that disagree** on target, kind, unit, numeric meta, items or Optional (the path
    crossed a struct whose subtypes declare it differently; graph socket structs declare `value` per type,
    `graph/api.cc:346`): refused at define time, naming them. `PropertyDef::sameAs` isn't used for this, since
    it also compares `uiName` and the description (`props/def.cc:382-391`).
  - `{required: true}` overrides the derived Optional. Most commands will want it: "nudge the active object"
    can't run without one (OQ-O4).
- **Captured in `start`,** after `conformInputs`, before the required check and the `canRun` slot, under a
  `SlotScope`: a script getter could otherwise start a nested run, since `refuseNested` checks only
  `running() || slotDepth_` (`command/executor/executor.cc:80-84`). So `canRun` can look at what was captured,
  and a required input with nothing to capture makes `canRun` answer no.
  - **Only when the run didn't give the input, and once.** The bag gets a per-entry `captured` flag. `setAt`
    and `reset` clear it; `conformInputs` copies it. A capture that finds nothing for an Optional input leaves
    it unset but captured. `rerunLast` copies the bag (`bind/run_facades.cc:343`), so it keeps captures;
    `rerunHead` keeps them only for a bag built from `head->inputs()`. C++ callers and tests that pass a fresh
    `newInputs()` capture again (`tests/command/test_command_evaluating.cc:83`).
  - **An explicit `null` on any `fromContext` input,** required ones included, means "capture again": it
    clears the value and the flag before `coerce` sees it, in a run and in `rerunLast` alike. So a redo panel
    can ask for a fresh capture of a required input.
  - **`lastCommand()`** also returns `captured: string[]`, so a host that repeats a command with
    `lastCommand().inputs` can leave the captured ones out rather than pass stale values as given
    (`bind/ts/run.ts:154-156`).
  - **The path resolves from the context root,** not the prefix, which isn't known at define time (OQ-O5).
  - `resolve` then `getValue` give the canonical `StableRef` (`api/resolve.cc:600-601`). Its type is checked
    with `ApiRegistry::isA`, as `coercePointer` does (`command/literal.cc:272-279`), since `coerce` alone compares
    exactly (`props/def.cc:747`).
  - **NotFound** (through a null pointer, or no active item) captures nothing, and so does `Undefined`, which
    an empty trailing Pointer member reads as (`api/resolve.cc:613-617`). Required, the run is refused,
    naming the path; Optional, it runs with `Undefined`. **Any other error,** a wrong type included, fails the
    run. A capture marks the input as set, as the re-run plan's §4.3 asks.
- **Value members** (OQ-O9, decided 2026-12-02): `fromContext('scene.frame')`,
  `fromContext('toolSettings["core.tool.stroke"].radius')`, a component, an enum or flags member.
  - **What a path may end in:** a value member; a component (`location[1]`), which gives a Float with the
    member's numeric meta; an enum key, which gives a Bool; `.length`, which gives an Int.
  - **Scripts derive the input's def from the member:** kind, subtype, unit and display unit, hard and soft
    range, step and precision, enum or flags items, max length, and Optional. This is also how a script gets an
    Enum or Flags input, which `scriptProp` can't make (`bind/foreign_command.cc:311-334`).
  - **The copy drops the member's dynamic hook.** A bag calls the hook with the bag as the owner
    (`props/bag.cc:44-48`), while a member's hook expects its struct: the test app's `level` hook casts the owner
    to its `Data` (`testapp/host.cc:203-207`). So a dynamic Enum or Flags member, whose items depend on
    the owner, is refused at define time, and a dynamic numeric member keeps its kind and unit but not its hard
    range.
  - **C++ commands declare the input,** and the capture checks it against the member, as for Pointers.
  - **At capture,** with `rp.member->def()` (no hook is called): the kind must be equal (Float for a
    component), and the unit family too; Enum and Flags values map by key, which catches two lists that drifted
    apart (the transform tool's `domain` setting at `tool/builtins.cc:48-51` and the element transform's input at
    `tool/elements.cc:487-490`).
    Then `coerce` runs, and the result must equal the value read. If it doesn't, the run fails, naming the path.
    `coerce` would otherwise clamp to the hard range (`props/def.cc:677`, `:691`, `:722`), broadcast a scalar
    into a vector (`:707-714`), or ignore units.
  - **Not Optional means required,** as for Pointers: nothing captured refuses the run. With no default
    allowed (`validate()` above), `location=(0,0,0)` can't quietly stand in when nothing is active.
  - **Precedence:** given, then captured, then nothing. `fromContext` inputs are never remembered (§4.2).
  - **First users:** the stroke tool's seven settings, copied into `core.stroke.apply` today
    (`tool/stroke_tool.cc:187-193`, the inputs restated at `tool/stroke_command.cc:288-299`); the transform
    gizmo's `domain` and `symmetry` (`tool/gizmos/transform_gizmo.cc:404-408`); `scene.frame` for keyframe
    commands to come.
- **Cost:** one `resolve` per `fromContext` input per `start`, so per `canRun` too: about a short `get`, or one
  JS call for a script object's member. `invocationChecksRun` polls `canInvoke` for every button
  (`bind/run_facades.cc:216-244`), so an expensive computed member multiplies. No cache; one keyed on the
  ChangeBus epoch can come if a profile asks.
- **Sub-commands** capture in their own `start`, so again each time the parent's exec re-runs, in the context
  of then: such a capture doesn't act on what it first acted on. The drift check warns (re-run plan §4.3,
  OQ-R6). A parent that needs the first target passes its own captured input down.

### 4.7 Type checking

- **gen-paths** (`bind/ts/gen_paths.ts:74-90`) adds `'Required'` and a `$context` path to `Prop` for inputs.
  `InputsOf` makes required inputs non-optional keys; `fromContext` inputs stay optional, since the context
  fills them. `Typed.run` takes `inputs?` (`bind/ts/typed.ts:201-210`), so `doc.run(id)` would still compile:
  its `inputs` becomes a rest parameter that is required when the command has a required input. `canRun` keeps
  `inputs?`, since "no, it needs X" is its answer. `WritableOf` leaves `null` out for a required input, except a
  `fromContext` one, where `null` means "capture again" (§4.6).
- **gen-paths emits `'ActiveOptional'` as well as `'Active'`** for a collection whose `activeMember` is
  Optional, or which has none. Today it emits only `'Active'` (`bind/ts/gen_paths.ts:86`), which can't say
  whether `.active` adds `| undefined`, and `Items` tests `'Active' extends T['$is']` (`bind/ts/typed.ts:153`),
  so `'Active'` must stay.
- **Typed spec helpers** need the root's type. TS can't infer one type argument and take another explicitly, so
  they come from a factory, as `typed<Root, Commands>(ctx)` does:

  ```ts
  const {fromContext} = inputSpecs<Root, Structs>()
  const spec = commandSpec({id: 'my.nudge', inputs: {a: fromContext('scene.objects.active', {required: true})}})
  // in exec: const {a} = inputsOf(ctx, spec)  -> RefTo<'coredcc.SceneObject'>
  ```

  - `commandSpec` is an identity function with a `const` type parameter, so the literal types survive. That
    makes defaults literal types too (`3`, `'abc'`, `readonly [1, 2, 3]`), which `SpecValue` widens: to `Int`,
    `string`, `boolean`, and a `number` tuple of the same length.
  - `fromContext<const P extends string>(path: PathArg<Root, P>, ...)` reuses `PathArg`'s error text
    (`bind/ts/typed.ts:178-182`). Its type comes from `At<Root, P>`: `RefOf<target>`, plus `| undefined` when
    Optional (for `.active`, `'ActiveOptional'`) unless `required`. For a value member it is
    `ValueOf<Found<Root, P>>`, without `undefined` when required.
  - gen-paths adds `'Dynamic'` to `$is`, so tsc can refuse `fromContext` on a dynamic Enum or Flags member,
    as the runtime does. Paths whose subtypes disagree type as a union, while the runtime refuses them.
  - `pointer<const T extends keyof Structs & string>(target)` checks the struct name.
  - `inputsOf(ctx, spec)` reads each input with `commandInput`, typed by `SpecValue`.
  - The untyped helpers stay, for scripts without generated types. Declaration merging, as path.ux does, would
    drop the factory, at the cost of one root per program (OQ-O6).
- **Paths under a prefix:** `typedAt<Root, Commands, Prefix>(ctx)` types relative paths from
  `At<Root, Prefix>`, as path.ux's `withDataPrefix` does. Today's `typed` types them from `Root`, which is wrong
  under a prefix.
- **An ESLint rule** against `apiCatalog`, like path.ux's, would cover untyped call sites and layout XML; coredcc
  has no ESLint, so it isn't staged (OQ-O7).
- **Limits, stated in `docs/script-hosts.md`:** non-literal paths aren't checked (`bind/ts/typed.ts:9`);
  dynamic members are typed by their static def; generated types go stale when a kit or script registers
  later; collection keys are any string; a root other than `Root`, or a prefix other than `Prefix`, isn't
  checked at run time; editors can't complete whole paths, since there is no union of them
  (`bind/ts/gen_paths.ts:4-5`).

## 5. Edge cases

Beyond those §4 already answers (`.active` with nothing active, component writes, sub-command captures):

1. **An explicit `null` on a `fromContext` input** means "capture again", required or Optional (§4.6). A
   script that wants "none" uses an Optional input without `fromContext`.
2. **A document whose root isn't the one the command was defined against:** the path is resolved again at
   capture, and a wrong struct type fails the run rather than storing `Undefined`.
3. **A required input given as `""` in an invocation** reads `Undefined`; from O3, `bagFor` refuses it
   (`command/executor/invoke.cc:32`), before `start`.
4. **An old file's null pointer in a bag entry that is now required** is a `BagIssue`; the entry stays unset.
5. **TS tests that compare a pointer with `null`** use `node:assert/strict`, so they fail on `undefined`:
   `tests/wasm/scene.test.ts:93`, `tests/wasm/spike.test.ts:93`, `:104`, `:139`, `:161`, the type tests
   (`tests/wasm/paths.types.ts:85-107`), and `apps/testapp/tests/ta1.test.ts:177-187` and `ta2.test.ts:207`,
   where `undefined` is also dropped from the JSON sent over CDP. O1 changes them, with OQ-O1.
6. **Binding the member that exec edits** is wrong: the test app's `AddCount` and `Weigh` read the member they
   change, for their undo (`apps/testapp/src/backend/methods.ts:40-62`). `docs/script-hosts.md` says so.
7. **A sub-command bound to runtime-owner state** (tool settings, a frame written with NoUndo) captures again
   whenever its parent re-runs, and that state isn't undone, so the drift check warns on redo.

## 6. Stages

| Stage | What | Tests |
|---|---|---|
| O1 | §4.1: the rename; `ofPointer` of a null ref is `Undefined`; `nullPointer` gone; `validate`'s Pointer default clause; the readers of §3.3; TS reads and types give `undefined`, writes take `null`. `coerce` still accepts `Undefined` on every Pointer | Every `pointerProp` def registers; `parsePointer` of `""` gives `Undefined`; an old payload's `Null` Pointer field fails the read cleanly; old `Null` pointers read `Undefined`, written as tag 0; `formatLiteral`, `parsePointer` and a graph-instance call on an empty member give errors, not aborts; a missing layout container is absent in C++ and TS; TS `get` gives `undefined`, `set(path, null)` clears |
| O2 | §4.2-4.3 for every kind but Pointer, and the decisions for value inputs without an explicit default (an explicit default, or required; recorded in `docs/optional-audit.md`; the required check itself lands in O3): `validate`, `coerce`, bag `isRequired`, struct members, the graph param getter, `coerce(rt, …)` narrowing, the overriding-member check, `blockInputDef` split into input and output helpers, metadata `required`, `test_optional_inventory` | Optional on each kind round-trips `Undefined` through a bag, a member, `setValue` and undo; Optional on a Collection or with a default is refused; a component write to `Undefined` fails; a non-Optional value def refuses `Undefined`; the inventory has `blockInputDef`'s defs; a C++ input targeting `coredcc.SceneObject` takes an object's Ref through `setInputs`; an override with another Optional fails `validate` |
| O3 | §4.4: the audit's decisions (`docs/optional-audit.md`, outputs included) and Pointers' rules in one change: the `Optional` marks, `coerce`, the required check in `start` for every kind, Pointer getters, output writes; migration note in `docs/embedding.md`. No audit tooling lands | A def without a decision fails the inventory test; `core.object.setParent` with `parent=""` clears the parent, and duplicate's `scene=""` uses the active scene; each required input has a negative test, and each newly Optional one a run without it that works; `git grep -n -i "optional.audit"` over `source/`, `tests/`, `cmake/`, `CMakePresets.json` and `tools/` finds nothing; the stroke command's `canRun` without `object` is no, and `core.block.rename`'s without `name` too if it was decided required; a remembered value fills a required input; `setValue(Undefined)` on a non-Optional member is InvalidArgument; `object=""` is refused by `bagFor`; an exec that edits directly and then writes `Undefined` to a non-Optional output fails, and its edits are undone by its own `undo`; the same when the exec ignores the write's error |
| O5 | §4.5, §4.7 without `fromContext` | `pointer('coredcc.SceneObject')` given `get('scene.activeObject')` runs; a `required('Int')` script input: `canRun` is no without it; an Optional one reads `undefined`; type tests for `InputsOf`, `inputsOf` and widened defaults; a bad struct name or path doesn't compile |
| O6 | §4.6: `fromContext` for C++ and scripts, declared targets in `StaticResolver`, the `captured` flag, typed `fromContext` | Captured when not given, an explicit input wins; one target for `scene.objects.active` after a script object type; a wrong-type capture fails the run; `rerunLast` doesn't capture again, but does after an explicit `null`; a getter that starts a run during a capture is refused; nothing active: required refuses, Optional runs with `Undefined`; ambiguous paths refused at define time; explicit `null` captures again on a required input; a captured value input isn't remembered, and a second fresh run captures again; `location[1]` and `flags["HIDE"]` capture; a capture that would clamp, broadcast Float into a Vec or change kind fails the run; a dynamic numeric member derives without its hook, and a dynamic Enum member is refused; `lastCommand()` lists the captured inputs |

O5 can start after O2, but its refusal tests need O3. O6 needs O3's required check.

## 7. Claims this design depends on

1. Nothing treats a null pointer and `None` differently on purpose. Every reader either maps both to "absent"
   or only meets one of them, except `isRefField` on old or malformed payloads (§4.2).
2. Every null Pointer value is made through `ofPointer`, so normalizing there catches all of them.
3. The readers that would abort on `Undefined` are found by grepping `asPointer()`, `*…tryPointer()`,
   `case PropKind::Pointer`, `Type::Pointer` and TS `=== null` (§3.3), plus the places that coerce against a
   temporary def, which the grep doesn't find (`parsePointer`).
4. `pointerTo(lib, h)` of a live block never gives a null ref.
5. Every Pointer def that `source/` and the test app register can be listed from the registries, with the
   test-app host compiled into the native inventory test. Test fixtures and UberTopo are found by the throwaway
   prints instead.
6. Old files read unchanged, and an older build reads tag 0 into a Pointer as the null pointer.
7. `canRun` goes through `start`, so capture and the required check there make `canRun` answer for them.
8. `StaticResolver`, extended to report declared targets and the collection behind `.active`, names one
   definition for the paths scripts use, whatever subtypes are registered, or refuses (no single candidate).
9. Narrowing through `isA` wherever a Runtime sets an input is enough for real targets on Pointer inputs.
10. One `resolve` per `fromContext` input per `canRun` is cheap enough for graying out buttons.
11. TypeScript 5.9 keeps literal types through a `const` type parameter, and `At` can type every path the
    runtime accepts as a literal.

## 8. Decisions on the open questions

- **OQ-O1 (decided 2026-12-02):** scripts read every absent value, Pointers included, as `undefined`. Writes
  still accept `null` for Pointers.
- **OQ-O2 (decided 2026-12-02):** a def opts in to being Optional with no default, so `validate()` refuses
  Optional with an explicit default.
- **OQ-O3 (decided 2026-12-02):** a write of `Undefined` to a non-Optional output fails the run, and the
  executor calls the command's own `undo` after rolling back its sub-commands (§4.3). v3 had proposed leaving
  the output unset with a warning.
- **OQ-O4 (decided 2026-12-02):** a script's `fromContext` takes Optional from the member, and
  `{required: true}` overrides it.
- **OQ-O5 (decided 2026-12-02):** `fromContext` paths resolve from the context root.
- **OQ-O6 (decided 2026-12-02):** typed spec helpers come from a factory, `inputSpecs<Root, Structs>()`.
- **OQ-O7 (decided 2026-12-02):** path.ux's `valid-datapath` ESLint rule isn't ported for now.
- **OQ-O8 (decided 2026-12-02):** this plan's O6 owns `fromContext`. The re-run plan's C2 only hashes its
  captures, and its OQ-R5 points here.
- **OQ-O9 (decided 2026-12-02):** yes, for value members too, with the rules of §4.6 ("Value members"). The
  stroke tool's and the transform gizmo's settings are the first users.
- **OQ-O10 (decided for now, 2026-12-02):** an explicitly unset Optional input leaves its remembered value
  alone (§4.3). It may later become a configurable policy, so the code says so in a comment. The owner chose
  to wait until a case needs it.
- **OQ-O11 (decided 2026-12-02):** no lenient mode, neither a build option nor a Runtime setting. The audit's
  tooling stays on a throwaway branch, and O3 marks Pointers and applies their rules in one change (§4.4).
- **OQ-O12 (decided 2026-12-02):** an input is required unless it has a default or is marked Optional,
  whatever its kind (§4.3). A remembered value fills a required input.

## 9. Pressure test record

### Review 1 (2026-12-02, of v1; fresh-context agent; read the code, no experiments)

The coordinator checked the blocking claims against the code, and the author the rest. All were accepted.
- **Held:** `ofPointer` is the only maker of Pointer values; `canRun` goes through `start`; captures are cheap;
  files read unchanged both ways; the TS types are expressible.
- **Broke, and v2's answers:**
  - **B1:** `validate` refused an `Undefined` Pointer default until O2, so O1 broke every `pointerProp`. → The
    clause moved into O1.
  - **B2:** `bind/graph_instance_facades.cc:66` dereferences `tryPointer()` unchecked. → In O1; wider grep.
  - **B3:** `StaticResolver` widens to subtypes, so script object types made `.active` ambiguous. → Declared
    targets.
  - **B4:** no root exists when C++ commands register. → The type is checked at capture.
  - Also: O3's "prints nothing" was unreachable; the test-app widget, TS `containerIsThere`, the path reader's
    type and metadata's `default: null` changed for consumers; re-captures; where explicit `null` and `""` are
    refused; failing output writes; the table's `evaluated` and duplicate output; the graph param getter; the
    inventory's blind spots; TS `null` in `Value`, literal defaults and `run(id)`.

### Review 2 (2026-12-02, of v2; fresh-context agent; read the code, ran tsc experiments)

The coordinator checked scenario A against the code, and the author the rest. All were accepted.
- **Held:** the O1 `validate` clause fixes B1 (`props/def.cc:473-476`, used by `props/bag.cc:16` and
  `graph/node_type.cc:430`); the C++ reader grep is complete; `canRun` goes through `start`; `.active` uses
  `itemStruct` (`api/static_resolve.cc:254`); `SpecValue` and the rest-parameter typing compile; `rerunLast`
  copies the bag, LastUsed has no Pointers, undo and redo never call `start`, and history bags aren't saved.
- **Broke, and v3's answers:**
  - **A (blocking):** an object's Ref is typed `coredcc.Object`, and `setInputs` → `coerce` compares exactly,
    so `pointer('coredcc.SceneObject')` refused every real object. → `coerce(rt, …)` narrows through `isA`
    (§4.2, O2), with that exact call as an O5 test.
  - **B:** failing an output write left exec's direct edits with nothing to undo them. → v3 proposed leaving
    the output unset with a warning. The owner chose instead to fail the run and call the command's own
    `undo` (§4.3, OQ-O3).
  - **C:** O3's criterion checked a label, so a run succeeding without a "required" input would only fail at
    O4. → The print records the run's outcome; done means no print from a run that succeeded (§4.4). O3's
    "canRun refuses it" test moved to O4, since `start` is still lenient there.
  - **Captures ran script getters outside a `SlotScope`.** → Under one (§4.6).
  - **An empty trailing Pointer member reads `Undefined`, not NotFound.** → Both mean nothing captured.
  - **Overrides could disagree on Optional.** → `ApiRegistry::validate()` checks them (§4.2).
  - **The `captured` flag's rules** (`setAt`, `reset`, `rerunHead`'s fresh bags, explicit `null` in
    `rerunLast`). → Stated (§4.6).
  - **The inventory** needs the test-app host compiled in, and missed four Pointer outputs. → In
    `docs/optional-audit.md`; `blockInputDef` is split.
  - **The audit build's tests** would never run in the gates, and NW.js prints need collecting. → A preset run
    by hand, tests registered only with the option, the console over CDP (§4.4).
  - **TS:** no `activeMember` Optional in gen-paths; `canRun` should keep `inputs?`; boolean literals; `null`
    in required inputs' writable types; text helpers still using `null`. → §4.1, §4.7.
  - **Minor:** §5's old item 5 couldn't happen (`ofPointer` already drops a null ref's type); a sub-command's
    capture repeats on each re-run of its parent. → Removed; §4.6.

**After review 2,** the owner decided OQ-O1, OQ-O3, OQ-O5 and OQ-O8. OQ-O3's answer (fail the run and call the
command's own `undo`) replaced v3's proposal. The owner then ruled out a lenient mode (OQ-O11), which folded O4
into O3 and moved the audit's tooling to a throwaway branch. A fresh agent investigated OQ-O9 (value members,
read the code only), and the owner accepted its rules. The owner then made every kind of input required
unless it has a default or is Optional (OQ-O12). None of these changes has been reviewed.

### Review 3 (2026-12-02, of v3 with the owner's decisions; fresh-context agent; read the code, ran tsc experiments)

The reviewer saw the plan without §9, so some findings repeat older ones. The coordinator checked three
findings against the code (`parsePointer`, `unsetValue`, `itemStruct`), and the author the rest. All were
accepted.
- **Held:** claim 2 (`props/value.cc:249-254`), 4, 6 (`readBag` has only test callers), 7, 10 and 11 (tsc 5.9.3:
  `x === null` on `T | undefined` compiles, a `const` type parameter keeps `readonly [1,2,3]`, a conditional rest
  parameter refuses `run('a')` with a required key); roots and `refuseNested` for captures.
- **Broke, and v4's answers:**
  - **Scenario 1:** `parsePointer` coerced `""` against a fresh non-Optional def, so `parent=""` couldn't clear
    an Optional `parent` (claim 3). → It returns `Undefined` before `coerce` (§4.1); an O3 test.
  - **§4.2 and §4.3 disagreed on unset inputs; scenario 2:** holding `Undefined` for a required input would make
    `commandDefaults` read Internal errors. → The bag keeps implicit defaults; missing is
    `isRequired && !wasSet` (§4.2, §4.3).
  - **Implicit defaults not counting is bigger than stated:** enums and bools without a default, the stroke
    inputs. → Listed, with the stroke tool's case (§4.3).
  - **The output latch had no home.** → A latch on the outputs bag that `execRecord` reads (§4.3).
  - **Scenarios 3 and 4:** UberTopo's and coredcc's test fixtures have value inputs without defaults that
    `rerunHead` and `runSub` run with `newInputs()`. → Hosts decide value inputs too, UberTopo's list is in
    the audit doc, and the test fixtures are sized into O2 and O3 (§4.4, claim 5).
  - **Scenario 5:** `runSub` with an instance always passes `newInputs()`, so a required `core.graph.edit`
    `name` would refuse every graph edit in an exec. → Noted in the audit doc, with an explicit default.
  - **Scenario 6:** undo after a failed output write is retroactive. → O3's audit checks the order (§4.3).
  - **The grep gate matched docs and the inventory.** → `OPTIONAL_AUDIT_PRINT` (§4.4).
  - **TS:** `'ActiveOptional'` alone broke `Items`; `null` must stay for `fromContext` inputs; no helper made a
    required script value input. → Both flags, the exception, `required(kind)` (§4.5, §4.7).
  - **Minor:** `isRefField` and old `Null` fields (§4.2, claim 1); `refine`/`candidates` members (§4.6, claim
    8); `graphCommand`'s `graph` targets `kGraphDefType` (§4.2); the `domain` attribution (§4.6).

v4 hasn't been reviewed.
