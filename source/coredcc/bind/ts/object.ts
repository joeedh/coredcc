/**
 * Object types whose objects are a script host's (bind/foreign_object.h): coredcc sees the host's own
 * objects, through one spec per type that is told which object by its key. Exported by index.ts, whose
 * rules hold here too.
 *
 * - A key names one object of its type in a Runtime: `newForeignObject` refuses a key that has an object,
 *   until that object's `release`.
 * - Inside a slot every coredcc call that takes a Context is Busy. A host whose own change listeners call
 *   coredcc must keep `writeChannels` from reaching them.
 * - Parent, flags and locks are kept by coredcc. `setParent`, `setFlags` and `setLocks` tell the host of each
 *   change (a command, its undo or redo) before it is kept; throwing refuses it.
 * - Saving: a type with `save` and `load` is saved with the document. `save` gives an object's own state as
 *   bytes; `load` makes an object from them, from the bytes alone, and returns its new key. A load and a
 *   duplicate call it; coredcc keeps the parent, flags, locks and channels, and writes the channels back
 *   (`writeChannels`) after `load`. Both run as slots: coredcc calls are Busy in them. A type without them
 *   is the host's to save: a save or a duplicate of a document holding one fails, naming the type.
 * - A document loaded before the kit that defines its types has stand-ins for their objects;
 *   `resolvePlaceholders` makes them objects once the type is defined, while there is nothing to undo.
 * - `release` is called once per object, when coredcc destroys its block for good: the document closing, or
 *   the record of the command that deleted it leaving the history (`clearHistory`, eviction). It can run
 *   inside `invoke` or `clearHistory`, where coredcc calls are Busy. Not at exit after the foreign host is
 *   gone.
 * - `renderGeometry` gives a renderer the object's triangles, with their materials (geometry.ts).
 */
import {getBindingBackend} from '@litestl/typescript-runtime'
import type {Box3d} from 'coredcc-gen/coredcc/Box3d'
import type {ObjectBytesSink} from 'coredcc-gen/coredcc/ObjectBytesSink'
import type {ScriptBytes} from 'coredcc-gen/coredcc/ScriptBytes'
import type {ChannelBlock} from 'coredcc-gen/coredcc/ChannelBlock'
import type {Context} from 'coredcc-gen/coredcc/Context'
import type {MaterialNames} from 'coredcc-gen/coredcc/MaterialNames'
import * as cd from 'coredcc-gen/coredcc/functions'
import type {Status} from 'coredcc-gen/coredcc/Status'
import {StatusCode} from 'coredcc-gen/coredcc/StatusCode'

import {check, checkCtx, inSlot, Ref, statusOf, sync, take, toJs} from './core.ts'
import {GeometryChangeSink, GeometrySink, type BoundChangeSink, type BoundSink, type RenderGeometrySpec} from './geometry.ts'

export interface ObjectTypeSpec {
  /** Dotted; `core.` is coredcc's. */
  id: string
  /** The transform type of its objects, which may be a script's (defineTransformType). */
  transformType: string
  /** The object's channels, as many as its transform type has. */
  read(key: number): ArrayLike<number>
  /** Stores them: an undo, a tool, a command. */
  writeChannels(key: number, channels: number[]): void
  /** The bounds of the object's data in its own space, untransformed (coredcc applies the world matrix): the
   * minimum, then the maximum, 6 numbers; null for none. coredcc keeps them until `notifyChanged` on the object
   * (or a change of every block). Without it the object can't be picked. */
  localBounds?(key: number): ArrayLike<number> | null
  /** The object's block is gone for good. */
  release?(key: number): void
  /** coredcc's parent of the object is now `parent` (undefined for none). `parentKey` is its key when the
   * parent is a script's object too. */
  setParent?(key: number, parent: Ref | undefined, parentKey: number | undefined): void
  /** Its ObjectFlags are now `flags`. */
  setFlags?(key: number, flags: number): void
  /** Its locks are now `locks`: bit i locks channel i. */
  setLocks?(key: number, locks: number): void
  /** The object's triangles, for a renderer. Without it the type has no render geometry. */
  renderGeometry?: RenderGeometrySpec
  /** The object's own state, as bytes (`load` and `save` come together). Not the channels, parent, flags or
   * locks, which coredcc saves. */
  save?(key: number): Uint8Array
  /** Makes an object from what `save` gave, written at `version` (this spec's or older), from the bytes
   * alone, and returns its key: a whole number that no object of the type has. */
  load?(bytes: Uint8Array, version: number): number
  /** What `save` writes, 1 or more; 1 by default. A document saved with a newer version doesn't load. */
  version?: number
}

