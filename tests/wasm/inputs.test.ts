// The inputs and outputs of script commands (retired plan 2026-12-02-script-inputs, stage O5): the spec
// helpers, defaults of every kind a script writes, required and Optional inputs, and the typed
// rerunLast. inputs.types.ts checks their types.
//
// Runs on both backends: the WASM module and the N-API addon.

import assert from 'node:assert/strict'
import {afterEach, beforeEach, test} from 'node:test'

import * as cdcc from 'coredcc-script'
import {
  bytes,
  float,
  inputsOf,
  listOf,
  optional,
  pointer,
  Ref,
  required,
  Session,
  StatusCode,
  structOf,
  type Context,
  type SpecEntries,
  type Value,
  type Writable,
} from 'coredcc-script'
import type {Host} from 'coredcc-gen/testapp/Host'
import * as app from 'coredcc-gen/testapp/functions'

import {fails} from './fixture.ts'

let session: Session
let ctx: Context

beforeEach(() => {
  const host = app.create() as Host
  session = new Session(host, app.context(host) as Context)
  ctx = session.ctx
  cdcc.setScene(ctx, cdcc.newScene(ctx, 'Scene'))
})
afterEach(() => {
  if (!session.disposed) session[Symbol.dispose]()
})

/** What the last run of a command from `define` read with inputsOf. */
let seen: Record<string, Value> = {}
/** Defines command `id` with `inputs`, whose exec reads them all and sets `outputs` to `set`. */
const define = (id: string, inputs: SpecEntries, outputs: SpecEntries = {}, set: Record<string, Writable> = {}) => {
  const spec = {id, inputs, outputs}
  cdcc.defineCommand(
    ctx,
    spec,
    class {
      exec(c: Context) {
        seen = {...inputsOf(c, spec)} as Record<string, Value>
        for (const [name, v] of Object.entries(set)) cdcc.setCommandOutput(c, name, v)
      }
      undo() {}
    }
  )
}
/* A struct value reads as an object without a prototype: here, as one with, to compare. */
const plain = (v: Value): Value => {
  if (Array.isArray(v)) return v.map(plain)
  if (typeof v === 'object' && v !== null && !(v instanceof Ref) && !(v instanceof Uint8Array)) {
    return Object.fromEntries(Object.entries(v).map(([k, x]) => [k, plain(x)]))
  }
  return v
}
const run = (id: string, inputs: Record<string, Writable | undefined> = {}) => {
  seen = {}
  cdcc.run(ctx, id, inputs, {lastUsed: false})
  return plain(seen) as Record<string, Value>
}
const canRun = (id: string, inputs: Record<string, Writable | undefined> = {}) =>
  cdcc.canRun(ctx, id, inputs, {lastUsed: false})
const catalogInput = (id: string, name: string) =>
  cdcc.apiCatalog(ctx).commands.find((c) => c.id === id)?.inputs.find((m) => m.name === name)
const addObject = (name: string) => cdcc.invoke(ctx, `core.object.new(name="${name}")`).object as Ref
const same = (a: Value, b: Ref) => a instanceof Ref && cdcc.blockIdText(ctx, [a]) === cdcc.blockIdText(ctx, [b])

test('a pointer input, given the ref of the active object', () => {
  define('ts.nudge', {target: pointer('coredcc.SceneObject')})
  const made = addObject('Cube')
  cdcc.set(ctx, 'scene.activeObject', made)
  const active = cdcc.get(ctx, 'scene.activeObject')
  assert.ok(active instanceof Ref)
  assert.ok(same(run('ts.nudge', {target: active}).target, made))
  assert.equal(catalogInput('ts.nudge', 'target')?.required, true)
  assert.equal(catalogInput('ts.nudge', 'target')?.target, 'coredcc.SceneObject')
  /* Required: not given, or given as unset, it can't run. */
  assert.match(canRun('ts.nudge') ?? '', /needs input 'target'/)
  assert.throws(() => run('ts.nudge'), fails(StatusCode.FailedPrecondition, /needs input 'target'/))
  assert.throws(() => run('ts.nudge', {target: null}), fails(StatusCode.InvalidArgument, /target/))
  /* A pointer to a struct of another family is refused. */
  const scene = cdcc.get(ctx, 'scene') as Ref
  assert.throws(() => run('ts.nudge', {target: scene}), ScriptErrorOn(/target/))
  /* An Optional one is undefined when not given, and when given as unset. */
  define('ts.pivot', {pivot: optional(pointer('coredcc.SceneObject'))})
  assert.equal(canRun('ts.pivot'), undefined)
  assert.equal(run('ts.pivot').pivot, undefined)
  assert.equal(run('ts.pivot', {pivot: null}).pivot, undefined)
  assert.ok(same(run('ts.pivot', {pivot: made}).pivot, made))
  assert.equal(catalogInput('ts.pivot', 'pivot')?.required, undefined)
  /* A struct that isn't there is NotFound when the command is defined, with suggestions. */
  assert.throws(
    () => define('ts.typo', {target: pointer('coredcc.SceneObjekt')}),
    fails(StatusCode.NotFound, /no struct 'coredcc.SceneObjekt'.*coredcc\.SceneObject/s)
  )
  assert.throws(() => define('ts.empty', {target: pointer('')}), fails(StatusCode.NotFound, /no struct ''/))
})

