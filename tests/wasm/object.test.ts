/**
 * Object types whose objects are a script's (source/coredcc/bind/ts/object.ts, bind/foreign_object.h): a
 * host's own objects seen by coredcc. run.mjs builds and runs it, on both backends.
 */
import assert from 'node:assert/strict'
import {spawnSync} from 'node:child_process'
import {afterEach, beforeEach, test} from 'node:test'

import * as cdcc from 'coredcc-script'
import {Ref, ScriptError, Session, StatusCode, type Context, type ObjectTypeSpec, type TransformTypeSpec} from 'coredcc-script'
import type {Host} from 'coredcc-gen/testapp/Host'
import * as app from 'coredcc-gen/testapp/functions'

import {isNapi} from './fixture.ts' /* loads the module or the addon */

const fails = (code: StatusCode, re: RegExp) => (e: unknown) =>
  e instanceof ScriptError && e.code === code && re.test(e.message)
const near = (a: ArrayLike<number>, b: ArrayLike<number>, eps = 1e-9) => {
  assert.equal(a.length, b.length)
  for (let i = 0; i < a.length; i++) assert.ok(Math.abs(a[i] - b[i]) < eps, `${Array.from(a)} isn't ${Array.from(b)}`)
}
const at = (x: number, y: number, z: number) => [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1]
/** An orthographic view of x and y from -10 to 10, 100 pixels wide: a pixel is 0.2 units, y down. */
const view: cdcc.ViewSpec = {
  viewport: [0, 0, 100, 100],
  view: at(0, 0, 0),
  proj: [0.1, 0, 0, 0, 0, 0.1, 0, 0, 0, 0, -0.05, 0, 0, 0, 0.5, 1],
  ortho: true,
}
/** Pixel of a world point, in that view. */
const pixel = (x: number, y: number) => [50 + x * 5, 50 - y * 5]

/** A host's object: a location and a uniform scale, and a box of half size `half` around its origin. */
interface HostObject {
  location: number[]
  scale: number
  half: number
}

/** The host's transform model: translate, then scale. */
const hostTransform: TransformTypeSpec = {
  id: 'host.ts',
  channels: {x: cdcc.float(0), y: cdcc.float(0), z: cdcc.float(0), s: cdcc.float(1)},
  distances: ['x', 'y', 'z'],
  evaluate({channels: [x, y, z, s]}, parent) {
    const local = [s, 0, 0, 0, 0, s, 0, 0, 0, 0, s, 0, x, y, z, 1]
    return {world: mul(parent.world, local), rotation: parent.rotation, localScale: [s, s, s]}
  },
  setWorld({channels}, target, parent) {
    const s = channels[3]
    return [target[12] - parent.world[12], target[13] - parent.world[13], target[14] - parent.world[14], s]
  },
}
const mul = (a: ArrayLike<number>, b: ArrayLike<number>) =>
  Array.from({length: 16}, (_, i) => {
    let sum = 0
    for (let k = 0; k < 4; k++) sum += a[k * 4 + (i % 4)] * b[Math.floor(i / 4) * 4 + k]
    return sum
  })

let session: Session
let ctx: Context
let objects: Map<number, HostObject>
let calls: {read: number; write: number; bounds: number; released: number[]}
let inWrite: (() => void) | undefined

const spec = (): ObjectTypeSpec => ({
  id: 'host.object',
  transformType: 'host.ts',
  read(key) {
    calls.read++
    const o = objects.get(key)!
    return [...o.location, o.scale]
  },
  writeChannels(key, [x, y, z, s]) {
    calls.write++
    inWrite?.()
    const o = objects.get(key)!
    o.location = [x, y, z]
    o.scale = s
  },
  localBounds(key) {
    calls.bounds++
    const h = objects.get(key)!.half
    return [-h, -h, -h, h, h, h]
  },
  release(key) {
    calls.released.push(key)
  },
})

const open = () => {
  const host = app.create() as Host
  session = new Session(host, app.context(host) as Context)
  ctx = session.ctx
  cdcc.setScene(ctx, cdcc.newScene(ctx, 'Scene'))
  objects = new Map()
  calls = {read: 0, write: 0, bounds: 0, released: []}
  inWrite = undefined
  cdcc.defineTransformType(ctx, hostTransform)
  cdcc.defineObjectType(ctx, spec())
}
beforeEach(open)
afterEach(() => {
  if (!session.disposed) session[Symbol.dispose]()
})