/* Calls copy their spans, so large ones are read in parts. */
const CHUNK = 1 << 16

/** What C++ calls: the spec, with plain values. */
class ObjectAdapter {
  /* C++ copies it as soon as `localBounds` returns. */
  private box = getBindingBackend().construct('coredcc::Box3d') as Box3d
  constructor(private spec: ObjectTypeSpec) {}

  read(key: number, channels: ChannelBlock) {
    inSlot(() => {
      const values = sync('read', this.spec.read(key))
      if (typeof values !== 'object' || values === null) throw new TypeError('read returned no channels')
      const n = channels.size()
      if (values.length !== n) throw new TypeError(`read gave ${values.length} channels, not ${n}`)
      for (let i = 0; i < n; i++) {
        if (typeof values[i] !== 'number') throw new TypeError(`read: channel ${i} isn't a number`)
        channels.set(i, values[i])
      }
    })
  }
  writeChannels(key: number, channels: ChannelBlock): Status | undefined {
    return this.statusOf(() => {
      const values = Array.from({length: channels.size()}, (_, i) => channels.get(i))
      sync('writeChannels', this.spec.writeChannels(key, values) as void)
    })
  }
  localBounds(key: number): Box3d {
    return inSlot(() => {
      const b = sync('localBounds', this.spec.localBounds!(key))
      const values = b ?? [Infinity, Infinity, Infinity, -Infinity, -Infinity, -Infinity]
      if (typeof values !== 'object' || values.length !== 6) throw new TypeError('localBounds gives 6 numbers, or null')
      for (let axis = 0; axis < 3; axis++) this.box.put(axis, values[axis], values[axis + 3])
      return this.box
    })
  }
  release(key: number) {
    inSlot(() => sync('release', this.spec.release!(key) as void))
  }
  setParent(key: number, parent: string, parentKey: number): Status | undefined {
    return this.statusOf(() => {
      const ref = parent === '' ? undefined : new Ref(parent)
      sync('setParent', this.spec.setParent!(key, ref, Number.isNaN(parentKey) ? undefined : parentKey) as void)
    })
  }
  setFlags(key: number, flags: number): Status | undefined {
    return this.statusOf(() => void sync('setFlags', this.spec.setFlags!(key, flags) as void))
  }
  setLocks(key: number, locks: number): Status | undefined {
    return this.statusOf(() => void sync('setLocks', this.spec.setLocks!(key, locks) as void))
  }
  /* A throw here, in geometryChanges and in geometryMaterialNames fails the update that asked: C++ takes the
   * error it leaves. */
  geometryVersion(key: number): number {
    return inSlot(() => {
      const version = sync('renderGeometry.version', this.spec.renderGeometry!.version(key))
      if (typeof version !== 'number') throw new TypeError('renderGeometry.version returned no number')
      return version
    })
  }
  geometryFill(key: number, bound: BoundSink): Status | undefined {
    const sink = new GeometrySink(bound)
    try {
      return this.statusOf(() => void sync('renderGeometry.fill', this.spec.renderGeometry!.fill(key, sink) as void))
    } finally {
      sink.close()
    }
  }
  geometryChanges(key: number, since: number, bound: BoundChangeSink) {
    const sink = new GeometryChangeSink(bound)
    try {
      inSlot(() => sync('renderGeometry.changes', this.spec.renderGeometry!.changes!(key, since, sink) as void))
    } finally {
      sink.close()
    }
  }
  geometryMaterialNames(key: number, out: MaterialNames) {
    inSlot(() => {
      const names = sync('renderGeometry.materialNames', this.spec.renderGeometry!.materialNames!(key))
      if (!Array.isArray(names)) throw new TypeError('renderGeometry.materialNames returned no array')
      for (let i = 0; i < names.length; i++) {
        if (typeof names[i] !== 'string') throw new TypeError(`renderGeometry.materialNames: name ${i} isn't a string`)
        check(cd.materialNamesAdd(out, names[i]))
      }
    })
  }
  save(key: number, out: ObjectBytesSink): Status | undefined {
    return this.statusOf(() => {
      const bytes = sync('save', this.spec.save!(key))
      if (Object.prototype.toString.call(bytes) !== '[object Uint8Array]') throw new TypeError('save returned no Uint8Array')
      for (let at = 0; at < bytes.length; at += CHUNK) check(cd.objectBytesWrite(out, bytes.subarray(at, at + CHUNK)))
    })
  }
  /* A throw fails the load or duplicate that asked: C++ takes the error it leaves. */
  load(from: ScriptBytes, version: number): number {
    return inSlot(() => {
      const bytes = new Uint8Array(Number(cd.bytesByteSize(from)))
      for (let at = 0; at < bytes.length; at += CHUNK) {
        check(cd.bytesRead(from, BigInt(at), bytes.subarray(at, at + CHUNK)))
      }
      const key = sync('load', this.spec.load!(bytes, version))
      if (typeof key !== 'number') throw new TypeError('load returned no key')
      return key
    })
  }
  private statusOf(fn: () => void): Status | undefined {
    return inSlot(() => {
      try {
        fn()
        return undefined
      } catch (e) {
        return statusOf(StatusCode.Internal, e)
      }
    })
  }
}

