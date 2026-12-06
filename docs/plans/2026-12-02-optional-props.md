# Optional properties and one absence value (2026-12-02)

- **Status:** draft v6, after five fresh-context reviews (§9). v5 answered review 4, with the owner's decisions of
  2026-12-05 (OQ-O13 to OQ-O16), and built on A2 (list, struct and bytes values), which landed first (V0–V5, V7;
  `2026-12-04-a2-list-struct-bytes-values.md`). v6 answers review 5, which found no blocker; it needed no new
  decision from the owner. v6 hasn't been reviewed. There is no lenient mode, and no
  transition code or build support stays in the final code (§4.4), so O4 was folded into O3. The audit's method,
  decisions and host checklist are in `docs/optional-audit.md`.
- **Split (2026-12-02):** `2026-12-02-script-inputs.md` now holds script input specs, `fromContext` and TS
  typing (O5, O6). Stage, claim and OQ numbers are unchanged. That plan builds on O1–O3 here. Some
  rules here name `fromContext` inputs (LastUsedStore, metadata, the required check); it defines them.
- **Origin:** the owner's decisions of 2026-12-02 (§2).
- **Verified against:** coredcc master `2aadbec` (v1–v4) and `33ebb4a` (review 4). Line numbers are from those
  commits, and A2 has since rewritten the props files, so O1 starts by checking every reference again (§6). v5's
  A2 section (§4.5) is written against master `c6c9555`. Paths without a prefix are under `source/coredcc/`.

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

- **`canRun` goes through `start`** (`command/executor/executor.cc:399-415` at `33ebb4a`). `start` runs
  `conformInputs`, then makes the instance, then calls the `canRun` slot (about `:171-240`).
- **"A run fails after its edits were applied" already has a path:** re-run C1 put it in `execFrame` as
  `checkMadeBlocks` (roll back the sub-commands, `rec.undo(RollForward::Off)`, `destroyMade`; about
  `executor.cc:232-262`). Redo of a command without a redo slot re-runs exec through `execFrame` too
  (`command/executor/record.cc:270`), not through `execRecord`.

### 3.6 Since A2

- **Three more types and kinds:** `PropValue::Type::List`, `Struct` and `Bytes`; `PropKind::List`,
  `StructValue` and `Bytes`. Item and field defs are shared by the defs that hold them. Defaults are an empty
  list, a struct of its fields' defaults and no bytes (A2 §3.1-3.2).
- **`coerce` of a Struct fills a missing field with its default** (A2 §3.3). A2 §8 leaves "a missing field of a
  struct given as an input" to this plan.
- **`PropertyDef::holdsPointer()`** says whether a def holds a pointer at any depth. `validate` refuses one that
  holds a pointer inside a list or struct until A2's P1, which waits on this plan's O2 (A2 §3.9).
- **Paths into a value** (`stops[2].position`, `stops.length`) are `ResolvedPath::Kind::Inside`
  (`api/resolve_inside.h`), and `core.list.insert`, `remove` and `move` edit a list member by path (A2 §3.7).
- **Not remembered, not tool settings:** an input of the three kinds starts each run at its default.
- **Every switch over a type or kind that the compiler checks is exhaustive,** so the rename of §4.1 stops the
  build at each. Three keep a `default:` (`graph/value.cc`, `bind/foreign_command.cc`, `scene/channel_io.cc`),
  which the rename's search must cover by hand.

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
  `case PropKind::Pointer`, `Type::Pointer`, TS `=== null` and `!== null`, and since A2 `holdsPointer`,
  `listItem(`, `structValue(` and `field(`, which reach values inside a list or struct.
- **A layout condition on an `Undefined` value is a value that doesn't hold, not an error,** in C++ and TS alike.
  So `!activeItem` is true without an active item, as `layout/layout.h` documents, and `!activeItem.locked` is
  false, since walking through `Undefined` is NotFound. C++'s `valueHolds` already gives false for it
  (`layout/layout.cc`). TS `conditionHolds` (`bind/ts/layout.ts:74-79`) returns false for type `'None'` even when
  negated, which today only an unset value reaches; O1 makes it treat `'Undefined'` as a value that doesn't
  hold. Without that, `tests/wasm/ui.test.ts:296-306` fails, on WASM only, which the pre-commit gate doesn't
  run: O1 builds `wasm-st-debug` before it is pushed. The `=== null` search can't find this site.
- **Consumers see three changes,** noted in O1's commit and `docs/script-hosts.md`: an empty pointer's
  path-reader type is `'Undefined'` (TS `PathChange.type` is renamed with the C++ type, from `'None'`), Pointer
  metadata has no `default: null`, and an input without an explicit default has no `default` at all (§4.3).
- **Scripts.** Once null pointers are gone, `toJs` can't tell an absent Pointer from any other absent value, so
  OQ-O1 had to be answered before O1. The owner chose `undefined` (2026-12-02):
  - **Reads give `undefined`** for every absent value. O1 changes the types with the reads: `Value` loses
    `null`, and `typed.ts` gives every Pointer `RefOf<T> | undefined` (O3 narrows that to Optional ones). tsc
    still accepts `x === null` on such a type, so the `=== null` search above is what finds those branches.
  - **Writes accept `null` as `Undefined`,** for any property, so `set(path, null)` still clears a pointer. In
    `run`'s inputs, `undefined` keeps meaning "not given", and `null` means "given as unset".
  - `fromJs(undefined)` stays a TypeError: an undefined variable is more often a bug than a choice. Inside an
    array or a plain object it is an absent item or field (§4.5), so a value read and written back unchanged
    round-trips.
  - **The text-based helpers move with it:** `setScene`, `sceneObjects`, `sceneChildren`,
    `DriverDiagnostic.graph` (`bind/ts/scene.ts:369`, `:421`, `:427`, `:716`) and the `setParent` callback
    (`bind/ts/object.ts:45`) use `undefined` where they use `null` today.

### 4.2 Optional on any kind

