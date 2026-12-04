# Optional properties and one absence value (2026-12-02)

- **Status:** draft v4, after three fresh-context reviews (§9). Review 4 (2026-12-04) found that v4 must change
  before anyone builds it. The biggest change is that A2's V0–V5 now land first. Its findings and proposed answers
  are in §9; the text above §9 isn't revised yet, and four answers wait on the owner. The owner had decided every
  earlier open question (2026-12-02), OQ-O10 for now. There is no lenient mode, and no transition code or build support stays in the
  final code (§4.4), so O4 was folded into O3. The audit's method, decisions and host checklist are in
  `docs/optional-audit.md`.
- **Split (2026-12-02):** `2026-12-02-script-inputs.md` now holds script input specs, `fromContext` and TS
  typing (O5, O6). Stage, claim and OQ numbers are unchanged. That plan builds on O1–O3 here. Some
  rules here name `fromContext` inputs (LastUsedStore, metadata, the required check); it defines them.
- **Origin:** the owner's decisions of 2026-12-02 (§2).
- **Verified against:** coredcc master `2aadbec`, and the re-run plan at `origin/coredcc/rerun-reclaim-plan`
  `20b3376`. Line numbers are from those commits. Paths without a prefix are under `source/coredcc/`.

## 1. Problem

- **Absence has two spellings,** `None` and the null pointer, and `coerce` turns one into the other on every
  Pointer (`props/def.cc:755-756`). So every Pointer accepts "nothing", whether or not it makes sense for it.
- **Nothing says which Pointers may be empty.** A command that needs a block finds out in `exec` that it got
  none, and `canRun` can't say so beforehand.
- **Only command inputs can be Optional,** and only by convention: `PropAccess::Optional` is documented as
  "a command input without a default" (`props/kind.h:99-100`).
- **Script commands can't take Pointers or say "the active object":** see `2026-12-02-script-inputs.md`.

## 2. Decisions (owner, 2026-12-02)

- **One absence value, `Undefined`.** Absence is explicit, and has one name.
- **Any property may be marked Optional, with no default.** That is `PropAccess::Optional`, extended to every
  kind and to struct members as well as inputs.
- **`coerce` refuses `Undefined` for a non-Optional property,** Pointers included.
- **An input is required unless it has a default or is marked Optional,** whatever its kind (OQ-O12). This
  replaces "every non-Optional property needs a default".
- **Script commands get Pointer inputs and context-bound (`fromContext`) inputs,** type-checked in TS: see
  `2026-12-02-script-inputs.md`.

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

### 3.5 Where inputs are checked

- **`canRun` goes through `start`** (`command/executor/executor.cc:331-352`). `start` runs `conformInputs`, then
  makes the instance, then calls the `canRun` slot (`command/executor/executor.cc:139-210`).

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
  `defaultSet_`, so implicit defaults don't count; OQ-O2). Its `fromContext` clauses are in the script-inputs
  plan §4.2.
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
- **LastUsedStore,** apart from `fromContext` inputs (script-inputs plan §4.2): no change. Pointers aren't
  kept, and an unset Optional input isn't recorded, so its earlier remembered value stays (OQ-O10). The next
  fresh run that doesn't give the input gets that value back. The code that skips it in `LastUsedStore` gets a
  comment saying this may become a configurable policy (erase on an explicit unset), which needs the bag to
  tell "unset" from "not given".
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
  inputs, though the bag still holds them (§4.2). A `fromContext` input is filled first (script-inputs plan
  §4.2), so it is missing only when nothing could be captured.
- **Struct members and node-type params** aren't affected. A member's value comes from its getter, and a param
  still falls back to its implicit default (`graph/def.cc:350`).
- **A remembered value fills a required input.** `LastUsedStore::apply` sets it as given
  (`command/last_used.cc:112-121`), so the input isn't missing. Only `fromContext` inputs are never remembered
  (script-inputs plan §4.2).
- **Existing value inputs without an explicit default** become required under the rule. There are many: every
  `enumProp` and `boolProp` input without `defaultValue`, such as the delta commands' `kind`
  (`scene/apply_delta.cc:49-52`), the select `mode`, the stroke command's `brush`, `space`, `method`,
  `radiusIsWorld` and `symmetry` (`tool/stroke_command.cc:288-300`), and `core.block.rename`'s `name`
  (`command/block_edits.cc:237`). Each one is decided like a Pointer (§4.4): an explicit default that keeps
  today's behaviour, or required with a negative test. The stroke tool passes its settings only when the store
  has them (`tool/stroke_tool.cc:189-193`), so those get explicit defaults until O6 makes them `fromContext`.
  `test_optional_inventory` lists them, since `defaultSet_` alone finds them.
