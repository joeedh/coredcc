/**
 * The types of script command inputs (retired plan 2026-12-02-script-inputs, stage O5): the typed spec
 * helpers, what a default widens to, `inputsOf`, and the generated `'Required'` with `InputsOf` and
 * `run`. Checked by tsc (run.mjs): a wrong type fails, and so does a `@ts-expect-error` without an
 * error. Nothing here runs.
 */
import {
  float,
  inputSpecs,
  list,
  quat,
  type Context,
  type FloatValue,
  type InputsOf,
  type InputValues,
  type Ref,
  type RefOf,
  type RefTo,
  type SpecInputs,
  type SpecValue,
  type ContextAt,
  type ContextInputsOf,
  type Typed,
  type Widen,
  typedAt,
} from 'coredcc-script'
import type {Commands, Prop, Root, StructFamilies, Structs} from 'coredcc-paths'

type Equal<A, B> = (<T>() => T extends A ? 1 : 2) extends <T>() => T extends B ? 1 : 2 ? true : false
const check = <T extends true>(_: T) => {}
type Int = number | bigint
type Objects = StructFamilies['coredcc.SceneObject']
type ObjectRef = RefOf<Objects>

declare const ctx: Context
declare const doc: Typed<Root, Commands>
const {pointer, required, optional, listOf, structOf, bytes, commandSpec, inputsOf, run, fromContext} = inputSpecs<
  Root,
  Structs,
  StructFamilies
>()

/* ---- the family map ---- */

/* A pointer's target is the family; the struct's interface alone takes no real ref. */
check<Equal<StructFamilies['TestItem'], Structs['TestItem']>>(true) /* no subtypes */
check<Equal<Structs['coredcc.SceneObject'] extends Objects ? 1 : 2, 1>>(true)
declare const active: ReturnType<typeof getActive>
const getActive = () => doc.get('scene.activeObject')
check<Equal<typeof active, ObjectRef | undefined>>(true)

/* ---- a pointer input given the narrowed ref of the active object ---- */

const nudge = commandSpec({id: 'my.nudge', inputs: {target: pointer('coredcc.SceneObject'), count: required('Int')}})
if (active !== undefined) {
  run(ctx, nudge, {target: active, count: 1})
  // @ts-expect-error: may be undefined
  run(ctx, nudge, {target: doc.get('scene.activeObject'), count: 1})
}
// @ts-expect-error: count and target are required
run(ctx, nudge)
// @ts-expect-error: target is required
run(ctx, nudge, {count: 1})
// @ts-expect-error: a required pointer can't be given as unset
run(ctx, nudge, {target: null, count: 1})
declare const item: RefTo<'TestItem'>
// @ts-expect-error: a pointer to another struct
run(ctx, nudge, {target: item, count: 1})
/* The base interface's own ref type takes only the base, not the family: why there is a family map. */
declare const anyObject: ObjectRef
// @ts-expect-error: the family isn't the base interface
const narrow: RefOf<Structs['coredcc.SceneObject']> = anyObject
void narrow

// @ts-expect-error: no such struct
pointer('coredcc.SceneObjekt')
// @ts-expect-error: no such struct, in a list
listOf(pointer('coredcc.Nope'))
// @ts-expect-error: a path in a typed get
doc.get('scene.activeObjekt')
// @ts-expect-error: only a Pointer item can be absent
listOf(optional('Int'))
// @ts-expect-error: no kind
required('Mat5')
// @ts-expect-error: an Optional input has no default
optional(listOf('Int', {default: []}))
listOf(optional(pointer('coredcc.SceneObject')))

/* ---- what the values read as ---- */