/** A host object and its coredcc object, linked into the scene. */
const make = (key: number, location: number[], half = 1, scale = 1) => {
  objects.set(key, {location, scale, half})
  const ref = cdcc.newObject(ctx, 'host.object', key, `o${key}`)
  cdcc.invoke(ctx, `core.scene.link(object="${ref.text}")`)
  return ref
}
const where = (o: Ref) => cdcc.worldMatrix(ctx, o).slice(12, 15)
const ids = (...refs: Ref[]) => cdcc.blockIdText(ctx, refs)

test('objects of a script type: evaluated with the script transform type', () => {
  const refs = [make(1, [1, 2, 3]), make(2, [-4, 0, 1], 1, 2), make(3, [0, 0, -2], 1, 0.5)]
  assert.ok(refs.every((r) => r instanceof Ref))
  cdcc.evaluateScene(ctx)
  const results = cdcc.sceneResults(ctx)
  assert.equal(results.placeCount, 3)
  for (const [i, key] of [1, 2, 3].entries()) {
    const o = objects.get(key)!
    const s = o.scale
    near(cdcc.worldMatrix(ctx, refs[i]), [s, 0, 0, 0, 0, s, 0, 0, 0, 0, s, 0, ...o.location, 1])
    assert.equal(cdcc.foreignObjectKey(ctx, refs[i]), key)
  }
  assert.ok(results.status.every((s) => s === cdcc.EvalStatus.Ok))
  /* The datapath sees them as scene objects. */
  assert.equal(cdcc.get(ctx, 'scene.objects[0].name'), 'o1')
  assert.equal(cdcc.get(ctx, 'scene.objects[0].transform.y'), 2)
})

test('applyDelta, undo and redo write the script object', () => {
  const o = make(1, [1, 0, 0])
  cdcc.invoke(ctx, `core.object.applyDelta(vector=(2, 0, 0) objects="${ids(o)}")`)
  near(objects.get(1)!.location, [3, 0, 0])
  cdcc.undo(ctx)
  near(objects.get(1)!.location, [1, 0, 0])
  cdcc.redo(ctx)
  near(objects.get(1)!.location, [3, 0, 0])
  near(where(o), [3, 0, 0])
  assert.ok(calls.write >= 3)
  /* The datapath writes through it too. */
  cdcc.set(ctx, 'scene.objects[0].transform.z', 5)
  assert.equal(objects.get(1)!.location[2], 5)
})

test('the transform gizmo drags a script object, and undo puts it back', () => {
  const o = make(1, [2, 0, 0])
  cdcc.invoke(ctx, `core.scene.select(objects="${ids(o)}")`)
  cdcc.setActiveTool(ctx, 'core.tool.transform')
  cdcc.evaluateScene(ctx)
  /* Find the X arrow: the gizmo is at the object, the arrow along +x. */
  const [px, py] = pixel(2, 0)
  let grabbed = false
  for (let dx = 4; dx <= 20 && !grabbed; dx++) {
    cdcc.sendToolEvent(ctx, view, {type: 'pointermove', x: px + dx, y: py})
    grabbed = cdcc.sendToolEvent(ctx, view, {type: 'pointerdown', x: px + dx, y: py, button: 0, buttons: 1})
    if (grabbed && !(cdcc.interactiveId(ctx) !== undefined)) {
      grabbed = false
      cdcc.sendToolEvent(ctx, view, {type: 'pointerup', x: px + dx, y: py, button: 0})
    }
    if (grabbed) {
      cdcc.sendToolEvent(ctx, view, {type: 'pointermove', x: px + dx + 10, y: py, buttons: 1})
      cdcc.sendToolEvent(ctx, view, {type: 'pointerup', x: px + dx + 10, y: py, button: 0})
    }
  }
  assert.ok(grabbed, 'the X arrow was not found')
  const moved = objects.get(1)!.location
  assert.ok(Math.abs(moved[0] - 4) < 1e-6, `moved to ${moved}`)
  near(moved.slice(1), [0, 0], 1e-6)
  cdcc.undo(ctx)
  near(objects.get(1)!.location, [2, 0, 0])
})