- **Scripts** type an input from its default (`bind/foreign_command.cc:297-338`), so every script input has
  one today. A required script value input comes from O5's `required(kind)` helper (script-inputs plan §4.1).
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
- **The test fixtures are part of the work.** The inventory can't see the value inputs without a default that
  `tests/` fixtures register (`docs/optional-audit.md` lists them); the throwaway prints do, and each gets an
  explicit default or a test change in O2 or O3.
- **Hosts outside the repo** (UberTopo) decide their own Pointer defs *and* their value inputs without an
  explicit default before they take O2 and O3, using the throwaway branch or reading their code. UberTopo's
  known cases are in `docs/optional-audit.md`. `docs/embedding.md` gets a migration note covering both.

## 5. Edge cases

Those of `fromContext` are in the script-inputs plan's §5. The joint plan numbered these 3–5.

1. **A required input given as `""` in an invocation** reads `Undefined`; from O3, `bagFor` refuses it
   (`command/executor/invoke.cc:32`), before `start`.
2. **An old file's null pointer in a bag entry that is now required** is a `BagIssue`; the entry stays unset.
3. **TS tests that compare a pointer with `null`** use `node:assert/strict`, so they fail on `undefined`:
   `tests/wasm/scene.test.ts:93`, `tests/wasm/spike.test.ts:93`, `:104`, `:139`, `:161`, the type tests
   (`tests/wasm/paths.types.ts:85-107`), and `apps/testapp/tests/ta1.test.ts:177-187` and `ta2.test.ts:207`,
   where `undefined` is also dropped from the JSON sent over CDP. O1 changes them, with OQ-O1.

## 6. Stages

| Stage | What | Tests |
|---|---|---|
| O1 | §4.1: the rename; `ofPointer` of a null ref is `Undefined`; `nullPointer` gone; `validate`'s Pointer default clause; the readers of §3.3; TS reads and types give `undefined`, writes take `null`. `coerce` still accepts `Undefined` on every Pointer | Every `pointerProp` def registers; `parsePointer` of `""` gives `Undefined`; an old payload's `Null` Pointer field fails the read cleanly; old `Null` pointers read `Undefined`, written as tag 0; `formatLiteral`, `parsePointer` and a graph-instance call on an empty member give errors, not aborts; a missing layout container is absent in C++ and TS; TS `get` gives `undefined`, `set(path, null)` clears |
| O2 | §4.2-4.3 for every kind but Pointer, and the decisions for value inputs without an explicit default (an explicit default, or required; recorded in `docs/optional-audit.md`; the required check itself lands in O3): `validate`, `coerce`, bag `isRequired`, struct members, the graph param getter, `coerce(rt, …)` narrowing, the overriding-member check, `blockInputDef` split into input and output helpers, metadata `required`, `test_optional_inventory` | Optional on each kind round-trips `Undefined` through a bag, a member, `setValue` and undo; Optional on a Collection or with a default is refused; a component write to `Undefined` fails; a non-Optional value def refuses `Undefined`; the inventory has `blockInputDef`'s defs; a C++ input targeting `coredcc.SceneObject` takes an object's Ref through `setInputs`; an override with another Optional fails `validate` |
| O3 | §4.4: the audit's decisions (`docs/optional-audit.md`, outputs included) and Pointers' rules in one change: the `Optional` marks, `coerce`, the required check in `start` for every kind, Pointer getters, output writes; migration note in `docs/embedding.md`. No audit tooling lands | A def without a decision fails the inventory test; `core.object.setParent` with `parent=""` clears the parent, and duplicate's `scene=""` uses the active scene; each required input has a negative test, and each newly Optional one a run without it that works; `git grep -n -i "optional.audit"` over `source/`, `tests/`, `cmake/`, `CMakePresets.json` and `tools/` finds nothing; the stroke command's `canRun` without `object` is no, and `core.block.rename`'s without `name` too if it was decided required; a remembered value fills a required input; `setValue(Undefined)` on a non-Optional member is InvalidArgument; `object=""` is refused by `bagFor`; an exec that edits directly and then writes `Undefined` to a non-Optional output fails, and its edits are undone by its own `undo`; the same when the exec ignores the write's error |

