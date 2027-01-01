// List, struct and bytes values from a script: what an array, a typed array and an object become,
// what comes back, and a command that takes and returns them (the test app's `testapp.echo`).
//
// Runs on both backends: the WASM module and the N-API addon.

import assert from 'node:assert/strict'
import {afterEach, beforeEach, test} from 'node:test'
import vm from 'node:vm'

import * as cdcc from 'coredcc-script'
import {float, list, Ref, ScriptError, Session, StatusCode, type Context, type Value, type Writable} from 'coredcc-script'
import * as cd from 'coredcc-gen/coredcc/functions'
import type {Host} from 'coredcc-gen/testapp/Host'
import * as app from 'coredcc-gen/testapp/functions'
import {PropValueType} from 'coredcc-gen/coredcc/PropValueType'

import './fixture.ts' /* loads the module or the addon */

let host: Host
let session: Session
let ctx: Context

beforeEach(() => {
  host = app.create() as Host
  session = new Session(host, app.context(host) as Context)
  ctx = session.ctx
})
afterEach(() => {
  if (!session.disposed) session[Symbol.dispose]()
})

/** What `x` is as a value, and what that value is back in JS. */
const through = (x: Writable): {type: string; back: Value} => {
  const v = cdcc.fromJs(ctx, x)
  try {
    return {type: PropValueType[v.type()], back: cdcc.toJs(ctx, v)}
  } finally {
    v[Symbol.dispose]()
  }
}
const echo = (inputs: Record<string, Writable>) => cdcc.run(ctx, 'testapp.echo', inputs)

test('what an array becomes', () => {
  /* 2, 3, 4 and 16 numbers are a vector or a matrix, as before. */
  assert.equal(through([1, 2, 3]).type, 'Vec3')
  assert.equal(through(new Float32Array(4)).type, 'Vec4')
  assert.equal(through(Array.from({length: 16}, () => 0)).type, 'Mat4')
  assert.equal(through([1n, 2n, 3n] as unknown as Writable).type, 'Vec3')
  assert.equal(through([true, false] as unknown as Writable).type, 'Vec2')
  /* Any other length is a list: Ints for whole numbers, Floats otherwise. */
  assert.deepEqual(through([1, 2, 3, 4, 5]), {type: 'List', back: [1, 2, 3, 4, 5]})
  assert.deepEqual(through([0.5]), {type: 'List', back: [0.5]})
  assert.deepEqual(through([]), {type: 'List', back: []})
  assert.deepEqual(through(new Float64Array([0.5, 1.5, 2.5, 3.5, 4.5])).back, [0.5, 1.5, 2.5, 3.5, 4.5])
  /* `list()` makes a list at the lengths of a vector too. */
  assert.deepEqual(through(list([1, 2, 3])), {type: 'List', back: [1, 2, 3]})
  assert.deepEqual(through(list([1, float(2)])), {type: 'List', back: [1, 2]})
  /* An array of strings is a list of strings, at any length. */
  assert.deepEqual(through(['A', 'B']), {type: 'List', back: ['A', 'B']})
  assert.deepEqual(through(['only']), {type: 'List', back: ['only']})
  /* What isn't numbers at a vector's length is a list, not a vector by accident. */
  assert.deepEqual(through([1, '2'] as unknown as Writable), {type: 'List', back: [1, '2']})
  /* Items are made as they would be alone, and lists nest. */
  assert.deepEqual(through([1, 0.5, 'x', true, [7, 8, 9, 10, 11], list([])] as unknown as Writable).back, [
    1,
    0.5,
    'x',
    true,
    [7, 8, 9, 10, 11],
    [],
  ])
  /* An Int past 2^53 keeps every digit, there and back: at a vector's length too, where a
   * bigint that a number can't hold makes the array a list. */
  const big = 2n ** 62n + 1n
  assert.deepEqual(through([big, 1n] as unknown as Writable), {type: 'List', back: [big, 1]})
  assert.deepEqual(through([1n, big, 3n] as unknown as Writable).back, [1, big, 3])
  assert.equal(through(new BigInt64Array([1n, 2n, 3n]) as unknown as Writable).type, 'Vec3')
  assert.equal(through(new BigInt64Array([1n, big, 3n]) as unknown as Writable).type, 'List')
  assert.deepEqual(through(list([big, 1n])).back, [big, 1])
  assert.deepEqual(through([1, 2, 3, 4, big] as unknown as Writable).back, [1, 2, 3, 4, big])
})

