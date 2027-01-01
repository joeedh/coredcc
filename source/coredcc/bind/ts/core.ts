/**
 * What the parts of coredcc's TS layer share: loading, sessions, errors, and values. Hosts
 * import index.ts, which exports the public ones.
 */
import {
  BindingManager,
  createWasmHelpers,
  getBindingBackend,
  setBindingBackend,
  WasmBindingBackend,
  type IBindingBackend,
} from '@litestl/typescript-runtime'
import type {Context} from 'coredcc-gen/coredcc/Context'
import * as cd from 'coredcc-gen/coredcc/functions'
import type {PropertyBag} from 'coredcc-gen/coredcc/PropertyBag'
import type {PropValue} from 'coredcc-gen/coredcc/PropValue'
import {PropValueType} from 'coredcc-gen/coredcc/PropValueType'
import type {Status} from 'coredcc-gen/coredcc/Status'
import {StatusCode} from 'coredcc-gen/coredcc/StatusCode'


/**
 * A pointer value: what it points to, as text (`api/ref_text.h`), e.g.
 * `@block(coredcc, <32 hex digits>) : Mesh`. Frozen. Two with the same text are the same
 * pointer.
 */
export class Ref {
  readonly text: string
  constructor(text: string) {
    if (typeof text !== 'string') throw new TypeError(`Ref: expected a string, not ${typeof text}`)
    this.text = text
    Object.freeze(this)
  }
  toString() {
    return this.text
  }
}

/** A value as scripts read it. Vectors, quaternions and Mat4 are arrays; an Int past
 * 2^53 is a bigint; a pointer is a Ref. An absent value (Undefined: an empty pointer, an unset
 * Optional property) is `undefined`. */
export type Value =
  | boolean
  | number
  | bigint
  | string
  | number[]
  | Ref
  | undefined
  /** A list value: its items. */
  | Value[]
  /** A struct value: an object without a prototype, a property for each field. */
  | {[name: string]: Value}
  /** A bytes value: a copy. */
  | Uint8Array
/** With `{names: true}`: an enum's key, and a flags' keys. */
export type NamedValue = Value | string[]

/** A Float, even when the number is whole: `inputs: {factor: float(1)}`. */
export class FloatValue {
  constructor(readonly value: number) {}
}
/** A Float value: `float(1)`, where the bare number 1 is an Int. A number with a fraction needs no `float`. */
export const float = (value: number) => new FloatValue(value)

/** A rotation, xyzw. Written to a Quat, an array of 4 numbers does as well. */
export class QuatValue {
  readonly value: readonly number[]
  constructor(x: number, y: number, z: number, w: number) {
    this.value = [x, y, z, w]
  }
}
/** A rotation as a quaternion, with w last. A bare array of 4 numbers is a vector, unless it is written to a Quat. */
export const quat = (x: number, y: number, z: number, w: number) => new QuatValue(x, y, z, w)

/** A list, whatever its length and items: `list([1, 2, 3])` is three Ints, where the bare array
 * is a Vec3. */
export class ListValue<T extends Writable | undefined = Writable | undefined> {
  constructor(readonly items: ArrayLike<T>) {}
}
/** A list value: `list([1, 2, 3])` is three Ints, where the bare array is a vector. Needed for lists of 2 to 4,
 * or 16, numbers; any other array is a list already. */
export const list = <T extends Writable | undefined>(items: ArrayLike<T>) => new ListValue<T>(items)

/** A value scripts can write. A whole number is an Int (use `float()` for a Float); null is
 * Undefined, no value, which empties a pointer. Arrays of 2-4 numbers are vectors, and of 16 a
 * Mat4 (column by column); `quat()` makes a Quat.
 *
 * Any other array is a list of its items, an array of strings among them: a Flags property
 * takes a list of its keys (`[]` for none). A `Uint8Array` is bytes, and a plain object a struct
 * value of its own properties. `list()` makes a list of an array that would be a vector.
 * Inside an array `undefined` is an absent item, and a property that is `undefined` is an
 * absent field, so a value read and written back is the same. */
