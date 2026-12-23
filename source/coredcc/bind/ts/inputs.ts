/**
 * The inputs and outputs of script commands (retired plan 2026-12-02-script-inputs, §4.1, §4.3 and §4.4):
 *
 *     defineCommand(ctx, {
 *       id: 'my.nudge',
 *       inputs: {
 *         amount: float(0.1),                              // a default: its kind is the default's
 *         target: pointer('coredcc.SceneObject'),          // required: no default
 *         pivot: optional(pointer('coredcc.SceneObject')), // undefined when not given
 *         count: required('Int'),
 *         points: listOf('Float', {min: 1}),
 *         stop: structOf({position: 0.5, mode: required('Int'), label: optional('String')}),
 *         png: bytes({format: 'image/png'}),
 *         active: fromContext('scene.objects.active', {required: true}), // captured when not given
 *       },
 *     }, Nudge)
 *
 * A spec without a default is required, unless it is `optional(...)`: a run that doesn't give it
 * is refused before the command's `canRun`. `inputsOf(ctx, spec)` reads them in a slot, typed.
 * `inputSpecs<Root, Structs, StructFamilies>()` gives the same helpers with a struct name and a
 * `fromContext` path checked.
 */
import {getBindingBackend} from '@litestl/typescript-runtime'
import type {CommandDef} from 'coredcc-gen/coredcc/CommandDef'
import type {Context} from 'coredcc-gen/coredcc/Context'
import * as cd from 'coredcc-gen/coredcc/functions'
import type {InputSpec as RawSpec} from 'coredcc-gen/coredcc/InputSpec'

import {
  check,
  take,
  withValue,
  type FloatValue,
  type ListValue,
  type QuatValue,
  type Ref,
  type Value,
  type Writable,
} from './core.ts'
import {commandInput} from './index.ts'
import {run, type RunOptions} from './run.ts'
import type {AnyProp, Found, PathArg, RefOf, ValueOf} from './typed.ts'

type Int = number | bigint
type Vec<N> = N extends 2
  ? [number, number]
  : N extends 3
    ? [number, number, number]
    : N extends 4
      ? [number, number, number, number]
      : number[]

/** What `required(kind)` and `optional(kind)` take, and a list's item kind. */
export type KindName = 'Bool' | 'Int' | 'Float' | 'String' | 'Vec2' | 'Vec3' | 'Vec4' | 'Quat' | 'Mat4'
type KindValue = {
  Bool: boolean
  Int: Int
  Float: number
  String: string
  Vec2: Vec<2>
  Vec3: Vec<3>
  Vec4: Vec<4>
  Quat: Vec<4>
  Mat4: number[]
}

/** A spec: `V` is the type of its value as `inputsOf` reads it, `Req` whether a run must give it,
 * and `W` what a run may give, with `undefined` for "not given". None is there at run time. */
export abstract class InputSpecBase<V = Value, Req extends boolean = boolean, W = V> {
  declare readonly $value: V
  declare readonly $required: Req
  declare readonly $writable: W
}
/** A Pointer to the struct `target` names, or one that inherits from it. */
export class PointerInput<V = Value> extends InputSpecBase<V, true> {
  constructor(readonly target: string) {
    super()
  }
}
/** A value of `kind`, without a default. */
export class RequiredInput<K extends KindName = KindName> extends InputSpecBase<KindValue[K], true> {
  constructor(readonly kind: K) {
    super()
  }
}
/** `undefined` when not given. */
export class OptionalInput<
  V = Value,
  S extends KindName | InputSpecBase<unknown, boolean, unknown> = KindName | InputSpecBase<unknown, boolean, unknown>,
  W = V,
> extends InputSpecBase<V | undefined, false, W | undefined> {
  constructor(readonly spec: S) {
    super()
  }
}
export interface ListOptions {
  /** How many items it may have, both ends included. */
  min?: number
  max?: number
}
export class ListInput<V = Value, Req extends boolean = boolean, W = V> extends InputSpecBase<V[], Req, W[]> {
  constructor(
    readonly item: KindName | InputSpecBase<unknown, boolean, unknown>,
    readonly opts: ListOptions & {default?: Writable}
  ) {
    super()
  }
}
export class StructInput<V = Value, Req extends boolean = boolean, W = V> extends InputSpecBase<V, Req, W> {
  constructor(
    readonly fields: Record<string, Writable | InputSpecBase<unknown, boolean, unknown>>,
    readonly opts: {default?: Writable}
  ) {
    super()
  }
}
export interface ContextOptions {
  /** Required even where the member is Optional: a run with nothing there is refused. */
  required?: boolean
  /** Optional even where the member isn't: a run with nothing there reads `undefined`. */
  optional?: boolean
}
/** Captured from the context at `path`, from its root, when a run doesn't give it: so a run
 * needn't give it, whether it is required or not. */