test('the facades check what they are given', () => {
  /* The TS layer only sends whole numbers this way; another caller is told. */
  for (const bad of [[1.5], [2 ** 60], [NaN], [1, Infinity]]) {
    const r = cd.valueListOfInts(new Float64Array(bad))
    assert.equal(r.status.code(), StatusCode.InvalidArgument)
    r[Symbol.dispose]()
  }
  const v = cdcc.fromJs(ctx, [1, 2, 3, 4, 5])
  const wrong = cd.valueListNumbers(v, new Float64Array(4)) /* one place too few */
  assert.equal(wrong.code(), StatusCode.InvalidArgument)
  wrong[Symbol.dispose]()
  const item = cd.valueListItem(v, 5)
  assert.equal(item.status.code(), StatusCode.OutOfRange)
  item[Symbol.dispose]()
  const size = cd.valueStructSize(v) /* a list isn't a struct */
  assert.equal(size.status.code(), StatusCode.InvalidArgument)
  size[Symbol.dispose]()
  v[Symbol.dispose]()
  /* A struct with a field twice can't be made. */
  const parts = cd.newValueParts()
  const one = cdcc.fromJs(ctx, 1)
  cd.valuePartsAdd(parts, 'a', one)[Symbol.dispose]()
  cd.valuePartsAdd(parts, 'a', one)[Symbol.dispose]()
  const twice = cd.valueStructMake(parts)
  assert.equal(twice.status.code(), StatusCode.InvalidArgument)
  for (const x of [twice, parts, one]) x[Symbol.dispose]()
})

test('bytes and struct values', () => {
  const bytes = through(new Uint8Array([0, 255, 16]))
  assert.equal(bytes.type, 'Bytes')
  assert.ok(bytes.back instanceof Uint8Array)
  assert.deepEqual(Array.from(bytes.back as Uint8Array), [0, 255, 16])
  /* A Uint8Array is bytes at a vector's lengths too, and a Node Buffer is one. */
  assert.equal(through(new Uint8Array(3)).type, 'Bytes')
  assert.equal(through(new Uint8Array(0)).type, 'Bytes')
  assert.equal(through(Buffer.from([1, 2])).type, 'Bytes')
  /* Other typed arrays are numbers. */
  assert.equal(through(new Uint8ClampedArray(3)).type, 'Vec3')
  assert.equal(through(new Uint16Array(5)).type, 'List')

  const stop = through({position: 0.5, color: [1, 0, 0, 1], label: 'a', skipped: undefined, inner: {deep: [1, 2, 3, 4, 5]}})
  assert.equal(stop.type, 'Struct')
  const back = stop.back as {[name: string]: Value}
  assert.equal(Object.getPrototypeOf(back), null)
  assert.deepEqual(Object.keys(back), ['position', 'color', 'label', 'inner'])
  assert.equal(back.position, 0.5)
  assert.deepEqual(back.color, [1, 0, 0, 1])
  assert.deepEqual((back.inner as {[name: string]: Value}).deep, [1, 2, 3, 4, 5])
  assert.deepEqual(through({}), {type: 'Struct', back: Object.create(null)})
  /* A field called __proto__ or toString is data. */
  const odd = through(JSON.parse('{"__proto__": 1, "toString": 2, "my name": 3}'))
  assert.deepEqual(Object.keys(odd.back as object), ['__proto__', 'toString', 'my name'])
  assert.equal((odd.back as {[name: string]: Value})['__proto__'], 1)
  /* An object without a prototype is plain too; one of a class isn't a value. */
  assert.equal(through(Object.assign(Object.create(null), {a: 1})).type, 'Struct')
  class Thing {
    a = 1
  }
  assert.throws(() => through(new Thing() as unknown as Writable), TypeError)
  assert.throws(() => through(new Map() as unknown as Writable), TypeError)
  assert.throws(() => through(new Date() as unknown as Writable), TypeError)
})