- **`validate()` refuses** Optional on a Collection, Optional with an explicit `defaultValue` (by
  `defaultSet_`, so implicit defaults don't count; OQ-O2), and an explicit `Undefined` default on a
  non-Optional def: `pointerProp(...).defaultValue(PropValue())` would set `defaultSet_`, so the input wouldn't be
  required, yet it would hold `Undefined`, an Optional under another name. Its `fromContext` clauses are in the
  script-inputs plan §4.2.
- **`coerce(def, v)`:** `Undefined` gives `Undefined` for an Optional def, and InvalidArgument otherwise: "'x'
  needs a value (it isn't Optional)". Pointers keep today's behaviour, accepting it, until O3, which marks the
  Optional ones and applies the rule to Pointers in the same change (§4.4). The `None` →
  null pointer branch (`props/def.cc:755-756`) goes, and the doc comment (`props/def.h:262-278`) changes.
- **PropertyBag keeps today's unset values** (`props/bag.h:15-17`, `props/bag.cc:9-12`): an unset Optional
  entry holds `Undefined`, any other the def's default, implicit ones included (`0`, `""`, the first item). A
  Pointer's implicit default is `Undefined`. **"Missing" is `isRequired(i) && !wasSet(i)`,** not a value.
  New: `isRequired(i)` and `missingRequired()`.
- **An entry has three states: not given, given, and given as unset.** Setting `Undefined` on an Optional
  entry makes it "given as unset" (`givenUnset(i)`), where today it makes it "not given"
  (`props/bag.cc:95-99`); its value is `Undefined` and `wasSet` stays false. `reset` and a later set clear it,
  and `conformInputs` copies it. Remembered values (`LastUsedStore::apply`) and the script-inputs plan's
  `fromContext` capture both skip it, so `run(id, {pivot: null})` means "no pivot" even when one could be
  remembered or captured. It isn't remembered either (OQ-O10 stands: it doesn't erase the remembered value). Holding `Undefined` instead would reach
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
    `component()`, and so is an enum-key read (`mode[EDIT]`): `getValue` calls `asEnum()` after `readMember`
    today, which would abort on an unset Optional Enum or Flags member. Paths into a value are §4.5.
- **C++ readers** use `asX` on non-Optional inputs and members, which always hold a value from O3, and `tryX`
  or `isUndefined()` on Optional ones. `PropValue`'s doc comment says so (`props/value.h:37-38`).
- **LastUsedStore,** apart from `fromContext` inputs (script-inputs plan §4.2): no change. Pointers aren't
  kept, and an unset Optional input isn't recorded, so its earlier remembered value stays (OQ-O10). The next
  fresh run that doesn't give the input gets that value back. The code that skips it in `LastUsedStore` gets a
  comment saying this may become a configurable policy (erase on an explicit unset), which the bag's "given as
  unset" state now makes possible.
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
- **UI metadata:** `writeProperty` (`bind/meta.cc:222-253`) adds `"required": true`, and the catalog carries it
  (`bind/catalog.cc:43`, `:83`); `"fromContext"` is the script-inputs plan's (O6). **For command inputs,
  `default` is written only for an explicit default** (owner, OQ-O16). Today it writes the implicit one too
  (`bind/meta.cc:248-252`), and a UI that pre-filled a required input from it would satisfy "required" without
  anyone choosing a value. `writeProperty` is shared with path metadata (`meta.cc:274`, `:353-421`), where a
  member's, component's or enum key's `default` stays as it is: a member is never required, and
  `tests/wasm/ui.test.ts:381-382` and `values.test.ts:300-301` read those defaults. O1 drops `default` for Pointer
  inputs; O2 for the other kinds of input, and O2 builds `wasm-st-debug` before it is pushed. Widgets that unset
  an Optional value are each host's work.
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
  a pair different flags, `fromContext('scene.activeObject.data')` would be ambiguous. `ApiRegistry::add` checks
  it in both directions (a parent may be registered after its child), so a host's struct is refused when it
  registers. Scripts can't declare struct members today (`bind/foreign_object.cc:338-340` registers an empty
  struct), so the hosts' C++ structs are the subjects. `ApiRegistry::validate()` (`api/struct.cc:295`) runs only
  from `Runtime::validateAll`, which tests and the test app call, and keeps the check as well.
- **A Pointer that can lose its target is Optional.** Adding a member to a struct refuses a Pointer member
  with a `PointerAccessor::cell` that isn't Optional, since a weak cell reads empty once its target is deleted.
  §4.5 applies the same rule to pointers inside values.
  - **Node types' Pointer params get cells** (`paramsStruct`, `graph/api.cc:571-575`, registered by
    `addNodeStructs`, `:672`), so registering a node type makes its Pointer params Optional, as the graph bullet
    below says of `pointerParam` and `objectParam`. Otherwise the test fixtures' plain `pointerProp` params
    (`tests/graph/def_fixture.h:41-42`, `foreach_fixture.h:157-168`, `random_world.h:241`,
    `test_graph_api.cc:31`, `:353`, `tests/bench/bench_graph.cc:141`) would stop registering.
  - **So O2 marks every member with a cell Optional,** ahead of the other Pointer marks in O3: Object `parent`
    and `data`, the scene's `active`, the graph `group`, the test app's items, and node-type Pointer params. Each
    already reads empty today, so the marks change no behaviour before O3's rules.
- **Graph params:** Pointer params made by `pointerParam` (`bind/graph_facades.cc:151`) and `objectParam`
  (`drive/node_types.cc:71-74`) become Optional: a param nobody set has no block. Node-type inputs stay
  non-Optional.

### 4.3 Required inputs

