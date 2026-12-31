/**
 * coredcc's TS layer over the generated bindings (P1f step 5 in
 * retired plan 2026-11-20-p1-application-spine): plain JS values in and out, errors
 * as exceptions, and script commands as ordinary classes.
 *
 * Imports the generated TS as `coredcc-gen/*` and litestl's runtime as
 * `@litestl/typescript-runtime`; the host maps both (tests/wasm/run.mjs).
 *
 * Rules the generated shapes impose, handled here so callers never see them:
 * - Result structs and the PropValues inside them are views that don't keep the result
 *   alive, so every result is unwrapped into JS values at once, then disposed.
 * - Facades that change the document are limited per command slot (facades.h).
 * - int64 is `bigint` in the generated types; this layer takes and returns numbers,
 *   and a bigint only for an Int past 2^53.
 *
 * Errors: a failed coredcc call throws a `ScriptError`. Misuse of this layer itself (a
 * value it can't convert, a disposed context, a second module) throws a `TypeError`
 * or `Error`.
 */
import {getBindingBackend} from '@litestl/typescript-runtime'
import type {CommandDef} from 'coredcc-gen/coredcc/CommandDef'
import {CommandFlags} from 'coredcc-gen/coredcc/CommandFlags'
import type {Context} from 'coredcc-gen/coredcc/Context'
import type {PropValue} from 'coredcc-gen/coredcc/PropValue'
import * as cd from 'coredcc-gen/coredcc/functions'
import type {Status} from 'coredcc-gen/coredcc/Status'
import {StatusCode} from 'coredcc-gen/coredcc/StatusCode'

import {
  bagToJs,
  check,
  checkCtx,
  newErrorStatus,
  inSlot,
  isFatal,
  ScriptError,
  statusOf,
  sync,
  take,
  toJs,
  toNamed,
  withValue,
  type Disposable,
  type NamedValue,
  type Value,
  type Writable,
} from './core.ts'
import {addSpec, type SpecEntries} from './inputs.ts'

export {CommandFlags, StatusCode}
export type {Context}
export {float, FloatValue, fromJs, list, ListValue, load, quat, QuatValue, Ref, ScriptError, Session, toJs, type LoadOptions, type NamedValue, type Value, type Writable} from './core.ts'
export * from './catalog.ts'
export * from './graph.ts'
export * from './inputs.ts'
export * from './kit.ts'
export * from './layout.ts'
export * from './library.ts'
export * from './object.ts'
export * from './plugin.ts'
export {activeAttribute, GeometryChangeSink, GeometrySink, kGeometryNoMaterial, setActiveAttribute, type AttributeRole, type GeometryRun, type RenderGeometrySpec} from './geometry.ts'
export * from './reader.ts'
export * from './run.ts'
export * from './scene.ts'
export * from './tool.ts'
export * from './drawlist.ts'
export * from './typed.ts'

/* ---- datapaths and commands ---- */

/** A property's kind: the names of the bound enum PropKind (tests/wasm/enums.types.ts checks them). */
export type PropKind =
  | 'Bool' | 'Int' | 'Float' | 'String' | 'Enum' | 'Flags' | 'Vec2' | 'Vec3' | 'Vec4'
  | 'Mat4' | 'Quat' | 'Pointer' | 'Collection' | 'List' | 'StructValue' | 'Bytes'
/** What a path is: a PropKind for a member, or what the rest can name. 'Struct' is a struct
 * instance of the datapath; a member that holds a struct value is 'StructValue'. */
export type PathKind = PropKind | 'Struct' | 'Component' | 'EnumKey' | 'Length'
/** A property's subtype: the names of the bound enum PropSubtype. */
export type PropSubtype =
  | 'None' | 'Color' | 'ColorGamma' | 'Angle' | 'Distance' | 'Factor' | 'Percentage' | 'Time'
  | 'Direction' | 'Euler' | 'Xyz' | 'FilePath' | 'Password'