O5 and O6 are in the script-inputs plan.

## 7. Claims this design depends on

Numbered as in the joint plan, so the review records' references hold. Claims 8, 10 and 11 are in the
script-inputs plan; claim 7 is in both.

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
9. Narrowing through `isA` wherever a Runtime sets an input is enough for real targets on Pointer inputs.

## 8. Decisions on the open questions

OQ-O4 to OQ-O9 are in the script-inputs plan.

- **OQ-O1 (decided 2026-12-02):** scripts read every absent value, Pointers included, as `undefined`. Writes
  still accept `null` for Pointers.
- **OQ-O2 (decided 2026-12-02):** a def opts in to being Optional with no default, so `validate()` refuses
  Optional with an explicit default.
- **OQ-O3 (decided 2026-12-02):** a write of `Undefined` to a non-Optional output fails the run, and the
  executor calls the command's own `undo` after rolling back its sub-commands (§4.3). v3 had proposed leaving
  the output unset with a warning.
- **OQ-O10 (decided for now, 2026-12-02):** an explicitly unset Optional input leaves its remembered value
  alone (§4.3). It may later become a configurable policy, so the code says so in a comment. The owner chose
  to wait until a case needs it.
- **OQ-O11 (decided 2026-12-02):** no lenient mode, neither a build option nor a Runtime setting. The audit's
  tooling stays on a throwaway branch, and O3 marks Pointers and applies their rules in one change (§4.4).
- **OQ-O12 (decided 2026-12-02):** an input is required unless it has a default or is marked Optional,
  whatever its kind (§4.3). A remembered value fills a required input.

## 9. Pressure test record

Reviews 1–3 read the joint plan. Each record here keeps the findings about O1–O3; those about script inputs,
`fromContext` and TS typing are in the script-inputs plan's §9.

### Review 1 (2026-12-02, of v1; fresh-context agent; read the code, no experiments)

The coordinator checked the blocking claims against the code, and the author the rest. All were accepted.
- **Held:** `ofPointer` is the only maker of Pointer values; `canRun` goes through `start`; files read
  unchanged both ways.
- **Broke, and v2's answers:**
  - **B1:** `validate` refused an `Undefined` Pointer default until O2, so O1 broke every `pointerProp`. → The
    clause moved into O1.
  - **B2:** `bind/graph_instance_facades.cc:66` dereferences `tryPointer()` unchecked. → In O1; wider grep.
  - Also: O3's "prints nothing" was unreachable; the test-app widget, TS `containerIsThere`, the path reader's
    type and metadata's `default: null` changed for consumers; where `""` is refused; failing output writes;
    the table's `evaluated` and duplicate output; the graph param getter; the inventory's blind spots; TS
    `null` in `Value`.

### Review 2 (2026-12-02, of v2; fresh-context agent; read the code, ran tsc experiments)

The coordinator checked scenario A against the code, and the author the rest. All were accepted.
- **Held:** the O1 `validate` clause fixes B1 (`props/def.cc:473-476`, used by `props/bag.cc:16` and
  `graph/node_type.cc:430`); the C++ reader grep is complete; `canRun` goes through `start`; LastUsed has no
  Pointers, and history bags aren't saved.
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
  - **Overrides could disagree on Optional.** → `ApiRegistry::validate()` checks them (§4.2).
  - **The inventory** needs the test-app host compiled in, and missed four Pointer outputs. → In
    `docs/optional-audit.md`; `blockInputDef` is split.
  - **The audit build's tests** would never run in the gates, and NW.js prints need collecting. → A preset run
    by hand, tests registered only with the option, the console over CDP (§4.4).
  - **TS:** text helpers still using `null`. → §4.1.
  - **Minor:** §5's old item 5 couldn't happen (`ofPointer` already drops a null ref's type). → Removed.

**After review 2,** the owner decided OQ-O1 and OQ-O3 (and, in the script-inputs plan, OQ-O5 and OQ-O8).
OQ-O3's answer (fail the run and call the command's own `undo`) replaced v3's proposal. The owner then ruled out
a lenient mode (OQ-O11), which folded O4 into O3 and moved the audit's tooling to a throwaway branch. The owner
then made every kind of input required unless it has a default or is Optional (OQ-O12). None of these changes
has been reviewed.

