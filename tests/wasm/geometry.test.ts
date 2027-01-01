/**
 * Render geometry from a script's object type (source/coredcc/bind/ts/geometry.ts, docs/render-geometry.md):
 * the test app keeps buffers for an object as a renderer would (testapp::geometryUpdate), and the script fills
 * them. run.mjs builds and runs it, on both backends.
 */
import assert from 'node:assert/strict'
import {afterEach, beforeEach, test} from 'node:test'

import * as cdcc from 'coredcc-script'
import {GeometryChangeSink, GeometrySink, kGeometryNoMaterial, Ref, ScriptError, Session, StatusCode, type Context, type GeometryRun, type ObjectTypeSpec} from 'coredcc-script'
import * as cd from 'coredcc-gen/coredcc/functions'
import type {Host} from 'coredcc-gen/testapp/Host'
import * as app from 'coredcc-gen/testapp/functions'

import {backend, isNapi} from './fixture.ts' /* loads the module or the addon */

/** What testapp::geometryUpdate reports. Runs are pairs: first, count. A group is a material number, its first
 * index and its index count. */
interface Report {
  code: StatusCode
  message: string
  sticky: boolean
  invalid: string
  valid: boolean
  vertices: number
  indexCount: number
  changed: boolean
  changedAll: boolean
  resized: boolean
  positions: number[][]
  indices: number[][]
  attributes: {name: string; given: boolean; changed: number[][]}[]
  bounds: (number | string)[]
  names: string[]
  namesChanged: boolean
  materials: number[][]
  groups: number[][]
  groupedAll: boolean
  grouped: number[][]
  skipped: number
  approximated: number
}

/** A host's mesh. The script keeps it; coredcc asks for it by key. */
interface Mesh {
  version: number
  positions: Float32Array
  indices: Uint32Array
  uvs: Float32Array
  /** A number for each triangle, and what the numbers are called. */
  materials?: Uint32Array
  names?: string[]
}

/* 0.1 isn't a float: what arrives has to be the float nearest to it, as the array holds it. */
const tetrahedron = (): Mesh => ({
  version: 1,
  positions: new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0, 0.1, 0.2, 1]),
  indices: new Uint32Array([0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3]),
  uvs: new Float32Array([0, 0, 1, 0, 0, 1, 0.3, 0.7]),
})

let session: Session
let ctx: Context
let host: Host
let meshes: Map<number, Mesh>
let calls: {version: number; fill: number; changes: number; since: number[]; names: number}
/** What the next `fill`, `version`, `changes` and `materialNames` do instead of the usual. */
let inFill: ((key: number, sink: GeometrySink) => unknown) | undefined
let inVersion: ((key: number) => unknown) | undefined
let inChanges: ((key: number, since: number, sink: GeometryChangeSink) => void) | undefined
let inNames: ((key: number) => unknown) | undefined
/** What the last `fill` was asked for. */
let asked: {all: boolean; positions: GeometryRun[]; indices: GeometryRun[]; uv: GeometryRun[]; normal: GeometryRun[]}
let askedMaterials: GeometryRun[]
let lastSink: GeometrySink | undefined

/** Writes what the sink asks for, as a script that keeps whole arrays would. */
const fillFrom = (mesh: Mesh, sink: GeometrySink) => {
  sink.begin(mesh.positions.length / 3, mesh.indices.length)
  if (sink.wantsAll) {
    sink.writePositions(0, mesh.positions)
    sink.writeIndices(0, mesh.indices)
    sink.writeAttribute('uv', 0, mesh.uvs)
    if (mesh.materials) sink.writeMaterials(0, mesh.materials)
    return
  }
  for (const r of sink.positionRuns) sink.writePositions(r.first, mesh.positions.subarray(r.first * 3, (r.first + r.count) * 3))
  for (const r of sink.attributeRuns('uv')) sink.writeAttribute('uv', r.first, mesh.uvs.subarray(r.first * 2, (r.first + r.count) * 2))
  for (const r of sink.indexRuns) sink.writeIndices(r.first, mesh.indices.subarray(r.first, r.first + r.count))
  for (const r of sink.materialRuns) sink.writeMaterials(r.first, mesh.materials!.subarray(r.first, r.first + r.count))
}