test('values made in another realm', () => {
  /* As NW.js's page and its Node side are to each other: other constructors, the same tags. */
  const other = vm.createContext({})
  const made = <T>(code: string): T => vm.runInContext(code, other) as T
  assert.deepEqual(through(made<Writable>('[1, 2, 3, 4, 5]')), {type: 'List', back: [1, 2, 3, 4, 5]})
  assert.equal(through(made<Writable>('[1, 2, 3]')).type, 'Vec3')
  assert.equal(through(made<Writable>('new Uint8Array([1, 2, 3])')).type, 'Bytes')
  assert.equal(through(made<Writable>('new Float32Array(3)')).type, 'Vec3')
  const stop = through(made<Writable>('({position: 0.5, tags: ["a", "b"]})'))
  assert.equal(stop.type, 'Struct')
  assert.deepEqual((stop.back as {[name: string]: Value}).tags, ['a', 'b'])
  assert.throws(() => through(made<Writable>('new (class Thing {})()')), TypeError)
})

test('a command that takes and returns them', () => {
  const out = echo({
    faces: [3, 7, 12, 40, 41],
    stops: [
      {position: 0.25, mode: 'NEGATE'},
      {mode: 0, position: 1},
    ],
    key: new Uint8Array([9, 8]),
    modes: ['NEGATE', 'KEEP'],
  })
  assert.equal(out.count, 5)
  assert.deepEqual(out.faces, [3, 7, 12, 40, 41])
  /* A field that isn't given has its default, the fields are in the def's order, and an enum reads as its
   * number. */
  const stops = out.stops as {[name: string]: Value}[]
  assert.deepEqual(stops.map((s) => Object.keys(s)), [
    ['position', 'mode'],
    ['position', 'mode'],
  ])
  assert.deepEqual(stops.map((s) => [s.position, s.mode]), [
    [0.25, 1],
    [1, 0],
  ])
  assert.deepEqual(Array.from(out.key as Uint8Array), [9, 8])
  assert.deepEqual(out.modes, [1, 0])

  /* A short array of numbers arrives as a vector, and a list of numbers takes it. */
  assert.deepEqual(echo({faces: [3, 7, 12]}).faces, [3, 7, 12])
  /* Ints past 2^53 come back as they went, at a vector's length. */
  const wide = [2n ** 62n + 1n, -(2n ** 60n) - 1n]
  assert.deepEqual(echo({faces: wide as unknown as Writable}).faces, wide)
  assert.deepEqual(echo({faces: echo({faces: wide as unknown as Writable}).faces as Writable}).faces, wide)
  assert.deepEqual(echo({faces: new Int32Array([5, 6])}).faces, [5, 6])
  /* So what was read can be written back, at the lengths of a vector too. */
  for (const modes of [[1], [1, 0], [1, 0, 1], [0, 1, 0, 1], [0, 0, 0, 0, 1]]) {
    assert.deepEqual(echo({modes: echo({modes}).modes as Writable}).modes, modes)
  }
  assert.deepEqual(echo({stops: out.stops as Writable}).stops, out.stops)
  /* An Optional field that isn't given is absent, not undefined; a property that is undefined is
   * one not given. So a value read and written back unchanged is the same value. */
  const tinted = echo({
    stops: [
      {position: 0.5, mode: 0, tint: 0.25},
      {position: 1, mode: 0, tint: undefined},
    ],
  }).stops as {[name: string]: Value}[]
  assert.deepEqual(tinted.map((s) => Object.keys(s)), [
    ['position', 'mode', 'tint'],
    ['position', 'mode'],
  ])
  assert.equal('tint' in tinted[1], false)
  assert.deepEqual(echo({stops: tinted as Writable}).stops, tinted)
  /* A field that is required (not Optional, no default) and missing refuses the run, naming it. */
  const lacking = {stops: [{position: 0.5, mode: 0}, {position: 1}]}
  assert.equal(cdcc.canRun(ctx, 'testapp.echo', lacking), "'testapp.echo' needs 'stops[1].mode'")
  assert.throws(
    () => echo(lacking),
    (e: unknown) => e instanceof ScriptError && e.message.includes("needs 'stops[1].mode'")
  )
  /* Inside an array, undefined is an absent item, which a list of Ints doesn't take: the place is
   * named. */
  assert.throws(
    () => echo({faces: [1, undefined, 3]}),
    (e: unknown) => e instanceof ScriptError && e.message.includes('faces[1]')
  )
  /* Empty, and absent. */
  assert.deepEqual(echo({faces: []}).faces, [])
  assert.deepEqual(echo({}).faces, [])
  assert.equal((echo({}).key as Uint8Array).length, 0)

  /* What a def refuses names the place. */
  const refused = (inputs: Record<string, Writable>, what: string) =>
    assert.throws(
      () => echo(inputs),
      (e: unknown) => e instanceof ScriptError && e.message.includes(what)
    )
  refused({faces: [1, 'x'] as unknown as Writable}, 'faces[1]')
  refused({stops: [{position: 'far'}] as unknown as Writable}, 'stops[0].position')
  refused({stops: [{positon: 1}]}, 'positon')
  refused({modes: ['NEGATE', 'SIDEWAYS']}, 'modes[1]')
  refused({faces: {a: 1}}, 'faces')
  refused({key: [1, 2, 3, 4, 5]}, 'key')
  /* `faces` isn't remembered: a run without it gets the default, not the last value set. */
  echo({faces: [1, 2, 3, 4, 5]})
  assert.deepEqual(echo({}).faces, [])
})