test('picking by local bounds, kept until invalidated', () => {
  const o = make(1, [6, 0, 0], 1)
  make(2, [-6, 0, 0], 0.5, 2)
  cdcc.evaluateScene(ctx)
  const [x, y] = pixel(6, 0)
  const hits = cdcc.pick(ctx, view, x, y)
  assert.equal(hits.length, 1)
  assert.equal(hits[0].object.text, o.text)
  /* Not where a world box taken as local would be (12, 0, 0). */
  const [fx, fy] = pixel(9, 0)
  assert.deepEqual(cdcc.pick(ctx, view, fx, fy), [])
  /* Scaled by its world matrix: half 0.5 at scale 2 covers [-7, -5]. */
  const [sx, sy] = pixel(-6.8, 0)
  assert.equal(cdcc.pick(ctx, view, sx, sy).length, 1)

  /* Asked once over two evaluations, and again after notifyChanged. */
  const before = calls.bounds
  objects.get(1)!.location = [6, 1, 0]
  cdcc.invoke(ctx, `core.object.applyDelta(vector=(0, 0, 0) objects="${ids(o)}")`)
  cdcc.evaluateScene(ctx)
  cdcc.evaluateScene(ctx)
  cdcc.pick(ctx, view, x, y)
  assert.equal(calls.bounds, before)
  objects.get(1)!.half = 3
  cdcc.notifyChanged(ctx, o)
  cdcc.evaluateScene(ctx)
  cdcc.pick(ctx, view, x, y)
  assert.equal(calls.bounds, before + 1)
})

test('a coredcc call from inside writeChannels is Busy; a throwing slot is a Status', () => {
  const o = make(1, [0, 0, 0])
  let inside: unknown
  inWrite = () => {
    try {
      cdcc.set(ctx, 'count', 1)
    } catch (e) {
      inside = e
    }
  }
  cdcc.invoke(ctx, `core.object.applyDelta(vector=(1, 0, 0) objects="${ids(o)}")`)
  assert.ok(inside instanceof ScriptError && inside.code === StatusCode.Busy, String(inside))
  inWrite = () => {
    throw new Error('boom')
  }
  assert.throws(
    () => cdcc.invoke(ctx, `core.object.applyDelta(vector=(1, 0, 0) objects="${ids(o)}")`),
    fails(StatusCode.Internal, /boom/)
  )
  near(objects.get(1)!.location, [1, 0, 0])
})

test('a throwing slot during a gizmo drag cancels it', () => {
  const o = make(1, [2, 0, 0])
  cdcc.invoke(ctx, `core.scene.select(objects="${ids(o)}")`)
  cdcc.setActiveTool(ctx, 'core.tool.transform')
  cdcc.evaluateScene(ctx)
  const [px, py] = pixel(2, 0)
  let x = 0
  for (let dx = 4; dx <= 20 && !x; dx++) {
    cdcc.sendToolEvent(ctx, view, {type: 'pointermove', x: px + dx, y: py})
    cdcc.sendToolEvent(ctx, view, {type: 'pointerdown', x: px + dx, y: py, button: 0, buttons: 1})
    if (cdcc.interactiveId(ctx) !== undefined) x = px + dx
    else cdcc.sendToolEvent(ctx, view, {type: 'pointerup', x: px + dx, y: py, button: 0})
  }
  assert.ok(x, 'the X arrow was not found')
  inWrite = () => {
    throw new Error('drag boom')
  }
  let thrown: unknown
  try {
    cdcc.sendToolEvent(ctx, view, {type: 'pointermove', x: x + 10, y: py, buttons: 1})
    cdcc.sendToolEvent(ctx, view, {type: 'pointerup', x: x + 10, y: py, button: 0})
  } catch (e) {
    thrown = e
  }
  inWrite = undefined
  assert.match(String(thrown), /drag boom/)
  assert.equal(cdcc.interactiveId(ctx), undefined)
  near(objects.get(1)!.location, [2, 0, 0])
  assert.equal(cdcc.canUndo(ctx), true) /* only the selection */
  cdcc.undo(ctx)
  near(objects.get(1)!.location, [2, 0, 0])
})

test('a save of a library holding one fails, naming the type', () => {
  make(1, [0, 0, 0])
  assert.throws(() => cdcc.saveLibrary(ctx), fails(StatusCode.FailedPrecondition, /host\.object/))
})