- **The rule (owner, OQ-O12):** a command input is required unless it has an explicit default or is marked
  Optional, whatever its kind: a Pointer, a String, an Int, an Enum, a List, a struct value, Bytes. "Has a
  default" means `defaultSet_`: the implicit defaults that `stringProp` and the like give (`""`, `0`, an enum's
  first item, an empty list, a struct of its fields' defaults, no bytes) don't count for inputs, though the bag
  still holds them (§4.2). Fields of a struct value given as an input follow the same rule (§4.5). A `fromContext` input is filled first (script-inputs plan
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
  today's behaviour, or required with a negative test. The stroke tool passes all of its settings on every
  stroke, since `ToolSettingsStore::get` gives a value for every declared setting (`tool/settings.cc:57-62`), so
  its inputs can be required with no explicit default in between; O6 then makes them `fromContext`.
  `test_optional_inventory` lists them, since `defaultSet_` alone finds them.
- **Scripts** type an input from its default (`bind/foreign_command.cc:297-338`), so every script input has
  one today. A required script value input comes from O5's `required(kind)` helper (script-inputs plan §4.1).
- **Checked in `start`,** after `conformInputs` and the `fromContext` capture, before the instance is made and
  before the `canRun` slot. A missing one is FailedPrecondition, "'core.stroke.apply' needs input 'object'".
  - So `canRun` answers no and `invoke` refuses, without the command's own code. Sub-commands, `rerunHead`
    and `rerunLast` go through `start` too. The `canRun` slot and `exec` can then use `asX()` on every
    required input, and needn't check for an empty name or path.
  - **`rerunHead` checks the conformed bag before it undoes the head.** Today it undoes and redoes the head
    before `start` would refuse (`executor.cc:522-600` at `33ebb4a`), and a history that fails that redo drops
    the head record. `missingRequired()` on the bag it is about to run is enough, except for `fromContext`
    entries that `start` will capture (unset and not captured, or named in `recapture`): the pre-check skips
    those. A capture that then finds nothing fails after the undo, and takes the path a refused re-run takes
    today: redo the head, and report the refusal.
  - **A refused instance run discards the instance** it was handed (`runSub(cmd, def)`, `runInstance`), as the
    `conformInputs` failure branch does (`executor.cc:177-182` at `33ebb4a`).
- **Outputs follow the input rule** (owner, OQ-O15): after `exec` returns ok, a non-Optional output without an
  explicit default that `exec` didn't set fails the run. Otherwise it would hold its implicit default, which for
  a Pointer is `Undefined`, and callers that read it with `asPointer()` would abort: UberTopo's
  `test_dcc_serialize.cc:142` and `test_dcc_spatial.cc:762` do. The audit marks Optional the outputs that may
  be left unset, and gives an explicit default to those whose implicit one is meant.
- **Writing `Undefined` to a non-Optional output fails the run too** (OQ-O3, decided 2026-12-02). The write
  returns InvalidArgument. C++ writes outputs straight to the bag, often with `.ignore()`
  (`scene/membership_commands.cc:140`), so the refusal is latched on the bag: a refused `Undefined` write
  records its Status in the bag, and the run fails even if `exec` ignored the error.
- **Both checks are in `execFrame`,** beside `checkMadeBlocks` (§3.5), after `exec` returns ok: the latch, then
  the unset outputs. `execFrame` clears the latch when it starts, and a redo that re-runs exec (a command
  without a redo slot) first resets the outputs bag, which today is filled once in the record's constructor
  (`record.cc:16`) and kept, so that "left unset" means unset by this exec. A redo that fails them fails as any
  redo whose exec fails does: the history keeps the record (`history.cc:236-243`).
  - **Interactive commands are checked at commit,** after `finishInteractive`, since their outputs may be
    written in `updateInteractive` or `finishInteractive`. `beginInteractive` goes through `execFrame` too
    (`executor.cc:690`), so the check there is skipped for them. A failure at commit cancels the run as a
    cancel does. `core.stroke.apply` declares a `samples` output that nothing writes
    (`tool/stroke_command.cc:300`); the audit decides it (Optional, or removed).
  - **One clean-up for every "a run fails after its edits were applied":** roll back the sub-commands, call the
    command's own `undo` with RollForward::Off once, and destroy the blocks the exec made directly where
    `checkMadeBlocks` does today (a command without a redo slot, or a script's; `executor.cc:269-272`), so blocks
    that `CreatedBlocks` pins don't also go through `destroyFromHistory`. An exec that both made blocks and left a
    bad output is undone once. If that `undo` fails, the run's error names both. **The clean-up doesn't discard
    the record:** its caller does, `execRecord` for a run, while on a redo the history keeps it, as it does today.
  - **NoUndo and UndoBarrier commands** are exempt from `checkMadeBlocks` (`exempt = neverRedone()`), and their
    `undo` may do nothing. For them a failed output check fails the run and undoes nothing; the audit checks that
    each writes its outputs.
  - **A new contract for command authors,** written in `command.h` (its exec contract, `:29-31`): `undo` may be
    called after an `exec` that returned ok but left its outputs wrong, so it must cope with an exec that
    stopped part-way. In practice: write outputs last, after the edits they describe. This applies to existing
    commands too, so O3's audit checks, for each command with a non-Optional output, that it writes the output
    after capturing its undo state.
  - **A `BlockSnapshot` command** (`command/block_snapshot.h`) restores its before images in `undo`, so it
    copes already. If its exec also called `rollback` before returning, the images are restored a second time,
    and a third time when the snapshot is discarded; each is the same state, so this is harmless.
    `block_snapshot.h`'s contract says so.
  - UberTopo's complex-object command writes such an output (`source/ubertopo/dcc/complex_object.h:79` there).
    Its work is in a sub-command, so the clean-up is the sub-command's rollback.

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
- **No transition code is left at the end.** No audit macro, preset, CMake option, test registration or lenient
  branch lands in `source/`, `tests/`, `cmake/`, `CMakePresets.json` or `tools/` at any stage. Two things are
  in between on purpose, and O3 removes both: `coerce`'s acceptance of `Undefined` on every Pointer (O1, O2),
  and TS typing every Pointer `RefOf<T> | undefined` (O1, narrowed to the Optional ones in O3). O3's review
  checks the first with `git grep -n OPTIONAL_AUDIT_PRINT` over those paths, which must find nothing.
  (`optional-audit` itself appears in docs and the inventory's file names.)
- **The inventory's one source of truth is a golden file in `tests/`,** which `test_optional_inventory`
  compares against. `docs/optional-audit.md` holds the decisions and the reasons, and points at the golden file
  for the list.
- **The test fixtures are part of the work.** The inventory can't see the value inputs without a default that
  `tests/` fixtures register (`docs/optional-audit.md` lists them); the throwaway prints do, and each gets an
  explicit default or a test change in O2 or O3.
- **Hosts outside the repo,** UberTopo and forgedcc, decide their own Pointer defs, their value inputs and their
  outputs without an explicit default before they take O2 and O3, using the throwaway branch or reading their
  code. `docs/embedding.md` gets a migration note covering all three. Their known cases are in
  `docs/optional-audit.md`, which v5 adds to:
  - **forgedcc** relies on "empty means none": renderkit's `render.scene.setCamera` `camera` input ("Leave the
    camera empty", `kits/renderkit/src/camera.cc:432-440` there) and Assign Material's `material` input
    (`slot.cc:237-238`); the `camera` and slot `material` members, whose getters return `PointerRef()` when
    empty (`camera.cc:428`, `slot.cc:227`); look_at's `object`; the `object` and `material` outputs; the host's
    `scene` member (`source/forgedcc/host/host.cc:110`). Unmarked, `setCamera(camera="")` is refused after O3,
    and the two members read Internal errors.
  - **UberTopo** also has `ubertopo.complex.drag`'s `block` input (`dcc/complex_drag.h:136` there), which is
    product code.
- **O3, P1a and P2 land together** (owner, OQ-O13). Each breaks hosts: O3 with its rules, A2's P1a and P2 with
  lists of pointers as command inputs and outputs, and with lists of blocks for `objects` and `blocks`. They are
  built in order (O3, then P1a, then P2, each gated), and pushed in one window, once forgedcc and UberTopo each
  have a commit ready for all three. Both host sessions are told a stage ahead, when O2 lands.
  - **P1 was split (A2 §13, 2026-12-06)** after its pressure test. P1a is lists of pointers as command inputs,
    outputs and read-only computed members. P1b (pointers inside values held in cells, files, the two views,
    undo) is not scheduled and doesn't break hosts, so it is outside the window.
  - **O3 meets P1a in `command/literal.cc`.** P1a's `parseArgument(ctx, def, raw)` calls `parsePointer` for each
    pointer inside a list or struct. O3's refusal of `""` for a non-Optional Pointer must not refuse an item's
    `""`, since a Pointer item def is always Optional.

### 4.5 With A2's List, Struct and Bytes

A2 §8 asks this plan for four things: an absent item in a list of pointers, the required rule for each field of
a struct given as an input, `coerce(rt, …)` for an item's target, and an inventory that walks item and field
defs. They are in O2, since A2's P1 waits on O2.

- **Optional applies to the three kinds as to any other.** An Optional List that is `Undefined` is not an empty
  list, and an Optional Bytes that is `Undefined` is not empty bytes.
- **Where `Undefined` sits inside a value:**
  - **A list item is `Undefined` in its place,** and the list keeps its length. Only a Pointer item def may be
    Optional, and it must be: `validate` refuses a Pointer item def that isn't Optional, and an Optional item
    def of any other kind. So absent items exist only where a target can go away (A2 §3.9), and the text form
    of one is `""`, as for a Pointer input.
  - **An absent field is left out of the struct, never held as `Undefined`.** `makeStruct`, `ofStruct` and
    `coerce` drop a field whose value is `Undefined`, so there is one form, and `==`, the hash, watchers and
    `keptValue` agree. A field of any kind may be Optional; a Pointer field must be, as a Pointer item must.
  - **`coerce` of a Struct def,** for a field the value lacks: an Optional field stays absent, and any other
    gets its default, in members and files as A2 §3.3 says. Since `makeStruct` drops a field given as
    `Undefined` before `coerce` sees it, `set('ramp', {…, interp: null})` fills a non-Optional `interp` with its
    default and leaves an Optional one absent; `set('ramp.interp', null)` on a non-Optional field is refused, as
    any write of `Undefined` to one is.
  - **A struct def's own default leaves Optional fields out** (today `structProp` builds it from every field's
    default, `def_compound.cc:61`), so an unset entry and the item `core.list.insert` adds have one form of "no
    tint". `coerce`'s "changed" count counts only the fields that are there (`def_compound.cc:303`), so a
    conforming value with an absent Optional field keeps its payload.
  - **A write by path to an absent Optional field adds it,** in the def's order: today the Field step answers
    NotFound, "the value has no field" (`resolve_inside.cc:80-84`). A read of one is NotFound.
- **Pointers inside values (for A2's P1):**
  - The rule above makes "a pointer that can lose its target is Optional" hold inside values too (§4.2), so an
    item whose target was deleted reads as `Undefined` in its place, and a field as absent. Undoing a whole-list
    write over an absent item then sets a list the def allows, and a reload keeps it.
  - **Cells line up with the def's pointer places, not with the value's types:** one for each Pointer item and
    each Pointer field, in the order a walk of the def over the value meets them, whether the value holds a ref
    there or not. A2 §3.9's "a null pointer in the value has a cell too" reads "an absent pointer" from O1 on,
    since no null Pointer value exists.
  - `coerce(rt, …)` narrows through `isA` at every depth. Narrowing rewrites a ref's type (`literal.cc:435`), and
    `StableRef::operator==` compares types (`props/ref.cc:87`), so the narrowed list is a new payload and isn't
    `==` the one given. Code that asks "same targets?" compares refs by handle with `sameTarget`, which O2
    adds beside `StableRef` in `props/ref.h` so that A2's P1 can use it, not with `==`.
  - **What P1b must do in files** (P1 before the split; not in the O3 window): an absent item carries no reference, so the loader makes its empty cell by
    walking the def; and a list whose pointers are all absent must still keep its entry whole on a V3–V5 build,
    for example by writing absent Pointer items with tag 16 and no reference, not tag 0. P1 chooses the form.
  - **An older build's round trip:** a pre-O2 build that reads a struct with an absent Optional field fills it
    with the field's default (its def isn't Optional there, and `keptValue` forgives a gained field), and saves
    it so. Accepted: the field is then present, at the value that build gives it.
- **Required fields of a struct given as an input** (owner, OQ-O14: a record of what was given):
  - **A field is required** by §4.3's rule: not Optional and no explicit default. A struct value's implicit
    default doesn't make its fields given.
  - **The bag records, when an entry is set, the first required field that the given value lacked,** at any
    depth, through list items: `stops[1].position`. It is computed from the value before `coerce` fills
    defaults in, and kept beside `wasSet`; `reset` and the next set clear it, and `conformInputs` copies it,
    since it copies values already coerced (`executor.cc:21-44`), from which the record can't be made again.
    Every bag records it; only `start` reads it.
  - **`missingRequired()` reports it,** so `start` refuses the run as for a missing input, and `canRun` answers
    no: "'mesh.ramp' needs 'ramp.stops[1].position'". A field that `coerce` filled is then a value nobody chose,
    as an implicit default is for an input.
  - `coerce` itself keeps one behaviour. A coerce mode for inputs was the other choice; it would have had every
    caller choose a mode, and the record keeps the rule where the input rule is, in `start`.
  - An input that holds an explicit default, or a value captured by `fromContext` from a member, has every
    field.
- **Paths into an `Undefined` value:** `stops.length`, `stops[0]` and `stops[0].position` on an `Undefined`
  Optional List read NotFound, as a component read does (§4.2), and so does a step into an `Undefined` item or
  an absent field. A write into one is FailedPrecondition, "'stops' has no value to change a part of". The
  three list commands refuse an `Undefined` list the same way; the caller sets an empty list first. They move
  `Undefined` items as they move any item.
- **Scripts:** `toJs` gives `undefined` for an absent item, in its place in the array, and leaves an absent field
  out of the object. `fromJs` reads `undefined` inside an array as an absent item, and skips an own property
  whose value is `undefined`, so A2's rule 6 builds a Struct of the properties that have a value. A struct value
  read and written back unchanged round-trips.
- **The inventory and the reader search walk item and field defs:** `test_optional_inventory` lists every
  Pointer item and field, and every field without an explicit default inside a struct input's def.

## 5. Edge cases

Those of `fromContext` are in the script-inputs plan's §5. The joint plan numbered these 3–5.

1. **A required input given as `""` in an invocation** reads `Undefined`; from O3, `bagFor` refuses it
   (`command/executor/invoke.cc:32`), before `start`.
2. **An old file's null pointer in a bag entry that is now required** is a `BagIssue`; the entry stays unset.
3. **TS tests that compare a pointer with `null`** use `node:assert/strict`, so they fail on `undefined`:
   `tests/wasm/scene.test.ts:93`, `tests/wasm/spike.test.ts:93`, `:104`, `:139`, `:161`, the type tests
   (`tests/wasm/paths.types.ts:85-107`), and `apps/testapp/tests/ta1.test.ts:177-187` and `ta2.test.ts:207`,
   where `undefined` is also dropped from the JSON sent over CDP. O1 changes them, with OQ-O1.
4. **Text has no literal for "unset" but `""` on a Pointer.** An Optional input of another kind is unset in an
   invocation by leaving it out, and `parseValue`, which reads what a person typed into a field, can't clear
   an Optional value member: a widget does that with `set(path, null)`. Recorded in `docs/script-hosts.md`; a
   literal can come later if a case needs one.
5. **An explicit `null` on an Optional input isn't remembered (OQ-O10),** so `run(id, lastCommand().inputs)` gives
   the remembered value back where the original run had none. O1 writes this hazard into
   `docs/script-hosts.md`.

## 6. Stages

| Stage | What | Tests |
|---|---|---|
| O1 | First, every line reference here checked again against master, since A2 rewrote the props files. §4.1: the rename (C++, TS `PropValueType` and `PathChange.type`); `ofPointer` of a null ref is `Undefined`; `nullPointer` gone; `validate`'s Pointer default clause; the readers of §3.3, TS `conditionHolds` among them; TS reads and types give `undefined`, writes take `null`; Pointer metadata without `default`; `docs/script-hosts.md` (§5 items 4 and 5). `coerce` still accepts `Undefined` on every Pointer. Built on `wasm-st-debug` before it is pushed | Every `pointerProp` def registers; `parsePointer` of `""` gives `Undefined`; an old payload's `Null` Pointer field fails the read cleanly; old `Null` pointers read `Undefined`, written as tag 0; `formatLiteral`, `parsePointer` and a graph-instance call on an empty member give errors, not aborts; a missing layout container is absent in C++ and TS; `!activeItem` is true without an active item and `!activeItem.locked` false, in C++ and TS; TS `get` gives `undefined`, `set(path, null)` clears |
| O2 | §4.2-4.3 for every kind but Pointer, and §4.5. The decisions for value inputs and outputs without an explicit default (an explicit default, or required; recorded in `docs/optional-audit.md`; the checks themselves land in O3): `validate` (an explicit `Undefined` default, Optional item defs, Pointer items and fields), `coerce`, bag `isRequired` and the record of missing fields, struct members, enum-key reads, paths into a value, the list commands, the graph param getter, `coerce(rt, …)` narrowing at every depth, the overriding-member check in `ApiRegistry::add`, Optional for members with a cell, `blockInputDef` split into input and output helpers, metadata `required` and an input's `default` only when explicit, `toJs` and `fromJs` inside values, the bag's "given as unset" state, every member with a cell marked Optional and node types' Pointer params made Optional, a struct def's default without its Optional fields, path writes that add an absent Optional field, `readBag`'s `BagIssue` for `Undefined` in a non-Optional value entry, the LastUsedStore comment, `test_optional_inventory` and its golden file. Built on `wasm-st-debug` before it is pushed | Optional on each kind, the three of A2 included, round-trips `Undefined` through a bag, a member, `setValue` and undo; Optional on a Collection, with a default, or on a non-Pointer item def is refused, and so is an explicit `Undefined` default on a non-Optional def; a component write to `Undefined` fails, and a component or enum-key read is NotFound; a non-Optional value def refuses `Undefined`; a struct with an absent Optional field equals and hashes as the one without it; a struct given with a required field missing, at depth through a list, records it; `stops.length` on an `Undefined` list is NotFound, and `core.list.insert` on one fails; a struct value with an absent field read by a script and written back unchanged; the inventory has `blockInputDef`'s defs, item and field defs; a C++ input targeting `coredcc.SceneObject` takes an object's Ref through `setInputs`; a C++ struct whose override has another Optional is refused when it registers, whichever of the two registers first; a cell member that isn't Optional is refused, and a node type with a plain `pointerProp` param registers; a struct input with a required field missing still records it after `conformInputs`; `setAt(Undefined)` on an Optional input is "given as unset", which a remembered value doesn't fill; `ramp.stops[0].tint` written when absent is added in the def's order; a list item inserted by `core.list.insert` has no Optional field; path metadata of a member's component and enum key keeps its `default` |
| O3 | §4.4: the audit's decisions (`docs/optional-audit.md`, outputs included) and Pointers' rules in one change: the `Optional` marks, `coerce`, the required check in `start` for every kind and for missing fields, `rerunHead`'s check before its undo, an instance discarded on refusal, Pointer getters, `setPointer`'s Optional check, `readBag`'s `BagIssue` for an `Undefined` Pointer, the output checks in `execFrame` (outputs reset before a redo's exec, the latch cleared) and at an interactive commit, with one clean-up that leaves the record to its caller, `command.h`'s and `block_snapshot.h`'s contracts; migration note in `docs/embedding.md`. No audit tooling lands. Pushed with A2's P1a and P2 (§4.4) | A def without a decision fails the inventory test; `core.object.setParent` with `parent=""` clears the parent, and duplicate's `scene=""` uses the active scene; each required input has a negative test, and each newly Optional one a run without it that works; `git grep -n OPTIONAL_AUDIT_PRINT` over `source/`, `tests/`, `cmake/`, `CMakePresets.json` and `tools/` finds nothing; the stroke command's `canRun` without `object` is no, and `core.block.rename`'s without `name` too if it was decided required; a struct input with a required field missing is refused by `canRun`, naming the field; a remembered value fills a required input; `setValue(Undefined)` on a non-Optional member is InvalidArgument; `object=""` is refused by `bagFor`; `rerunHead` with a required input missing refuses and leaves the head record; an exec that edits directly and then writes `Undefined` to a non-Optional output fails, and its edits are undone by its own `undo`; the same when the exec ignores the write's error; an exec that leaves a non-Optional output unset fails the same way; one that also made blocks is undone once; a redo that re-runs an exec which leaves the output unset only on the redo fails, and the history keeps the record; an interactive command that writes its output in `finishInteractive` commits; a stroke commits with `samples` decided |

O5 and O6 are in the script-inputs plan. A2's P1a and P2 come after O2, and are pushed with O3 (§4.4; P1b is
not scheduled).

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
12. (v5) Every struct value is made through `makeStruct`, `ofStruct` or `coerce`, so dropping `Undefined` fields
    there gives one form everywhere.