/** A family of units: the names of the bound enum UnitFamily. */
export type UnitFamily =
  | 'None' | 'Length' | 'Angle' | 'Time' | 'Mass' | 'Factor' | 'Illuminance' | 'LuminousIntensity'
  | 'Luminance' | 'Exposure'

/** A property's description, or a path's (bind/meta.h says which fields there are when). An
 * integer past 2^53 is a string. */
export interface PathMeta {
  kind: PathKind
  canonical: string
  struct?: string
  members?: string[]
  component?: number
  of?: PathKind
  key?: string
  readOnly?: boolean
  /** A hook may change the range, the items and the access: see PathReader's takeChangedMeta. */
  dynamic?: boolean
  name?: string
  uiName?: string
  description?: string
  icon?: string
  subtype?: PropSubtype
  access?: string[]
  ui?: {iconsOnly?: boolean; expand?: boolean; slider?: 'Slider' | 'Number'; multiline?: boolean}
  hardMin?: number
  hardMax?: number
  softMin?: number
  softMax?: number
  step?: number
  precision?: number
  /** A family of units; values are in its base unit. */
  unit?: UnitFamily
  /** What to show them in. */
  displayUnit?: string
  /** The components' names, of a vector. */
  components?: string[]
  items?: {key: string; value: number | string; uiName: string; description?: string; icon?: string}[]
  maxLength?: number
  target?: string
  /** A List: its item def, as these fields, and how many items it may have. */
  item?: PropMeta
  minCount?: number
  maxCount?: number
  /** A StructValue: its fields' defs, in order. */
  fields?: PropMeta[]
  /** Bytes: the most it may hold, and what the bytes are, if the def says. */
  maxSize?: number
  format?: string
  default?: unknown
}
/** A def inside a List's or a StructValue's: what PathMeta says of a property. */
export type PropMeta = Omit<PathMeta, 'kind' | 'canonical' | 'struct' | 'members' | 'component' | 'of' | 'key' | 'readOnly' | 'dynamic'>

/** What `path` is. Throws (NotFound, with suggestions in the message) unless it resolves. */
export function resolve(ctx: Context, path: string): PathKind {
  return take(cd.resolvePath(ctx, path), (kind) => kind as PathKind)
}
/** What `path` is, in full. */
export function meta(ctx: Context, path: string): PathMeta {
  return JSON.parse(take(cd.pathMeta(ctx, path), (json) => json)) as PathMeta
}
/** `value` as text in its meta's display unit: "1.25 m". Of a meta without a unit, the number. */
export function formatUnit(value: number, meta: Pick<PathMeta, 'unit' | 'displayUnit' | 'precision'>): string {
  return take(cd.formatUnit(value, meta.unit ?? '', meta.displayUnit ?? '', meta.precision ?? 3), (s) => s)
}
/** The number that a user typed, in base units: "1.5", in the meta's display unit, or "2 cm".
 * Throws a ScriptError if it is none. */
export function parseUnit(text: string, meta: Pick<PathMeta, 'unit' | 'displayUnit'>): number {
  return take(cd.parseUnit(text, meta.unit ?? '', meta.displayUnit ?? ''), (x) => x)
}
/** With `names`, an enum reads as its key and flags as their keys; a number without an item
 * stays a number. */
export function get(ctx: Context, path: string): Value
export function get(ctx: Context, path: string, opts: {names?: boolean}): NamedValue
export function get(ctx: Context, path: string, opts: {names?: boolean} = {}): NamedValue {
  return take(cd.getValue(ctx, path), (v) => (opts.names ? toNamed(ctx, path, v) : toJs(ctx, v)))
}
/** The value at `path` as text, in the active scene's units: "1.5 cm". */
export function format(ctx: Context, path: string): string {
  return take(cd.formatValue(ctx, path), (text) => text)
}
/** What `format` would give if `value` were set at `path` (clamped as `set` would), for a
 * value not written yet: a slider's while it is dragged. Nothing is set. */