export type Writable =
  | boolean
  | number
  | bigint
  | string
  | ArrayLike<number>
  | readonly string[]
  | FloatValue
  | QuatValue
  | Ref
  | null
  | PropValue
  | ListValue
  | readonly (Writable | undefined)[]
  | Uint8Array
  | {readonly [name: string]: Writable | undefined}

/**
 * A failed coredcc call. `message` reads "Code: message (did you mean: ...)"; `detail`
 * is the Status's own message, which a script command's slot passes back on.
 */
export class ScriptError extends Error {
  readonly code: StatusCode
  readonly detail: string
  constructor(code: StatusCode, detail: string, message = detail) {
    super(message)
    this.name = 'ScriptError'
    this.code = code
    this.detail = detail
  }
  static from(s: Status): ScriptError {
    return new ScriptError(s.code(), s.message(), cd.statusText(s))
  }
}

export interface Disposable {
  [Symbol.dispose](): void
}
export interface ResultOf<T> extends Disposable {
  status: Status
  value: T
}

/** The key of `value` in a table of names by bound enum item: the inverse of `get`. */
export function keyOf<K, V>(table: ReadonlyMap<K, V>, value: V): K | undefined {
  for (const [k, v] of table) if (v === value) return k
  return undefined
}

/** Throws a ScriptError for a failed Status, and disposes of it either way. */
export function check(s: Status) {
  try {
    if (!s.ok()) throw ScriptError.from(s)
  } finally {
    s[Symbol.dispose]()
  }
}

/** `read(r.value)` for an ok result; a ScriptError otherwise. Disposes of `r`. */
export function take<T, J>(r: ResultOf<T>, read: (v: T) => J): J {
  try {
    if (!r.status.ok()) throw ScriptError.from(r.status)
    return read(r.value)
  } finally {
    r[Symbol.dispose]()
  }
}

export const isFatal = (e: unknown) =>
  e instanceof WebAssembly.RuntimeError || (e as {name?: unknown} | null)?.name === 'ExitStatus'

/* ---- loading ---- */

let loaded: {module: object; backend: IBindingBackend} | undefined

/** An N-API addon's exports (bind/napi/addon.h), which are a binding backend as they are. */
export const isAddon = (m: object): m is IBindingBackend =>
  (m as {kind?: unknown}).kind === 'napi' && typeof (m as {getFunction?: unknown}).getFunction === 'function'

/** What `load` takes besides the module. */
export interface LoadOptions {
  /** A WASM module's export that returns its BindingManager (default `CDCC_GetManager`).
   * An addon has no such export, and ignores it. */
  getManager?: string
  /** Switch from the loaded module to this one, which invalidates everything made through
   * the first. */
  replace?: boolean
}

/**
 * Makes `module` the active binding backend: an instantiated Emscripten module, through
 * the BindingManager its `getManager` export returns, or an N-API addon's exports.
 * `load(module, opts)` is the usual form; `load(module, getManager, opts)` is the older one.
 *
 * One coredcc module per JS realm: bound functions resolve against the active backend,
 * and a wrapper from one module would read another's memory. Loading the same module
 * again returns its backend; another module throws unless `replace` is set.
 */
export function load(module: object, opts?: LoadOptions): IBindingBackend
export function load(module: object, getManager: string, opts?: LoadOptions): IBindingBackend
export function load(module: object, a: string | LoadOptions = {}, b: LoadOptions = {}): IBindingBackend {
  const opts = typeof a === 'string' ? {...b, getManager: a} : a
  if (loaded?.module === module) return loaded.backend
  if (loaded && !opts.replace) {
    throw new Error('load: another coredcc module is loaded (pass {replace: true} to switch)')
  }
  const backend = isAddon(module) ? module : wasmBackend(module, opts.getManager ?? 'CDCC_GetManager')
  setBindingBackend(backend)
  /* A slot returning nothing returns an ok Status. */
  const ok = backend.construct('coredcc::Status') as Status
  backend.setForeignConverter('coredcc::Status', {ret: (v) => (v === undefined ? ok : v)})
  loaded = {module, backend}
  if (isAddon(module)) closeSessionsAtExit()
  return backend
}

