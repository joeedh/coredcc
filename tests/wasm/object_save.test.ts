/**
 * Saving a script's object types (source/coredcc/bind/ts/object.ts's `save`, `load` and `version`; forgedcc's
 * script geometry plan, §3.10): a save loaded into another document, a duplicate, the refusals, and a document
 * loaded before its type. run.mjs runs it, on both backends.
 */
import assert from 'node:assert/strict'
import {test} from 'node:test'

import * as cdcc from 'coredcc-script'
import {Ref, ScriptError, StatusCode, type Context, type ObjectTypeSpec, type TransformTypeSpec} from 'coredcc-script'

import {fails, refList} from './fixture.ts'

/** The host's own state of an object, which only `save` and `load` carry, and its location. */
interface HostObject {
  label: string
  payload: Uint8Array
  location: number[]
}

/** Bytes of every value, longer than the adapter's 64 KiB chunk. */
const payload = (seed: number) => Uint8Array.from({length: 70000}, (_, i) => (i * 7 + seed) & 255)

const encode = (o: HostObject) => {
  const label = new TextEncoder().encode(o.label)
  const out = new Uint8Array(4 + label.length + o.payload.length)
  new DataView(out.buffer).setUint32(0, label.length, true)
  out.set(label, 4)
  out.set(o.payload, 4 + label.length)
  return out
}
const decode = (bytes: Uint8Array) => {
  const n = new DataView(bytes.buffer, bytes.byteOffset).getUint32(0, true)
  return {label: new TextDecoder().decode(bytes.subarray(4, 4 + n)), payload: bytes.slice(4 + n)}
}

const loc: TransformTypeSpec = {
  id: 'host.loc',
  channels: {x: cdcc.float(0), y: cdcc.float(0), z: cdcc.float(0)},
  distances: ['x', 'y', 'z'],
  evaluate({channels: [x, y, z]}, parent) {
    const world = Array.from(parent.world)
    for (let i = 0; i < 3; i++) world[12 + i] += [x, y, z][i]
    return {world, rotation: parent.rotation, localScale: [1, 1, 1]}
  },
  setWorld(_, target, parent) {
    return [target[12] - parent.world[12], target[13] - parent.world[13], target[14] - parent.world[14]]
  },
}

/** A host of one document: its objects by key, and what its slots were told. `load` makes keys from 100 on. */
class Host {
  objects = new Map<number, HostObject>()
  next = 100
  versions: number[] = []
  released: number[] = []
  loadThrows = false
  /** What a coredcc call from inside `load` did. */
  inLoad: unknown
  constructor(readonly ctx: Context) {}

  spec(version = 2): ObjectTypeSpec {
    return {
      id: 'host.saved',
      transformType: 'host.loc',
      version,
      read: (key) => [...this.objects.get(key)!.location],
      writeChannels: (key, [x, y, z]) => {
        this.objects.get(key)!.location = [x, y, z]
      },
      release: (key) => {
        this.released.push(key)
        this.objects.delete(key)
      },
      save: (key) => encode(this.objects.get(key)!),
      load: (bytes, v) => {
        this.versions.push(v)
        try {
          cdcc.get(this.ctx, 'scene')
          this.inLoad = 'allowed'
        } catch (e) {
          this.inLoad = e
        }
        if (this.loadThrows) throw new Error('no room')
        const key = this.next++
        this.objects.set(key, {...decode(bytes), location: [NaN, NaN, NaN]})
        return key
      },
    }
  }
  define(version = 2) {
    cdcc.defineTransformType(this.ctx, loc)
    cdcc.defineObjectType(this.ctx, this.spec(version))
  }
  make(key: number, label: string, location: number[]) {
    this.objects.set(key, {label, payload: payload(key), location})
    const ref = cdcc.newForeignObject(this.ctx, 'host.saved', key, `o${key}`)
    cdcc.invoke(this.ctx, `core.scene.link(object="${ref.text}")`)
    return ref
  }
  keyOf(name: string) {
    return cdcc.foreignObjectKey(this.ctx, cdcc.get(this.ctx, `scene.objects["${name}"]`) as Ref)
  }
}

/** Runs `fn` with a document of coredcc's own and its host, then closes it. */
const withDoc = <T>(fn: (host: Host) => T): T => {
  const doc = cdcc.openDocument()
  try {
    return fn(new Host(doc.ctx))
  } finally {
    doc[Symbol.dispose]()
  }
}

/** A document with o1 (key 1, at (1, 2, 3), locked) and o2 (key 2, hidden, o1's child), saved. */
const saved = (fn: (host: Host, bytes: Uint8Array, scene: Ref) => void) =>
  withDoc((host) => {
    const ctx = host.ctx
    host.define()
    cdcc.setScene(ctx, cdcc.newScene(ctx, 'Scene'))
    const o1 = host.make(1, 'one', [1, 2, 3])
    const o2 = host.make(2, 'two', [4, 5, 6])
    cdcc.invoke(ctx, `core.object.setParent(objects=${refList([o2])} parent="${o1.text}" keepWorld=false)`)
    cdcc.invoke(ctx, `core.object.setFlags(objects=${refList([o2])} flags="HIDDEN")`)
    cdcc.invoke(ctx, `core.object.setLocks(objects=${refList([o1])})`)
    fn(host, cdcc.saveLibrary(ctx).bytes, cdcc.get(ctx, 'scene') as Ref)
  })