export function formatAs(ctx: Context, path: string, value: Writable): string {
  return withValue(ctx, value, (v) => take(cd.formatValueAs(ctx, path, v), (text) => text))
}
/** What to set `path` to for text that a user typed, as "1 m, 20 cm, 0" for a vector. A number
 * without a unit is in the active scene's. Nothing is set. */
export function parse(ctx: Context, path: string, text: string): Value {
  return take(cd.parseValue(ctx, path, text), (v) => toJs(ctx, v))
}
/** An undoable set; from a command's exec, a sub-command. Sets of one member with the same
 * `gesture` (one slider drag, from beginGesture) are one undo step. */
export function set(ctx: Context, path: string, value: Writable, gesture?: number) {
  if (gesture !== undefined && !(Number.isSafeInteger(gesture) && gesture > 0)) {
    throw new TypeError(`set: a gesture is a positive integer, not ${gesture}`)
  }
  withValue(ctx, value, (v) =>
    check(gesture === undefined ? cd.setValue(ctx, path, v) : cd.setValueGesture(ctx, path, v, BigInt(gesture)))
  )
}
/** A new gesture's id: for the sets of one drag. */
export function beginGesture(ctx: Context): number {
  return take(cd.beginGesture(ctx), Number)
}
/** Takes back what a gesture's sets did, if no other command ran since (Escape). Not redoable. */
export function cancelGesture(ctx: Context, gesture: number) {
  check(cd.cancelGesture(ctx, BigInt(gesture)))
}
/** The raw, unrecorded write, for a command's exec, undo, redo and writeInteractive. */
export function write(ctx: Context, path: string, value: Writable) {
  withValue(ctx, value, (v) => check(cd.writeValue(ctx, path, v)))
}
/**
 * In the `exec` of a command with `snapshotUndo`: names the block that `path` is in, before the
 * command changes it with `write` or a host's own calls. coredcc then puts the block back on undo
 * and redo. Call it for every block first, before the first `set` or `invoke`. A member that
 * points to another block names the block it belongs to: for the other, give a path inside it.
 * Throws for a path that is in no block.
 */
export function willChange(ctx: Context, path: string) {
  check(cd.willChange(ctx, path))
}
/**
 * In a command's `exec`: says that this run changed nothing, so it adds no undo step and leaves what
 * could be redone. The run still succeeds with its outputs. In an interactive command, call it in
 * `finishInteractive`, about the whole drag; a call in its `exec` is ignored.
 * - Say it only when it is true: a change made all the same can't be undone.
 * - What the command ran with `set`, `invoke` or `run` keeps its own undo: if any of it is recorded,
 *   this command is too.
 * - Throws outside those two slots.
 */
export function changedNothing(ctx: Context) {
  check(cd.changedNothing(ctx))
}
/** Runs `mesh.extrude(distance=2)`, returning its outputs. */
export function invoke(ctx: Context, invocation: string): Record<string, Value> {
  return take(cd.invoke(ctx, invocation), (bag) => bagToJs(ctx, bag))
}
/** As `invoke`, with a path prefix ("" for none), as a layout's tool has: argument paths start
 * from it, and so do the command's own, also in its undo and redo. */
export function invokeAt(ctx: Context, prefix: string, invocation: string): Record<string, Value> {
  return take(cd.invokeAt(ctx, prefix, invocation), (bag) => bagToJs(ctx, bag))
}
/** Takes back the last step of the history: a command, or a whole `undoGroup`. While an interactive command is
 * open, cancels that instead. Throws if there is nothing to undo, inside an undo group, and from a slot. It can
 * return without having undone anything: `historyNotice` then says why. */
export function undo(ctx: Context) {
  check(cd.undo(ctx))
}
/** Does the last undone step again. Running a command drops what could be redone. Throws if there is nothing to
 * redo, inside an undo group, and from a slot. `historyNotice` says why if it returned without redoing. */