function wasmBackend(module: object, getManager: string): IBindingBackend {
  const m = module as Record<string, unknown>
  if (!(m.HEAPU8 instanceof Uint8Array) || typeof m.wasmMemory !== 'object') {
    throw new TypeError('load: expected an instantiated Emscripten module (HEAPU8, wasmMemory) or a coredcc N-API addon')
  }
  if (typeof m['_' + getManager] !== 'function' && typeof m[getManager] !== 'function') {
    throw new TypeError(`load: the module exports no ${getManager}`)
  }
  const wasm = createWasmHelpers(module as never, undefined) as unknown as Record<string, () => number>
  const manager = new BindingManager(wasm as never, wasm[getManager]())
  manager.load()
  return new WasmBindingBackend(manager)
}

/* ---- sessions ---- */

/* Script slots (of commands and graph kernels) in progress: a document can't close under
 * one. */
export const scriptSlots = {callDepth: 0}

/* The sessions not yet disposed. Weak, so that a dropped one can still be collected. */
const openSessions = new Set<WeakRef<Session>>()
/* Drops the WeakRef of a session collected without being disposed. */
const sessionGone = new FinalizationRegistry<WeakRef<Session>>((ref) => openSessions.delete(ref))
let exitHooked = false

/*
 * Under N-API, Node destroys at exit every C++ object a wrapper still owns, newest first,
 * after the foreign host is gone (docs/script-hosts.md, "Node and NW.js"). Closing the open
 * sessions first, on 'exit', runs their normal dispose while it still exists. A session
 * whose dispose is refused (a slot in progress) is left to its finalizer.
 */
function closeSessionsAtExit() {
  const proc = (globalThis as {process?: {once?: (event: string, fn: () => void) => void}}).process
  if (exitHooked || typeof proc?.once !== 'function') return
  exitHooked = true
  proc.once('exit', () => {
    for (const ref of [...openSessions].reverse()) {
      try {
        ref.deref()?.[Symbol.dispose]()
      } catch {
        /* left to its finalizer */
      }
    }
  })
}

/* What goes with a session's context, before its host. */
const owners = new WeakMap<Context, Set<Disposable>>()

/** Disposes of `owned` with the session that `ctx` is of, at the latest. */
export function disposeWith(ctx: Context, owned: Disposable) {
  const set = owners.get(ctx)
  if (!set) throw new Error("expected a session's context")
  set.add(owned)
}
export function forget(ctx: Context, owned: Disposable) {
  owners.get(ctx)?.delete(owned)
}

/**
 * A document's context, tied to the host object that owns it. The context keeps the
 * host alive, so GC can't free the document while the context is reachable, and
 * disposing of the session invalidates the context: later calls throw.
 */
export class Session implements Disposable {
  readonly ctx: Context
  private host: Disposable | undefined
  private ref = new WeakRef(this)
  constructor(host: Disposable, ctx: Context) {
    this.host = host
    this.ctx = ctx
    openSessions.add(this.ref)
    sessionGone.register(this, this.ref, this.ref)
    owners.set(ctx, new Set())
    Object.defineProperty(ctx, '__host', {value: host, enumerable: false})
  }
  get disposed() {
    return this.host === undefined
  }
  /** Closes the document. Not from inside a script command's slot. */
  [Symbol.dispose]() {
    if (!this.host) return
    if (scriptSlots.callDepth > 0) throw new Error("Session: can't close the document from inside a command")
    for (const owned of [...(owners.get(this.ctx) ?? [])]) owned[Symbol.dispose]()
    owners.delete(this.ctx)
    cd.disableDrivers(this.ctx)[Symbol.dispose]() /* before the Library goes */
    /* The context is a view: disposing it detaches it, so later calls throw on both backends. */
    ;(this.ctx as unknown as Disposable)[Symbol.dispose]()
    openSessions.delete(this.ref)
    sessionGone.unregister(this.ref)
    const host = this.host
    this.host = undefined
    host[Symbol.dispose]()
  }
}

/** The loaded module's memory now (it moves when memory grows): for zero-copy views. */
export function moduleHeap(): Uint8Array | undefined {
  const heap = (loaded?.module as {HEAPU8?: unknown} | undefined)?.HEAPU8
  return heap instanceof Uint8Array ? heap : undefined
}

/**
 * Throws unless `ctx` still addresses a live context: not detached by its session, nor a
 * slot's argument after the slot returned. A side-effect-free call is the probe, since
 * N-API wrappers show no pointer to look at. Any other error (such as a fatal one after an
 * abort) is rethrown unchanged.
 */