test('a property that takes a list of keys', () => {
  /* The test app's `flags`: an array of strings is a list, which a Flags property takes. */
  cdcc.set(ctx, 'flags', ['SELECT', 'HIDE'])
  assert.deepEqual(cdcc.get(ctx, 'flags', {names: true}), ['SELECT', 'HIDE'])
  cdcc.set(ctx, 'flags', [])
  assert.equal(cdcc.get(ctx, 'flags'), 0)
  /* An enum takes a list of one key. */
  cdcc.set(ctx, 'mode', ['EDIT'])
  assert.equal(cdcc.get(ctx, 'mode'), 1)
  assert.throws(() => cdcc.set(ctx, 'mode', ['EDIT', 'OBJECT']), ScriptError)
  /* A String property no longer takes an array of strings. */
  assert.throws(
    () => cdcc.set(ctx, 'label', ['a', 'b']),
    (e: unknown) => e instanceof ScriptError && e.code === StatusCode.TypeMismatch
  )
  /* A vector property doesn't take a list. */
  assert.throws(() => cdcc.set(ctx, 'offset', list([1, 2, 3])), ScriptError)
  cdcc.set(ctx, 'offset', [1, 2, 3])
  assert.deepEqual(cdcc.get(ctx, 'offset'), [1, 2, 3])
})