export function redo(ctx: Context) {
  check(cd.redo(ctx))
}
/** Whether `undo` has something to take back. */
export function canUndo(ctx: Context): boolean {
  return take(cd.canUndo(ctx), (x) => x)
}
/** Whether `redo` has a step to do again. */
export function canRedo(ctx: Context): boolean {
  return take(cd.canRedo(ctx), (x) => x)
}
/**
 * What a host with its own undo stack follows coredcc's history by: one step of its own per record.
 * - `serial` moves on every change to the history; 0 means the history can't be followed.
 * - `undoId` and `redoId` are the records an undo or a redo would act on, or 0. A record keeps its id
 *   through folds, undo, redo and `rerunLast`: after a command, a new `undoId` is a new record, and the same
 *   one with a new serial is a fold.
 * - `oldestId` is the oldest record an undo can still reach, or 0: older ones were evicted or are below a
 *   barrier.
 * - Ids grow along the history. Read after each call, the records alive are those alive at the last read
 *   with ids from `oldestId` to `undoId` and, if `redoId` isn't 0, from `redoId` on. `script-hosts.md` lists
 *   every transition.
 */
export interface HistoryState {
  serial: number
  undoId: number
  redoId: number
  oldestId: number
}
/**
 * Why the last undo or redo did less than asked though it returned: undo reached a record whose
 * history was lost for good (a command's `checkUndo` threw `StatusCode.HistoryLost`, or the Library of
 * a `cdcc.set` is gone) and stopped there, as at a barrier; or redo dropped such a record. Also set
 * when an undo that threw made a barrier: its command's undo failed and was redone, and can't be
 * expected to pass (no `checkUndo`, or it failed twice). Null when it didn't, and for a history that
 * gives no notices. The next undo, redo or command clears it.
 */
export function historyNotice(ctx: Context): string | null {
  const s = take(cd.historyNotice(ctx), String)
  return s === '' ? null : s
}
/** Where the undo history is now, for a host that follows it with a history of its own. All 0 when it can't be
 * followed. */
export function historyState(ctx: Context): HistoryState {
  return take(cd.historyState(ctx), (v) => ({serial: v.serial, undoId: v.undoId, redoId: v.redoId, oldestId: v.oldestId}))
}
/** The running command's input `name` (inside a slot). */
export function commandInput(ctx: Context, name: string): Value {
  return take(cd.commandInput(ctx, name), (v) => toJs(ctx, v))
}
/** Sets the running command's output `name` (inside a slot). */
export function setCommandOutput(ctx: Context, name: string, value: Writable) {
  withValue(ctx, value, (v) => check(cd.setCommandOutput(ctx, name, v)))
}

/* ---- script commands ---- */

/**
 * A command written in TS. Slots are methods (not arrow-function fields), and are
 * synchronous: one that returns a Promise fails. `ctx` is valid for the call only.
 * - `canRun`: return nothing (or true) to allow, a string or false to refuse; a throw
 *   refuses too, with its message (FailedPrecondition, or a ScriptError's code).
 * - `exec` captures what `undo` needs. A throw fails the run (Internal, or a
 *   ScriptError's code).
 * - `undo`: a throw drops the command from the history. Its code is reported as
 *   Internal, with the error in the message (undo has no Status to carry one), and so
 *   is a throw from the constructor.
 * - `redo` is optional: without it, redo runs `exec` again.
 * - `finishInteractive` is optional, for Interactive commands: `commitInteractive` calls it
 *   before the command is recorded, to finish the live edit. A throw cancels the command
 *   (`undo`, then `discard`), and `commitInteractive` throws (Internal, or a ScriptError's
 *   code).
 * - `writeInteractive` is optional, for Interactive commands: while the command is open,
 *   `cdcc.writeInteractive(ctx, path, value)` calls it instead of writing the path itself,
 *   so the command's own undo covers the write. A throw makes that call throw (Internal,
 *   or a ScriptError's code).
 * - A command without `redo` is redone by running `exec` again, after its sub-commands are
 *   discarded. So its `exec` may only run commands without `redo`, or those flagged
 *   `CommandFlags.RerunSafe`; others are refused. `cdcc.set` runs the member's set command:
 *   `core.property.set` or `core.graph.node.setValue`, which are RerunSafe, for coredcc's
 *   members, but `ubertopo.complex.set`, which isn't, for a complex's. A `redo` that does nothing lifts the limit.
 * - `checkUndo` and `checkRedo` are optional: whether `undo` (or `redo`) would succeed now,
 *   changing nothing. coredcc asks every command of a record before undoing any of them, so a
 *   refusal leaves the whole record as it was. Answer as `canRun` does. Throw a ScriptError with
 *   `StatusCode.HistoryLost` when what the command needs is gone for good: undo then stops there as
 *   at a barrier, and `cdcc.historyNotice` says why. Don't check state that an earlier step of the
 *   same undo changes, such as whether a block exists: it may not yet.
 * - `byteSize` (bytes held for undo) and `discard` are optional; a throw from either is
 *   ignored (reported with console.warn).
 */