export function checkCtx(ctx: Context) {
  try {
    cd.graphInstanceCount(ctx)
  } catch (e) {
    if (!isFatal(e) && e instanceof Error && detached.test(e.message)) throw new Error('the context was disposed')
    throw e
  }
}
/* What both backends throw for a wrapper whose object is gone (litestl's bind.ts, binding.ts,
 * foreign.ts and napi_runtime.cc). */
const detached = /bound object was disposed|outlived its call/

/* ---- values ---- */

export function copyValue(v: PropValue): PropValue {
  return getBindingBackend().constructWith('coredcc::PropValue', 'copy', v) as PropValue
}

/** A bigint only past 2^53, where a number would lose digits. */
export const toNumber = (n: bigint): number | bigint => (n >= -(2n ** 53n) && n <= 2n ** 53n ? Number(n) : n)
/** An integer as JSON has it: past 2^53, a string. */
export const wideNumber = (n: number | string): number | bigint => (typeof n === 'number' ? n : toNumber(BigInt(n)))

/** Graph sockets and params hold no pointers, so a node has no context to read them with. */
const pointerCtx = (ctx: Context | undefined): Context => {
  if (!ctx) throw new TypeError('a graph value is never a pointer')
  return ctx
}

/** A JS form of `v`, copied out of it. */
export function toJs(ctx: Context | undefined, v: PropValue): Value {
  const components = () => {
    const out: number[] = []
    for (let i = 0; i < v.componentCount(); i++) out.push(take(cd.readComponent(v, i), (x) => x))
    return out
  }
  switch (v.type()) {
    case PropValueType.Undefined:
      return undefined
    case PropValueType.Bool:
      return take(cd.readBool(v), (x) => x)
    case PropValueType.Int:
      return toNumber(take(cd.readInt(v), (x) => BigInt(x)))
    case PropValueType.Float:
      return take(cd.readFloat(v), (x) => x)
    case PropValueType.String:
      return take(cd.readString(v), (x) => x)
    case PropValueType.Enum:
      return Number(take(cd.readEnum(v), (x) => x))
    case PropValueType.Flags:
      return toNumber(BigInt.asUintN(64, BigInt(take(cd.readFlags(v), (x) => x))))
    case PropValueType.Vec2:
    case PropValueType.Vec3:
    case PropValueType.Vec4:
    case PropValueType.Quat:
    case PropValueType.Mat4:
      return components()
    case PropValueType.Pointer:
      return new Ref(take(cd.pointerText(pointerCtx(ctx), v), (x) => x))
    case PropValueType.List: {
      const n = Number(take(cd.valueListSize(v), (x) => x))
      /* Floats, or Ints a number holds exactly: all of them in one call. */
      if (Number(take(cd.valueListNumberKind(v), (x) => x)) !== 0) {
        const numbers = new Float64Array(n)
        check(cd.valueListNumbers(v, numbers))
        return Array.from(numbers)
      }
      const items: Value[] = []
      for (let i = 0; i < n; i++) items.push(take(cd.valueListItem(v, i), (item) => toJs(ctx, item)))
      return items
    }
    case PropValueType.Struct: {
      /* No prototype: a field named __proto__ or toString is data. */
      const fields: {[name: string]: Value} = Object.create(null)
      const n = Number(take(cd.valueStructSize(v), (x) => x))
      for (let i = 0; i < n; i++) {
        const name = take(cd.valueStructName(v, i), (s) => s)
        fields[name] = take(cd.valueStructValue(v, i), (field) => toJs(ctx, field))
      }
      return fields
    }
    case PropValueType.Bytes: {
      const bytes = new Uint8Array(Number(take(cd.valueBytesSize(v), (x) => x)))
      check(cd.valueBytesRead(v, bytes))
      return bytes
    }
    default:
      throw new TypeError(`toJs: a value of an unknown type (${v.type()})`)
  }
}

/** As toJs, but an enum is its key, and flags their keys. A value that no item has is the number
 * instead: an enum's items may be dynamic, and a document may hold one that they no longer have. */