13. (v5, v6) Every way an input bag's entry is set (`set`, `setAt`, `apply` of remembered values, the capture)
    sees the value before `coerce` fills defaults in, so the record of a missing field can be made there; and
    `conformInputs`, which copies coerced values, copies the record with them.
14. (v5, v6) `execFrame` is the one place an exec's result is checked, for a run and for a redo that re-runs
    exec, so the output checks there cover both, once the outputs are reset before a redo's exec. Interactive
    commands are checked at commit instead.
15. (v5) No caller reads a Pointer value inside a list or struct expecting a null ref rather than `Undefined`:
    none can exist before P1, which is built on O1.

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
- **OQ-O13 (decided 2026-12-05):** O3 and A2's P1 and P2 are pushed together, so the hosts change once (§4.4).
  Since A2 split P1 (2026-12-06), the window holds P1a; P1b doesn't break hosts and is outside it.
- **OQ-O14 (decided 2026-12-05):** a required field missing from a struct given as an input is found by a
  record, kept by the bag, of the first required field the given value lacked; `start` refuses on it (§4.5).
  The other choice was a coerce mode for inputs.
- **OQ-O15 (decided 2026-12-05):** a non-Optional output without an explicit default that exec leaves unset
  fails the run, with the same clean-up as a refused output write (§4.3). The other choice was to document that
  callers read outputs with `tryX`.
