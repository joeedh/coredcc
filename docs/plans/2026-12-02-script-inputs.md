# Script inputs and `fromContext` (2026-12-02)

- **Status:** draft v4, after three fresh-context reviews of the joint plan (§9). Review 4 (2026-12-04) found that
  v4 must change before anyone builds it; one reason is that A2's V0–V5 now land first. Its findings and proposed
  answers are in §9; the text above §9 isn't revised yet, and two answers wait on the owner. The owner had decided
  every earlier open question (2026-12-02).
- **Split (2026-12-02)** out of `2026-12-02-optional-props.md`, which keeps `Undefined`, Optional on any kind,
  required inputs and the audit (O1–O3). This plan holds the script input specs, `fromContext` and TS typing
  (O5, O6). The stage names, the claim numbers and the OQ numbers stay as they were.
- **Depends on optional-props:** `Undefined` and the TS reads and writes of O1; Optional on any kind and
  `coerce(rt, …)` narrowing (its §4.2, O2); the required-input check in `start` (its §4.3, O3). References to
  it say "optional-props §N".
- **Origin:** the owner's decisions of 2026-12-02. §4.2 also answers OQ-R5 of
  `2026-12-02-rerun-determinism.md`: scripts get `fromContext`.
- **Verified against:** coredcc master `2aadbec`, and the re-run plan at `origin/coredcc/rerun-reclaim-plan`
  `20b3376`. Line numbers are from those commits. Paths without a prefix are under `source/coredcc/`.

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
  - `optional(x)` → `OptionalInput`: `x` is a `PointerInput`, or a kind name (`'Bool' | 'Int' | 'Float' |
    'String' | 'Vec2' | 'Vec3' | 'Vec4'`, what `scriptProp` takes). It has no default (optional-props §4.2).
  - `required(kind)` → `RequiredInput`: a required value input of that kind, with no default.
  - `fromContext(path, {required?})` → `ContextInput` (§4.2). Inputs only.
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
  - **Precedence:** given, then captured, then nothing. `fromContext` inputs are never remembered (below).
  - **First users:** the stroke tool's seven settings, copied into `core.stroke.apply` today
    (`tool/stroke_tool.cc:187-193`, the inputs restated at `tool/stroke_command.cc:288-299`); the transform
    gizmo's `domain` and `symmetry` (`tool/gizmos/transform_gizmo.cc:404-408`); `scene.frame` for keyframe
    commands to come.
- **LastUsedStore:** `fromContext` inputs aren't storable, whether given or captured: a remembered value would
  be applied as given (`command/last_used.cc:112-121`) and stop the capture on every later run. So `storable()`
  (`:16`) returns false for them, which also keeps them out of `commandDefaults` (`:322`).
- **Cost:** one `resolve` per `fromContext` input per `start`, so per `canRun` too: about a short `get`, or one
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
  `inputs?`, since "no, it needs X" is its answer. `WritableOf` leaves `null` out for a required input, except a
  `fromContext` one, where `null` means "capture again" (§4.2).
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

Beyond those §4 already answers (`.active` with nothing active, component writes, sub-command captures). The
numbers are this plan's; the joint plan numbered them 1, 2, 6 and 7.

1. **An explicit `null` on a `fromContext` input** means "capture again", required or Optional (§4.2). A
   script that wants "none" uses an Optional input without `fromContext`.
2. **A document whose root isn't the one the command was defined against:** the path is resolved again at
   capture, and a wrong struct type fails the run rather than storing `Undefined`.
3. **Binding the member that exec edits** is wrong: the test app's `AddCount` and `Weigh` read the member they
   change, for their undo (`apps/testapp/src/backend/methods.ts:40-62`). `docs/script-hosts.md` says so.
4. **A sub-command bound to runtime-owner state** (tool settings, a frame written with NoUndo) captures again
   whenever its parent re-runs, and that state isn't undone, so the drift check warns on redo.

## 6. Stages

| Stage | What | Tests |
|---|---|---|
| O5 | §4.1, §4.3 without `fromContext` | `pointer('coredcc.SceneObject')` given `get('scene.activeObject')` runs; a `required('Int')` script input: `canRun` is no without it; an Optional one reads `undefined`; type tests for `InputsOf`, `inputsOf` and widened defaults; a bad struct name or path doesn't compile |
| O6 | §4.2: `fromContext` for C++ and scripts, declared targets in `StaticResolver`, the `captured` flag, typed `fromContext` | Captured when not given, an explicit input wins; one target for `scene.objects.active` after a script object type; a wrong-type capture fails the run; `rerunLast` doesn't capture again, but does after an explicit `null`; a getter that starts a run during a capture is refused; nothing active: required refuses, Optional runs with `Undefined`; ambiguous paths refused at define time; explicit `null` captures again on a required input; a captured value input isn't remembered, and a second fresh run captures again; `location[1]` and `flags["HIDE"]` capture; a capture that would clamp, broadcast Float into a Vec or change kind fails the run; a dynamic numeric member derives without its hook, and a dynamic Enum member is refused; `lastCommand()` lists the captured inputs |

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
  stroke tool's and the transform gizmo's settings are the first users.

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
(`tool/elements.cc:504-505`, `bind/tool_facades.cc:418-429`) and finding 8 (`tool/settings.cc`). The plan text
isn't revised yet. The answers below are proposals, and two of them wait on the owner (marked **owner**).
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
