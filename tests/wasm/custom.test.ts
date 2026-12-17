/**
 * Custom properties from a script (source/coredcc/scene/custom_properties.h, A5 plan stage U1): the four
 * commands, `custom["x"].value` read and written, undo and redo, and a script-defined object type's
 * `custom`. run.mjs builds and runs it, on both backends.
 */
import assert from 'node:assert/strict'
import {afterEach, beforeEach, test} from 'node:test'

import * as cdcc from 'coredcc-script'
import {list, Ref, ScriptError, Session, StatusCode, type Context, type Value, type Writable} from 'coredcc-script'
import type {Host} from 'coredcc-gen/testapp/Host'
import * as app from 'coredcc-gen/testapp/functions'

import './fixture.ts' /* loads the module or the addon */

let session: Session
let ctx: Context
let cube: Ref

beforeEach(() => {
  const host = app.create() as Host
  session = new Session(host, app.context(host) as Context)
  ctx = session.ctx
  cdcc.setScene(ctx, cdcc.newScene(ctx, 'Scene'))
  cube = cdcc.invoke(ctx, 'core.object.new(name="o")').object as Ref
})
afterEach(() => {
  if (!session.disposed) session[Symbol.dispose]()
})

const at = (name: string) => `scene.objects["o"].custom["${name}"].value`
const add = (name: string, kind: string, more: Record<string, Writable> = {}) =>
  cdcc.run(ctx, 'core.customProperty.add', {block: cube, name, kind, ...more})
const fails = (code: StatusCode, re: RegExp) => (e: unknown) =>
  e instanceof ScriptError && e.code === code && re.test(e.message)

/** A kind, what it reads unset, and a value written and read back. */
const kinds: [string, Record<string, Writable>, Value, Writable, Value][] = [
  ['BOOL', {}, false, true, true],
  ['INT', {}, 0, -3, -3],
  ['FLOAT', {}, 0, 0.5, 0.5],
  ['STRING', {}, '', 'hi', 'hi'],
  ['VEC3', {}, [0, 0, 0], [1, 2, 3], [1, 2, 3]],
  ['ENUM', {items: ['LOW', 'HIGH']}, 0, 'HIGH', 1],
  ['LIST', {itemKind: 'FLOAT'}, [], list([0.5, 1.5]), [0.5, 1.5]],
  ['LIST', {itemKind: 'STRING'}, [], ['a', 'b'], ['a', 'b']],
]

test('each kind: added, written, undone and redone', () => {
  for (const [i, [kind, more, unset, written, back]] of kinds.entries()) {
    const name = `p${i}`
    add(name, kind, more)
    assert.deepEqual(cdcc.get(ctx, at(name)), unset, kind)
    cdcc.set(ctx, at(name), written)
    assert.deepEqual(cdcc.get(ctx, at(name)), back, kind)
    cdcc.undo(ctx)
    assert.deepEqual(cdcc.get(ctx, at(name)), unset, kind)
    cdcc.undo(ctx)
    assert.throws(() => cdcc.get(ctx, at(name)), fails(StatusCode.NotFound, /no such item in 'custom'/), kind)
    cdcc.redo(ctx)
    cdcc.redo(ctx)
    assert.deepEqual(cdcc.get(ctx, at(name)), back, kind)
  }
  assert.equal(cdcc.get(ctx, 'scene.objects["o"].custom.length'), kinds.length)
})

test('the definition: its metadata, and the inputs canRun checks', () => {
  add('radius', 'FLOAT', {hardMin: 0, hardMax: 2, default: '1.5', uiName: 'Size', unit: 'LENGTH'})
  assert.equal(cdcc.get(ctx, at('radius')), 1.5)
  const meta = cdcc.meta(ctx, at('radius'))
  assert.equal(meta.hardMax, 2)
  assert.equal(meta.uiName, 'Size')
  assert.equal(cdcc.get(ctx, 'scene.objects["o"].custom["radius"].kind', {names: true}), 'FLOAT')
  cdcc.set(ctx, at('radius'), 9)
  assert.equal(cdcc.get(ctx, at('radius')), 2)
  /* writeValue, outside the history. */
  cdcc.write(ctx, at('radius'), 1)
  assert.equal(cdcc.get(ctx, at('radius')), 1)
  assert.throws(() => add('s', 'STRING', {hardMin: 0}), fails(StatusCode.InvalidArgument, /hardMin: only for a numeric kind/))
  assert.throws(() => add('not one', 'INT'), fails(StatusCode.InvalidArgument, /identifier/))
  assert.throws(() => add('radius', 'INT'), fails(StatusCode.AlreadyExists, /radius/))
  assert.throws(() => cdcc.set(ctx, at('radius'), 'abc'), ScriptError)
})