- **OQ-O16 (decided 2026-12-05):** metadata writes `default` only for an explicit default (§4.2).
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
(`bind/ts/layout.ts:75`) and B5 (forgedcc `kits/renderkit/src/camera.cc:432-438`). The answers below are v5's.
The four marked **owner** were decided on 2026-12-05 as proposed (OQ-O13 to OQ-O16), and A2 §8's four asks are
§4.5.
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
- **Where v5 differs from the proposals above:**
  - **A1:** a Pointer item def must be Optional, rather than absent items being allowed whatever the item def says.
    That is one rule ("a pointer that can lose its target is Optional") for members with a cell, items and
    fields, and the item def then says the truth to readers. Optional item defs of other kinds are refused, so
    an absent item has a text form (`""`).
  - **A4:** the omitted form is made by `makeStruct`, `ofStruct` and `coerce` alike (claim 12), not by `coerce`
    alone.
  - **Text** (gap "parseValue can't clear"): not built. Leaving an input out unsets it in an invocation, and a
    widget clears a member with `set(path, null)` (§5 item 4).

### Review 5 (2026-12-05, of v5 at master `a0f436d`; fresh-context agent; read the code, UberTopo and forgedcc)

The reviewer read §1–§8 before the earlier records. The coordinator checked B2 (`record.cc:259-276`), B6
(`tool/stroke_command.cc:300`) and B7 (`graph/api.cc` cells). All findings were accepted; v6's answers follow
each. The script-inputs plan's review 5 found B4 and B5 too.
- **Held:**
  - `canRun` goes through `start`, and every refusal there discards the instance;
  - claim 2 (`ofPointer` is the only maker of Pointer values) and claim 12 (`makeStruct` makes every Struct);
  - the bag's semantics, remembered values applied before explicit ones, `itemStruct` keeping Optional;
  - `rerunHead`'s order, and redo without a redo slot re-running exec through `execFrame`;
  - the graph param getter, both layout conditions and both `containerIsThere`;
  - §4.5's targets for change (`insideGet`, the list commands, TS `listOf`), `parsePointer`, metadata's
    `default`;
  - no `.defaultValue(PropValue())` in coredcc, UberTopo or forgedcc; UberTopo's complex-object command writes
    its output last;
  - plan 14 agrees on the required rule, no default on `fromContext` inputs, `WritableOf` and capture order.