test('members by path, and the path reader', () => {
  cdcc.set(ctx, 'weights', [0.5, 1.5, 2.5, 3.5, 4.5])
  assert.deepEqual(cdcc.get(ctx, 'weights'), [0.5, 1.5, 2.5, 3.5, 4.5])
  cdcc.set(ctx, 'weights', [1, 2, 3]) /* a vector, which a list of numbers takes */
  assert.deepEqual(cdcc.get(ctx, 'weights'), [1, 2, 3])
  cdcc.set(ctx, 'stops', [{position: 0.25, mode: 'NEGATE'}, {position: 2}])
  const stops = cdcc.get(ctx, 'stops') as {[name: string]: Value}[]
  assert.deepEqual(stops.map((s) => [s.position, s.mode]), [
    [0.25, 1],
    [1, 0], /* clamped, and the default */
  ])
  cdcc.set(ctx, 'blob', new Uint8Array([1, 2, 255]))
  assert.deepEqual(Array.from(cdcc.get(ctx, 'blob') as Uint8Array), [1, 2, 255])
  assert.throws(
    () => cdcc.set(ctx, 'stops', [{position: 'x'}] as unknown as Writable),
    (e: unknown) => e instanceof ScriptError && e.message.includes('stops[0].position')
  )

  /* The reader's packed form nests: a list of numbers, a list of struct values, bytes. */
  const reader = new cdcc.PathReader(ctx, ['weights', 'stops', 'blob', 'count'])
  reader.read()
  assert.deepEqual(reader.value(0), [1, 2, 3])
  const read = reader.value(1) as {[name: string]: Value}[]
  assert.equal(read.length, 2)
  assert.equal(Object.getPrototypeOf(read[0]), null)
  assert.deepEqual(read.map((s) => [s.position, s.mode]), [
    [0.25, 1],
    [1, 0],
  ])
  const blob = reader.value(2)
  assert.ok(blob instanceof Uint8Array)
  assert.deepEqual(Array.from(blob as Uint8Array), [1, 2, 255])
  /* What it reads again after a change. */
  cdcc.set(ctx, 'weights', [])
  cdcc.set(ctx, 'blob', new Uint8Array(0))
  reader.read()
  assert.deepEqual(reader.value(0), [])
  assert.equal((reader.value(2) as Uint8Array).length, 0)
  reader[Symbol.dispose]()
})

