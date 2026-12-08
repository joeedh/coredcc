# Script inputs and `fromContext` (2026-12-02)

- **Status:** draft v6, after five fresh-context reviews (§9). v5 answered review 4, with the owner's decisions
  of 2026-12-05 (OQ-O17, OQ-O18), and added script inputs of A2's three kinds (§4.4), since A2 landed first. v6
  answers review 5; it needed no new decision from the owner. v6 hasn't been reviewed.
- **Split (2026-12-02)** out of `2026-12-02-optional-props.md`, which keeps `Undefined`, Optional on any kind,
  required inputs and the audit (O1–O3). This plan holds the script input specs, `fromContext` and TS typing
  (O5, O6). The stage names, the claim numbers and the OQ numbers stay as they were.
- **Depends on optional-props:** `Undefined` and the TS reads and writes of O1; Optional on any kind and
  `coerce(rt, …)` narrowing (its §4.2, O2); the required-input check in `start` (its §4.3, O3). References to
  it say "optional-props §N".
- **Origin:** the owner's decisions of 2026-12-02. §4.2 also answers OQ-R5 of
  `2026-12-02-rerun-determinism.md`: scripts get `fromContext`.
- **Verified against:** coredcc master `2aadbec` (v1–v4) and `33ebb4a` (review 4); §4.4 against `c6c9555`. A2
  has since moved many lines, so O5 starts by checking every reference again. Paths without a prefix are under
  `source/coredcc/`.

## 1. Problem

- **Script commands can't take Pointers,** or say "the active object" (`bind/foreign_command.cc:297-338`), and
  their inputs are untyped (`commandInput`, `bind/ts/index.ts:228-230`).

## 2. Decisions (owner, 2026-12-02)

- **Script commands get Pointer inputs and context-bound (`fromContext`) inputs,** type-checked in TS.
- The rest of the owner's decisions, which this plan builds on, are in optional-props §2.

## 3. What exists today

### 3.1 Script inputs, and the precedents for input specs

- `scriptProp` accepts Bool, Int, Float, String and Vec2-4 defaults only (`bind/foreign_command.cc:311-334`);
  `CommandSpec.inputs` is `Record<string, Writable>` (`bind/ts/index.ts:292`, `:427-429`).
- **Existing spec helpers,** small classes recognized by `instanceof` or shape: `payload`, `enumParam`,
  `pointerParam` (`bind/ts/graph.ts:156-189`), and tool settings' `{keys}` (`bind/ts/tool.ts:248-261`).

### 3.2 Context and type checking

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