export function toNamed(ctx: Context, path: string, v: PropValue): NamedValue {
  const flags = v.type() === PropValueType.Flags
  if (!flags && v.type() !== PropValueType.Enum) return toJs(ctx, v)
  try {
    const keys = take(cd.valueKeys(ctx, path, v), (s) => s)
    return !flags ? keys : keys === '' ? [] : keys.split('|')
  } catch (e) {
    if (e instanceof ScriptError && e.code === StatusCode.NotFound) return toJs(ctx, v)
    throw e
  }
}

const isBoundValue = (x: unknown): x is PropValue => getBindingBackend().typeName(x) === 'coredcc::PropValue'
const isArrayLike = (x: unknown): x is ArrayLike<number> =>
  Array.isArray(x) || (ArrayBuffer.isView(x) && tagOf(x) !== '[object DataView]')

/* By tag, not instanceof: an array or object made in NW.js's other realm (its Node side and its
 * page) has other constructors. */
const tagOf = (x: unknown): string => Object.prototype.toString.call(x)
const isBytes = (x: unknown): x is Uint8Array => tagOf(x) === '[object Uint8Array]'
const isPlainObject = (x: unknown): x is {readonly [name: string]: Writable | undefined} => {
  if (typeof x !== 'object' || x === null || tagOf(x) !== '[object Object]') return false
  const proto = Object.getPrototypeOf(x)
  return proto === null || Object.getPrototypeOf(proto) === null
}
/* What a vector's component may be given as. A bigint only while a number holds it exactly:
 * past 2^53 the array is a list of Ints, which keeps every digit. */
const isComponent = (k: unknown) =>
  typeof k === 'number' ||
  typeof k === 'boolean' ||
  (typeof k === 'bigint' && k >= -(2n ** 53n) && k <= 2n ** 53n)

function listOf(ctx: Context | undefined, items: ArrayLike<Writable | undefined>): PropValue {
  const n = items.length
  /* Numbers that are all Ints, or all Floats, as they would be alone: in one call. */
  let ints = n > 0
  let floats = n > 0
  for (let i = 0; i < n && (ints || floats); i++) {
    const k = items[i]
    const whole = typeof k === 'number' && Number.isSafeInteger(k)
    ints = ints && whole
    floats = floats && typeof k === 'number' && !whole
  }
  if (ints) return take(cd.valueListOfInts(Float64Array.from(items as ArrayLike<number>)), copyValue)
  if (floats) return take(cd.valueListOfNumbers(Float64Array.from(items as ArrayLike<number>)), copyValue)
  const parts = cd.newValueParts()
  try {
    /* An absent item is Undefined in its place: the list keeps its length. */
    for (let i = 0; i < n; i++) withValue(ctx, items[i] ?? null, (pv) => check(cd.valuePartsAdd(parts, '', pv)))
    return take(cd.valueListMake(parts), copyValue)
  } finally {
    parts[Symbol.dispose]()
  }
}

function structOf(ctx: Context | undefined, fields: {readonly [name: string]: Writable | undefined}): PropValue {
  const parts = cd.newValueParts()
  try {
    for (const name of Object.keys(fields)) {
      const value = fields[name]
      if (value !== undefined) withValue(ctx, value, (pv) => check(cd.valuePartsAdd(parts, name, pv)))
    }
    return take(cd.valueStructMake(parts), copyValue)
  } finally {
    parts[Symbol.dispose]()
  }
}

const INT64_MIN = -(2n ** 63n)
const INT64_MAX = 2n ** 63n - 1n

function mat4(c: number[]): PropValue {
  const columns = [0, 4, 8, 12].map((i) => cd.makeVec4(c[i], c[i + 1], c[i + 2], c[i + 3]))
  try {
    return take(cd.makeMat4(columns[0], columns[1], columns[2], columns[3]), copyValue)
  } finally {
    for (const v of columns) v[Symbol.dispose]()
  }
}

/** An owned PropValue for `x`. A whole number is an Int, unless it is past 2^53 (then
 * a Float, which C++ range-checks); `float()` makes a Float. Bound PropValues are
 * copied.
 *
 * An array, or a typed array, of 2, 3, 4 or 16 numbers, bigints or booleans is a vector or a
 * Mat4. A Uint8Array is bytes at any length. Any other array is a list of its items, each made
 * as it would be alone (`undefined` as an absent item), and a plain object is a struct value of
 * its own enumerable properties, without those that are undefined. null is Undefined;
 * `undefined` itself is a TypeError, since an undefined variable is more often a mistake than a
 * choice. */