const base = (id: string): ObjectTypeSpec => ({
  id,
  transformType: 'host.one',
  read: () => [0],
  writeChannels() {},
})
const version = (key: number) => {
  calls.version++
  return (inVersion ? inVersion(key) : meshes.get(key)!.version) as number
}
const fill = (key: number, sink: GeometrySink) => {
  calls.fill++
  lastSink = sink
  asked = {all: sink.wantsAll, positions: sink.positionRuns, indices: sink.indexRuns, uv: sink.attributeRuns('uv'), normal: sink.attributeRuns('normal')}
  askedMaterials = sink.materialRuns
  return (inFill ? inFill(key, sink) : fillFrom(meshes.get(key)!, sink)) as void
}
const changes = (key: number, since: number, sink: GeometryChangeSink) => {
  calls.changes++
  calls.since.push(since)
  inChanges?.(key, since, sink)
}
const materialNames = (key: number) => {
  calls.names++
  return (inNames ? inNames(key) : meshes.get(key)!.names) as string[]
}

beforeEach(() => {
  host = app.create() as Host
  session = new Session(host, app.context(host) as Context)
  ctx = session.ctx
  meshes = new Map()
  calls = {version: 0, fill: 0, changes: 0, since: [], names: 0}
  inFill = inVersion = inChanges = inNames = undefined
  lastSink = undefined
  cdcc.defineTransformType(ctx, {
    id: 'host.one',
    channels: {x: cdcc.float(0)},
    evaluate: (_state, parent) => ({world: parent.world, rotation: parent.rotation, localScale: [1, 1, 1]}),
    setWorld: () => [0],
  })
  /* Four types: without geometry, with fills only, with `changes`, and with names for its materials too. */
  cdcc.defineObjectType(ctx, base('host.plain'))
  cdcc.defineObjectType(ctx, {...base('host.mesh'), renderGeometry: {version, fill}})
  cdcc.defineObjectType(ctx, {...base('host.live'), renderGeometry: {version, fill, changes}})
  cdcc.defineObjectType(ctx, {...base('host.painted'), renderGeometry: {version, fill, changes, materialNames}})
})
afterEach(() => {
  if (!session.disposed) session[Symbol.dispose]()
})

const make = (type: string, key: number): Ref => {
  meshes.set(key, tetrahedron())
  return cdcc.newForeignObject(ctx, type, key, `o${key}`)
}
/** One frame of the test app's renderer for `object`. A script's failure never stays behind as a sticky
 * error, and what the buffers hold is always consistent. */
const update = (object: Ref): Report => {
  const r = JSON.parse(app.geometryUpdate(host, object.text)) as Report
  assert.equal(r.sticky, false, r.message)
  assert.equal(r.invalid, '')
  return r
}
const values = (object: Ref, what: string) => JSON.parse(app.geometryValues(host, object.text, what)) as number[]
const given = (r: Report) => r.attributes.filter((a) => a.given).map((a) => a.name)
/** An update that fails with `code` and a message matching `re`, leaving nothing. */
const fails = (object: Ref, code: StatusCode, re: RegExp) => {
  const r = update(object)
  assert.equal(StatusCode[r.code], StatusCode[code], r.message)
  assert.match(r.message, re)
  assert.deepEqual([r.valid, r.vertices, r.indexCount], [false, 0, 0])
  return r
}

test('a script object type gives a tetrahedron; typed arrays reach the buffers unchanged', () => {
  const o = make('host.mesh', 1)
  const mesh = meshes.get(1)!
  /* A view that starts inside its buffer: the offset has to be honoured. */
  const padded = new Float32Array(15)
  padded.set(mesh.positions, 3)
  mesh.positions = padded.subarray(3)

  const r = update(o)
  assert.equal(r.code, StatusCode.Ok, r.message)
  assert.deepEqual([r.valid, r.vertices, r.indexCount, r.changed, r.changedAll], [true, 4, 12, true, true])
  assert.deepEqual(values(o, 'positions'), Array.from(mesh.positions))
  assert.deepEqual(values(o, 'indices'), Array.from(mesh.indices))
  assert.deepEqual(values(o, 'uv'), Array.from(mesh.uvs))
  assert.equal(values(o, 'positions')[9], Math.fround(0.1))
  /* The script gave `uv`: normals are computed, and the others get their defaults. */
  assert.deepEqual(given(r), ['uv'])
  const normals = values(o, 'normal')
  for (let v = 0; v < 4; v++) assert.ok(Math.abs(Math.hypot(...normals.slice(v * 3, v * 3 + 3)) - 1) < 1e-4)
  assert.deepEqual(values(o, 'color'), Array(16).fill(1))
  assert.deepEqual(values(o, 'weight'), Array(4).fill(0.5))
  assert.deepEqual(r.bounds, [0, 0, 0, 1, 1, 1])

  /* The version is asked each frame, and nothing else while it stays. */
  const again = update(o)
  assert.deepEqual([calls.version, calls.fill, again.changed], [2, 1, false])
})