const sixteen = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15] as const
const spec = commandSpec({
  id: 'my.all',
  inputs: {
    target: pointer('coredcc.SceneObject'),
    count: required('Int'),
    label: optional('String'),
    pivot: optional(pointer('coredcc.SceneObject')),
    whole: 3,
    half: 0.5,
    f: float(1),
    on: true,
    text: 'abc',
    v3: [1, 2, 3],
    v2: [true, false],
    m: sixteen,
    floats: [0, 0, 0, 0, 0],
    strings: ['a', 'b'],
    listed: list([1, 2, 3]),
    st: {x: 1, inner: {y: 'z'}},
    blob: new Uint8Array(1),
    q: quat(0, 0, 0, 1),
    ints: listOf('Int', {default: []}),
    points: listOf('Vec3', {min: 1}),
    targets: listOf(pointer('coredcc.SceneObject')),
    stop: structOf({position: required('Float'), label: optional('String'), weight: 2, at: pointer('coredcc.SceneObject')}),
    later: structOf({a: 1}, {default: {a: 2}}),
    key: bytes({format: 'x'}),
    keyed: bytes({default: new Uint8Array(0)}),
    maybe: optional(listOf('Float')),
  },
})
type V = InputValues<typeof spec.inputs>
check<
  Equal<
    V,
    {
      target: ObjectRef
      count: Int
      label: string | undefined
      pivot: ObjectRef | undefined
      whole: Int
      half: number
      f: number
      on: boolean
      text: string
      v3: [number, number, number]
      v2: [number, number]
      m: number[]
      floats: number[]
      strings: string[]
      listed: number[]
      st: {x: Int; inner: {y: string}}
      blob: Uint8Array
      q: [number, number, number, number]
      ints: Int[]
      points: [number, number, number][]
      targets: (ObjectRef | undefined)[]
      stop: {position: number; label: string | undefined; weight: Int; at: ObjectRef | undefined}
      later: {a: Int}
      key: Uint8Array
      keyed: Uint8Array
      maybe: number[] | undefined
    }
  >
>(true)
/* inputsOf reads them so. */
check<Equal<ReturnType<typeof inputsOf<typeof spec>>, V>>(true)
const read = () => inputsOf(ctx, spec)
check<Equal<ReturnType<typeof read>['stop']['at'], ObjectRef | undefined>>(true)

/* Widening alone. */
check<Equal<Widen<7>, Int>>(true)
check<Equal<Widen<number>, Int>>(true)
check<Equal<Widen<2.5>, number>>(true)
check<Equal<Widen<FloatValue>, number>>(true)
check<Equal<Widen<readonly [1, 2]>, [number, number]>>(true)
check<Equal<Widen<readonly [1, 2, 3, 4]>, [number, number, number, number]>>(true)
check<Equal<Widen<readonly ['a', 'b', 'c']>, string[]>>(true)
check<Equal<Widen<readonly [true, false, true, true, true]>, boolean[]>>(true)
check<Equal<Widen<{readonly a: readonly [1, 2, 3, 4, 5]}>, {a: number[]}>>(true)
check<Equal<Widen<Float32Array>, number[]>>(true)
check<Equal<SpecValue<ReturnType<typeof required<'Bool'>>>, boolean>>(true)

/* ---- what a run takes ---- */

type In = SpecInputs<typeof spec.inputs>
check<Equal<In['target'], ObjectRef>>(true)
check<Equal<In['pivot'], ObjectRef | null | undefined>>(true)
check<Equal<In['label'], string | null | undefined>>(true)
check<Equal<In['whole'], Int | undefined>>(true)
type RequiredIn = {[K in keyof In as undefined extends In[K] ? never : K]: In[K]}
check<Equal<keyof RequiredIn, 'target' | 'count' | 'points' | 'targets' | 'stop' | 'key'>>(true)
declare const ref: ObjectRef
run(ctx, spec, {
  target: ref,
  count: 1,
  points: [[0, 0, 0]],
  targets: [ref, undefined],
  stop: {position: 0.5, at: ref},
  key: new Uint8Array(2),
})
run(ctx, commandSpec({id: 'my.none', inputs: {a: 1}}))

/* ---- the generated commands ---- */