export function fromJs(ctx: Context | undefined, x: Writable): PropValue {
  if (x === null) return cd.makeUndefined()
  if (x instanceof Ref) return take(cd.makePointer(pointerCtx(ctx), x.text), copyValue)
  if (typeof x === 'boolean') return cd.makeBool(x)
  if (typeof x === 'bigint') {
    if (x < INT64_MIN || x > INT64_MAX) throw new RangeError(`fromJs: ${x} is outside int64`)
    return cd.makeInt(x)
  }
  if (typeof x === 'number') {
    return Number.isSafeInteger(x) ? cd.makeInt(BigInt(x)) : cd.makeFloat(x)
  }
  if (typeof x === 'string') return take(cd.makeString(x), copyValue)
  if (x instanceof FloatValue) return cd.makeFloat(x.value)
  if (x instanceof QuatValue) return cd.makeQuat(x.value[0], x.value[1], x.value[2], x.value[3])
  if (x instanceof ListValue) return listOf(ctx, x.items)
  if (isBytes(x)) return take(cd.valueBytesMake(x), copyValue)
  if (isArrayLike(x)) {
    const n = x.length
    if ((n === 2 || n === 3 || n === 4 || n === 16) && Array.prototype.every.call(x, isComponent)) {
      const c = Array.from(x as ArrayLike<number>, Number)
      if (n === 2) return cd.makeVec2(c[0], c[1])
      if (n === 3) return cd.makeVec3(c[0], c[1], c[2])
      if (n === 4) return cd.makeVec4(c[0], c[1], c[2], c[3])
      return mat4(c)
    }
    return listOf(ctx, x as ArrayLike<Writable | undefined>)
  }
  if (isBoundValue(x)) return copyValue(x)
  if (isPlainObject(x)) return structOf(ctx, x)
  throw new TypeError(`fromJs: can't make a value of ${String(x)}`)
}

export function withValue<R>(ctx: Context | undefined, x: Writable, fn: (v: PropValue) => R): R {
  const v = fromJs(ctx, x)
  try {
    return fn(v)
  } finally {
    v[Symbol.dispose]()
  }
}

export function bagToJs(ctx: Context, bag: PropertyBag): Record<string, Value> {
  const out: Record<string, Value> = {}
  const n = cd.bagSize(bag)
  for (let i = 0; i < n; i++) {
    const name = take(cd.bagName(bag, i), (s) => s)
    /* defineProperty stores an output named __proto__ as data, and leaves the prototype alone. */
    const value = take(cd.bagGet(bag, name), (v) => toJs(ctx, v))
    Object.defineProperty(out, name, {value, enumerable: true, writable: true, configurable: true})
  }
  return out
}

/* ---- slots ---- */

/** An error Status for a slot's return, disposed of after C++ copies it. */
export function newErrorStatus(code: StatusCode, message: string): Status {
  const s = cd.newErrorStatus(code, message)
  queueMicrotask(() => s[Symbol.dispose]())
  return s
}

export function statusOf(code: StatusCode, e: unknown): Status {
  if (isFatal(e)) throw e
  if (e instanceof ScriptError) return newErrorStatus(e.code, e.detail)
  return newErrorStatus(code, e instanceof Error ? e.message : String(e))
}

const isThenable = (v: unknown) =>
  (typeof v === 'object' || typeof v === 'function') && v !== null && typeof (v as {then?: unknown}).then === 'function'

/** `r`, unless it is a Promise: slots are synchronous. */
export function sync<T>(slot: string, r: T): T {
  if (isThenable(r)) {
    ;(r as unknown as Promise<unknown>).catch(() => {}) /* reported here, not as unhandled */
    throw new TypeError(`${slot} returned a Promise: slots are synchronous`)
  }
  return r
}

/** Runs a slot's body. */
export function inSlot<T>(fn: () => T): T {
  scriptSlots.callDepth++
  try {
    return fn()
  } finally {
    scriptSlots.callDepth--
  }
}