test('the sink says what is wanted, and is closed when the slot returns', () => {
  const o = make('host.mesh', 1)
  let seen: unknown
  inFill = (key, sink) => {
    seen = {
      names: sink.attributeNames,
      count: sink.attributeCount,
      components: ['normal', 'uv', 'color', 'weight', 'nope'].map((n) => sink.attributeComponentCount(n)),
      index: [sink.attributeIndex('color'), sink.attributeIndex('nope')],
      all: sink.wantsAll,
      runs: [sink.positionRuns, sink.indexRuns, sink.attributeRuns('uv'), sink.attributeRuns('nope')],
    }
    fillFrom(meshes.get(key)!, sink)
    /* By name, an attribute no one asked for is skipped: a script writes what it has. */
    assert.equal(sink.writeAttribute('nope', 0, new Float32Array(4)), false)
    assert.equal(sink.writeAttribute('uv', 0, meshes.get(key)!.uvs), true)
    assert.throws(() => sink.writeAttribute('nope', 0, [0] as never), /takes a Float32Array/)
    sink.setBounds([-1, -1, -1, 2, 2, 2])
    sink.setSkipped(2)
    sink.setApproximated(1)
  }
  const r = update(o)
  assert.equal(r.code, StatusCode.Ok, r.message)
  assert.deepEqual(seen, {
    names: ['normal', 'uv', 'color', 'weight'],
    count: 4,
    components: [3, 2, 4, 1, 0],
    index: [2, -1],
    all: true,
    runs: [[], [], [], []],
  })
  assert.deepEqual([r.bounds, r.skipped, r.approximated], [[-1, -1, -1, 2, 2, 2], 2, 1])
  /* Kept past its call, it throws instead of writing to buffers it no longer has. */
  assert.throws(() => lastSink!.begin(1, 3), /valid during the call/)
  assert.throws(() => lastSink!.writePositions(0, new Float32Array(3)), /valid during the call/)
  assert.throws(() => lastSink!.wantsAll, /valid during the call/)
})

test('a failing script fails the update with its message, and leaves no sticky error', () => {
  const o = make('host.mesh', 1)
  const mesh = meshes.get(1)!
  assert.equal(update(o).code, StatusCode.Ok)

  /* A throw in `fill`. The script isn't asked to fill that version again. */
  mesh.version = 2
  inFill = () => {
    throw new Error('fill boom')
  }
  fails(o, StatusCode.Internal, /fill boom/)
  const fills = calls.fill
  const r = fails(o, StatusCode.Internal, /fill boom/)
  assert.equal(calls.fill, fills)
  assert.ok(r.changedAll || !r.changed)
  /* The next version recovers. */
  inFill = undefined
  mesh.version = 3
  assert.deepEqual([update(o).valid, values(o, 'positions').length], [true, 12])

  /* A write of the wrong length fails it, even when the script catches the error. */
  const each: [RegExp, StatusCode, (sink: GeometrySink) => unknown][] = [
    [/whole vertices/, StatusCode.InvalidArgument, (s) => {
      s.begin(4, 12)
      try {
        s.writePositions(0, new Float32Array(4))
      } catch (e) {
        assert.ok(e instanceof ScriptError && e.code === StatusCode.InvalidArgument, String(e))
      }
    }],
    /* Uncaught, the ScriptError's code and message are the update's. */
    [/GeometrySink: /, StatusCode.OutOfRange, (s) => (s.begin(4, 12), s.writeIndices(10, new Uint32Array(3)))],
    [/takes a Float32Array/, StatusCode.Internal, (s) => (s.begin(4, 12), s.writePositions(0, [0, 0, 0] as never))],
    [/takes a Uint32Array/, StatusCode.Internal, (s) => (s.begin(4, 12), s.writeIndices(0, new Uint16Array(3) as never))],
    [/wasn't asked for/, StatusCode.InvalidArgument, (s) => (s.begin(4, 12), s.writeAttribute(9, 0, new Float32Array(4)))],
    [/whole number/, StatusCode.Internal, (s) => s.begin(-1, 12)],
    [/whole number/, StatusCode.Internal, (s) => s.begin(4.5, 12)],
    [/without calling begin/, StatusCode.FailedPrecondition, () => undefined],
    [/of 4 positions/, StatusCode.FailedPrecondition, (s) => s.begin(4, 12)],
    [/an index of 9/, StatusCode.OutOfRange, (s) => {
      fillFrom(mesh, s)
      s.writeIndices(0, new Uint32Array([9, 0, 1]))
    }],
    [/isn't finite/, StatusCode.InvalidArgument, (s) => {
      fillFrom(mesh, s)
      s.writePositions(1, new Float32Array([NaN, 0, 0]))
    }],
    [/synchronous/, StatusCode.Internal, async () => undefined],
  ]
  for (const [re, code, body] of each) {
    mesh.version++
    inFill = (_key, sink) => body(sink)
    fails(o, code, re)
  }
  inFill = undefined
  mesh.version++
  assert.equal(update(o).valid, true)

  /* A version that isn't a whole number above 0, or isn't a number; a throw in `version`. Each is asked again. */
  for (const bad of [0, -3, 1.5, NaN, 2 ** 53 + 2]) {
    inVersion = () => bad
    fails(o, StatusCode.InvalidArgument, /whole number from 1 to 2\^53/)
  }
  inVersion = () => 'seven'
  fails(o, StatusCode.Internal, /returned no number/)
  inVersion = () => {
    throw new Error('version boom')
  }
  fails(o, StatusCode.Internal, /version boom/)
  const asks = calls.version
  fails(o, StatusCode.Internal, /version boom/)
  assert.equal(calls.version, asks + 1)
  inVersion = undefined
  assert.equal(update(o).valid, true)
})