/** A ScriptError of any code whose message matches. */
const ScriptErrorOn = (re: RegExp) => (e: unknown) => e instanceof cdcc.ScriptError && re.test(e.message)

test('required and Optional value inputs', () => {
  define('ts.count', {count: required('Int'), label: optional('String'), size: optional('Vec3'), amount: float(0.5)})
  assert.match(canRun('ts.count') ?? '', /'ts.count' needs input 'count'/)
  assert.equal(canRun('ts.count', {count: 2}), undefined)
  assert.throws(() => run('ts.count', {count: null}), ScriptErrorOn(/count/))
  assert.deepEqual(run('ts.count', {count: 2}), {count: 2, label: undefined, size: undefined, amount: 0.5})
  assert.deepEqual(run('ts.count', {count: 2, label: 'x', size: [1, 2, 3], amount: 1}), {
    count: 2,
    label: 'x',
    size: [1, 2, 3],
    amount: 1,
  })
  assert.equal(run('ts.count', {count: 2, label: null}).label, undefined)
  assert.equal(catalogInput('ts.count', 'count')?.kind, 'Int')
  assert.equal(catalogInput('ts.count', 'label')?.access?.includes('Optional'), true)
  assert.throws(
    () => define('ts.kind', {x: required('Nope' as 'Int')}),
    fails(StatusCode.InvalidArgument, /no kind 'Nope'/)
  )
})

test('lists, struct values and bytes: defined, run and read back', () => {
  const stop = structOf({position: required('Float'), label: optional('String'), weight: 2, at: pointer('coredcc.SceneObject')})
  define(
    'ts.shapes',
    {
      faces: listOf('Int', {min: 1, max: 3}),
      stop,
      key: bytes({maxSize: 4, format: 'test/key'}),
      targets: listOf(pointer('coredcc.SceneObject')),
      nested: listOf(listOf('Float'), {default: []}),
    },
    {faces: listOf('Int'), stop: optional(structOf({position: 0.5})), key: bytes({default: new Uint8Array([9])})},
    {faces: [4, 5, 6, 7, 8], stop: {position: 0.25}}
  )
  const a = addObject('a')
  const given = {
    faces: [1, 2],
    stop: {position: 0.5, at: a},
    key: new Uint8Array([1, 2, 3]),
    targets: [a, undefined],
  }
  const out = plain(cdcc.run(ctx, 'ts.shapes', given, {lastUsed: false}))
  assert.deepEqual(out, {faces: [4, 5, 6, 7, 8], stop: {position: 0.25}, key: new Uint8Array([9])})
  assert.deepEqual(seen.faces, [1, 2])
  const s = seen.stop as Record<string, Value>
  assert.deepEqual({...s, at: undefined}, {position: 0.5, weight: 2, at: undefined})
  assert.equal('label' in s, false) /* an absent Optional field */
  assert.ok(same(s.at, a))
  assert.deepEqual(seen.key, new Uint8Array([1, 2, 3]))
  const targets = seen.targets as Value[]
  assert.ok(targets.length === 2 && same(targets[0], a) && targets[1] === undefined)
  assert.deepEqual(seen.nested, [])
  assert.deepEqual(run('ts.shapes', {...given, nested: [[0.5], [1, 2, 3, 4, 5]]}).nested, [[0.5], [1, 2, 3, 4, 5]])
  assert.equal((run('ts.shapes', {...given, stop: {position: 1, label: 'x'}}).stop as Record<string, Value>).label, 'x')

  /* What each is, to the catalog. */
  const faces = catalogInput('ts.shapes', 'faces')
  assert.deepEqual([faces?.kind, faces?.required], ['List', true])
  assert.equal(catalogInput('ts.shapes', 'stop')?.kind, 'StructValue')
  assert.equal(catalogInput('ts.shapes', 'nested')?.required, undefined)

  /* The count range, the size and the item kinds are checked. */
  assert.throws(() => run('ts.shapes', {...given, faces: []}), fails(StatusCode.OutOfRange, /faces/))
  assert.throws(() => run('ts.shapes', {...given, faces: [1, 2, 3, 4, 5]}), fails(StatusCode.OutOfRange, /faces/))
  assert.throws(() => run('ts.shapes', {...given, faces: [0.5]}), ScriptErrorOn(/faces\[0\]/))
  assert.throws(() => run('ts.shapes', {...given, key: new Uint8Array(5)}), ScriptErrorOn(/key/))
  /* Each is required without a default, and a struct value's field too. */
  for (const name of ['faces', 'stop', 'key', 'targets']) {
    assert.match(canRun('ts.shapes', {...given, [name]: undefined}) ?? '', new RegExp(`needs input '${name}'`))
  }
  assert.match(canRun('ts.shapes', {...given, stop: {weight: 3}}) ?? '', /'ts.shapes' needs 'stop.position'/)
  assert.equal(canRun('ts.shapes', given), undefined)
})