test('properties added from a script survive a save and a load (stage U2)', () => {
  add('radius', 'FLOAT', {hardMin: 0, hardMax: 2, default: '1.5', uiName: 'Size'})
  add('tags', 'LIST', {itemKind: 'STRING'})
  add('mode', 'ENUM', {items: ['LOW', 'HIGH']})
  add('maybe', 'INT', {optional: true})
  cdcc.set(ctx, at('radius'), 0.5)
  cdcc.set(ctx, at('tags'), ['a', 'b'])
  const scene = cdcc.get(ctx, 'scene') as Ref
  const {bytes} = cdcc.saveLibrary(ctx)

  /* A document of coredcc's own: another Runtime, which finds the definitions in the file. */
  const doc = cdcc.openDocument()
  try {
    cdcc.loadLibrary(doc.ctx, bytes)
    cdcc.setScene(doc.ctx, new Ref(scene.text))
    assert.equal(cdcc.get(doc.ctx, at('radius')), 0.5)
    assert.deepEqual(cdcc.get(doc.ctx, at('tags')), ['a', 'b'])
    assert.equal(cdcc.get(doc.ctx, at('mode')), 0) /* unset: the default */
    assert.equal(cdcc.get(doc.ctx, at('maybe')), undefined)
    const meta = cdcc.meta(doc.ctx, at('radius'))
    assert.equal(meta.hardMax, 2)
    assert.equal(meta.uiName, 'Size')
    assert.equal(cdcc.get(doc.ctx, 'scene.objects["o"].custom.length'), 4)
    /* Edited there, and saved again: the edit is kept, and the rest. */
    cdcc.set(doc.ctx, at('mode'), 'HIGH')
    cdcc.run(doc.ctx, 'core.customProperty.rename', {block: new Ref(cube.text), name: 'tags', to: 'labels'})
    const again = cdcc.saveLibrary(doc.ctx).bytes
    const third = cdcc.openDocument()
    try {
      cdcc.loadLibrary(third.ctx, again)
      cdcc.setScene(third.ctx, new Ref(scene.text))
      assert.equal(cdcc.get(third.ctx, at('mode')), 1)
      assert.deepEqual(cdcc.get(third.ctx, at('labels')), ['a', 'b'])
      assert.equal(cdcc.get(third.ctx, at('radius')), 0.5)
    } finally {
      third[Symbol.dispose]()
    }
  } finally {
    doc[Symbol.dispose]()
  }
})

test('rename and remove, undone, keep the values', () => {
  add('x', 'INT')
  cdcc.set(ctx, at('x'), 4)
  cdcc.run(ctx, 'core.customProperty.rename', {block: cube, name: 'x', to: 'y'})
  assert.equal(cdcc.get(ctx, at('y')), 4)
  cdcc.run(ctx, 'core.customProperty.remove', {block: cube, name: 'y'})
  assert.equal(cdcc.get(ctx, 'scene.objects["o"].custom.length'), 0)
  cdcc.undo(ctx)
  assert.equal(cdcc.get(ctx, at('y')), 4)
  cdcc.undo(ctx)
  assert.equal(cdcc.get(ctx, at('x')), 4)
  cdcc.undo(ctx)
  assert.equal(cdcc.get(ctx, at('x')), 0)
  /* By invocation, too. */
  cdcc.invoke(ctx, `core.customProperty.rename(block='scene.objects["o"]' name="x" to="z")`)
  assert.equal(cdcc.get(ctx, at('z')), 0)
})