test('renderGeometry needs version and fill', () => {
  const type = (renderGeometry: unknown) => ({...base('host.bad'), renderGeometry}) as ObjectTypeSpec
  assert.throws(() => cdcc.defineObjectType(ctx, type({version})), /host\.bad: renderGeometry\.fill must be a function/)
  assert.throws(() => cdcc.defineObjectType(ctx, type({fill})), /renderGeometry\.version must be a function/)
  assert.throws(() => cdcc.defineObjectType(ctx, type({version, fill, changes: 1})), /renderGeometry\.changes must be a function/)
  assert.throws(() => cdcc.defineObjectType(ctx, type({version, fill, materialNames: ['brick']})), /renderGeometry\.materialNames must be a function/)
  assert.throws(() => cdcc.defineObjectType(ctx, type({materialNames})), /renderGeometry\.version must be a function/)
  assert.throws(() => cdcc.defineObjectType(ctx, type(7)), /renderGeometry must be an object/)
  /* C++ refuses the slots too, for a host that registers without this layer. */
  const wrong = ['geometryVersion', 'geometryFill', 'geometryChanges', 'geometryVersion geometryChanges', 'geometryMaterialNames', 'geometryVersion geometryMaterialNames']
  for (const slots of wrong) {
    const handle = backend.foreignHandle({})
    const s = cd.registerForeignObjectType(ctx, 'host.bad', 'host.one', handle, `read writeChannels ${slots}`, 1)
    try {
      assert.equal(StatusCode[s.code()], StatusCode[StatusCode.InvalidArgument])
      assert.match(s.message(), /^registerForeignObjectType: .*geometryVersion and geometryFill come together/)
    } finally {
      s[Symbol.dispose]()
    }
  }
  /* Nothing of the type was left: it registers now. */
  cdcc.defineObjectType(ctx, type({version, fill}))
})

test('an object type without renderGeometry has no capability', () => {
  const o = make('host.plain', 1)
  const r = update(o)
  assert.equal(StatusCode[r.code], StatusCode[StatusCode.NotFound])
  assert.match(r.message, /no render geometry/)
  assert.deepEqual([r.valid, calls.version, calls.fill], [false, 0, 0])
})

test('without changes, another version is a fill of everything', () => {
  const o = make('host.mesh', 1)
  const mesh = meshes.get(1)!
  update(o)
  mesh.version = 2
  mesh.positions[3] = 4
  const r = update(o)
  assert.deepEqual([r.changed, r.changedAll, calls.fill, asked.all], [true, true, 2, true])
  assert.equal(values(o, 'positions')[3], 4)
})