- **Broke, and v6's answers:**
  - **B1:** the shared clean-up discarded the record, which a redo's history keeps. → The caller discards (§4.3).
  - **B2:** outputs aren't reset before a redo's exec, so "left unset" couldn't fire, and the latch was never
    cleared. → Both (§4.3), with a redo test.
  - **B3:** `conformInputs` copies coerced values, so the missing-field record was lost (claim 13). → It copies
    the record (§4.5).
  - **B4:** `rerunHead`'s pre-check refused a `fromContext` input that `start` would capture, `recapture` ones
    included. → It skips them (§4.3).
  - **B5:** `setAt(Undefined)` on an Optional entry made it "not given", so a remembered or captured value
    filled an explicit `null`. → A third state, "given as unset" (§4.2).
  - **B6:** interactive commands' outputs were checked at `beginInteractive`, and `core.stroke.apply`'s `samples`
    output is never written. → Checked at commit; the audit decides `samples` (§4.3, audit doc).
  - **B7:** node types' Pointer params get cells, so O2's cell rule broke plain `pointerProp` params, and the
    cell members had to be marked in O2, not O3. → Node types make them Optional; O2 marks every cell member
    (§4.2).
  - **B8:** "`default` only when explicit" also hit path metadata, which WASM tests read. → Command inputs only;
    O2 builds WASM (§4.2).
  - **B9:** a path write to an absent Optional field was NotFound. → It adds the field (§4.5).
  - **B10:** a struct def's default held its Optional fields at their implicit values, and `coerce`'s "changed"
    count was always true for an absent field. → Both fixed (§4.5).
  - **B11, B12 (minor):** a field given as `Undefined` never reaches `coerce`; a narrowed ref isn't `==` the one
    given. → Stated as they are (§4.5).