type Nudge = Commands['ts.nudge']
check<Equal<Nudge['inputs']['target'], Prop<'Pointer', never, Objects, 'Required'>>>(true)
check<Equal<Nudge['inputs']['count'], Prop<'Int', never, never, 'Required'>>>(true)
check<Equal<Nudge['inputs']['label'], Prop<'String', never, never, 'Optional'>>>(true)
check<
  Equal<
    InputsOf<Nudge>,
    {
      target: ObjectRef
      count: Int
      label?: string
      pivot?: ObjectRef | null
      amount?: number | FloatValue
    }
  >
>(true)
if (active !== undefined) doc.run('ts.nudge', {target: active, count: 2})
// @ts-expect-error: inputs are required
doc.run('ts.nudge')
// @ts-expect-error: count is required
doc.run('ts.nudge', {target: active as ObjectRef})
// @ts-expect-error: not as unset
doc.run('ts.nudge', {target: null, count: 1})
doc.run('ts.add')
is(doc.canRun('ts.nudge'))
is(doc.canRun('ts.nudge', {count: 1}))
doc.rerunLast('ts.nudge', {count: 3})
doc.rerunLast('ts.add')
// @ts-expect-error: no such command
doc.rerunLast('ts.nope')
// @ts-expect-error: an Int
doc.rerunLast('ts.nudge', {count: 'x'})

/* ---- fromContext (O6) ---- */

/* `.active` of a collection whose active member is Optional: a ref, or nothing. */
check<Equal<ContextAt<Root, 'scene.objects.active'>['optional'], true>>(true)
const byActive = fromContext('scene.objects.active')
check<Equal<SpecValue<typeof byActive>, ObjectRef | undefined>>(true)
check<Equal<SpecValue<ReturnType<typeof fromContext<'scene.objects.active', {required: true}>>>, ObjectRef>>(true)
/* A value member: what it holds. An item by key is that item's ref. */
check<Equal<SpecValue<ReturnType<typeof fromContext<'strength'>>>, number>>(true)
check<Equal<SpecValue<ReturnType<typeof fromContext<'strength', {optional: true}>>>, number | undefined>>(true)
check<Equal<SpecValue<ReturnType<typeof fromContext<'scene.activeObject'>>>, ObjectRef | undefined>>(true)
check<Equal<SpecValue<ReturnType<typeof fromContext<'mode'>>>, number>>(true) /* an Enum reads as its number */
fromContext('level') /* a dynamic Float: its kind is known */
// @ts-expect-error: a typo
fromContext('scene.objekts.active')
// @ts-expect-error: a dynamic Enum is not captured
fromContext('focus')
// @ts-expect-error: nor a collection
fromContext('scene.objects')
/* In a spec, it reads as its value; a run needn't give it. */
const focusOn = commandSpec({id: 'my.focus', inputs: {target: fromContext('scene.objects.active', {required: true})}})
run(ctx, focusOn)
run(ctx, focusOn, {target: active as ObjectRef})
declare const seenFocus: ReturnType<typeof inputsOf<typeof focusOn>>
check<Equal<typeof seenFocus.target, ObjectRef>>(true)

/* The generated command: its fromContext inputs aren't required, and rerunLast recaptures them. */
check<Equal<ContextInputsOf<Commands['ts.focus']>, 'target' | 'offset'>>(true)
check<Equal<keyof InputsOf<Commands['ts.focus']>, 'target' | 'offset' | 'count'>>(true)
doc.run('ts.focus', {count: 1})
// @ts-expect-error: count is required
doc.run('ts.focus')
doc.rerunLast('ts.focus', {}, {recapture: ['target']})
// @ts-expect-error: count isn't captured
doc.rerunLast('ts.focus', {}, {recapture: ['count']})

/* Under a prefix, paths are relative to what it names. */
const atScene = typedAt<Root, Commands, 'scene'>(ctx)
check<Equal<ReturnType<typeof atScene.get<'activeObject'>>, ObjectRef | undefined>>(true)

function is(_: string | undefined) {}
void (null as unknown as Ref)