test('with changes, the script is asked for the runs it listed', () => {
  const o = make('host.live', 1)
  const mesh = meshes.get(1)!
  /* The first update fills everything, because there is no earlier fill to compare with. */
  assert.deepEqual([update(o).changedAll, calls.changes], [true, 0])

  /* A moved vertex: its position and its attributes, and the normals coredcc computes. */
  mesh.version = 5
  mesh.positions[7] = 3
  let kept: GeometryChangeSink | undefined
  inChanges = (_key, _since, sink) => {
    kept = sink
    sink.vertices(2, 1)
  }
  let r = update(o)
  assert.throws(() => kept!.all(), /valid during the call/)
  assert.deepEqual(calls.since, [1])
  assert.deepEqual(asked, {all: false, positions: [{first: 2, count: 1}], indices: [], uv: [{first: 2, count: 1}], normal: []})
  assert.deepEqual([r.changedAll, r.resized, r.positions, r.indices], [false, false, [[2, 1]], []])
  assert.deepEqual(r.attributes.map((a) => a.changed), [[[0, 4]], [[2, 1]], [], []])
  assert.equal(values(o, 'positions')[7], 3)

  /* One attribute of two vertices, and one the renderer didn't ask for. */
  mesh.version = 6
  mesh.uvs[2] = 0.5
  inChanges = (_key, _since, sink) => {
    sink.attribute('uv', 1, 1)
    sink.attribute('uv', 3, 1)
    sink.attribute('paint', 0, 4)
  }
  r = update(o)
  assert.deepEqual(asked, {all: false, positions: [], indices: [], uv: [{first: 1, count: 1}, {first: 3, count: 1}], normal: []})
  assert.deepEqual([r.positions, r.attributes[0].changed, r.attributes[1].changed], [[], [], [[1, 1], [3, 1]]])
  assert.equal(values(o, 'uv')[2], 0.5)

  /* A vertex and a triangle more: the tail is asked for without being listed. */
  mesh.version = 7
  mesh.positions = new Float32Array([...mesh.positions, 2, 2, 2])
  mesh.uvs = new Float32Array([...mesh.uvs, 1, 1])
  mesh.indices = new Uint32Array([...mesh.indices, 1, 2, 4])
  inChanges = (_key, _since, sink) => sink.resize(5, 15)
  r = update(o)
  assert.deepEqual(asked, {all: false, positions: [{first: 4, count: 1}], indices: [{first: 12, count: 3}], uv: [{first: 4, count: 1}], normal: []})
  assert.deepEqual([r.resized, r.vertices, r.indexCount, r.positions, r.indices], [true, 5, 15, [[4, 1]], [[12, 3]]])
  assert.deepEqual(values(o, 'indices').slice(12), [1, 2, 4])

  /* Nothing told: the version changed and the geometry didn't. */
  mesh.version = 8
  inChanges = undefined
  const fills = calls.fill
  r = update(o)
  assert.deepEqual([r.changed, calls.fill, calls.since.at(-1)], [false, fills, 7])

  /* `all`, and a throw, which fails the update. */
  mesh.version = 9
  inChanges = (_key, _since, sink) => sink.all()
  r = update(o)
  assert.deepEqual([r.changedAll, asked.all], [true, true])
  mesh.version = 10
  inChanges = () => {
    throw new Error('changes boom')
  }
  fails(o, StatusCode.Internal, /changes boom/)
  mesh.version = 11
  inChanges = (_key, _since, sink) => sink.vertices(9, 1)
  assert.equal(update(o).valid, true) /* after a failure there is nothing to compare with: a full fill */
  /* A run coredcc refuses throws in `changes`, which has no Status to return: the message is kept. */
  mesh.version = 12
  fails(o, StatusCode.Internal, /OutOfRange: GeometryChangeSink: a run outside the sizes/)
})

/** An object of host.painted: brick, but for its second triangle, which is glass. */
const makePainted = (key: number): [Ref, Mesh] => {
  const o = make('host.painted', key)
  const mesh = Object.assign(meshes.get(key)!, {materials: new Uint32Array([0, 1, 0, 0]), names: ['brick', 'glass']})
  return [o, mesh]
}

test('a script mesh of two materials: numbers, names, and groups to draw', () => {
  const [o, mesh] = makePainted(1)
  let r = update(o)
  assert.equal(r.code, StatusCode.Ok, r.message)
  assert.deepEqual([r.names, r.namesChanged, r.changedAll, askedMaterials], [['brick', 'glass'], true, true, []])
  assert.deepEqual(values(o, 'materials'), [0, 1, 0, 0])
  /* Three triangles of brick, then the one of glass. */
  assert.deepEqual([r.groups, r.groupedAll], [[[0, 0, 9], [1, 9, 3]], true])
  assert.deepEqual(values(o, 'indices'), Array.from(mesh.indices))
  assert.deepEqual(values(o, 'grouped'), [0, 2, 1, 0, 3, 2, 1, 2, 3, 0, 1, 3])
  /* Nothing is asked for while the version stays. */
  assert.deepEqual([update(o).changed, calls.names, calls.fill], [false, 1, 1])

  /* Only the last triangle is repainted, so only that triangle's number is requested. */
  mesh.version = 2
  mesh.materials![3] = 1
  inChanges = (_key, _since, sink) => sink.materials(3, 1)
  r = update(o)
  assert.deepEqual(asked, {all: false, positions: [], indices: [], uv: [], normal: []})
  assert.deepEqual([askedMaterials, r.materials, r.indices, r.positions], [[{first: 3, count: 1}], [[3, 1]], [], []])
  assert.deepEqual([r.changed, r.changedAll, r.namesChanged, r.groups], [true, false, false, [[0, 0, 6], [1, 6, 6]]])
  assert.deepEqual(values(o, 'grouped'), [0, 2, 1, 0, 3, 2, 0, 1, 3, 1, 2, 3])

  /* Other names for the same numbers: nothing is filled. */
  mesh.version = 3
  mesh.names = ['brick', '', 'roof']
  inChanges = undefined
  const fills = calls.fill
  r = update(o)
  assert.deepEqual([r.changed, r.namesChanged, r.names, r.materials, calls.fill], [true, true, ['brick', '', 'roof'], [], fills])

  /* A triangle that has no material: the last group. */
  mesh.version = 4
  mesh.materials![0] = kGeometryNoMaterial
  inChanges = (_key, _since, sink) => sink.materials(0, 1)
  assert.deepEqual(update(o).groups, [[0, 0, 3], [1, 3, 6], [kGeometryNoMaterial, 9, 3]])

  /* No names is the same as no `materialNames`: the numbers stay, and need none. */
  mesh.version = 5
  mesh.names = []
  mesh.materials = new Uint32Array([7, 7, 0, 0])
  inChanges = (_key, _since, sink) => sink.all()
  r = update(o)
  assert.deepEqual([r.names, r.namesChanged, r.groups], [[], true, [[0, 0, 6], [7, 6, 6]]])
})