export class ContextInput<V = Value, W = V> extends InputSpecBase<V, false, W> {
  constructor(
    readonly path: string,
    readonly opts: ContextOptions
  ) {
    super()
  }
}
export interface BytesOptions {
  maxSize?: number
  /** What the bytes are, e.g. "image/png". coredcc keeps it and doesn't read them. */
  format?: string
}
export class BytesInput<Req extends boolean = boolean> extends InputSpecBase<Uint8Array, Req> {
  constructor(readonly opts: BytesOptions & {default?: Uint8Array}) {
    super()
  }
}

/* ---- the types of values ---- */

type ListItem<T> = T extends number | bigint ? number : T extends string ? string : T extends boolean ? boolean : Widen<T>

/**
 * The value a default makes, as it reads back: what a value means when written (values.md). A
 * whole number is an Int, an array of 2, 3, 4 or 16 numbers or booleans a vector or a Mat4, any
 * other array a list (of Floats, if numbers), a plain object a struct value of its fields.
 */
export type Widen<D> = D extends boolean
  ? boolean
  : D extends number
    ? number extends D
      ? Int
      : `${D}` extends `${bigint}`
        ? Int
        : number
    : D extends bigint
      ? Int
      : D extends string
        ? string
        : D extends FloatValue
          ? number
          : D extends QuatValue
            ? Vec<4>
            : D extends ListValue<infer T>
              ? ListItem<T>[]
              : D extends Uint8Array
                ? Uint8Array
                : D extends readonly unknown[]
                  ? D['length'] extends 2 | 3 | 4 | 16
                    ? D[number] extends number | bigint | boolean
                      ? Vec<D['length']>
                      : ListItem<D[number]>[]
                    : ListItem<D[number]>[]
                  : D extends ArrayLike<number>
                    ? number[]
                    : D extends object
                      ? {-readonly [K in keyof D]: Widen<D[K]>}
                      : Value

/** The type of an input's value, as `inputsOf` reads it: of a spec, or of a default. */
export type SpecValue<S> = S extends InputSpecBase<infer V, boolean, unknown> ? V : Widen<S>
/* What a run may give for it, `undefined` included where it needn't. */
type SpecWritable<S> = S extends InputSpecBase<unknown, boolean, infer W> ? W : Widen<S>

/* A list's item or a struct value's field: a Pointer there is Optional, since its target can go. */
type PartValue<S> = S extends KindName ? KindValue[S] : S extends PointerInput<infer V> ? V | undefined : SpecValue<S>
type PartWritable<S> = S extends KindName
  ? KindValue[S]
  : S extends PointerInput<infer V>
    ? V | undefined
    : SpecWritable<S>
type Fields<F> = {-readonly [K in keyof F]: PartValue<F[K]>}
/* A field that a struct value given must have: required, and not a Pointer. */
type NeededFields<F> = {
  [K in keyof F]: F[K] extends PointerInput<unknown> ? never : F[K] extends InputSpecBase<unknown, true, unknown> ? K : never
}[keyof F]
type FieldsGiven<F> = Flat<
  {-readonly [K in NeededFields<F>]: PartWritable<F[K]>} & {-readonly [K in Exclude<keyof F, NeededFields<F>>]?: PartWritable<F[K]>}
>

/** What a list's item may be: `listOf(optional('Int'))` isn't, as only a Pointer can be absent. */
export type ItemSpec =
  | KindName
  | PointerInput<unknown>
  | RequiredInput
  | OptionalInput<unknown, PointerInput<unknown>, unknown>
  | ListInput<unknown, boolean, unknown>
  | StructInput<unknown, boolean, unknown>
  | BytesInput

/* Its value: for `undefined` given, null, which is "given as unset". */
type WritableOf<V> = Exclude<V, undefined> | (undefined extends V ? null : never)
type RequiredKeys<I> = {[K in keyof I]: I[K] extends InputSpecBase<unknown, true, unknown> ? K : never}[keyof I]
type Flat<T> = {[K in keyof T]: T[K]}
/** What a run of the command `spec` describes takes: each input it must be given, and the others. */
export type SpecInputs<I> = Flat<
  {-readonly [K in RequiredKeys<I>]: WritableOf<SpecWritable<I[K]>>} & {
    -readonly [K in Exclude<keyof I, RequiredKeys<I>>]?: WritableOf<SpecWritable<I[K]>> | undefined
  }