### Review 3 (2026-12-02, of v3 with the owner's decisions; fresh-context agent; read the code, ran tsc experiments)

The reviewer saw the plan without §9, so some findings repeat older ones. The coordinator checked three
findings against the code (`parsePointer`, `unsetValue`, `itemStruct`), and the author the rest. All were
accepted.
- **Held:** claims 2 (`props/value.cc:249-254`), 4, 6 (`readBag` has only test callers) and 7.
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
  - **TS:** no helper made a required script value input. → `required(kind)`, in the script-inputs plan.
  - **Minor:** `isRefField` and old `Null` fields (§4.2, claim 1); `graphCommand`'s `graph` targets
    `kGraphDefType` (§4.2).

### Review 4 (2026-12-04, of v4 at master `33ebb4a`; fresh-context agent; read the code, UberTopo and forgedcc, no experiments)

The reviewer was told that A2's V0–V5 land before O1 (owner, 2026-12-04). The coordinator checked B1
(`bind/ts/layout.ts:75`) and B5 (forgedcc `kits/renderkit/src/camera.cc:432-438`). The plan text isn't revised yet.
The answers below are proposals, and four of them wait on the owner (marked **owner**).
- **Held:**
  - the §3.1 counts;
  - claim 2: `ofPointer` is the only place a null ref is normalized, and A2's makers must keep using it;
  - claims 4, 6 and 7, including the two `pointerTo` sites added since `2aadbec`;
  - the C++ Pointer reader list (all 9 `asPointer()` and 21 `tryPointer()` sites);
  - no existing def is Optional with an explicit default;
  - the audit covers every `pointerProp`, including `scene/active_attributes.cc`;
  - `bagFor` refuses `""` before `start`;
  - run inputs apply last-used values before explicit ones.
- **Broke:**
  - **B1, the TS `conditionHolds`:** `bind/ts/layout.ts:75` returns false for type `'None'` even when the
    condition is negated.
    - After O1, `!activeItem` is false in TS but true in C++ (`layout/layout.cc:29`, `layout/layout.h:134`).
      `tests/wasm/ui.test.ts:296-306` fails, but only CI runs WASM.
    - → Add it to O1's reader list. Define "`Undefined`" versus "the path errored" once for both languages, and
      test `!activeItem` in each.
  - **B2:** an enum-key read (`mode[EDIT]`) calls `asEnum()` on an `Undefined` Optional Enum or Flags member and
    aborts. → In O2, that read is NotFound.
  - **B3, the output latch's place has moved:** re-run C1 put "the run fails after exec applied edits" into
    `execFrame` (`checkMadeBlocks`). Redo without a redo slot re-runs exec through `execFrame`
    (`executor/record.cc:270`), so a latch read only in `execRecord` is never checked on redo.
    - → Check the latch in `execFrame` next to `checkMadeBlocks`, with one shared clean-up (one undo even when
      blocks were also made).
    - → Say what redo does with the latch.
    - → Update `command.h:29-31` and `block_snapshot.h`.
  - **B4, non-Optional doesn't mean "holds a value":**
    - A non-Optional Pointer output that exec never writes holds the def's default, which is `Undefined` after
      O1. Callers that use `asPointer()` then abort: UberTopo `test_dcc_serialize.cc:142` and
      `test_dcc_spatial.cc:762`.
    - An explicit `defaultValue(PropValue())` on a non-Optional def passes the O1 `validate` clause, yet the
      input then holds `Undefined`. That makes it Optional under another name.
    - → `validate` refuses an explicit `Undefined` default on a non-Optional def.
    - → **owner:** either fail a run that leaves a non-Optional output unset, or document that callers read
      outputs with `tryX`.
  - **B5, forgedcc is a host with "empty means none" Pointers** (§4.4 names only UberTopo):
    - renderkit's `render.scene.setCamera` `camera` input and Assign Material's `material` input;
    - the `camera` and slot `material` members;
    - look_at's `object`, the `object` and `material` outputs;
    - the host's `scene` member.

    The audit's UberTopo list also misses `ubertopo.complex.drag`'s `block` input (`dcc/complex_drag.h:136`).
    → Add forgedcc to §4.4 and to the audit's host section. O3 lands with both hosts.
  - **B6:** "each stage's commit leaves nothing a later stage removes" is false. O1 and O2 keep a `coerce`
    branch that O3 removes, and O1's `RefOf<T> | undefined` typing is narrowed by O3. → Reword it so it promises
    only that nothing transitional is left at the end.
  - **B7:** the O3 table still names the old `optional.audit` grep, and the inventory has two sources of truth:
    the audit doc, and a golden file in `tests/`. → Fix the table and pick the golden file.
  - **B8:** line references are stale (`executor.h:452` is now `executor.cc:423`, and so on). V0–V5 rewrite the
    props files. → Re-verify every reference when O1 starts.