test('edit changes a definition in place and clamps the value; undo brings both back', () => {
  add('size', 'FLOAT', {hardMin: 0, hardMax: 10, default: '1'})
  cdcc.set(ctx, at('size'), 8)
  cdcc.run(ctx, 'core.customProperty.edit', {block: cube, name: 'size', hardMax: 5, uiName: 'How big', default: '2'})
  assert.equal(cdcc.get(ctx, at('size')), 5)
  const meta = cdcc.meta(ctx, at('size'))
  assert.equal(meta.uiName, 'How big')
  assert.equal(meta.hardMax, 5)
  cdcc.undo(ctx)
  assert.equal(cdcc.get(ctx, at('size')), 8)
  assert.equal(cdcc.meta(ctx, at('size')).hardMax, 10)
  cdcc.invoke(ctx, `core.customProperty.edit(block='scene.objects["o"]' name="size" clear="HARD_MIN|HARD_MAX")`)
  assert.equal(cdcc.meta(ctx, at('size')).hardMax, undefined)
  assert.throws(
    () => cdcc.run(ctx, 'core.customProperty.edit', {block: cube, name: 'size', hardMax: 0.5}),
    fails(StatusCode.InvalidArgument, /give another default/)
  )
})

test('a list of pointers (stage U3): {$ref} both ways, undo, a target deleted, a save and a load', () => {
  const other = cdcc.invoke(ctx, 'core.object.new(name="p")').object as Ref
  add('friends', 'LIST', {itemKind: 'POINTER', target: 'coredcc.Object'})
  assert.deepEqual(cdcc.get(ctx, at('friends')), [])
  cdcc.set(ctx, at('friends'), [other, cube])
  const back = cdcc.get(ctx, at('friends')) as Ref[]
  assert.deepEqual(
    back.map((r) => r.text),
    [other.text, cube.text],
  )
  assert.ok(back[0] instanceof Ref)
  /* A Ref made from its text, as one that crossed a wire is. */
  cdcc.set(ctx, at('friends'), [new Ref(cube.text)])
  assert.equal((cdcc.get(ctx, at('friends')) as Ref[])[0].text, cube.text)
  assert.equal((cdcc.get(ctx, `${at('friends')}[0]`) as Ref).text, cube.text)
  cdcc.undo(ctx)
  assert.equal((cdcc.get(ctx, at('friends')) as Ref[]).length, 2)
  /* The scene isn't an object. */
  assert.throws(() => cdcc.set(ctx, at('friends'), [cdcc.get(ctx, 'scene') as Ref]), ScriptError)
  assert.throws(() => add('bad', 'LIST', {itemKind: 'POINTER'}), fails(StatusCode.InvalidArgument, /target/))
  cdcc.run(ctx, 'core.block.delete', {block: other})
  assert.deepEqual(
    (cdcc.get(ctx, at('friends')) as (Ref | undefined)[]).map((r) => r?.text),
    [undefined, cube.text],
  )
  cdcc.undo(ctx)
  assert.equal((cdcc.get(ctx, at('friends')) as Ref[])[0].text, other.text)
  const scene = cdcc.get(ctx, 'scene') as Ref
  const {bytes} = cdcc.saveLibrary(ctx)
  const doc = cdcc.openDocument()
  try {
    cdcc.loadLibrary(doc.ctx, bytes)
    cdcc.setScene(doc.ctx, new Ref(scene.text))
    assert.deepEqual(
      (cdcc.get(doc.ctx, at('friends')) as Ref[]).map((r) => r.text),
      [other.text, cube.text],
    )
  } finally {
    doc[Symbol.dispose]()
  }
})

test('a pointer (stage U3): {$ref} both ways, a path through it, undo, a target deleted, a save and a load', () => {
  const other = cdcc.invoke(ctx, 'core.object.new(name="q")').object as Ref
  add('buddy', 'POINTER', {target: 'coredcc.Object'})
  assert.equal(cdcc.get(ctx, at('buddy')), undefined)
  cdcc.set(ctx, at('buddy'), other)
  const back = cdcc.get(ctx, at('buddy')) as Ref
  assert.ok(back instanceof Ref)
  assert.equal(back.text, other.text)
  cdcc.set(ctx, at('buddy'), new Ref(cube.text))
  assert.equal((cdcc.get(ctx, at('buddy')) as Ref).text, cube.text)
  /* Through it: the target's own members, written with undo. */
  cdcc.set(ctx, `${at('buddy')}.transform.location`, [1, 2, 3])
  assert.deepEqual(cdcc.get(ctx, `${at('buddy')}.transform.location`), [1, 2, 3])
  cdcc.undo(ctx)
  cdcc.undo(ctx)
  assert.equal((cdcc.get(ctx, at('buddy')) as Ref).text, other.text)
  assert.throws(() => cdcc.set(ctx, at('buddy'), cdcc.get(ctx, 'scene') as Ref), ScriptError)
  cdcc.run(ctx, 'core.block.delete', {block: other})
  assert.equal(cdcc.get(ctx, at('buddy')), undefined)
  cdcc.undo(ctx)
  assert.equal((cdcc.get(ctx, at('buddy')) as Ref).text, other.text)
  const scene = cdcc.get(ctx, 'scene') as Ref
  const {bytes} = cdcc.saveLibrary(ctx)
  const doc = cdcc.openDocument()
  try {
    cdcc.loadLibrary(doc.ctx, bytes)
    cdcc.setScene(doc.ctx, new Ref(scene.text))
    assert.equal((cdcc.get(doc.ctx, at('buddy')) as Ref).text, other.text)
  } finally {
    doc[Symbol.dispose]()
  }
})