>
/** The inputs of a command, as `inputsOf` reads them. */
export type InputValues<I> = {-readonly [K in keyof I]: SpecValue<I[K]>}

/* ---- the helpers ---- */

/** A required Pointer input to the struct `target` names, or one that inherits from it. */
export const pointer = (target: string) => new PointerInput<Ref>(target)
/** A required value of `kind`, without a default. */
export const required = <K extends KindName>(kind: K) => new RequiredInput<K>(kind)
/** `x` made Optional: it reads `undefined` when not given. It has no default. */
export const optional = <const S extends KindName | InputSpecBase<unknown, true, unknown>>(x: S) =>
  new OptionalInput<S extends KindName ? KindValue[S] : SpecValue<S>, S, S extends KindName ? KindValue[S] : SpecWritable<S>>(x)
/** A List of `item`: a kind, `pointer(...)` (made Optional) or another spec. Without a default it
 * is required; `[]` is a default. */
export function listOf<const I extends ItemSpec>(
  item: I,
  opts: ListOptions & {default: Writable}
): ListInput<PartValue<I>, false, PartWritable<I>>
export function listOf<const I extends ItemSpec>(item: I, opts?: ListOptions): ListInput<PartValue<I>, true, PartWritable<I>>
export function listOf(item: ItemSpec, opts: ListOptions & {default?: Writable} = {}) {
  return new ListInput(item, opts)
}
/** A struct value of `fields`: a default (its value is the field's default), `required(kind)`,
 * `optional(x)`, `pointer(...)` (made Optional) or another spec. Without a default it is required,
 * and so is each field without one. */
export function structOf<const F extends Record<string, Writable | InputSpecBase<unknown, boolean, unknown>>>(
  fields: F,
  opts: {default: Writable}
): StructInput<Fields<F>, false, FieldsGiven<F>>
export function structOf<const F extends Record<string, Writable | InputSpecBase<unknown, boolean, unknown>>>(
  fields: F,
  opts?: {default?: undefined}
): StructInput<Fields<F>, true, FieldsGiven<F>>
export function structOf(fields: Record<string, Writable | InputSpecBase<unknown, boolean, unknown>>, opts: {default?: Writable} = {}) {
  return new StructInput(fields, opts)
}
/** Bytes; required without a default. */
export function bytes(opts: BytesOptions & {default: Uint8Array}): BytesInput<false>
export function bytes(opts?: BytesOptions): BytesInput<true>
export function bytes(opts: BytesOptions & {default?: Uint8Array} = {}) {
  return new BytesInput(opts)
}

/**
 * An input captured from the context at `path` when a run doesn't give it: `'scene.frame'`,
 * `'scene.objects.active'`, `'toolSettings["my.tool"].radius'`. The path is from the context's
 * root, whatever the prefix, and its member, as the root's type declares it, makes the input's
 * def: a Pointer to its target, or its kind, unit, range and items. It is Optional when the
 * member is (for `.active`, when there may be no active item), unless `{required: true}`; a
 * required one with nothing there refuses the run. A given value wins; a re-run keeps what was
 * captured unless `rerunLast`'s `recapture` names it. Inputs only.
 */
export function fromContext(path: string, opts: ContextOptions & {required: true}): ContextInput<Value, Value>
export function fromContext(path: string, opts?: ContextOptions): ContextInput<Value | undefined, Value | undefined>
export function fromContext(path: string, opts: ContextOptions = {}) {
  return new ContextInput(path, opts)
}

/** What `defineCommand` takes as `inputs` and `outputs`. */
export type SpecEntries = Record<string, Writable | InputSpecBase<unknown, boolean, unknown>>

/** `spec` as it is, with its literal types: `inputsOf` and the typed calls read them. */
export const commandSpec = <const S extends {id: string; inputs?: SpecEntries; outputs?: SpecEntries}>(spec: S): S =>
  spec