test('paths into a value, and the list commands', () => {
  cdcc.set(ctx, 'stops', [{position: 0.25, mode: 'NEGATE'}, {position: 1}])
  cdcc.set(ctx, 'weights', [0.5, 1.5, 2.5, 3.5, 4.5])
  assert.equal(cdcc.get(ctx, 'stops[0].position'), 0.25)
  assert.equal(cdcc.get(ctx, 'stops[0].mode', {names: true}), 'NEGATE')
  assert.equal(cdcc.get(ctx, 'stops[0].mode[NEGATE]'), true)
  assert.equal(cdcc.get(ctx, 'stops.length'), 2)
  assert.equal(cdcc.get(ctx, 'weights[4]'), 4.5)
  /* What a path into a value is. */
  assert.equal(cdcc.resolve(ctx, 'stops[0].position'), 'Float')
  assert.equal(cdcc.resolve(ctx, 'stops[0]'), 'StructValue')
  assert.equal(cdcc.resolve(ctx, 'stops'), 'List')
  assert.equal(cdcc.resolve(ctx, 'stops.length'), 'Length')
  assert.equal(cdcc.resolve(ctx, 'stops[0].mode[KEEP]'), 'EnumKey')
  assert.equal(cdcc.meta(ctx, 'stops[1].position').hardMax, 1)
  /* A key inside a value says which key, of what, and the item's name, as a member's key does. */
  const key = cdcc.meta(ctx, 'stops[0].mode[NEGATE]')
  assert.deepEqual([key.kind, key.key, key.of, key.default], ['EnumKey', 'NEGATE', 'Enum', false])
  assert.equal(cdcc.meta(ctx, 'stops[0].mode[KEEP]').default, true)
  /* A list member's metadata has its item def, and a struct value's its fields. */
  const whole = cdcc.meta(ctx, 'stops')
  assert.equal(whole.item?.name, 'item')
  assert.deepEqual(whole.item?.fields?.map((f) => f.name), ['position', 'mode'])
  assert.equal(cdcc.meta(ctx, 'blob').maxSize, 1 << 16)

  /* A layout's conditions take a list, its length, and a key inside a value. */
  for (const condition of ['stops', 'stops.length', '!weights', 'stops[0].mode[KEEP]', 'blob']) {
    assert.deepEqual(cdcc.validateLayout(ctx, `<layout><prop path="count" visibleIf="${condition}"/></layout>`), [], condition)
  }
  assert.equal(cdcc.validateLayout(ctx, '<layout><prop path="count" visibleIf="stops[0].position"/></layout>').length, 1)
  assert.equal(cdcc.validateLayout(ctx, '<layout><prop path="stops[0].position"/></layout>').length, 0)
  /* A write is one undo step, and leaves the other items. */
  cdcc.set(ctx, 'stops[1].position', 0.5)
  assert.equal(cdcc.get(ctx, 'stops[1].position'), 0.5)
  assert.equal(cdcc.get(ctx, 'stops[0].position'), 0.25)
  cdcc.undo(ctx)
  assert.equal(cdcc.get(ctx, 'stops[1].position'), 1)
  cdcc.set(ctx, 'stops[0].mode', 'KEEP')
  assert.equal(cdcc.get(ctx, 'stops[0].mode'), 0)
  /* Past the end is an error of the read, not of the path. */
  assert.throws(
    () => cdcc.get(ctx, 'stops[7].position'),
    (e: unknown) => e instanceof ScriptError && e.code === StatusCode.OutOfRange
  )
  assert.throws(() => cdcc.get(ctx, 'stops[0].positon'), ScriptError)

  /* The reader takes such paths, and says when a list no longer reaches one. */
  const reader = new cdcc.PathReader(ctx, ['stops[1].position', 'stops.length', 'weights[0]'])
  reader.read()
  assert.deepEqual([reader.value(0), reader.value(1), reader.value(2)], [1, 2, 0.5])

  /* The list commands, as a layout's button would run them. */
  assert.equal(cdcc.run(ctx, 'core.list.insert', {path: 'stops'}).index, 2)
  assert.equal(cdcc.get(ctx, 'stops.length'), 3)
  assert.equal(cdcc.get(ctx, 'stops[2].position'), 0)
  assert.equal(cdcc.run(ctx, 'core.list.insert', {path: 'stops', index: 0, from: 1}).index, 0)
  assert.equal(cdcc.get(ctx, 'stops[0].position'), 1)
  cdcc.run(ctx, 'core.list.move', {path: 'stops', from: 0, to: 3})
  assert.equal(cdcc.get(ctx, 'stops[3].position'), 1)
  cdcc.run(ctx, 'core.list.remove', {path: 'stops', index: 0})
  assert.equal(cdcc.get(ctx, 'stops.length'), 3)
  cdcc.undo(ctx)
  assert.equal(cdcc.get(ctx, 'stops.length'), 4)
  cdcc.invoke(ctx, "core.list.remove(path='weights')")
  assert.deepEqual(cdcc.get(ctx, 'weights'), [0.5, 1.5, 2.5, 3.5])
  assert.throws(
    () => cdcc.run(ctx, 'core.list.remove', {path: 'weights', index: 9}),
    (e: unknown) => e instanceof ScriptError && e.code === StatusCode.OutOfRange
  )
  cdcc.set(ctx, 'stops', [])
  reader.read()
  assert.equal(reader.value(1), 0)
  assert.throws(() => reader.value(0), ScriptError)
  reader[Symbol.dispose]()
})