test("a script-defined object type's objects have `custom`", () => {
  cdcc.defineTransformType(ctx, {
    id: 'script.still',
    channels: {x: cdcc.float(0)},
    evaluate: (_object, parent) => ({world: parent.world, rotation: parent.rotation}),
    setWorld: ({channels}) => [channels[0]],
  })
  cdcc.defineObjectType(ctx, {id: 'script.thing', transformType: 'script.still', read: () => [0], writeChannels: () => {}})
  const thing = cdcc.newForeignObject(ctx, 'script.thing', 1, 'thing')
  cdcc.invoke(ctx, `core.scene.link(object="${thing.text}")`)
  cdcc.run(ctx, 'core.customProperty.add', {block: thing, name: 'note', kind: 'STRING'})
  const path = 'scene.objects["thing"].custom["note"].value'
  cdcc.set(ctx, path, 'kept')
  assert.equal(cdcc.get(ctx, path), 'kept')
  cdcc.undo(ctx)
  assert.equal(cdcc.get(ctx, path), '')
})

/* The light families (attachments-and-light plan, stage U1): `unit` by key or by the family's
 * number, and the luminance symbol, which isn't ASCII, both ways across the boundary. */
test('light units: keys, numbers, and cd/m² through a script', () => {
  const nits = 'cd/m²'
  assert.equal(nits, 'cd/m²') /* the source is UTF-8 */
  add('glow', 'FLOAT', {unit: 'LUMINANCE', default: '250'})
  const meta = cdcc.meta(ctx, at('glow'))
  assert.equal(meta.unit, 'Luminance')
  assert.equal(cdcc.format(ctx, at('glow')), `250 ${nits}`)
  assert.equal(cdcc.parse(ctx, at('glow'), `3 ${nits}`), 3)
  assert.equal(cdcc.parse(ctx, at('glow'), '4 nits'), 4)
  assert.equal(cdcc.formatUnit(5, meta), `5 ${nits}`)
  assert.equal(cdcc.parseUnit(`6 ${nits}`, meta), 6)
  assert.equal(cdcc.formatUnit(5, {unit: 'Luminance', displayUnit: 'nits'}), `5 ${nits}`)

  /* The `unit` input takes the family's number too: 6 to 8 are the light families, 9 is Exposure. */
  const families: [number, string][] = [[6, 'Illuminance'], [7, 'LuminousIntensity'], [8, 'Luminance'], [9, 'Exposure']]
  for (const [n, family] of families) {
    add(`n${n}`, 'FLOAT', {unit: n})
    assert.equal(cdcc.meta(ctx, at(`n${n}`)).unit, family)
  }
  assert.throws(() => add('n10', 'FLOAT', {unit: 10}), fails(StatusCode.OutOfRange, /unit: 10 is not one of its values/))
  add('ev', 'FLOAT', {unit: 'EXPOSURE', default: '15'})
  assert.equal(cdcc.format(ctx, at('ev')), '15 EV')
  assert.equal(cdcc.parse(ctx, at('ev'), '12 EV'), 12)

  add('sun', 'FLOAT', {unit: 'ILLUMINANCE', default: '107.63910416709722'})
  assert.equal(cdcc.format(ctx, at('sun')), '107.639 lx')
  cdcc.set(ctx, 'scene.units.illuminanceUnit', 'footcandle')
  assert.equal(cdcc.format(ctx, at('sun')), '10 fc')
  assert.equal(cdcc.get(ctx, 'scene.units.illuminanceUnit', {names: true}), 'footcandle')
})