type InputsIn<S> = S extends {inputs: infer I} ? I : {}
/** The running command's inputs (inside a slot), typed by the spec it was defined with. */
export function inputsOf<const S extends {inputs?: SpecEntries}>(ctx: Context, spec: S): InputValues<InputsIn<S>> {
  const out: Record<string, Value> = {}
  for (const name of Object.keys(spec.inputs ?? {})) {
    Object.defineProperty(out, name, {value: commandInput(ctx, name), enumerable: true, writable: true})
  }
  return out as InputValues<InputsIn<S>>
}

/* ---- defining ---- */

const copySpec = (s: RawSpec) => getBindingBackend().constructWith('coredcc::InputSpec', 'copy', s) as RawSpec

/* The C++ spec of `x`, named `name`; disposed of by the caller. */
function rawSpec(ctx: Context, name: string, x: KindName | InputSpecBase<unknown, boolean, unknown> | Writable): RawSpec {
  if (typeof x === 'string') return take(cd.inputSpecOfKind(name, x), copySpec)
  if (!(x instanceof InputSpecBase)) return withValue(ctx, x, (v) => take(cd.inputSpecOfValue(name, v), copySpec))
  if (x instanceof PointerInput) return take(cd.inputSpecPointer(ctx, name, x.target), copySpec)
  if (x instanceof ContextInput) {
    return take(cd.inputSpecContext(ctx, name, x.path, x.opts.required === true, x.opts.optional === true), copySpec)
  }
  if (x instanceof RequiredInput) return take(cd.inputSpecOfKind(name, x.kind), copySpec)
  if (x instanceof OptionalInput) {
    const s = rawSpec(ctx, name, x.spec)
    return guarded(s, () => check(cd.inputSpecOptional(s)))
  }
  let s: RawSpec
  let def: Writable | undefined
  if (x instanceof ListInput) {
    const bound = (n: number | undefined, what: string) => {
      if (n === undefined) return -1
      if (!Number.isSafeInteger(n) || n < 0) throw new TypeError(`listOf: ${what} is a count, not ${n}`)
      return n
    }
    const item = rawSpec(ctx, 'item', x.item)
    try {
      s = take(cd.inputSpecList(name, item, BigInt(bound(x.opts.min, 'min')), BigInt(bound(x.opts.max, 'max'))), copySpec)
    } finally {
      item[Symbol.dispose]()
    }
    def = x.opts.default
  } else if (x instanceof StructInput) {
    s = take(cd.inputSpecStruct(name), copySpec)
    guarded(s, () => {
      for (const [field, f] of Object.entries(x.fields)) {
        const raw = rawSpec(ctx, field, f)
        try {
          check(cd.inputSpecAddField(s, raw))
        } finally {
          raw[Symbol.dispose]()
        }
      }
    })
    def = x.opts.default
  } else if (x instanceof BytesInput) {
    const size = x.opts.maxSize
    if (size !== undefined && (!Number.isSafeInteger(size) || size < 0)) {
      throw new TypeError(`bytes: maxSize is a count of bytes, not ${size}`)
    }
    s = take(cd.inputSpecBytes(name, BigInt(size ?? -1), x.opts.format ?? ''), copySpec)
    def = x.opts.default
  } else {
    throw new TypeError(`${name}: an input spec of an unknown kind`)
  }
  if (def === undefined) return s
  const d = def
  return guarded(s, () => withValue(ctx, d, (v) => check(cd.inputSpecDefault(s, v))))
}

/* `s` after `fn`, which may throw: then `s` is disposed of. */
function guarded(s: RawSpec, fn: () => void): RawSpec {
  try {
    fn()
    return s
  } catch (e) {
    s[Symbol.dispose]()
    throw e
  }
}

/** Adds `x` to `def` as input or output `name`. */
export function addSpec(ctx: Context, def: CommandDef, name: string, x: Writable | InputSpecBase<unknown, boolean, unknown>, output: boolean) {
  if (!(x instanceof InputSpecBase)) {
    withValue(ctx, x, (v) => check(output ? cd.commandDefValueOutput(def, name, v) : cd.commandDefValueInput(def, name, v)))
    return
  }
  const s = rawSpec(ctx, name, x)
  try {
    check(output ? cd.commandDefSpecOutput(def, s) : cd.commandDefSpecInput(def, s))
  } finally {
    s[Symbol.dispose]()
  }
}

/* ---- typed ---- */

type RunArgs<I> = [RequiredKeys<I>] extends [never]
  ? [inputs?: SpecInputs<I>, opts?: RunOptions]
  : [inputs: SpecInputs<I>, opts?: RunOptions]