- **Gaps, and v6's answers:** `destroyMade` only where `checkMadeBlocks` runs it, and NoUndo and UndoBarrier
  commands (§4.3); the override check both ways, and its subjects are C++ structs (§4.2); the audit's missing
  `samples`, fixture node params and forgedcc's `slot.cc:237` `target` (audit doc); an older build's round trip
  of an absent Optional field, accepted (§4.5); P1's files (§4.5); stages for `setPointer`, `readBag` and the
  LastUsedStore comment (§6).

v6 hasn't been reviewed.

## 10. What building found

- **O1** (`1e9a175`, 2026-12-05), built by a fresh agent from the O1 row; the coordinator reviewed the diff.
  - **Counts:** 58 uses of `nullPointer()`, not 55. About 45 of §3.1's "87 `isNone()`" were `GraphValue`'s own
    `isNone()`, which O1 leaves alone; `GraphValue::None` isn't a `PropValue` absence.
  - **`formatLiteral` never aborted** (§3.3): A2's type check already returned an error for an `Undefined` value.
    O1 makes an `Undefined` *Pointer* format as `""`, so it round-trips with `parsePointer` and §4.1's "`""` means
    unset". Other kinds still give an error.
  - **`parsePointer` on an empty member gives `Undefined`,** not an error as the O1 row said: an empty Pointer
    member read as a value is "unset", and `setAt` decides (§4.1). Only a step *through* it is NotFound.
  - **`isRefField` (claim 1's exception):** only the `takeRef` readers (object `parent` and `data`, scene `active`)
    fail an old Pointer-tagged `Null` field cleanly. Scene `takeCells` (`scene/scene_io.cc:58`) and the driver
    list's `graphs` (`drive/driver_list.cc:166`) take it as an empty ref list. Harmless, since only malformed
    payloads have one; the object case is tested.
  - **`layout/validate.cc:320`** still runs `coercePointer` on empty text. From O3, `validateLayout` flags
    `x=""` for a non-Optional Pointer. Decide in O3 whether that is wanted.
  - **Visible text:** `formatValue` and `toString` of an empty pointer print "Undefined", where they printed
    "{null}" (and "None" for an unset value). The resolver's "pointer 'x' is null" messages are unchanged.
  - **Not in the plan:** the facade `makeNullPointer` is now `makeUndefined`. `test_graph_undo`'s
    `setExtra(null pointer)` returning Unsupported can't be written any more; `Undefined` removes the extra.
  - **Line references** at `f2a4b06`: `props/def.cc:755-756` is `:817-818` and `:473-476` is `:511`;
    `props/value.h:74-77` is `:98`; `command/literal.cc:84-86` is `:90` and `:269` is `:428`;
    `api/resolve.cc:613-617` is `:629` and `setPointer` is at `:730`; `bind/meta.cc:119-124` is `:122` and
    `:249-252` is `:325`; `bind/path_reader.cc:225-231` is `:233`; `layout/layout.cc:39` is `:53`.
  - **Results:** native-clang-debug 199/199; pre-commit gate 197; `wasm-st-debug` 194, test app included;
    `native-msvc-debug` 196 with no warnings; the test app's typecheck, and ta1/ta2 on WASM and N-API.
  - **Twelve deliberate faults, all caught:** `ofPointer` keeping a null ref, `validate` refusing an `Undefined`
    Pointer default, `parsePointer` refusing empty text or aborting on an empty member, both `containerIsThere`,
    `formatLiteral` without `""`, `graphAt` dereferencing an empty member, metadata writing `default: null`, TS
    `conditionHolds`, TS `toJs` giving `null`, and a Pointer-tagged field taken as a ref field.
- **O2** (`024f98d`, 2026-12-06), built by a fresh agent from the O2 row; the coordinator reviewed the bag's API
  and the Runtime extension.
  - **`coerce(rt, …)` reaches the struct hierarchy through `StructHierarchy`,** a props-level Runtime extension
    that `ApiRegistry`'s constructor fills (`props/def.h`, `api/struct.cc`), since props can't see the registry.
  - **The bag's API:** `missingRequired()` returns the first missing name as a `std::string`, and `copyEntry`
    carries an entry's value, "given as unset" and missing field across for `conformInputs`. The plan named
    neither.
  - **`required` shows on Pointer inputs already:** `isRequired` doesn't look at the kind, so Pointer inputs
    without a default read `required: true` in the catalog and the inventory before O3 marks or enforces them.
  - **`coredcc.SceneObject`'s `parent` and `data` are Optional too,** not only `coredcc.Object`'s cell members:
    the override check refuses an override that differs in Optional.
  - **A list field without an explicit default is required** in a struct input: its implicit empty list doesn't
    count (OQ-O2's rule; the plan didn't spell it out).
  - **`readBag`'s `BagIssue`** needed no code: `coerce`'s refusal already gives it.
  - **`core.stroke.apply`'s `samples`** is Optional, not removed.
  - **Helper names:** `blockInputProp` and `blockOutputProp` (`blockInput` was taken).
  - **The inventory** compiles the test app's host in, collapses node types' per-type structs into one line
    (`GraphNode:*`), and skips the copies `commandDefaults` and `toolSettings` make; 147 entries.
  - **Audit decisions** for value inputs and outputs are in `docs/optional-audit.md`. After them, the throwaway
    prints found only two runs that leave a required input out, both of which fail anyway (`setFlags`'s `flags`,
    `list.insert`'s `path`).
  - **coerce's message** is "x: needs a value (it isn't Optional)", which fits `placedError`'s prefix.
  - **Results:** native-clang-debug 203/203; pre-commit gate 201; `wasm-st-debug` 197, test app included;
    `native-msvc-debug` 200 with no warnings; the test app's typecheck.
  - **Twenty-two deliberate faults, all caught,** across `validate`, `coerce`, the bag's three states and the
    missing-field record, `makeStruct`, struct defaults, `conformInputs`, LastUsedStore, component reads, the list
    commands, the override check both ways, cell members, field order, `readMember`, input metadata, the graph
    param getter, `sameTarget` and node Pointer params.
  - **Fixed after landing (`aa6f522`, by the A2 session):** O2 gave the inventory test its golden file's path as
    a compile definition, against `docs/debugging.md`'s "no string define may hold a path". The shared build cache
    leaves the checkout's folder out of its key, so other checkouts failed once the O2 worktree was removed. CI
    builds its own, so it passed. The path now comes from the test's environment.
- **O3** (`24fe8bb`, 2026-12-06), built by a fresh agent from the O3 row; the coordinator reviewed the executor,
  the bag and the Pointer rules. Kept on branch `optional-o3` until A2's P1a and P2 are ready (OQ-O13).
  - **A refused output write is kept on the bag** (`PropertyBag::refused()`, `clearRefused()`), since C++
    commands often ignore a write's error. `execFrame` fails the run on it.
  - **`checkMadeBlocks` became `checkExec`,** one clean-up for made blocks and bad outputs. It rolls back
    sub-commands, then calls the command's own `undo` once, then destroys made blocks, as `checkMadeBlocks` did.
  - **Readings of the plan:**
    - A NoUndo or UndoBarrier command's own `undo` isn't called when only its outputs are wrong. Its
      sub-commands are still rolled back.
    - With no history, outputs are still checked and `undo` is called. The "no history" exemption covers made
      blocks only.
    - `rerunHead` has no fromContext skip, since fromContext arrives in O6. O6 must add it to `missingInput`.
  - **No code change in `command/literal.cc`:** `parsePointer` already gives `Undefined` for `""`, and `setAt`
    and `coerce` decide by the def's Optional flag. So P1a's items, always Optional, keep `""` as absent.
  - **`layout/validate.cc:320`** keeps flagging `x=""` for a non-Optional Pointer, since invoking it is
    refused. A required input left out of an invocation isn't flagged: a remembered value may fill it.
  - **Error codes:** a refused `Undefined` write fails with the write's InvalidArgument. An unset output or a
    missing input fails with FailedPrecondition.
  - **More Optional marks than the audit's Pointer table named:**
    - `transform` on `coredcc.SceneObject` and `coredcc.Object` (its getter is empty for an unregistered
      transform type);
    - the Document's and the test app's `scene` and `evaluated`, which widens their TS reads to `| undefined`;
    - test fixtures that leave pointers empty.
  - **A generic negative test for every required input:** `test_optional_inventory` runs `canRun` with each
    required input left out, and checks that the count equals the golden file's `required` lines.
  - **Spike apps** (`apps/ubertopo-spike`, `apps/unreal-spike`) aren't built by any gate and weren't changed.
    The UberTopo spike's `complex` input is now required, and its code already refuses an empty one.
  - **Hosts:** `docs/optional-audit.md`, "What each host sees from O3".
  - **Results:** native-clang-debug 204/204; pre-commit gate 202; `wasm-st-debug` 198; `native-msvc-debug` 201
    with no warnings; the test app's typecheck. No `OPTIONAL_AUDIT_PRINT` anywhere.
  - **Twenty-four deliberate faults, all caught,** across `coerce`, `start`'s check and discard, `rerunHead`,
    the redo reset, the refused-write record, unset outputs, the clean-up's undo count and NoUndo case, the
    sub-command roll-back, the interactive check at begin and at commit, `setPointer`, the getter, five Optional
    marks, a def without a decision, a field named as an input, and the TS typing.