export interface ScriptCommand {
  canRun?(ctx: Context): void | boolean | string
  exec(ctx: Context): void
  undo(ctx: Context): void
  redo?(ctx: Context): void
  checkUndo?(ctx: Context): void | boolean | string
  checkRedo?(ctx: Context): void | boolean | string
  finishInteractive?(ctx: Context): void
  writeInteractive?(ctx: Context, path: string, value: Value): void
  byteSize?(): number
  discard?(): void
}

/**
 * A command defined with `snapshotUndo: true`: coredcc undoes and redoes the changes to the blocks
 * that `exec` names with `willChange`. `exec` that throws has them put back too.
 * - `undo` and `redo` are for what else the command changes, such as JS state. They run once the
 *   blocks are restored; a throw puts the blocks back as they were, and the undo (or redo) fails.
 * - What `exec` did with `set` and `invoke` is undone by those commands, and needs no `willChange`.
 * - Interactive: name the blocks in `exec`, then `write` (or `writeInteractive`) during the drag.
 *   Commit and cancel need no code.
 */
export type SnapshotCommand = Omit<ScriptCommand, 'undo'> & Partial<Pick<ScriptCommand, 'undo'>>

export interface CommandSpec {
  /** Dotted, e.g. "mesh.extrude". The `core.` namespace is reserved. */
  id: string
  uiName?: string
  description?: string
  icon?: string
  /** CommandFlags bits. */
  flags?: CommandFlags | number
  /** coredcc restores the blocks that `exec` names with `willChange`, so the class needs no `undo`
   * or `redo` for them (SnapshotCommand). */
  snapshotUndo?: boolean
  /**
   * Runs of the command under one gesture (`run(ctx, id, inputs, {gesture})`) are one undo step, if
   * nothing else was recorded between them: a nudge repeated by a held key. Needs `snapshotUndo`, and
   * isn't for NoUndo, UndoBarrier or Interactive commands (registration throws).
   * - The step undoes to the blocks as the first run found them, and redoes to the last run's.
   * - The class can't have `undo`, `redo`, `checkUndo` or `checkRedo`, as methods or as fields:
   *   the instance kept is the first run's, so its code would act on the first run's state.
   *   defineCommand throws a TypeError for a method, and a run fails for a field.
   * - A run that ran sub-commands (`set`, `invoke`, `run`) doesn't fold, nor one that changes a block
   *   the host changed outside the history since the previous run.
   * - `lastCommand()` says `folded: true` for such a step, and `rerunLast` refuses it.
   */
  folds?: boolean
  /** Inputs by name: a default, whose kind is the input's (a whole number declares an Int: use
   * `float(1)` for a Float; values.md says what an array or an object is), or a spec of inputs.ts
   * (`pointer`, `required`, `optional`, `listOf`, `structOf`, `bytes`). */
  inputs?: SpecEntries
  /** Outputs, as inputs: one without a default that isn't Optional must be set by `exec`. */
  outputs?: SpecEntries
}

/** The optional slots, registered only when the class has them as methods; and what goes wrong
 * when an instance has one as a field instead. */