/* `.active`'s collection, for a path that ends in it. */
type ActiveOf<Root, P extends string> = P extends `${infer C}.active` ? Found<Root, C> : never
/**
 * What `fromContext(P)` captures from a root of type `Root`: `found`, what the path names (a
 * Prop, or a struct for an item or `.active`), and `optional`, whether there may be nothing
 * there: an Optional member, or `.active` of a collection that is `'ActiveOptional'`. `At` can't
 * say the second, since it drops the collection's flags.
 */
export type ContextAt<Root, P extends string> = {
  found: Found<Root, P>
  optional: [ActiveOf<Root, P>] extends [never]
    ? Found<Root, P> extends AnyProp
      ? 'Optional' extends Found<Root, P>['$is']
        ? true
        : false
      : false
    : ActiveOf<Root, P> extends AnyProp
      ? 'ActiveOptional' extends ActiveOf<Root, P>['$is']
        ? true
        : false
      : false
}
/* What it reads, when something is there. */
type Captured<F> = [F] extends [AnyProp] ? (F['$kind'] extends 'Pointer' ? RefOf<F['$target']> : Exclude<ValueOf<F>, undefined>) : RefOf<F>
/** The type of `fromContext(P, O)`'s value. */
export type ContextValue<Root, P extends string, O> =
  | Captured<ContextAt<Root, P>['found']>
  | (O extends {required: true}
      ? never
      : O extends {optional: true}
        ? undefined
        : ContextAt<Root, P>['optional'] extends true
          ? undefined
          : never)
/* A member a context input can't be bound to: a collection, or a dynamic Enum or Flags, whose items
 * depend on the instance. */
type Unbindable<F> = F extends AnyProp
  ? F['$kind'] extends 'Collection'
    ? true
    : F['$kind'] extends 'Enum' | 'Flags'
      ? 'Dynamic' extends F['$is']
        ? true
        : never
      : never
  : never
/** The parameter that takes `fromContext`'s path: `PathArg`'s, and a reason for a member that isn't
 * bound. */
export type ContextPathArg<Root, P extends string> = string extends P
  ? P
  : [Found<Root, P>] extends [never]
    ? PathArg<Root, P>
    : [Unbindable<Found<Root, P>>] extends [never]
      ? P
      : 'a collection, or a dynamic Enum or Flags member, is not captured'

/** The helpers, with the struct names of a document's generated types (gen-paths). */
export interface InputSpecs<Root, Structs, StructFamilies> {
  /** The context root's type, which `fromContext` checks paths against. */
  readonly $root?: Root
  /** `fromContext(path, opts)`, whose path is checked against `Root` and whose value is typed by
   * what it names (`ContextValue`). */
  fromContext<const P extends string, const O extends ContextOptions = {}>(
    path: ContextPathArg<Root, P>,
    opts?: O
  ): ContextInput<ContextValue<Root, P, O>>
  /** Its value is a ref to any struct of `target`'s family: `RefOf<StructFamilies[T]>`. */
  pointer<const T extends keyof Structs & keyof StructFamilies & string>(target: T): PointerInput<RefOf<StructFamilies[T]>>
  required: typeof required
  optional: typeof optional
  listOf: typeof listOf
  structOf: typeof structOf
  bytes: typeof bytes
  commandSpec: typeof commandSpec
  inputsOf: typeof inputsOf
  /** Runs the command `spec` describes, with the inputs it takes: those it must be given are. */
  run<const S extends {id: string; inputs?: SpecEntries}>(
    ctx: Context,
    spec: S,
    ...args: RunArgs<InputsIn<S>>
  ): Record<string, Value>
}

/**
 * The spec helpers typed with gen-paths' `Structs` and `StructFamilies`:
 *
 *     const {pointer, commandSpec, inputsOf} = inputSpecs<Root, Structs, StructFamilies>()
 *
 * `Root` is the context root's type, which `fromContext` checks paths against.
 */
export function inputSpecs<Root, Structs, StructFamilies = Structs>(): InputSpecs<Root, Structs, StructFamilies> {
  return {
    pointer: (target: string) => new PointerInput(target),
    fromContext: (path: string, opts: ContextOptions = {}) => new ContextInput(path, opts),
    required,
    optional,
    listOf,
    structOf,
    bytes,
    commandSpec,
    inputsOf,
    run: (ctx: Context, spec: {id: string}, inputs?: Record<string, Writable | undefined>, opts?: RunOptions) =>
      run(ctx, spec.id, inputs, opts),
  } as InputSpecs<Root, Structs, StructFamilies>
}
