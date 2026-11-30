/**
 * Object types whose objects are a script host's (bind/foreign_object.h): coredcc sees the host's own
 * objects, through one spec per type that is told which object by its key. Exported by index.ts, whose
 * rules hold here too.
 *
 * - Inside a slot every coredcc call that takes a Context is Busy. A host whose own change listeners call
 *   coredcc must keep `writeChannels` from reaching them.
 * - The host saves its objects: a save of a document holding one fails, naming the type.
 * - `release` is called once per object, when coredcc destroys its block for good; not at exit after the
 *   foreign host is gone.
 */
import {getBindingBackend} from '@litestl/typescript-runtime'
import type {Box3d} from 'coredcc-gen/coredcc/Box3d'
import type {ChannelBlock} from 'coredcc-gen/coredcc/ChannelBlock'
import type {Context} from 'coredcc-gen/coredcc/Context'
import * as cd from 'coredcc-gen/coredcc/functions'
import type {Status} from 'coredcc-gen/coredcc/Status'
import {StatusCode} from 'coredcc-gen/coredcc/StatusCode'

import {check, checkCtx, inSlot, statusOf, sync, take, toJs, type Ref} from './core.ts'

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
   * minimum, then the maximum, 6 numbers; null for none. Kept until `notifyChanged` on the object. Without it
   * the object can't be picked. */
  localBounds?(key: number): ArrayLike<number> | null
  /** The object's block is gone for good. */
  release?(key: number): void
}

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
    return inSlot(() => {
      try {
        const values = Array.from({length: channels.size()}, (_, i) => channels.get(i))
        sync('writeChannels', this.spec.writeChannels(key, values) as void)
        return undefined
      } catch (e) {
        return statusOf(StatusCode.Internal, e)
      }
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
}

/** Registers an object type, for as long as the document is open. */
export function defineObjectType(ctx: Context, spec: ObjectTypeSpec) {
  checkCtx(ctx)
  const optional = ['localBounds', 'release'] as const
  for (const slot of ['read', 'writeChannels', ...optional] as const) {
    const left = optional.some((s) => s === slot) && spec[slot] === undefined
    if (typeof spec[slot] !== 'function' && !left) {
      throw new TypeError(`defineObjectType: ${spec.id}: ${slot} must be a function`)
    }
  }
  const slots = ['read', 'writeChannels', ...optional.filter((s) => spec[s] !== undefined)].join(' ')
  const handle = getBindingBackend().foreignHandle(new ObjectAdapter(spec))
  check(cd.registerForeignObjectType(ctx, spec.id, spec.transformType, handle, slots))
}

/** A new object of a script's object type for the host's object `key` (a whole number), not undoable: the
 * host's object is there already. Link it into a scene with `core.scene.link`. */
export function newObject(ctx: Context, type: string, key: number, name = 'Object'): Ref {
  return take(cd.newObject(ctx, type, key, name), (v) => toJs(ctx, v) as Ref)
}

/** The key of an object of a script's object type, such as a pick's. */
export function foreignObjectKey(ctx: Context, object: Ref): number {
  return take(cd.foreignObjectKey(ctx, object.text), (k) => k)
}