const optionalSlots: Record<string, string> = {
  redo: 'redo would run exec instead',
  checkUndo: "undo wouldn't check it",
  checkRedo: "redo wouldn't check it",
  finishInteractive: "commit wouldn't call it",
  writeInteractive: 'writes would bypass it',
}

/** The slots a command with `folds` can't have: the instance kept is the first run's. */
const foldsRefuse = ['undo', 'redo', 'checkUndo', 'checkRedo'] as const

/** The first slot of `foldsRefuse` that `cmd` has, as a method or a field. */
function refusedByFolds(cmd: object): string | undefined {
  return foldsRefuse.find((slot) => typeof (cmd as Record<string, unknown>)[slot] === 'function')
}

/** What C++ calls: the user's command with defaults for the slots it left out. */
class Adapter {
  constructor(
    private cmd: SnapshotCommand,
    private id: string,
    private snapshot: boolean,
    slots: ReadonlySet<string>,
    private folds: boolean
  ) {
    const refused = folds ? refusedByFolds(cmd) : undefined
    if (refused) throw new TypeError(`${id}: a command with folds can't have ${refused}, also as a field`)
    for (const [slot, why] of Object.entries(optionalSlots)) {
      if (!slots.has(slot) && typeof (cmd as unknown as Record<string, unknown>)[slot] === 'function') {
        throw new TypeError(`${id}: ${slot} must be a method, not a field (${why})`)
      }
    }
  }
  /** A yes-or-no slot (canRun, checkUndo, checkRedo): nothing or true is yes, a string or false no. */
  private answer(slot: string, call: () => void | boolean | string | undefined): Status | undefined {
    return inSlot(() => {
      try {
        const r = sync(slot, call())
        if (typeof r === 'string') return newErrorStatus(StatusCode.FailedPrecondition, r)
        if (r === false) return newErrorStatus(StatusCode.FailedPrecondition, 'refused')
        return undefined
      } catch (e) {
        return statusOf(StatusCode.FailedPrecondition, e)
      }
    })
  }
  canRun(ctx: Context): Status | undefined {
    return this.answer('canRun', () => this.cmd.canRun?.(ctx))
  }
  checkUndo(ctx: Context): Status | undefined {
    return this.answer('checkUndo', () => this.cmd.checkUndo?.(ctx))
  }
  checkRedo(ctx: Context): Status | undefined {
    return this.answer('checkRedo', () => this.cmd.checkRedo?.(ctx))
  }
  exec(ctx: Context): Status | undefined {
    return inSlot(() => {
      try {
        sync('exec', this.cmd.exec(ctx))
        /* One assigned in exec: the run fails, and its blocks are put back. */
        const refused = this.folds ? refusedByFolds(this.cmd) : undefined
        if (refused) throw new TypeError(`${this.id}: a command with folds can't have ${refused}, also as a field`)
        return undefined
      } catch (e) {
        return statusOf(StatusCode.Internal, e)
      }
    })
  }
  undo(ctx: Context) {
    inSlot(() => {
      /* Without snapshotUndo nothing else undoes the command, so a class without undo fails here.
       * With folds the class's own is never called, whenever it was assigned. */
      if (!this.folds && (this.cmd.undo || !this.snapshot)) sync('undo', this.cmd.undo!(ctx))
    })
  }
  redo(ctx: Context): Status | undefined {
    return inSlot(() => {
      try {
        if (!this.folds) sync('redo', this.cmd.redo?.(ctx))
        return undefined
      } catch (e) {
        return statusOf(StatusCode.Internal, e)
      }
    })
  }
  finishInteractive(ctx: Context): Status | undefined {
    return inSlot(() => {
      try {
        sync('finishInteractive', this.cmd.finishInteractive?.(ctx))
        return undefined
      } catch (e) {
        return statusOf(StatusCode.Internal, e)
      }
    })
  }
  writeInteractive(ctx: Context, path: string, value: PropValue): Status | undefined {
    return inSlot(() => {
      try {
        sync('writeInteractive', this.cmd.writeInteractive?.(ctx, path, toJs(ctx, value)))
        return undefined
      } catch (e) {
        return statusOf(StatusCode.Internal, e)
      }
    })
  }
  /* A failing byteSize or discard would report an unrelated applied run as failed. */
  byteSize(): number {
    return inSlot(() => {
      try {
        const n = Number(sync('byteSize', this.cmd.byteSize?.() ?? 0))
        return Number.isFinite(n) && n > 0 ? Math.min(Math.floor(n), Number.MAX_SAFE_INTEGER) : 0
      } catch (e) {
        if (isFatal(e)) throw e
        console.warn(`${this.id}: byteSize failed, counted as 0:`, e)
        return 0
      }
    })
  }
  discard() {
    inSlot(() => {
      try {
        sync('discard', this.cmd.discard?.())
      } catch (e) {
        if (isFatal(e)) throw e
        console.warn(`${this.id}: discard failed:`, e)
      }
    })
  }
}