test('registration and newObject errors', () => {
  assert.throws(() => cdcc.defineObjectType(ctx, {...spec(), id: 'core.x'}), fails(StatusCode.InvalidArgument, /reserved/))
  assert.throws(() => cdcc.defineObjectType(ctx, {...spec(), id: 'flat'}), fails(StatusCode.InvalidArgument, /dotted/))
  assert.throws(() => cdcc.defineObjectType(ctx, {...spec(), id: 'host.other', transformType: 'host.nope'}), fails(StatusCode.NotFound, /host\.nope/))
  assert.throws(() => cdcc.defineObjectType(ctx, spec()), fails(StatusCode.AlreadyExists, /host\.object/))
  assert.throws(() => cdcc.defineObjectType(ctx, {...spec(), read: 1 as never}), /read must be/)
  assert.throws(() => cdcc.newObject(ctx, 'host.nope', 1), fails(StatusCode.NotFound, /host\.nope/))
  assert.throws(() => cdcc.newObject(ctx, 'host.object', 1.5), fails(StatusCode.InvalidArgument, /whole number/))
  assert.throws(() => cdcc.foreignObjectKey(ctx, cdcc.newScene(ctx, 'x')), fails(StatusCode.NotFound, /script's object/))
})

test('dropping the objects and the document releases each key once', () => {
  const a = make(1, [0, 0, 0])
  make(2, [1, 0, 0])
  make(3, [2, 0, 0])
  cdcc.invoke(ctx, `core.object.delete(objects="${ids(a)}")`)
  assert.deepEqual(calls.released, []) /* the history keeps it */
  session[Symbol.dispose]()
  assert.deepEqual(calls.released.sort(), [1, 2, 3])
})

/* Under N-API the TS layer's exit listener closes the sessions; WASM has none, so nothing does. */
for (const mode of ['sessions', 'finalizers'] as const) {
  const closes = mode === 'sessions' && isNapi
  test(`at exit, in ${mode} mode: ${closes ? 'released once each' : 'none released, no crash'}`, () => {
    const r = spawnSync(process.execPath, [process.env.SPIKE_TEARDOWN as string, mode, 'objects'], {encoding: 'utf8'})
    assert.equal(r.status, 0, r.stderr)
    const m = /objects released: (\d+)/.exec(r.stdout)
    assert.ok(m, r.stdout)
    assert.equal(Number(m[1]), closes ? 3 : 0)
  })
}

test('measure: evaluateScene and a pick over 1,000 script objects, against 1,000 C++ boxes', () => {
  const n = 1000
  let first = make(1, [-10, -6, 0], 0.2)
  for (let i = 1; i < n; i++) make(i + 1, [(i % 40) * 0.5 - 10, Math.floor(i / 40) * 0.5 - 6, 0], 0.2)
  const time = (fn: () => void) => {
    fn()
    const t0 = performance.now()
    for (let k = 0; k < 5; k++) fn()
    return (performance.now() - t0) / 5
  }
  const evalScript = time(() => {
    cdcc.invoke(ctx, `core.object.applyDelta(vector=(0, 0, 0) objects="${ids(first)}")`)
    cdcc.evaluateScene(ctx)
  })
  const pickScript = time(() => void cdcc.pick(ctx, view, 50, 50))
  /* Every object again: each is read by a script call. */
  const allScript = time(() => {
    cdcc.invoke(ctx, `core.object.applyDelta(vector=(0, 0, 0) objects="${ids(...cdcc.sceneObjects(ctx).map((r) => r!))}")`)
    cdcc.evaluateScene(ctx)
  })
  session[Symbol.dispose]()

  open()
  for (let i = 0; i < n; i++) {
    const box = app.addBox((ctx as unknown as {__host: Host}).__host, 0.2)
    const o = cdcc.invoke(ctx, `core.object.new(location=(${(i % 40) * 0.5 - 10}, ${Math.floor(i / 40) * 0.5 - 6}, 0) data="${box}")`).object as Ref
    if (i === 0) first = o
  }
  const evalBoxes = time(() => {
    cdcc.invoke(ctx, `core.object.applyDelta(vector=(0, 0, 0) objects="${ids(first)}")`)
    cdcc.evaluateScene(ctx)
  })
  const pickBoxes = time(() => void cdcc.pick(ctx, view, 50, 50))
  const allBoxes = time(() => {
    cdcc.invoke(ctx, `core.object.applyDelta(vector=(0, 0, 0) objects="${ids(...cdcc.sceneObjects(ctx).map((r) => r!))}")`)
    cdcc.evaluateScene(ctx)
  })
  console.log(
    `measure (${n} objects, ms): one moved, then evaluateScene: script ${evalScript.toFixed(2)} boxes ${evalBoxes.toFixed(2)}; ` +
      `all moved: script ${allScript.toFixed(2)} boxes ${allBoxes.toFixed(2)}; ` +
      `pick: script ${pickScript.toFixed(2)} boxes ${pickBoxes.toFixed(2)}`
  )
})