test('defaults of every kind, as a value means when written', () => {
  const sixteen = Array.from({length: 16}, (_, i) => i)
  define('ts.defaults', {
    v3: [1, 2, 3],
    v2: [true, false],
    m: sixteen,
    floats: [0, 0, 0, 0, 0],
    strings: ['a', 'b'],
    st: {x: 1, inner: {y: 'z', ys: [1, 2, 3, 4, 5]}},
    blob: new Uint8Array([7]),
    ints: listOf('Int', {default: []}),
    q: cdcc.quat(0, 0, 0, 1),
  })
  const kinds = Object.fromEntries(
    (cdcc.apiCatalog(ctx).commands.find((c) => c.id === 'ts.defaults')?.inputs ?? []).map((m) => [m.name, m.kind])
  )
  assert.deepEqual(kinds, {
    v3: 'Vec3',
    v2: 'Vec2',
    m: 'Mat4',
    floats: 'List',
    strings: 'List',
    st: 'StructValue',
    blob: 'Bytes',
    ints: 'List',
    q: 'Quat',
  })
  assert.deepEqual(run('ts.defaults'), {
    v3: [1, 2, 3],
    v2: [1, 0],
    m: sixteen,
    floats: [0, 0, 0, 0, 0],
    strings: ['a', 'b'],
    st: {x: 1, inner: {y: 'z', ys: [1, 2, 3, 4, 5]}},
    blob: new Uint8Array([7]),
    ints: [],
    q: [0, 0, 0, 1],
  })
  /* The numbers are Floats, so 0.5 is taken; Int items are listOf('Int')'s, which refuses it. */
  assert.deepEqual(run('ts.defaults', {floats: [0.5]}).floats, [0.5])
  assert.deepEqual(run('ts.defaults', {ints: [1, 2, 3]}).ints, [1, 2, 3])
  assert.throws(() => run('ts.defaults', {ints: [0.5]}), ScriptErrorOn(/ints\[0\]/))
  assert.deepEqual(run('ts.defaults', {strings: ['c']}).strings, ['c'])
  /* Each field of an inferred struct has its value as its default, so any may be left out. */
  assert.deepEqual(run('ts.defaults', {st: {}}).st, {x: 1, inner: {y: 'z', ys: [1, 2, 3, 4, 5]}})
  assert.deepEqual(run('ts.defaults', {st: {x: 2}}).st, {x: 2, inner: {y: 'z', ys: [1, 2, 3, 4, 5]}})
  assert.deepEqual(run('ts.defaults', {st: {inner: {y: 'w'}}}).st, {x: 1, inner: {y: 'w', ys: [1, 2, 3, 4, 5]}})
  assert.throws(() => run('ts.defaults', {st: {nope: 1}}), ScriptErrorOn(/no field "nope"/))
  /* Outputs take them too. */
  define('ts.out', {}, {list: [1, 2, 3, 4, 5], st: {x: 1}}, {list: [0.5]})
  assert.deepEqual(plain(cdcc.run(ctx, 'ts.out')), {list: [0.5], st: {x: 1}})
})