test('large lists cross in one call each way', () => {
  const n = 100000
  const floats = Float64Array.from({length: n}, (_, i) => i + 0.5)
  const ints = Array.from({length: n}, (_, i) => i * 3)
  let t0 = performance.now()
  const f = through(floats)
  const tFloats = performance.now() - t0
  assert.equal((f.back as number[]).length, n)
  assert.equal((f.back as number[])[n - 1], n - 0.5)
  t0 = performance.now()
  const out = echo({faces: ints}).faces as number[]
  const tInts = performance.now() - t0
  assert.equal(out.length, n)
  assert.equal(out[n - 1], (n - 1) * 3)
  /* Item by item is tens of thousands of calls; in one call it is a few milliseconds. The limits
   * are loose enough for a Debug build on a busy machine. */
  console.log(`100,000 floats there and back: ${tFloats.toFixed(1)} ms; ints through a command: ${tInts.toFixed(1)} ms`)
  assert.ok(tFloats < 2000 && tInts < 4000, `${tFloats} ms, ${tInts} ms`)
  /* A pointer inside a list is a value in memory, and reads back as a Ref; null is an absent item. */
  const cube = cdcc.get(ctx, 'items["Cube"]') as Ref
  const refs = through(list([cube, null])).back as Value[]
  assert.ok(refs[0] instanceof Ref && (refs[0] as Ref).text === cube.text)
  assert.ok(refs.length === 2 && refs[1] === undefined)
})

test('a list of pointers: a command takes and gives one, and a member computes one', () => {
  cdcc.setScene(ctx, cdcc.newScene(ctx, 'Scene'))
  const add = (name: string) => cdcc.invoke(ctx, `core.object.new(name="${name}")`).object as Ref
  const a = add('a')
  const b = add('b')
  /* Which block a Ref is to, whatever struct it is typed as. */
  const id = (r: Ref | undefined) => cdcc.blockIdText(ctx, [r as Ref])
  /* An array of Refs is a list of pointers, and an absent item is `undefined` in its place. A Ref
   * of an object goes into a list whose items are of the struct that objects inherit from. */
  const out = echo({targets: list([a, undefined, b])}).targets as (Ref | undefined)[]
  assert.equal(out.length, 3)
  assert.ok(out[0] instanceof Ref && out[2] instanceof Ref && out[1] === undefined)
  assert.equal(id(out[0]), id(a))
  assert.equal(id(out[2]), id(b))
  assert.deepEqual(echo({targets: []}).targets, [])
  /* A length of two is a list here too: a Ref isn't a vector's component. */
  assert.equal((echo({targets: [a, b]}).targets as Ref[]).length, 2)
  /* By invocation: a path, a reference's text, and nothing. */
  const text = JSON.stringify(b.text)
  const inv = cdcc.invoke(ctx, `testapp.echo(targets=['scene.objects["a"]', '', ${text}])`).targets as (Ref | undefined)[]
  assert.ok(inv.length === 3 && inv[1] === undefined)
  assert.ok(id(inv[0]) === id(a) && id(inv[2]) === id(b))
  /* What isn't an object is refused, with its place. */
  const cube = cdcc.get(ctx, 'items["Cube"]') as Ref
  assert.throws(
    () => echo({targets: [a, cube, b]}),
    (e: unknown) => e instanceof ScriptError && /targets\[1\]/.test(e.message)
  )
  assert.throws(() => echo({targets: [1, 2, 3, 4, 5]}), ScriptError)

  /* The test app's `sceneObjects` is computed at each read, so it is read-only. */
  const all = cdcc.get(ctx, 'sceneObjects') as Ref[]
  assert.equal(all.length, 2)
  assert.deepEqual(all.map(id), [id(a), id(b)])
  assert.equal(cdcc.get(ctx, 'sceneObjects.length'), 2)
  const first = cdcc.get(ctx, 'sceneObjects[0]') as Ref
  assert.ok(first instanceof Ref && id(first) === id(a))
  assert.throws(() => cdcc.set(ctx, 'sceneObjects', []), ScriptError)
  const meta = cdcc.meta(ctx, 'sceneObjects')
  assert.equal(meta.item?.name, 'item')
  /* It is what the command takes, whole. */
  assert.equal((echo({targets: all}).targets as Ref[]).length, 2)
  /* The path reader gives the same. */
  const reader = new cdcc.PathReader(ctx, ['sceneObjects', 'sceneObjects[1]'])
  reader.read()
  const read = reader.value(0) as Ref[]
  assert.ok(read.length === 2 && read[1] instanceof Ref && read[1].text === all[1].text)
  assert.equal((reader.value(1) as Ref).text, all[1].text)
})