### 4.1 Script input specs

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
    active: fromContext('scene.objects.active'),      // §4.2
  },
  outputs: {made: optional(pointer('coredcc.SceneObject'))},
}, Nudge)
```

- **Helpers, each a small class as `payload` and `pointerParam` are** (`bind/ts/graph.ts:156-189`):
  - `pointer(target)` → `PointerInput`: a required Pointer input to the struct named `target`.
  - `optional(x)` → `OptionalInput`: `x` is a `PointerInput`, a kind name (`'Bool' | 'Int' | 'Float' |
    'String' | 'Vec2' | 'Vec3' | 'Vec4'`, what `scriptProp` takes), or a spec of A2's kinds (§4.4). It has no
    default (optional-props §4.2).
  - `required(kind)` → `RequiredInput`: a required value input of that kind, with no default.
  - `fromContext(path, {required?, optional?})` → `ContextInput` (§4.2). Inputs only.
- **C++ facades** beside `commandDefInput` (`bind/foreign_command.cc:340-349`): `commandDefPointerInput`,
  `commandDefOptionalInput` (also for outputs) and `commandDefContextInput`. An unknown target struct is
  NotFound at define time, with suggestions.
- **Reading:** `commandInput` gives `undefined` for an unset Optional; typed reading is §4.3.

### 4.2 `fromContext`

**One mechanism, for C++ and for scripts.** This plan owns it. The re-run plan's drift hash then hashes its
captures, as that plan's §4.3 already lists (OQ-O8).

- **C++:** `PropertyDef::pointerProp("object", target).fromContext("scene.objects.active")`. Registration
  checks only the path's syntax. There is no root to check it against: roots are each Context's own, and the
  Document registers its commands before its root (§3.2). The capture checks the type (below).
- **`validate()` refuses** `fromContext` on a Collection input, and an explicit default on a `fromContext`
  input, which would otherwise stand in when nothing can be captured.
- **Only command inputs take `fromContext`:** `CommandDef::output`, `ApiStruct::add`, `ToolDef::setting` and
  node-type params refuse a def that has it.
- **No `fromContext` on an input whose source depends on the caller,** and none on a def shared with, or copied
  from, a public non-interactive command (owner, OQ-O17). The transform gizmo is the case that showed it: its
  tool is chosen per gizmo (`addGizmo(..., settingsOf)`, `bind/tool_facades.cc:418-429`), so no one path names
  its settings, and the inputs' def, `elementsDef` (`tool/elements.cc:468-507`), also builds the public
  `core.element.applyDelta`, which scripts would then run with the transform tool's UI setting.
  `core.element.applyDelta` and `dragDelta` keep explicit `domain` and `symmetry`.
- **Scripts:** `fromContext(path)` names no struct. `commandDefContextInput` resolves the path's *definition*
  at define time from `ctx`'s root type. `StaticResolver` widens to subtypes, which a script object type would
  make ambiguous (§3.2), so `StaticTarget` gains the *declared* target of the member or collection the path
  ended in, and the collection a trailing `.active` went through:
  - **a Pointer member** (`scene.activeObject`): the input's target is the member's declared target, Optional
    if the member is;
  - **`.active` of a collection** (`scene.objects.active`): the target is the collection's `itemStruct`,
    Optional if its `activeMember` is, or if it has none;
  - **a value member:** see "Value members" below;
  - **a Pointer member with `refine` and `candidates` but no `target`** (`api/struct.h:57-62`,
    `api/static_resolve.cc:155-162`): the single candidate if there is one, else refused. Nothing in `source/`
    has one today;
  - **the definition is the declared struct's own member,** or, for a member only subtypes have
    (`transform.location` exists only on TransformChannels' subtypes, `trs.cc:145`), the one those subtypes
    agree on. An override in a subtype may narrow a Pointer's target (optional-props §4.2), and the capture
    checks the real target with `isA` anyway, so a narrower override is no ambiguity. Define-time checks see
    the subtypes registered by then; one registered later that disagrees fails at capture. Members of the same name that differ in kind, unit, numeric meta or items (the
    path crossed a struct whose subtypes declare it differently; graph socket structs declare `value` per type,
    `graph/api.cc:346`) are refused at define time, naming them. `PropertyDef::sameAs` isn't used for this,
    since it also compares `uiName` and the description (`props/def.cc:382-391`).
  - **a static resolution that comes back `unknown`** (an unregistered struct, a dynamic enum key): refused at
    define time.
  - **a path into a value** (A2's `ResolvedPath::Kind::Inside`: `ramp.stops[2].position`, a list's `.length`):
    refused at define time for scripts, and at capture for C++. An index is a place, not an identity (A2 §3.7),
    a step past the end would fail the run rather than capture nothing, and the capture's checks are against
    the member's def, not the item's or field's. A whole List or struct-value member may be captured (§4.4).
  - `{required: true}` overrides the derived Optional. Most commands will want it: "nudge the active object"
    can't run without one (OQ-O4). `{optional: true}` makes an Optional input from a non-Optional member.
- **Captured in `start`,** after `conformInputs`, before the required check and the `canRun` slot, under a
  `SlotScope`: a script getter could otherwise start a nested run, since `refuseNested` checks only
  `running() || slotDepth_` (`command/executor/executor.cc:80-84`). So `canRun` can look at what was captured,
  and a required input with nothing to capture makes `canRun` answer no.
  - **Only when the run didn't give the input, and once.** The bag gets a per-entry `captured` flag. `setAt`
    and `reset` clear it; `conformInputs` copies it, for entries that are unset but captured too (today it
    skips unset entries, `executor.cc:33-35`, so an Optional input that captured nothing would be captured
    again on a re-run). A capture that finds nothing for an Optional input leaves it unset but captured.
    `rerunLast` copies the bag (`bind/run_facades.cc:343`), so it keeps captures; `rerunHead` keeps them only
    for a bag built from `head->inputs()`. C++ callers and tests that pass a fresh `newInputs()` capture again
    (`tests/command/test_command_evaluating.cc:83`).
  - **A re-run captures again only when asked, by name** (owner, OQ-O18): `rerunLast(inputs, {recapture:
    ['active']})` in TS, and a `recapture` list on the C++ `rerunHead`. Each named entry is reset (value and
    flag) before the run, so `start` captures it from the context of now. A redo panel offers "use the current
    active object" through this. A name that isn't a `fromContext` input is InvalidArgument. Invocation text
    needs nothing: it describes fresh runs, which always capture an input they don't give.
  - **An explicit `null` means what it means on any input** (optional-props §4.1): on an Optional input it is
    optional-props' "given as unset" state (its §4.2), which `start` doesn't capture, and on a required one it
    is refused (optional-props §5 item 1). v4 had made it mean "capture again", which overloaded a value with
    an action and contradicted optional-props.
  - **`recapture` and a given value for the same name** is InvalidArgument. A recapture reads the context after
    `rerunHead` has undone the head, not the one a redo panel showed before; `docs/script-hosts.md` says so.
    `rerunHead`'s pre-check skips the entries it will capture (optional-props §4.3).
  - **`lastCommand()`** also returns `captured: string[]` when some input was captured, so a host that repeats
    a command with `lastCommand().inputs` can leave the captured ones out rather than pass stale values as given
    (`bind/ts/run.ts:154-156`). The key is left out when nothing was captured, so the `deepEqual` checks of
    `tests/wasm/ui.test.ts:348` and `:682` hold.
  - **The record says which inputs were captured,** through the flag on its inputs bag, so the re-run plan's C2
    can hash the captured values (its §4.3) without a hook of its own.
  - **The path resolves from the context root,** not the prefix, which isn't known at define time (OQ-O5).
  - `resolve` then `getValue` give the canonical `StableRef` (`api/resolve.cc:600-601`). Its type is checked
    with `ApiRegistry::isA`, as `coercePointer` does (`command/literal.cc:272-279`), since `coerce` alone compares
    exactly (`props/def.cc:747`).
  - **"Nothing there" is told apart from "no such path".** NotFound is also what a missing member, collection
    key or enum key gives (`api/struct.cc:205-211`, `resolve.cc:228`), so a typo, or a Context whose root has
    no `scene`, would otherwise run an Optional input with `Undefined` every time.
    - **The path is checked statically against the Context root's type** at the first capture under that root
      type, and the result is kept per input and root type. A member that no struct in the path's family has
      (a typo), or a root without the first step, fails the run, naming the path and the root type. The static
      resolver accepts a path that fits any subtype, so this catches typos, not members that only some
      subtypes have.
    - **At run time, an empty step captures nothing:** walking through an empty Pointer member, `.active` with
      no active item, an `Undefined` trailing member (`api/resolve.cc:613-617`), or a member that the struct
      met at run time lacks though a subtype has it (`scene.objects.active.radius` when the active object is a
      plain `coredcc.Object`). The resolver says which step failed and why: `walkPath`'s branches tell an unknown
      member from a null pointer, and `.active` with nothing active from a missing key by `sub.kind`, so the
      reason is computed there.
    - **A missing collection key or an index past the end fails the run.** Collections with a `staticItem`,
      such as `toolSettings` (`tool/settings.cc:227-232`), catch a wrong key statically; others
      (`scene.objects["Nope"]`, the test app's `items["nope"]`) only at run time.
    - A script getter that fails during the capture may leave a sticky error; the capture collects it right
      after resolving, so it fails the run rather than reading as "nothing there".
    - Nothing captured: required, the run is refused, naming the path; Optional, it runs with `Undefined`.
      **Any other error,** a wrong type included, fails the run. A capture marks the input as set, as the
      re-run plan's §4.3 asks.
- **Value members** (OQ-O9, decided 2026-12-02): `fromContext('scene.frame')`,
  `fromContext('toolSettings["core.tool.stroke"].radius')`, a component, an enum or flags member.
  - **What a path may end in:** for a Pointer input, a Pointer member, `.active`, or a collection item
    (`scene.objects["Cube"]`, `scene.objects[0]`), which captures that item's ref. For a value input: a value
    member, A2's three kinds included (§4.4); a component (`location[1]`),
    which gives a Float with the member's numeric meta; an enum key (`flags[HIDE]`, an EnumKey, not the
    StringKey `flags["HIDE"]`), which gives a Bool; a collection's `.length`, which gives an Int. Not a path
    into a list or struct value (above).
  - **Scripts derive the input's def from the member:** kind, subtype, unit and display unit, hard and soft
    range, step and precision, enum or flags items, max length, and Optional. This is also how a script gets an
    Enum or Flags input, which `scriptProp` can't make (`bind/foreign_command.cc:311-334`).
  - **The copy drops the member's dynamic hook.** A bag calls the hook with the bag as the owner
    (`props/bag.cc:44-48`), while a member's hook expects its struct: the test app's `level` hook casts the owner
    to its `Data` (`testapp/host.cc:203-207`). So a dynamic Enum or Flags member, whose items depend on
    the owner, is refused at define time, and a dynamic numeric member keeps its kind and unit but not its hard
    range.
  - **C++ commands declare the input,** and the capture checks it against the member, as for Pointers.
  - **At capture,** with the member's effective def (`effectiveDef(ctx, rp)`, as `getMeta` uses it: the struct
    instance is at hand, so its hook is safe to call there; only the bag's copy of a def drops hooks): the kind
    must be equal (Float for a component), and the unit family too; Enum and Flags values map by key, which
    catches two item lists that drifted apart, and a key the input's items lack fails the run, naming it. So a C++
    input bound to a dynamic Enum or Flags member, such as the test app's `focus` (`testapp/host.cc:342-346`),
    works while the member's keys are among the input's, and fails clearly when not.
    Then `coerce` runs, and the result must equal the value read, with refs compared by handle, since narrowing
    rewrites a ref's type. If it doesn't, the run fails, naming the path.
    `coerce` would otherwise clamp to the hard range (`props/def.cc:677`, `:691`, `:722`), broadcast a scalar
    into a vector (`:707-714`), or ignore units.
  - **Not Optional means required,** as for Pointers: nothing captured refuses the run. With no default
    allowed (`validate()` above), `location=(0,0,0)` can't quietly stand in when nothing is active.
  - **Precedence:** given, then captured, then nothing. `fromContext` inputs are never remembered (below).
  - **First users:** the stroke tool's seven settings, copied into `core.stroke.apply` today
    (`tool/stroke_tool.cc:187-193`, the inputs restated at `tool/stroke_command.cc:288-299`), and `scene.frame`
    for keyframe commands to come. The stroke tool reads one fixed tool (`stroke_tool.cc:132`), and
    `core.stroke.apply` has one def with no public non-interactive twin. v4 also named the transform gizmo,
    which OQ-O17 rules out (above).
  - **What converting the stroke tool takes** (O6):
    - its copy loop goes, and the seven inputs become `fromContext('toolSettings["core.tool.stroke"].<name>')`;
      `spacing` and `radius` lose their explicit defaults (`stroke_command.cc:292-297`), as `validate()` asks;
    - the capture reads the Context root's datapath, where the tool read `ToolSettingsStore` directly, so every
      host root and the test fixtures' (`tests/tool/tool_fixture.h:26-37`, `tests/scene/scene_doc.h:222`) need
      `ToolSettingsStore::addCollectionTo`. A root without it fails the stroke with a message that says so,
      from the static check above;
    - a script that begins `core.stroke.apply` itself and leaves a setting out now gets the stroke tool's
      setting, not a default. `docs/script-hosts.md` says so.
    - Neither user re-runs: `core.stroke.apply` is Interactive, and interactive commands are never re-run
      (`executor.cc:367-372`, `:539-544`, `run_facades.cc:309`). The re-run tests keep using test commands.
- **LastUsedStore:** `fromContext` inputs aren't storable, whether given or captured: a remembered value would
  be applied as given (`command/last_used.cc:112-121`) and stop the capture on every later run. So `storable()`
  (`:16`) returns false for them, which also keeps them out of `commandDefaults` (`:322`). A2 already changed
  `storable()` (it uses `holdsPointer()`, and refuses the three kinds); this adds one clause to it. An old
  preferences line for an input that has become `fromContext` is dropped by `put`, not applied.
- **Cost:** one `resolve` per `fromContext` input per `start`, so per `canRun` too. A whole List member is read,
  coerced and compared each time: about 1.4 ms for a conforming list of 100,000 items (A2's V7), per button per
  poll, which `docs/script-hosts.md` states as a limit. Otherwise it costs about a short `get`, or one
  JS call for a script object's member. `invocationChecksRun` polls `canInvoke` for every button
  (`bind/run_facades.cc:216-244`), so an expensive computed member multiplies. No cache; one keyed on the
  ChangeBus epoch can come if a profile asks.
- **Sub-commands** capture in their own `start`, so again each time the parent's exec re-runs, in the context
  of then: such a capture doesn't act on what it first acted on. The drift check warns (re-run plan §4.3,
  OQ-R6). A parent that needs the first target passes its own captured input down.

### 4.3 Type checking

- **gen-paths** (`bind/ts/gen_paths.ts:74-90`) adds `'Required'` and a `$context` path to `Prop` for inputs.
  `InputsOf` makes required inputs non-optional keys; `fromContext` inputs stay optional, since the context
  fills them. `Typed.run` takes `inputs?` (`bind/ts/typed.ts:201-210`), so `doc.run(id)` would still compile:
  its `inputs` becomes a rest parameter that is required when the command has a required input. `canRun` keeps
  `inputs?`, since "no, it needs X" is its answer. `WritableOf` leaves `null` out for every required input,
  `fromContext` ones included (§4.2). `rerunLast`'s `recapture` is typed as the command's `fromContext` input
  names.
- **A Pointer's type is its target's family.** gen-paths types a Pointer member's target as the union of the
  struct and its subtypes (`AnyX`, `bind/ts/gen_paths.ts:67-71`, `:81`), while `Structs['coredcc.SceneObject']`
  is the base interface alone. In tsc 5.9.3 `RefOf<AnySceneObject>` isn't assignable to
  `RefOf<Structs['coredcc.SceneObject']>`, so v4's `pointer('coredcc.SceneObject')` refused a real ref. gen-paths
  emits a family map, `StructFamilies[name] = AnyX`, and `pointer<T>` and `fromContext` type their values as
  `RefOf<StructFamilies[T]>` (checked in tsc 5.9.3 in review 5). The factory takes it as a third type parameter,
  `inputSpecs<Root, Structs, StructFamilies>()`, since the family can't be derived from `Structs`. A tsc test
  passes the ref of an active object, narrowed from `get('scene.activeObject')`'s `| undefined`, to a
  `pointer('coredcc.SceneObject')` input through the spec's `run`.
- **`.active`'s Optional needs its own walk.** `At<Root, 'scene.objects.active'>` is the family union, the same as
  `scene.objects["Cube"]`: `Items` drops the collection's flags. A `ContextAt<Root, P>` keeps the last
  collection's `'Active'`/`'ActiveOptional'`, and `fromContext`'s type uses it.
- **`Typed` gains `rerunLast(id, inputs?, {recapture?})`,** whose `recapture` is typed as that command's
  `fromContext` input names.
- **gen-paths emits `'ActiveOptional'` as well as `'Active'`** for a collection whose `activeMember` is
  Optional, or which has none. Today it emits only `'Active'` (`bind/ts/gen_paths.ts:86`), which can't say
  whether `.active` adds `| undefined`, and `Items` tests `'Active' extends T['$is']` (`bind/ts/typed.ts:153`),
  so `'Active'` must stay.
- **Typed spec helpers** need the root's type. TS can't infer one type argument and take another explicitly, so
  they come from a factory, as `typed<Root, Commands>(ctx)` does:

  ```ts
  const {fromContext} = inputSpecs<Root, Structs>()
  const spec = commandSpec({id: 'my.nudge', inputs: {a: fromContext('scene.objects.active', {required: true})}})
  // in exec: const {a} = inputsOf(ctx, spec)  -> RefOf<StructFamilies['coredcc.SceneObject']>
  ```

  - `commandSpec` is an identity function with a `const` type parameter, so the literal types survive. That
    makes defaults literal types too (`3`, `'abc'`, `readonly [1, 2, 3]`), which `SpecValue` widens: to `Int`,
    `string`, `boolean`, and a `number` tuple of the same length.
  - `fromContext<const P extends string>(path: PathArg<Root, P>, ...)` reuses `PathArg`'s error text
    (`bind/ts/typed.ts:178-182`), and refuses a path that `At` reports as going into a value. Its type comes
    from `At<Root, P>`: `RefOf<family>`, plus `| undefined` when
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
  (`bind/ts/gen_paths.ts:4-5`). A keyed collection's items type as the union of every item struct, so
  `toolSettings["core.tool.stroke"].strength` compiles if any tool has a `strength`; the static check at capture
  (§4.2) catches it at run time.

### 4.4 Script inputs of A2's three kinds

A2 leaves script-defined inputs of List, Struct and Bytes to this plan (A2 §3.6, §8). Today a script takes and
returns them only through inputs that C++ defines (the test app's `testapp.echo`).

- **Spec helpers,** each a small class like the others. Their names don't clash with A2's value maker `list(x)`:
  - `listOf(item, {min?, max?, default?})` → a List input whose item def is `item`: a kind name,
    `pointer(target)` (made Optional, as optional-props §4.5 asks), or another spec; the count range and the
    default (`[]` among them) are optional. `listOf(optional('Int'))` is refused with a message: only a Pointer
    item can be absent;
  - `structOf({field: spec, ...}, {default?})` → a struct-value input. Each field is a default value,
    `required(kind)`, `optional(x)` or a nested spec, so each field's rule (optional-props §4.5) is written where
    the field is. A `pointer(target)` field is made Optional, as in a list;
  - `bytes({maxSize?, format?, default?})` → a Bytes input.
  - **`listOf(pointer(...))` and a Pointer field need A2's P1,** which is pushed with optional-props' O3. That
    part of O5 lands after them.
  - Each can be wrapped in `optional(...)`, and without a default the input is required, as for the others.
    As outputs they follow optional-props' output rule: required unless Optional or defaulted.
  - `{required: true, optional: true}` together on a `fromContext` input is refused at define time.
  - A `fromContext` struct-value input derived from a member inherits its fields' defs, so fields without an
    explicit default are required when a caller gives a partial struct (optional-props §4.5).
- **`scriptProp` stays as it is.** It is shared with transform channels (`foreign_transform.cc:39`, `:73`) and
  node-type params (`graph_facades.cc:47`), which no plan gives these kinds. Command inputs get their own path,
  `commandDefValueInput`, which takes a default of the three kinds.
- **A default value means what the same value means when written** (A2 §3.6), since it goes through `fromJs`
  first (`core.ts:503-520`):
  - an array of 2, 3, 4 or 16 numbers or booleans is a vector or a Mat4 default, as today;
  - any other array, or `list(x)` at any length, is a List. Its items are Floats if they are numbers (an Int
    item is asked for with `listOf('Int', {default})`, so `[0, 0, 0, 0, 0]` doesn't make an input that later
    refuses 0.5), and Strings or Bools if they are all those. An array of strings is a List of Strings, the
    break A2's question 4 accepted;
  - a plain object is a struct value whose fields are inferred the same way, **each with the given value as its
    explicit default**, so a caller may leave any of them out; `{}` is refused;
  - a `Uint8Array` is Bytes;
  - anything else, an empty array included, is refused at define time with a message that names `listOf` or
    `structOf`.
- **`SpecValue`** follows the same rules: a tuple of 2, 3, 4 or 16 numbers or booleans is a vector or a Mat4, any
  other array widens to its item type's array (`number[]`, not the 5-tuple a `const` type parameter keeps), a
  plain object to its fields' widened types, a `Uint8Array` stays one, and a `ListValue` from `list(x)` is an
  array of its items' type.
- **`fromContext` of a whole List or struct-value member** derives the input's def by sharing the member's item
  and field defs (A2 §3.2 shares them anyway) and copying the count range. Enum and Flags items inside are then
  the same items, so the capture's check by key holds at every depth.
- **Reading:** `commandInput` gives what `toJs` gives (A2 §3.6), and `inputsOf` types it from the spec.

## 5. Edge cases

Beyond those §4 already answers (`.active` with nothing active, component writes, sub-command captures). The
numbers are this plan's; the joint plan numbered them 1, 2, 6 and 7.

1. **An explicit `null` on a `fromContext` input** is given as unset on an Optional input, which is then not
   captured, and refused on a required one (§4.2). Capturing again is `rerunLast`'s `recapture` option.
2. **A document whose root isn't the one the command was defined against:** the path is resolved again at
   capture, and a wrong struct type fails the run rather than storing `Undefined`.
3. **Binding the member that exec edits** is wrong: the test app's `AddCount` and `Weigh` read the member they
   change, for their undo (`apps/testapp/src/backend/methods.ts:40-62`). `docs/script-hosts.md` says so.
4. **A sub-command bound to runtime-owner state** (tool settings, a frame written with NoUndo) captures again
   whenever its parent re-runs, and that state isn't undone, so the drift check warns on redo.

## 6. Stages

| Stage | What | Tests |
|---|---|---|
| O5 | First, every line reference checked again. §4.1, §4.3 without `fromContext`, §4.4 without `fromContext`: the spec helpers, `commandDefValueInput` and its defaults of the three kinds, gen-paths' family map, the factory's third type parameter, `Typed.rerunLast`. `listOf(pointer(...))` and Pointer fields after A2's P1 | `pointer('coredcc.SceneObject')` given the narrowed ref of the active object runs, and compiles (tsc); a `required('Int')` script input: `canRun` is no without it; an Optional one reads `undefined`; `listOf`, `structOf` with a required, an optional and a defaulted field, and `bytes()`: each defined, run and read back; a struct input without its required field: `canRun` is no, naming it; defaults `[1, 2, 3]` (a Vec3), `[true, false]` (a Vec2), sixteen numbers (a Mat4), `[0, 0, 0, 0, 0]` (a List of Floats that takes 0.5), `['a', 'b']`, and `{x: 1}` given `{}`; an empty array default and `{}` are refused, and `listOf('Int', {default: []})` works; `listOf(optional('Int'))` is refused; a transform channel and a node param still refuse a list default; type tests for `InputsOf`, `inputsOf` and widened defaults; a bad struct name or path doesn't compile |
| O6 | §4.2 and §4.4's `fromContext`: for C++ and scripts, declared targets in `StaticResolver`, the static check per root type, the resolver's reason for a NotFound, the `captured` flag, `recapture`, refusals on outputs, members, tool settings and node params, typed `fromContext` with `ContextAt`, metadata and catalog `fromContext`; the stroke tool converted, with the inventory's golden file and `docs/optional-audit.md` updated for `spacing` and `radius` | Captured when not given, an explicit input wins; one target for `scene.objects.active` after a script object type, and with an override that narrows a target; a wrong-type capture fails the run; a misspelled member and a root without `scene` fail the run, naming the path, for Optional inputs too; a member only a script subtype has captures nothing while a plain object is active; `scene.objects["Nope"]` fails the run, and `toolSettings["typo"]` fails statically; a getter that throws during a capture fails the run; `rerunLast` doesn't capture again, and does for the names in `recapture`; an Optional input that captured nothing isn't captured again by `rerunLast`; explicit `null` on a required `fromContext` input is refused, and on an Optional one runs with `Undefined` while something is active; `rerunHead` with `recapture` of a required input passes its pre-check and captures; `recapture` with a given value for the same name is refused; a getter that starts a run during a capture is refused; nothing active: required refuses, Optional runs with `Undefined`; paths whose members differ in kind refused at define time, and so are `unknown` resolutions and paths into a value; a captured value input isn't remembered, and a second fresh run captures again; `location[1]` and `flags[HIDE]` capture; a whole List member captures; a capture that would clamp, broadcast Float into a Vec or change kind fails the run; an Enum captured by key into an input whose items number differently, and a key the input lacks fails the run; the test app's `focus` captures a hook-added item; a dynamic numeric member derives without its hook, and a dynamic Enum member is refused for scripts; `fromContext` on an output is refused; `lastCommand()` lists the captured inputs, and has no `captured` key when there were none; the stroke tool strokes with its settings captured, a setting changed before a press is the one captured, and a root without `toolSettings` fails with a clear message |

O5 can start after O2, but its refusal tests need O3. O6 needs O3's required check. O1–O3 are in
optional-props §6.

## 7. Claims this design depends on

Numbered as in the joint plan, so the review records' references hold. Claims 1–7 and 9 are in optional-props
§7; claim 7 is in both.

7. `canRun` goes through `start`, so capture and the required check there make `canRun` answer for them.
8. `StaticResolver`, extended to report declared targets and the collection behind `.active`, names one
   definition for the paths scripts use, whatever subtypes are registered, or refuses (no single candidate).
10. One `resolve` per `fromContext` input per `canRun` is cheap enough for graying out buttons.
11. TypeScript 5.9 keeps literal types through a `const` type parameter, and `At` can type every path the
    runtime accepts as a literal.
12. (v5) The resolver can say which step of a path failed and whether it was an empty Pointer, `.active` or a
    member the run-time struct lacks, so a capture tells "nothing there" from "no such path".
13. (v5, v6) A static check of a path against a root struct type finds every member that no struct in the
    path's family has, so typos are caught; members only some subtypes have, and keys of collections without a
    `staticItem`, are left to run time.
14. (v5) `RefOf<StructFamilies[T]>` accepts every ref that `get` gives for a member targeting `T`, in tsc 5.9.

## 8. Decisions on the open questions

OQ-O1 to OQ-O3 and OQ-O10 to OQ-O12 are in optional-props §8.

- **OQ-O4 (decided 2026-12-02):** a script's `fromContext` takes Optional from the member, and
  `{required: true}` overrides it.
- **OQ-O5 (decided 2026-12-02):** `fromContext` paths resolve from the context root.
- **OQ-O6 (decided 2026-12-02):** typed spec helpers come from a factory, `inputSpecs<Root, Structs>()`.
- **OQ-O7 (decided 2026-12-02):** path.ux's `valid-datapath` ESLint rule isn't ported for now.
- **OQ-O8 (decided 2026-12-02):** this plan's O6 owns `fromContext`. The re-run plan's C2 only hashes its
  captures, and its OQ-R5 points here.
- **OQ-O9 (decided 2026-12-02):** yes, for value members too, with the rules of §4.2 ("Value members"). The
  stroke tool's settings are the first users (the gizmo was dropped by OQ-O17).
- **OQ-O17 (decided 2026-12-05):** the transform gizmo isn't a first user. It keeps passing `domain` and
  `symmetry`, and no `fromContext` goes on an input whose source depends on the caller or on a def shared with a
  public non-interactive command (§4.2). A second fresh-context review checked this against the code: no path
  names the gizmo's tool's settings, scripts begin `dragDelta` outside any gizmo, and interactive commands are
  never re-run, so `fromContext` would gain nothing there.
- **OQ-O18 (decided 2026-12-05):** a re-run captures again only for the inputs named in its `recapture` option.
  An explicit `null` keeps its meaning from optional-props, which v4 had overloaded with "capture again".

## 9. Pressure test record

Reviews 1–3 read the joint plan. Each record here keeps the findings about script inputs, `fromContext` and TS
typing; those about O1–O3, and how each review's findings were checked (all were accepted), are in
optional-props §9.

### Review 1 (2026-12-02, of v1; fresh-context agent; read the code, no experiments)

- **Held:** `canRun` goes through `start`; captures are cheap; the TS types are expressible.
- **Broke, and v2's answers:**
  - **B3:** `StaticResolver` widens to subtypes, so script object types made `.active` ambiguous. → Declared
    targets.
  - **B4:** no root exists when C++ commands register. → The type is checked at capture.
  - Also: re-captures; where explicit `null` is refused; TS literal defaults and
    `run(id)`.

### Review 2 (2026-12-02, of v2; fresh-context agent; read the code, ran tsc experiments)

- **Held:** `.active` uses `itemStruct` (`api/static_resolve.cc:254`); `SpecValue` and the rest-parameter
  typing compile; `rerunLast` copies the bag, and undo and redo never call `start`.
- **Broke, and v3's answers:**
  - **A (blocking):** `pointer('coredcc.SceneObject')` refused every real object. → Narrowing in optional-props
    §4.2 (O2), with that exact call as an O5 test.
  - **Captures ran script getters outside a `SlotScope`.** → Under one (§4.2).
  - **An empty trailing Pointer member reads `Undefined`, not NotFound.** → Both mean nothing captured.
  - **The `captured` flag's rules** (`setAt`, `reset`, `rerunHead`'s fresh bags, explicit `null` in
    `rerunLast`). → Stated (§4.2).
  - **TS:** no `activeMember` Optional in gen-paths; `canRun` should keep `inputs?`; boolean literals; `null`
    in required inputs' writable types. → §4.3.
  - **Minor:** a sub-command's capture repeats on each re-run of its parent. → §4.2.

**After review 2,** the owner decided OQ-O5 and OQ-O8 (and OQ-O1 and OQ-O3 in optional-props). A fresh agent
investigated OQ-O9 (value members, read the code only), and the owner accepted its rules. None of these changes
has been reviewed.

### Review 3 (2026-12-02, of v3 with the owner's decisions; fresh-context agent; read the code, ran tsc experiments)

- **Held:** claims 7, 10 and 11 (tsc 5.9.3: `x === null` on `T | undefined` compiles, a `const` type
  parameter keeps `readonly [1,2,3]`, a conditional rest parameter refuses `run('a')` with a required key); roots
  and `refuseNested` for captures.
- **Broke, and v4's answers:**
  - **TS:** `'ActiveOptional'` alone broke `Items`; `null` must stay for `fromContext` inputs; no helper made a
    required script value input. → Both flags, the exception, `required(kind)` (§4.1, §4.3).
  - **Minor:** `refine`/`candidates` members (§4.2, claim 8); the `domain` attribution (§4.2).

### Review 4 (2026-12-04, of v4 at master `33ebb4a`; fresh-context agent; read the code, ran one tsc 5.9.3 experiment)

The reviewer was told that A2's V0–V5 land before O1 (owner, 2026-12-04). The coordinator checked finding 2
(`tool/elements.cc:504-505`, `bind/tool_facades.cc:418-429`) and finding 8 (`tool/settings.cc`). The answers
below are v5's. The two marked **owner** were decided on 2026-12-05: finding 2 as proposed (OQ-O17, after a
second review of it), and finding 4 differently (OQ-O18: a `recapture` option, and `null` keeps its meaning).
- **Held:**
  - claim 7: every run path reaches `start`;
  - the `SlotScope` is needed (`refuseNested` checks only `running() || slotDepth_`);
  - StaticResolver widens to subtypes, and `.active` needs the "declared target" field;
  - the Document registers its commands before its root;
  - OQ-O5 (a leading `/`);
  - a read through a null pointer, or of an empty trailing Pointer, behaves as §4.2 says;
  - LastUsedStore drops an old preferences line for an input that becomes `fromContext`;
  - `rerunLast` copies the head's bag;
  - no `refine`/`candidates` pointers exist in `source/` or UberTopo;
  - gen-paths and `Items`;
  - `scriptProp`'s kinds;
  - the first users exist as described;
  - claim 10 (cost);
  - re-run C2 can hash the captures.
- **Broke:**
  1. **"NotFound captures nothing" can't tell a wrong path from an empty context** (§4.2, §5.2). A missing
     member, collection key or enum key is NotFound too (`api/struct.cc:205-211`, `resolve.cc:228`). So a typo,
     or a Context whose root has no `scene`, runs an Optional input with `Undefined` silently. That contradicts
     §5.2. → At capture, tell "a missing member, key or root" apart from "a null pointer, or nothing active", and
     fail the run on the first. For example, resolve statically against the root's type on the first capture,
     and cache that per root type.
  2. **The transform gizmo is the wrong first user.**
     - The gizmo reads `domain` and `symmetry` from its own tool, which scripts choose with
       `addGizmo(..., settingsOf)` (`bind/tool_facades.cc:418-429`). A capture from
       `toolSettings["core.tool.transform"]` would ignore that tool.
     - The input is in `elementsDef`, which also builds the public `core.element.applyDelta`
       (`tool/elements.cc:504-505`).
     - → **owner:** drop the gizmo as a first user (it keeps passing both inputs), or bind the drag-only command
       to a path for the gizmo's own tool. Either way, never put `fromContext` on `elementsDef`.
  3. **Typed `pointer('coredcc.SceneObject')` doesn't accept real refs.** gen-paths types a Pointer's target as
     the family union `AnyX`. In tsc 5.9.3, `RefOf<AnySceneObject>` isn't assignable to
     `RefOf<Structs['coredcc.SceneObject']>`, so the O5 test doesn't compile. → gen-paths emits a family map,
     `pointer<T>` uses `RefOf<family>`, and a tsc test covers it.
  4. **An explicit `null` or `""` on a required `fromContext` input.** This plan says it means "capture again",
     but optional-props §5.1 and its O3 `bagFor` test refuse it. Invocations go through `setAt`.
     - → **owner:** `PropertyBag::setAt` treats `Undefined` on a `fromContext` def as "clear the value and the
       captured flag", for every caller.
     - → Amend optional-props §5.1 and its test to exempt `fromContext` inputs.
  5. **Refusing members that disagree on target conflicts with optional-props §4.2,** which lets an override
     narrow its target. → Use the declared struct's own member, and refuse only on a difference in kind, unit
     or items.
  6. **The O6 test's `flags["HIDE"]` is a StringKey.** → It should be `flags[HIDE]`.
  7. **`conformInputs` skips unset entries** (`executor.cc:33-35`). An Optional input that captured nothing is
     unset, so it is dropped on a re-run and captured again. → `conformInputs` copies unset entries that have
     the captured flag.
  8. **`ToolSettingsStore::get` returns a value for every declared setting,** so the stroke tool always passes
     all seven. Optional-props' "explicit defaults until O6" are then unneeded transition code. → Drop them.
- **A2 landing first:**
  - **No script form for List, Struct or Bytes inputs**, although A2 §3.6 and §8 defer them here.
    - After A2, `scriptProp` refuses those defaults.
    - `SpecValue` types `[1,2,3,4,5]` as a 5-tuple while the runtime makes a List.
    - Per-field required, optional or default needs nested specs.
    - A2 already uses the name `list(x)`.
    - → `listOf(spec)`, `structOf({...})`, `bytes()`, with `scriptProp` rules and `SpecValue` shapes for each.
  - **`fromContext` paths into a value** (`ramp.stops[2].position`, `.length`):
    - the capture checks against the list member's def;
    - a step past the end is OutOfRange, which fails the run;
    - an index is "a place, not an identity" (A2 §3.7).
    - → Refuse these paths, at define time for scripts and at capture for C++, and in `At`-based typing too.
  - **Deriving a def from a List or Struct member** must copy the item and field defs and the count range. Enum
    values inside a list or struct are compared by key with a `sameAs`-like check.
  - **After P1,** narrowing rewrites each ref's type, so "the coerced value equals the value read" fails for a
    list of pointers. → Compare refs by handle.
  - **`storable()` becomes A2's `holdsPointer()`.** → Rebase onto it.
- **Other gaps, with proposed answers:**
  - **Static resolution can come back `unknown`.** → Refuse the define.
  - **`.fromContext` on an output, a struct member, a tool setting or a graph param.** → `CommandDef::output`,
    `ApiStruct::add`, `ToolDef::setting` and node params refuse it.
  - **O6 is missing three things:** converting the stroke tool, the metadata and catalog `fromContext` field,
    and a hook for C2.
  - **`captured` in `lastCommand()` breaks the `deepEqual` checks** at `tests/wasm/ui.test.ts:348` and `:682`.
    → Return it only when non-empty.
  - **Scripts can't make an Optional value `fromContext` input from a non-Optional member.**
  - **C++ dynamic Enum or Flags members** can't be mapped by key with the static def.
  - **Keyed collection items type as a union in TS,** so a bad key doesn't fail to compile there.

### Review 5 (2026-12-05, of v5 at master `a0f436d`; fresh-context agent; read the code, ran tsc 5.9.3 experiments)

The reviewer read §1–§8 before the earlier records. All findings were accepted; v6's answers follow each. B1 and
B2 were found by the optional-props plan's review 5 too, and its answers are there (its §4.2 and §4.3).
- **Held:** claims 7, 11 and 14 (`RefOf<StructFamilies[T]>` accepts real refs, where `RefOf<Structs[T]>` doesn't);
  claim 12 is implementable from `walkPath`'s branches; `SlotScope`; `conformInputs` can copy unset entries;
  `rerunLast` copies the flags; leaving `captured` out keeps `ui.test.ts`'s `deepEqual`s; the Document, test app
  and forgedcc roots have `toolSettings`; the stroke tool's settings match its inputs exactly; interactive
  commands are never re-run; old preference lines for `fromContext` inputs are dropped; no name clashes.
- **Broke, and v6's answers:**
  - **B1:** an explicit `null` on an Optional `fromContext` input was "not given", so it was captured. →
    optional-props' "given as unset" state, which `start` doesn't capture (§4.2).
  - **B2:** optional-props' `rerunHead` pre-check refused `recapture` of a required input. → It skips entries
    that `start` will capture (optional-props §4.3); a test.
  - **B3:** dynamic Enum keys still couldn't map with the static def. → The capture uses `effectiveDef` (§4.2).
  - **B4:** claim 13 was false: the static resolver accepts a path any subtype fits. → Typos only; a member the
    run-time struct lacks captures nothing; "declared member" defined for subtype-only members (§4.2).
  - **B5, B6:** `At` can't see `.active`'s Optional, and the factory couldn't produce the family type. →
    `ContextAt`, and `inputSpecs<Root, Structs, StructFamilies>` (§4.3).
  - **B7:** the default rules disagreed with A2's writing rules (16 numbers, booleans, mixed Int and Float). →
    Stated in A2's terms; number items are Floats unless `listOf('Int')` (§4.4).
  - **B8:** `scriptProp` is shared with transform channels and node params. → Unchanged; a command-only path
    (§4.4).
  - **B9:** `toolSettings` checks keys statically. → Reworded; the test uses `scene.objects["Nope"]` (§4.2).
  - **B10:** a whole-List capture costs about 1.4 ms per `canRun`. → Stated as a limit (§4.2).
- **Gaps, and v6's answers:** collection-item endings (§4.2); defaults for `listOf`, `structOf`, `bytes`, explicit
  defaults for inferred fields, Pointer fields made Optional, `listOf(optional('Int'))` refused, their outputs,
  derived struct inputs (§4.4); P1 before `listOf(pointer)` (§6); `recapture` with a given value, and its context
  (§4.2); typed `rerunLast` (§4.3); `ListValue` in `SpecValue` (§4.4); the O5 tsc test narrows (§6); O6 updates the
  inventory (§6); registration order (§4.2); `{required, optional}` together (§4.4); sticky errors (§4.2).

v6 hasn't been reviewed.

## 10. What building found

- **O5** (`e0d4ea7`, 2026-12-07), built by a fresh agent from the O5 row; the coordinator reviewed it and sent
  back one change (the narrowed `validate`, below).
  - **One C++ spec type, not separate facades:** nested specs (`listOf(pointer)`, `structOf` with required and
    optional fields) need a def tree, so there is one bound `InputSpec` (`bind/input_spec.h`), built bottom-up by
    `inputSpec*` facades and added by `commandDefSpecInput`/`commandDefSpecOutput`. `commandDefValueInput` is as
    planned, with a matching `commandDefValueOutput`. `defineCommand` no longer calls `scriptProp`, so Mat4 and
    Quat defaults work too; `scriptProp` (transform channels, node params) is unchanged.
  - **A list default's items** must be all numbers (Floats), all strings or all booleans; anything else, nested
    arrays included, is refused naming `listOf`.
  - **Implicit defaults of command inputs:** a required `listOf(x, {min: 1})` was refused at registration for
    its empty implicit list. `PropertyDef::validate(DefUse)` now skips the implicit-default check only for
    `DefUse::CommandIo` (command inputs and outputs, and their items and fields), where no explicit default
    means required. Members, tool settings and node params stay strict. A first version skipped it for every
    List and StructValue def, which would have let a member hold a list its own count range refuses.
  - **A struct input missing a required field with a count range** is refused with the count message
    ("stop.faces: 0 items, and it takes 1 to 8"), not "needs 'stop.faces'": `conformInputs` coerces the
    filled-in empty default before the missing-field check. Still refused; left as is.
  - **Left for O6:** `recapture` on `Typed.rerunLast` (which already checks the last command's id), `typedAt`
    with a prefix, gen-paths' `'ActiveOptional'` and `'Dynamic'`, `ContextAt`, and the use of `inputSpecs`'
    `Root` parameter. O6's capture goes in `start` between `conformInputs` and O3's `missingInput`, and
    `rerunHead`'s `missingInput` must skip inputs `start` will capture (optional-props §10, O3).
  - **Line references:** none cited is gone; most drifted. Notable: `coercePointer` (`command/literal.cc:460`)
    calls `coerce(rt, …)`, whose narrowing is at `props/def.cc:857-902`; `last_used.cc`'s `storable()` (`:18`)
    is still a switch on kind; the `RefOf<…> | null` of §3.2 is `bind/ts/typed.ts:72-73`.
  - **Hosts:** a script array default of other than 2, 3, 4 or 16 items, or an object default, now makes a
    List or struct input (refused before; empty ones still are). Generated paths gain `StructFamilies` (now a
    reserved name) and `'Required'`, so `typed().run(id)` without a required input doesn't compile.
  - **Results:** pre-commit gate 203; `wasm-st-debug` 199 (130 script tests); `native-msvc-debug` 202 with no
    warnings; the test app's typecheck.
  - **Twenty-two deliberate faults, all caught,** across list and struct defaults, Optional items, pointer
    targets, count and size limits, gen-paths' `'Required'`, `WritableOf`, `Widen`, `StructFamilies`,
    `inputsOf`, `optional()`, the typed `rerunLast`'s id check, and the `CommandIo` check both ways.
- **O6** (`521e020`, 2026-12-08), built by a fresh agent from the O6 row; the coordinator reviewed the capture's
  place in `start` and `rerunHead`'s handling of `recapture`.
  - **Capture** is in `command/executor/capture.cc`, called in `start` after `conformInputs` and before O3's
    `missingInput` and `canRun`. `rerunHead`'s pre-check skips the entries `start` will capture.
  - **`recapture`:** `rerunHead(ctx, bag, recapture)` refuses a name that isn't a fromContext input, or one
    the re-run itself gives a value or gives as unset. The script `rerunLast` resets each named entry, so a
    value the *first* run was given can be captured again; only a name given to the re-run is refused.
  - **Static check:** arrivals live on `StaticResolution` (`StaticArrival`), not on each `StaticTarget`. Only
    the path's last three places track declared structs. The script derivation uses only declared structs'
    members when there are any, so an override that narrows a target still gives one target. An item by key
    or index derives a required Pointer.
  - **Tests in C++, not scripts,** where a script can't make the case (struct members and overrides):
    a member only a subtype has, an override that narrows, members that differ in kind, a getter that fails or
    starts a run, and `focus` with a hook-added item (`tests/command/test_command_context.cc`).
  - **The stroke tool:** its seven settings capture `toolSettings["core.tool.stroke"].<name>`, and the tool
    passes only `object`. `spacing` and `radius` lose their defaults (fromContext takes none). A host whose
    root lacks `toolSettings` now fails a stroke, with a message saying so. forgedcc has `toolSettings` and
    no stroke tool; UberTopo's `rerunHead(ctx, bag)` still compiles, since `recapture` defaults to none.
  - **Names:** `activeOptional` in the catalog; `'ActiveOptional'`, `'FromContext'` and `'Dynamic'` in
    gen-paths. `typedAt` types relative paths only and doesn't check the prefix at run time.
  - **Open:** the catalog says `required: true` for a required fromContext input, though a run needn't give
    it; a consumer has to read `fromContext` beside it. The "about 1.4 ms" cost of a whole-List capture in
    `docs/script-hosts.md` is the plan's estimate, not measured.
  - **For the re-run plan:** C2 can read `PropertyBag::captured(i)` on a record's inputs; C3's recapture reads
    the context after the undo.
  - **Flaky timing:** `test_layout_validate`'s 20 s budget failed in 3 of 5 `native-msvc-debug` gate runs, two
    of them on O6's code. Run alone it takes the same time on master and on O6, so it is load on the machine,
    not O6. The test isn't changed.
  - **Results:** pre-commit gate 204; `wasm-st-debug` 200; `native-msvc-debug` 203 with no warnings; the
    test app's typecheck; `spike_napi`.
  - **Thirty deliberate faults, all caught,** across the capture (given values win, Optional with nothing
    there, the static check and its cache, sticky errors after resolve and read, paths into values, kind,
    unit, enum keys, clamps and broadcasts), the captured flag through `captureAt`, `copyEntry` and
    `conformInputs`, `rerunHead`'s reset, refusals and pre-check, LastUsedStore, the refusals on other uses,
    defaults and path syntax, the derivation of overrides and dynamic members, the stroke settings, the
    script `rerunLast`, `lastCommand`'s `captured` and the metadata.