/** Registers an object type, for as long as the document is open. */
export function defineObjectType(ctx: Context, spec: ObjectTypeSpec) {
  checkCtx(ctx)
  const optional = ['localBounds', 'release', 'setParent', 'setFlags', 'setLocks', 'save', 'load'] as const
  for (const slot of ['read', 'writeChannels', ...optional] as const) {
    const left = optional.some((s) => s === slot) && spec[slot] === undefined
    if (typeof spec[slot] !== 'function' && !left) {
      throw new TypeError(`defineObjectType: ${spec.id}: ${slot} must be a function`)
    }
  }
  const geometry = spec.renderGeometry
  if (geometry !== undefined) {
    const bad = (slot: string) => new TypeError(`defineObjectType: ${spec.id}: renderGeometry.${slot} must be a function`)
    if (typeof geometry !== 'object' || geometry === null) throw new TypeError(`defineObjectType: ${spec.id}: renderGeometry must be an object`)
    if (typeof geometry.version !== 'function') throw bad('version')
    if (typeof geometry.fill !== 'function') throw bad('fill')
    if (geometry.changes !== undefined && typeof geometry.changes !== 'function') throw bad('changes')
    if (geometry.materialNames !== undefined && typeof geometry.materialNames !== 'function') throw bad('materialNames')
  }
  if ((spec.save === undefined) !== (spec.load === undefined)) {
    throw new TypeError(`defineObjectType: ${spec.id}: save and load come together`)
  }
  const version = spec.version ?? 1
  if (!Number.isInteger(version) || version < 1 || version > 0xffffffff) {
    throw new TypeError(`defineObjectType: ${spec.id}: version is a whole number, 1 or more`)
  }
  const geometrySlots = !geometry ? [] : ['geometryVersion', 'geometryFill']
  if (geometry?.changes) geometrySlots.push('geometryChanges')
  if (geometry?.materialNames) geometrySlots.push('geometryMaterialNames')
  const slots = ['read', 'writeChannels', ...optional.filter((s) => spec[s] !== undefined), ...geometrySlots].join(' ')
  const handle = getBindingBackend().foreignHandle(new ObjectAdapter(spec))
  check(cd.registerForeignObjectType(ctx, spec.id, spec.transformType, handle, slots, version))
}

/** A new object of a script's object type for the host's object `key` (a whole number), not undoable: the
 * host's object is there already. Link it into a scene with `core.scene.link`. */
export function newForeignObject(ctx: Context, type: string, key: number, name = 'Object'): Ref {
  return take(cd.newForeignObject(ctx, type, key, name), (v) => toJs(ctx, v) as Ref)
}

/** The key of an object of a script's object type, such as a pick's. */
export function foreignObjectKey(ctx: Context, object: Ref): number {
  return take(cd.foreignObjectKey(ctx, object.text), (k) => k)
}

/** The host removed `block`'s data (its object), with its own undo: coredcc pushes no undo, keeps the block
 * Detached (scenes skip it), and keeps what an undo, a redo or a drag would write to it until
 * `markHostRestored`. Any block a host owns, not only a script's object. Not from inside a slot. */
export function markHostDestroyed(ctx: Context, block: Ref) {
  check(cd.blockHostDestroyed(ctx, block.text))
}

/** The host put `block`'s data back (its undo of the removal); what waited is written to it. */
export function markHostRestored(ctx: Context, block: Ref) {
  check(cd.blockHostRestored(ctx, block.text))
}