test('defaults and specs that are refused', () => {
  const refused = (inputs: SpecEntries, re: RegExp, outputs: SpecEntries = {}) =>
    assert.throws(() => define('ts.bad', inputs, outputs), fails(StatusCode.InvalidArgument, re))
  refused({x: []}, /empty list.*listOf/)
  refused({x: {}}, /empty struct.*structOf/)
  refused({x: {inner: {}}}, /'x.inner': an empty struct/)
  refused({x: [1, 'a', true, 4, 5]}, /listOf/)
  refused({x: [[1, 2, 3, 4, 5]]}, /listOf/)
  refused({x: null}, /can't be Undefined.*required\(kind\)/)
  refused({}, /empty list/, {x: []})
  refused({x: listOf(optional('Int') as never)}, /only a Pointer item can be absent/)
  refused({x: optional(listOf('Int', {default: []}) as never)}, /an Optional input has no default/)
  refused({x: structOf({})}, /a struct value needs a field/)
  refused({x: listOf(structOf({}))}, /a struct value needs a field/)
  refused({x: structOf({a: {}})}, /'a': an empty struct/)
  assert.throws(() => define('ts.bad', {x: listOf('Int', {default: [0.5]})}), ScriptErrorOn(/'x': x\[0\]/))
  refused({x: listOf('Int', {min: 3, max: 1})}, /count range/)
  refused({x: 'a', y: 'b', 'not an id': 1}, /not an identifier/)
  const a = addObject('a')
  assert.throws(() => define('ts.bad', {x: a}), fails(StatusCode.InvalidArgument, /use pointer\(target\)/))
  assert.throws(() => define('ts.bad', {x: listOf('Int', {min: -1})}), TypeError)
  assert.throws(() => define('ts.bad', {x: bytes({maxSize: 0.5})}), TypeError)
  /* An Optional pointer item is a pointer item: it is Optional anyway. */
  define('ts.good', {x: listOf(optional(pointer('coredcc.SceneObject')))})
  assert.deepEqual(run('ts.good', {x: [undefined]}).x, [undefined])
  /* A def refused leaves no command behind. */
  assert.equal(cdcc.apiCatalog(ctx).commands.some((c) => c.id === 'ts.bad'), false)
})

test('a transform channel and a node param still refuse a list default', () => {
  assert.throws(
    () =>
      cdcc.defineTransformType(ctx, {
        id: 'host.list',
        channels: {x: [1, 2, 3, 4, 5]},
        evaluate: (_s, parent) => ({world: parent.world, rotation: parent.rotation, localScale: [1, 1, 1]}),
        setWorld: () => [0],
      }),
    fails(StatusCode.InvalidArgument, /can't be List/)
  )
  assert.throws(
    () => cdcc.defineNodeType(ctx, {id: 'ts.listParam', params: {p: [1, 2, 3, 4, 5]}, outputs: {value: 'float'}, evaluate() {}}),
    fails(StatusCode.InvalidArgument, /can't be List/)
  )
})

test('the typed rerunLast', () => {
  define('ts.again', {count: required('Int')})
  define('ts.other', {})
  const doc = cdcc.typed<unknown, {'ts.again': {inputs: object; outputs: object}; 'ts.other': {inputs: object; outputs: object}}>(ctx)
  cdcc.run(ctx, 'ts.again', {count: 1})
  assert.equal(seen.count, 1)
  doc.rerunLast('ts.again', {count: 5})
  assert.equal(seen.count, 5)
  assert.deepEqual(cdcc.lastCommand(ctx), {id: 'ts.again', inputs: {count: 5}})
  assert.throws(
    () => doc.rerunLast('ts.other'),
    fails(StatusCode.FailedPrecondition, /the last command is ts.again, not ts.other/)
  )
})