- **A2 landing first:** plan 13 gives none of the four things A2's §8 asks for. These belong in O2's scope,
  because P1 waits on O2.
  - **A1, an absent item in a list of pointers:** A2 §3.9 needs one; for example, an item whose weak target was
    deleted reads `Undefined`. O3's rule refuses it unless the item def is Optional. If P1 lands before O3,
    undoing a whole-list write refuses the old list and sets a sticky error.
    - → Items of Pointer lists are allowed to be absent, whatever the item def says.
    - → **owner:** does O3 land before or after P1 and P2? Each one breaks hosts, so one landing for all of
      them is cheaper.
  - **A2, a required field inside a struct-value input:** `coerce` fills a missing field with its default before
    `start` runs, and `wasSet` is tracked per bag entry, not per field. So `isRequired && !wasSet` can't see a
    missing field. Refusing it in `coerce` would also refuse the field in members and files, where A2 §3.3 gives
    it its default.
    - → **owner:** a coerce mode for inputs, or a per-field "given" mask. This needs its own design.
  - **A3:** `coerce(rt, …)` narrowing and `test_optional_inventory` look only at the top level. → Both recurse
    into item and field defs.
  - **A4:** an absent field could be either present as `Undefined` or omitted. Then `==` and hash disagree, so
    watchers fire spuriously. → An absent field is omitted.
  - **A5:** `toJs` gives `undefined` for an absent item or field, but `fromJs(undefined)` is a TypeError. So a
    struct value read and written back unchanged throws. → `fromJs` reads `undefined` inside arrays and objects
    as absent.
  - **A6:** nothing says what paths into an `Undefined` Optional List do (`stops.length`, `stops[0].position`) or
    what `core.list.insert`, `remove` and `move` do with one. → Add rules for both.
  - **A7:** A2 §3.9 says "a null pointer in the value has a cell too", but after O1 no null Pointer value
    exists. → State where `Undefined` sits inside values. Cells line up with item positions, not with the
    values' types.
  - **A8:** add List, Struct and Bytes to O2's tests. The implicit defaults (an empty list, a struct of field
    defaults, empty bytes) don't count towards "required". Add `holdsPointer`, `listItem(`, `structValue(` and
    `field(` to the O1 reader searches.
- **Other gaps, with proposed answers:**
  - `rerunHead` undoes and redoes the head before `start` refuses a missing required input, and a failed redo
    drops the head record. → Check the conformed bag before the undo.
  - Instance runs (`runSub(cmd, def)`, `runInstance`) already hold the instance when `start` refuses. → Discard
    it, as the `conformInputs` failure branch does (`executor.cc:177-182`).
  - `writeProperty` (`bind/meta.cc:248-252`) writes the implicit default for a required input, so a UI that
    pre-fills from it defeats "required". → **owner:** omit `default` when no explicit default is set? Proposed:
    yes.
  - `ApiRegistry::validate()` runs only from `Runtime::validateAll`, so a script struct whose override disagrees
    on Optional isn't refused at registration. → Check in `ApiRegistry::add`.
  - A member with a `PointerAccessor::cell` can read null once a weak target is deleted. → `validate` requires
    it to be Optional. Today all of them are.
  - Block snapshot undo (S1): exec calls `rollback`, then O3 calls the command's own `undo`, and the discard
    restores again. The before images are restored three times, which is harmless. → Write the "undo after a
    failed exec" rule into `block_snapshot.h`.
  - `parseValue` can't clear an Optional value member, and invocation text has no literal meaning "unset" for
    kinds other than Pointer.
  - OQ-O10: an explicit `null` on an Optional input isn't recorded, so `run(id, lastCommand().inputs)` gets the
    remembered value back. → Note it in `docs/script-hosts.md`.
  - TS `PathChange.type` stays `'None'` while C++ becomes `Undefined`. → Rename it in O1.