/** `to`'s objects are `from`'s: the host's state, the channels, and coredcc's parent, flags and locks. */
const same = (from: Host, to: Host) => {
  for (const [name, key] of [['o1', 1], ['o2', 2]] as const) {
    const was = from.objects.get(key)!
    const now = to.objects.get(to.keyOf(name))!
    assert.ok(to.keyOf(name) >= 100)
    assert.equal(now.label, was.label)
    assert.deepEqual(now.payload, was.payload)
    assert.deepEqual(now.location, was.location)
    for (const member of ['flags', 'locks']) {
      const at = `scene.objects["${name}"].${member}`
      assert.deepEqual(cdcc.get(to.ctx, at), cdcc.get(from.ctx, at), at)
    }
  }
  /* The flags and locks compared differ between the two, so neither is a default. */
  for (const member of ['flags', 'locks']) {
    assert.notDeepEqual(cdcc.get(from.ctx, `scene.objects["o1"].${member}`), cdcc.get(from.ctx, `scene.objects["o2"].${member}`))
  }
  assert.equal(cdcc.get(to.ctx, 'scene.objects["o2"].parent.name'), 'o1')
}

test('saved, and loaded into another document: the host makes its objects again, coredcc keeps the rest', () => {
  saved((from, bytes, scene) => {
    const keys = withDoc((to) => {
      to.define()
      const report = cdcc.loadLibrary(to.ctx, bytes)
      assert.equal(report.missingType, 0)
      cdcc.setScene(to.ctx, new Ref(scene.text))
      same(from, to)
      assert.deepEqual(to.versions, [2, 2])
      /* A coredcc call from inside `load` is Busy, as in any slot. */
      assert.ok(to.inLoad instanceof ScriptError && to.inLoad.code === StatusCode.Busy, String(to.inLoad))
      /* Saved again: the same bytes. */
      assert.deepEqual(cdcc.saveLibrary(to.ctx).bytes, bytes)
      return {keys: [to.keyOf('o1'), to.keyOf('o2')], host: to}
    })
    /* The document went: each key released once. */
    assert.deepEqual([...keys.host.released].sort(), [...keys.keys].sort())
  })
})

test('a duplicate is load(save(key)), with undo and redo', () => {
  saved((host) => {
    const ctx = host.ctx
    const o2 = cdcc.get(ctx, 'scene.objects["o2"]') as Ref
    cdcc.invoke(ctx, `core.object.duplicate(objects=${refList([o2])})`)
    assert.equal(cdcc.get(ctx, 'scene.objects.length'), 3)
    assert.deepEqual(host.versions, [2])
    const copy = host.objects.get(100)!
    assert.equal(copy.label, 'two')
    assert.deepEqual(copy.payload, payload(2))
    assert.deepEqual(copy.location, [4, 5, 6])
    cdcc.undo(ctx)
    assert.equal(cdcc.get(ctx, 'scene.objects.length'), 2)
    cdcc.redo(ctx)
    assert.equal(cdcc.get(ctx, 'scene.objects.length'), 3)
    /* A throw in `load` fails the duplicate. */
    host.loadThrows = true
    assert.throws(() => cdcc.invoke(ctx, `core.object.duplicate(objects=${refList([o2])})`), /load: .*no room/)
    assert.equal(cdcc.get(ctx, 'scene.objects.length'), 3)
  })
})

test('refusals: save without load, a bad version, and a save of a type without them', () =>
  withDoc((host) => {
    const ctx = host.ctx
    cdcc.defineTransformType(ctx, loc)
    const {load: _, ...noLoad} = host.spec()
    assert.throws(() => cdcc.defineObjectType(ctx, noLoad), /save and load come together/)
    const {save: __, ...noSave} = host.spec()
    assert.throws(() => cdcc.defineObjectType(ctx, noSave), /save and load come together/)
    for (const version of [0, 1.5, -1]) {
      assert.throws(() => cdcc.defineObjectType(ctx, host.spec(version)), /version is a whole number/)
    }
    const {save: ___, load: ____, ...plain} = host.spec()
    cdcc.defineObjectType(ctx, {...plain, id: 'host.plain'})
    cdcc.setScene(ctx, cdcc.newScene(ctx, 'Scene'))
    host.objects.set(1, {label: '', payload: payload(1), location: [0, 0, 0]})
    cdcc.newForeignObject(ctx, 'host.plain', 1)
    assert.throws(() => cdcc.saveLibrary(ctx), fails(StatusCode.FailedPrecondition, /host\.plain \(its spec has no save and load\)/))
  }))

test('a document loaded before its type: placeholders, objects once the type is defined', () => {
  saved((from, bytes, scene) =>
    withDoc((to) => {
      const report = cdcc.loadLibrary(to.ctx, bytes)
      assert.equal(report.missingType, 2)
      to.define()
      const resolved = cdcc.resolvePlaceholders(to.ctx)
      assert.equal(resolved.missingType, 0)
      cdcc.setScene(to.ctx, new Ref(scene.text))
      same(from, to)
    })
  )
})

test('a load that throws leaves placeholders; a newer file than the type stays them', () => {
  saved((from, bytes, scene) => {
    withDoc((to) => {
      to.define()
      to.loadThrows = true
      const report = cdcc.loadLibrary(to.ctx, bytes)
      assert.equal(report.missingType, 2)
      assert.match(JSON.stringify(report.issues), /no room/)
      to.loadThrows = false
      assert.equal(cdcc.resolvePlaceholders(to.ctx).missingType, 0)
      cdcc.setScene(to.ctx, new Ref(scene.text))
      same(from, to)
    })
    withDoc((older) => {
      older.define(1)
      assert.equal(cdcc.loadLibrary(older.ctx, bytes).missingType, 2)
      assert.deepEqual(older.versions, [])
    })
  })
})