/** Registers `Cls` as command `spec.id`. Each run makes a new instance. */
export function defineCommand(ctx: Context, spec: CommandSpec & {snapshotUndo: true}, Cls: new () => SnapshotCommand): void
export function defineCommand(ctx: Context, spec: CommandSpec, Cls: new () => ScriptCommand): void
export function defineCommand(ctx: Context, spec: CommandSpec, Cls: new () => SnapshotCommand) {
  checkCtx(ctx)
  if (typeof Cls !== 'function' || typeof Cls.prototype !== 'object') {
    throw new TypeError(`defineCommand: ${spec.id}: expected a class, not ${typeof Cls}`)
  }
  const flags = spec.flags ?? 0
  if (!Number.isInteger(flags) || flags < 0 || flags > 0xffffffff) {
    throw new TypeError(`defineCommand: flags must be CommandFlags bits, not ${flags}`)
  }
  /* Own or inherited: the prototype chain has both. */
  const refused = spec.folds ? refusedByFolds(Cls.prototype as object) : undefined
  if (refused) {
    throw new TypeError(
      `defineCommand: ${spec.id}: a command with folds can't have ${refused}: the step it folds into keeps the first run's instance`
    )
  }
  const backend = getBindingBackend()
  const def = cd.newCommandDef(spec.id)
  if (!def) throw new Error(`defineCommand: no def for ${spec.id}`)
  try {
    if (spec.uiName !== undefined) check(cd.commandDefUiName(def, spec.uiName))
    if (spec.description !== undefined) check(cd.commandDefDescription(def, spec.description))
    if (spec.icon !== undefined) check(cd.commandDefIcon(def, spec.icon))
    check(cd.commandDefFlags(def, flags))
    if (spec.snapshotUndo) check(cd.commandDefSnapshotUndo(def, true))
    if (spec.folds) check(cd.commandDefFolds(def, true))
    for (const [name, v] of Object.entries(spec.inputs ?? {})) addSpec(ctx, def, name, v, false)
    for (const [name, v] of Object.entries(spec.outputs ?? {})) addSpec(ctx, def, name, v, true)
    /* The adapter supplies every required slot; an optional one only when the class has
     * it, so a class without redo keeps redo-by-exec, and so on. */
    const slots = ['canRun', 'exec', 'undo', 'byteSize', 'discard']
    for (const slot of Object.keys(optionalSlots)) {
      if (typeof (Cls.prototype as Record<string, unknown>)[slot] === 'function') slots.push(slot)
    }
    const has: ReadonlySet<string> = new Set(slots)
    const id = spec.id
    const snapshot = !!spec.snapshotUndo
    const folds = !!spec.folds
    const factory = {make: () => backend.foreignHandle(new Adapter(new Cls(), id, snapshot, has, folds))}
    /* checkCtx above: a stale ctx refused while packing the arguments would leave the
     * handle's count with nobody to release it. */
    check(cd.registerForeignCommand(ctx, def as CommandDef, backend.foreignHandle(factory), slots.join(' ')))
  } finally {
    def[Symbol.dispose]()
  }
}