test('a type without materialNames draws, with numbers and without', () => {
  const o = make('host.live', 1)
  const mesh = meshes.get(1)!
  let r = update(o)
  assert.deepEqual([r.valid, r.names, r.namesChanged, r.groups], [true, [], false, [[0, 0, 12]]])
  assert.deepEqual([values(o, 'materials'), values(o, 'grouped')], [[], Array.from(mesh.indices)])

  /* A mesh that has no numbers isn't asked for any; the first come with a fill of everything. */
  mesh.version = 2
  inChanges = (_key, _since, sink) => sink.materials(0, 4)
  r = update(o)
  assert.deepEqual([r.changed, calls.fill], [false, 1])
  mesh.version = 3
  mesh.materials = new Uint32Array([3, 0, 3, 0])
  inChanges = (_key, _since, sink) => sink.all()
  r = update(o)
  assert.deepEqual([r.valid, r.names, r.groups, calls.names], [true, [], [[0, 0, 6], [3, 6, 6]], 0])
  assert.deepEqual(values(o, 'materials'), [3, 0, 3, 0])
})

test('materials that are wrong fail the update', () => {
  const [o, mesh] = makePainted(1)
  assert.equal(update(o).valid, true)
  /* A throw in `materialNames` fails it as one in `fill` does: it isn't asked again for that version. */
  mesh.version = 2
  inNames = () => {
    throw new Error('names boom')
  }
  fails(o, StatusCode.Internal, /names boom/)
  const [names, fills] = [calls.names, calls.fill]
  fails(o, StatusCode.Internal, /names boom/)
  assert.deepEqual([calls.names, calls.fill], [names, fills])

  const wrong: [RegExp, unknown][] = [
    [/materialNames returned no array/, undefined],
    [/materialNames returned no array/, 'brick'],
    [/materialNames: name 1 isn't a string/, ['brick', 7]],
    [/materialNames: name 0 isn't a string/, [, 'glass']],
    [/MaterialNames: more than 65536 materials/, Array(65537).fill('brick')],
    [/synchronous/, Promise.resolve(['brick', 'glass'])],
    /* The mesh has a triangle of number 1. */
    [/material/, ['brick']],
  ]
  for (const [re, list] of wrong) {
    mesh.version++
    inNames = () => list
    const r = update(o)
    assert.notEqual(r.code, StatusCode.Ok)
    assert.match(r.message, re)
    assert.deepEqual([r.valid, r.names, r.groups], [false, [], []])
  }
  inNames = undefined
  mesh.version++
  assert.deepEqual(update(o).names, ['brick', 'glass'])

  /* What `fill` and `changes` can get wrong. */
  mesh.version++
  inChanges = (_key, _since, sink) => sink.all()
  inFill = (_key, sink) => (sink.begin(4, 12), sink.writeMaterials(0, [0, 0, 0, 0] as never))
  fails(o, StatusCode.Internal, /writeMaterials takes a Uint32Array/)
  mesh.version++
  inFill = (_key, sink) => (fillFrom(mesh, sink), sink.writeMaterials(2, new Uint32Array(3)))
  fails(o, StatusCode.OutOfRange, /GeometrySink: /)
  mesh.version++
  inFill = undefined
  assert.equal(update(o).valid, true)
  mesh.version++
  inChanges = (_key, _since, sink) => sink.materials(4, 1)
  fails(o, StatusCode.Internal, /a run outside the sizes/)
  /* Kept past its call, a sink throws. */
  assert.throws(() => lastSink!.writeMaterials(0, new Uint32Array(4)), /valid during the call/)
  assert.throws(() => lastSink!.materialRuns, /valid during the call/)
})

test('inside fill, coredcc is Busy: the script keeps its geometry itself', () => {
  const o = make('host.mesh', 1)
  let wrote: unknown
  let read: unknown
  inFill = (key, sink) => {
    try {
      cdcc.set(ctx, 'count', 1)
    } catch (e) {
      wrote = e
    }
    try {
      read = cdcc.get(ctx, 'count')
    } catch (e) {
      read = e
    }
    fillFrom(meshes.get(key)!, sink)
  }
  assert.equal(update(o).valid, true)
  assert.ok(wrote instanceof ScriptError && wrote.code === StatusCode.Busy, String(wrote))
  assert.ok(read instanceof ScriptError && read.code === StatusCode.Busy, String(read))

  /* The same inside `version` and `changes`. */
  const live = make('host.live', 2)
  update(live)
  const seen: unknown[] = []
  const tryRead = () => {
    try {
      cdcc.get(ctx, 'count')
    } catch (e) {
      seen.push(e)
    }
  }
  inFill = undefined
  inVersion = (key) => (tryRead(), meshes.get(key)!.version)
  inChanges = () => tryRead()
  meshes.get(2)!.version = 2
  assert.equal(update(live).valid, true)
  assert.equal(seen.length, 2)
  assert.ok(seen.every((e) => e instanceof ScriptError && e.code === StatusCode.Busy), String(seen))
})

test('a host\'s render is refused from inside a script\'s slot (script::hostGate)', () => {
  const o = make('host.mesh', 1)
  const other = make('host.mesh', 2)
  const gated = (object: Ref) => JSON.parse(app.geometryUpdateGated(host, object.text)) as {code: number; message: string}
  /* Outside every slot it is a render like any other. */
  assert.equal(gated(other).code, StatusCode.Ok)

  const seen: {code: number; message: string}[] = []
  inFill = (key, sink) => {
    seen.push(gated(other))
    fillFrom(meshes.get(key)!, sink)
  }
  meshes.get(1)!.version = 2
  assert.equal(update(o).valid, true)
  inFill = undefined
  inVersion = (key) => (seen.push(gated(other)), meshes.get(key)!.version)
  meshes.get(1)!.version = 3
  assert.equal(update(o).valid, true)
  inVersion = undefined

  assert.equal(seen.length, 2)
  assert.deepEqual(seen.map((r) => StatusCode[r.code]), ['Busy', 'Busy'])
  assert.match(seen[0].message, /testapp::geometryUpdateGated: not from inside a script's coredcc::ObjectModel\.geometryFill/)
  assert.match(seen[1].message, /coredcc::ObjectModel\.geometryVersion/)
})

test('measure: a fill from a script, and a frame over 1,000 unchanged script objects', () => {
  /* With the module every write copies value by value, so it gets a smaller mesh. */
  const side = isNapi ? 707 : 100
  const row = side + 1
  const grid: Mesh = {
    version: 2,
    positions: new Float32Array(row * row * 3),
    uvs: new Float32Array(row * row * 2),
    indices: new Uint32Array(side * side * 6),
  }
  for (let y = 0; y < row; y++) {
    for (let x = 0; x < row; x++) {
      grid.positions.set([x / side, y / side, 0], (y * row + x) * 3)
      grid.uvs.set([x / side, y / side], (y * row + x) * 2)
    }
  }
  for (let y = 0; y < side; y++) {
    for (let x = 0; x < side; x++) {
      const a = y * row + x
      grid.indices.set([a, a + 1, a + row + 1, a, a + row + 1, a + row], (y * side + x) * 6)
    }
  }
  /* The test app's frame updates every buffer it keeps, and reports nothing: what a renderer pays. */
  const o = make('host.mesh', 1)
  update(o)
  meshes.set(1, grid)
  let t0 = performance.now()
  assert.equal(app.geometryUpdateAll(host), 0)
  const fill = performance.now() - t0
  assert.equal(update(o).indexCount, side * side * 6)

  const count = 1000
  for (let key = 2; key <= count; key++) update(make('host.mesh', key))
  const frames = 20
  const asked = calls.version
  t0 = performance.now()
  for (let f = 0; f < frames; f++) assert.equal(app.geometryUpdateAll(host), 0)
  const frame = (performance.now() - t0) / frames
  assert.equal(calls.version, asked + frames * count)
  console.log(
    `measure (${isNapi ? 'addon' : 'module'}): a fill of ${side * side * 2} triangles from a script ${fill.toFixed(1)} ms; ` +
      `a frame over ${count} unchanged script objects ${frame.toFixed(2)} ms`
  )
})

test('active attributes from a script: by path, in a command, and for a host\'s own objects', () => {
  const thrown = (code: StatusCode, re: RegExp) => (e: unknown) => e instanceof ScriptError && e.code === code && re.test(e.detail)
  cdcc.setScene(ctx, cdcc.newScene(ctx, 'Scene'))
  /* A data block that carries geometry: the test app's box. */
  const box = new Ref(app.addBox(host, 0.5))
  cdcc.invoke(ctx, `core.object.new(data="${box.text}")`)
  const path = 'scene.objects[0].data.activeAttributes.'

  /* By path: it reads empty for none, and a write with undo is one step with a redo. */
  assert.equal(cdcc.get(ctx, path + 'uvSet'), '')
  cdcc.set(ctx, path + 'uvSet', 'lightmap')
  assert.equal(cdcc.get(ctx, path + 'uvSet'), 'lightmap')
  assert.equal(cdcc.activeAttribute(ctx, box, 'uv'), 'lightmap')
  assert.equal(cdcc.activeAttribute(ctx, box, 'tangent'), 'lightmap')
  cdcc.undo(ctx)
  assert.equal(cdcc.get(ctx, path + 'uvSet'), '')
  cdcc.redo(ctx)
  assert.equal(cdcc.get(ctx, path + 'uvSet'), 'lightmap')
  /* A write without undo is refused. */
  assert.throws(() => cdcc.write(ctx, path + 'uvSet', 'other'), thrown(StatusCode.FailedPrecondition, /with undo/))
  assert.equal(cdcc.get(ctx, path + 'uvSet'), 'lightmap')

  /* A script command without `redo` may set a name in its exec; redo runs the exec again. */
  cdcc.defineCommand(
    ctx,
    {id: 'ts.paint'},
    class implements cdcc.ScriptCommand {
      exec(c: Context) {
        cdcc.set(c, path + 'colorSet', 'paint')
      }
      undo() {}
    }
  )
  cdcc.invoke(ctx, 'ts.paint()')
  assert.equal(cdcc.get(ctx, path + 'colorSet'), 'paint')
  cdcc.undo(ctx)
  assert.equal(cdcc.get(ctx, path + 'colorSet'), '')
  cdcc.redo(ctx)
  assert.equal(cdcc.get(ctx, path + 'colorSet'), 'paint')

  /* A script's own object has no such path: the command sets, and activeAttribute reads. */
  const o = make('host.mesh', 7)
  cdcc.invoke(ctx, `core.attribute.setActive(block="${o.text}" role=NORMAL set="hard")`)
  assert.equal(cdcc.activeAttribute(ctx, o, 'normal'), 'hard')
  cdcc.undo(ctx)
  assert.equal(cdcc.activeAttribute(ctx, o, 'normal'), '')
  /* One that gives no geometry is refused. */
  const plain = make('host.plain', 8)
  assert.throws(
    () => cdcc.invoke(ctx, `core.attribute.setActive(block="${plain.text}" set="x")`),
    thrown(StatusCode.FailedPrecondition, /geometry/)
  )

  /* A host that saves its own objects puts the names back with no undo step. */
  const before = cdcc.historyState(ctx)
  cdcc.setActiveAttribute(ctx, o, 'uv', 'restored')
  assert.deepEqual(cdcc.historyState(ctx), before)
  assert.equal(cdcc.activeAttribute(ctx, o, 'uv'), 'restored')
  cdcc.setActiveAttribute(ctx, o, 'uv', '')
  assert.equal(cdcc.activeAttribute(ctx, o, 'uv'), '')
  assert.throws(() => cdcc.setActiveAttribute(ctx, o, 'tangent' as never, 'x'), thrown(StatusCode.InvalidArgument, /no set of its own/))
  /* A block that coredcc saves has its names saved with it: there they change with undo only. */
  assert.throws(() => cdcc.setActiveAttribute(ctx, box, 'uv', 'x'), thrown(StatusCode.FailedPrecondition, /coredcc saves this block/))
  assert.equal(cdcc.activeAttribute(ctx, box, 'uv'), 'lightmap')
  /* The command's spelling of a role is taken too. */
  assert.equal(cdcc.activeAttribute(ctx, box, 'UV' as never), 'lightmap')
  assert.throws(() => cdcc.activeAttribute(ctx, o, 'weights' as never), thrown(StatusCode.InvalidArgument, /isn't a role/))
  assert.throws(() => cdcc.activeAttribute(ctx, new Ref('nonsense'), 'uv'), thrown(StatusCode.NotFound, /isn't a block/))
})
