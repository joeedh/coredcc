/**
 * Running commands with JS values, asking whether they would run, and driving interactive ones.
 */
import type {Context} from 'coredcc-gen/coredcc/Context'
import * as cd from 'coredcc-gen/coredcc/functions'
import type {RunInputs} from 'coredcc-gen/coredcc/RunInputs'
import type {Status} from 'coredcc-gen/coredcc/Status'
import type {InvocationChecks as RawChecks} from 'coredcc-gen/coredcc/InvocationChecks'

import {
  bagToJs,
  check,
  checkCtx,
  disposeWith,
  forget,
  ScriptError,
  take,
  withValue,
  type Disposable,
  type Value,
  type Writable,
} from './core.ts'

export interface RunOptions {
  /** A path prefix, as a layout's `command` element has (see invokeAt). Without one, none. */
  prefix?: string
  /** Whether inputs that aren't given have the values of the command's last run, where those are remembered
   * (see `run`). True by default; with false they have their defaults. */
  lastUsed?: boolean
  /** For `run`: the gesture the run belongs to, from `beginGesture`, as `set` takes one. `cancelGesture`
   * takes the run back, and runs of a command defined with `folds` under one gesture are one undo step.
   * Not an input, so `lastCommand()` doesn't have it. `beginInteractive` refuses one; `canRun` ignores it. */
  gesture?: number
}

/** The gesture of `opts`, checked as `set` checks one; undefined for none. */
function gestureOf(what: string, opts: RunOptions): bigint | undefined {
  const g = opts.gesture
  if (g === undefined) return undefined
  if (!(Number.isSafeInteger(g) && g > 0)) throw new TypeError(`${what}: a gesture is a positive integer, not ${g}`)
  return BigInt(g)
}

function withInputs<R>(ctx: Context, values: Record<string, Writable | undefined>, fn: (inputs: RunInputs) => R): R {
  const inputs = cd.newRunInputs()
  try {
    for (const [name, v] of Object.entries(values)) {
      if (v !== undefined) withValue(ctx, v, (pv) => check(cd.runInputsSet(inputs, name, pv)))
    }
    return fn(inputs)
  } finally {
    inputs[Symbol.dispose]()
  }
}

/** The error's text, or undefined. */
function reason(s: Status): string | undefined {
  try {
    check(s)
    return undefined
  } catch (e) {
    if (e instanceof ScriptError) return e.detail
    throw e
  }
}

/**
 * Runs command `id`, returning its outputs. Inputs are JS values, so nothing has to be quoted. From a
 * command's exec, a sub-command.
 *
 * - **An input that isn't given can have the value of an earlier run,** not its default: a command's inputs
 *   are remembered when it has run. Pass `{lastUsed: false}` as `opts` to get the defaults, or give every
 *   input that matters. Pointers, lists, structs, bytes, inputs taken from the context and those a command
 *   marks so are never remembered.
 * - An undefined input isn't given. A null one is given as unset (an empty pointer, say), and no
 *   remembered value takes its place.
 */
export function run(
  ctx: Context,
  id: string,
  inputs: Record<string, Writable | undefined> = {},
  opts: RunOptions = {}
): Record<string, Value> {
  const gesture = gestureOf('run', opts)
  return withInputs(ctx, inputs, (raw) => {
    if (gesture !== undefined) check(cd.runInputsGesture(raw, gesture))
    return take(cd.runAt(ctx, opts.prefix ?? '', id, raw, opts.lastUsed ?? true), (bag) => bagToJs(ctx, bag))
  })
}

/** Why `run`, or `beginInteractive`, would refuse now: for a tooltip. undefined if it would start.
 * It asks the command's `canRun`, so it is only as cheap as that. From a slot it always refuses. */
export function canRun(
  ctx: Context,
  id: string,
  inputs: Record<string, Writable | undefined> = {},
  opts: RunOptions = {}
): string | undefined {
  return withInputs(ctx, inputs, (raw) => reason(cd.canRunAt(ctx, opts.prefix ?? '', id, raw, opts.lastUsed ?? true)))
}

/** As canRun, for `invokeAt(ctx, prefix, invocation)`. */
export function canInvokeAt(ctx: Context, prefix: string, invocation: string): string | undefined {
  return reason(cd.canInvokeAt(ctx, prefix, invocation))
}

/** The invocations of a UI: canInvokeAt of each in one call. Disposed of with the session at the latest. */
export class InvocationChecks implements Disposable {
  private raw: RawChecks | undefined
  constructor(private readonly ctx: Context) {
    checkCtx(ctx)
    disposeWith(ctx, this)
    this.raw = cd.newInvocationChecks()
  }
  private get checks(): RawChecks {
    if (!this.raw) throw new Error('the InvocationChecks were disposed')
    return this.raw
  }
  /** Its index. Throws if the prefix or the invocation doesn't parse. */
  add(prefix: string, invocation: string): number {
    return take(cd.invocationChecksAdd(this.checks, prefix, invocation), Number)
  }
  /** Those whose answer changed since the last call, or that are new, with why they can't run. */
  changed(): {index: number; reason?: string}[] {
    const json = take(cd.invocationChecksRun(this.ctx, this.checks), (s) => s)
    return (JSON.parse(json) as [number, string | null][]).map(([index, why]) =>
      why === null ? {index} : {index, reason: why}
    )
  }
  [Symbol.dispose]() {
    const raw = this.raw
    if (!raw) return
    this.raw = undefined
    forget(this.ctx, this)
    raw[Symbol.dispose]()
  }
}

/* ---- interactive commands ---- */

/**
 * Starts an Interactive command: its `exec` captures what `undo` needs. Then `writeInteractive`
 * changes the document, until `commitInteractive` makes it one undo step, or `cancelInteractive`
 * (or `undo`) takes it back. Until then no other command runs. Not from a slot, as the calls
 * below.
 */
export function beginInteractive(
  ctx: Context,
  id: string,
  inputs: Record<string, Writable | undefined> = {},
  opts: RunOptions = {}
) {
  const gesture = gestureOf('beginInteractive', opts)
  withInputs(ctx, inputs, (raw) => {
    if (gesture !== undefined) check(cd.runInputsGesture(raw, gesture))
    check(cd.beginInteractiveAt(ctx, opts.prefix ?? '', id, raw, opts.lastUsed ?? true))
  })
}
/** The open command's id. */
export function interactiveId(ctx: Context): string | undefined {
  return take(cd.interactiveId(ctx), (id) => id) || undefined
}
/** A write as if from the open command, so under its prefix. A script command with a
 * `writeInteractive` slot makes the write itself, so its undo covers it; for any other,
 * this is a raw write that the command's undo doesn't know about. */
export function writeInteractive(ctx: Context, path: string, value: Writable) {
  withValue(ctx, value, (v) => check(cd.writeInteractive(ctx, path, v)))
}
export function commitInteractive(ctx: Context) {
  check(cd.commitInteractive(ctx))
}
export function cancelInteractive(ctx: Context) {
  check(cd.cancelInteractive(ctx))
}

/* ---- undo groups ---- */

/* A failed Status as a ScriptError, or undefined; disposes of it. */
const failure = (s: Status) => {
  try {
    return s.ok() ? undefined : ScriptError.from(s)
  } finally {
    s[Symbol.dispose]()
  }
}

/**
 * Runs `body` with every command it runs recorded as one undo step under `label` (coredcc's undo
 * groups, `CommandExecutor::beginGroup`). Groups nest: only the outermost records, under its label.
 * A group of no commands records nothing, and one of one command records that command alone.
 *
 * - **A throw** rewinds what the body did: its commands are undone and dropped, so nothing is left to
 *   redo, and the throw goes on. An interactive command the body left open is cancelled first. If the
 *   rewind fails, the throw is a SuppressedError: `error` is the rewind's, `suppressed` the body's.
 * - **Top-level script code only.** Inside a command's exec that command is one step already, and
 *   coredcc refuses: Busy, "beginGroup: not from a script's coredcc::Command.exec", as in any slot.
 * - While the group is open, `undo` and `redo` are refused. `body` is synchronous: commands run after
 *   an `await` would land outside the group, so a body that returns a promise is rewound and refused.
 */
export function undoGroup<T>(ctx: Context, label: string, body: () => T): T {
  checkCtx(ctx)
  check(cd.beginGroup(ctx, label))
  let result: T
  try {
    result = body()
    const then = (result as {then?: unknown} | null)?.then
    if (typeof then === 'function') throw new TypeError(`undoGroup: ${label}: the body returned a promise`)
  } catch (e) {
    const open = take(cd.interactiveId(ctx), (id) => id)
    const cancelled = open ? failure(cd.cancelInteractive(ctx)) : undefined
    const rewound = cancelled ?? failure(cd.rewindGroup(ctx))
    const ended = failure(cd.endGroup(ctx))
    const why = rewound ?? ended
    if (why) throw new SuppressedError(why, e, `undoGroup: ${label}: the body threw, and the rewind failed: ${why.message}`)
    throw e
  }
  check(cd.endGroup(ctx))
  return result
}
/** How many undo groups are open, nested: 0 outside every `undoGroup`. */
export function groupDepth(ctx: Context): number {
  return cd.groupDepth(ctx)
}
/**
 * Rewinds and closes every open undo group, innermost first: what they ran is undone and can't be redone, and what
 * ran before them stays. `undoGroup` never leaves a group open but when its own `endGroup` fails (a body that
 * returned with an interactive command open: cancel that first). Returns how many it closed. A rewind that fails
 * throws, with the groups it hadn't reached still open.
 */
export function closeGroups(ctx: Context): number {
  checkCtx(ctx)
  let closed = 0
  for (; cd.groupDepth(ctx) > 0; closed++) {
    check(cd.rewindGroup(ctx))
    check(cd.endGroup(ctx))
  }
  return closed
}

/* ---- the last command ---- */

/** What `lastCommand` gives. */
export interface LastCommand {
  id: string
  inputs: Record<string, Value>
  captured?: string[]
  /** Present only when the step folded several runs (a command with `folds`, or a native one that
   * folds): `rerunLast` refuses it, and `inputs` are the last run's. */
  folded?: true
}
/** The last command in the history, if it can be run again with other inputs: not an interactive
 * one, nor a set, nor after an undo. `captured` names the inputs it captured from the context
 * (`fromContext`), and is there only when there are some: a host that runs it again with these
 * `inputs` can leave those out, so they are captured anew rather than given stale. `folded` is there
 * only for a step that folded runs: `run(id, inputs)` repeats it as a step of its own, but `rerunLast`
 * refuses it, so a redo panel hides. */
export function lastCommand(ctx: Context): LastCommand | undefined {
  const id = take(cd.lastCommandId(ctx), (s) => s)
  if (id === '') return undefined
  const out: LastCommand = {id, inputs: take(cd.lastCommandInputs(ctx), (bag) => bagToJs(ctx, bag))}
  const captured = take(cd.lastCommandCaptured(ctx), (s) => s)
  if (captured !== '') out.captured = captured.split(',')
  if (take(cd.lastCommandFolded(ctx), (b) => b)) out.folded = true
  return out
}
export interface RerunOptions {
  /** fromContext inputs to capture again, from the context as it is after the undo: not what it
   * was when a redo panel showed it. One also given in `inputs` is refused. */
  recapture?: readonly string[]
}
/** Undoes it and runs it again where it ran, with `inputs` over those it had: what it captured from
 * the context too, but for the inputs `recapture` names. If that fails, it stays as it was, and
 * this throws. A step that folded runs (`lastCommand().folded`) is refused (FailedPrecondition). */
export function rerunLast(ctx: Context, inputs: Record<string, Writable | undefined>, opts: RerunOptions = {}) {
  withInputs(ctx, inputs, (raw) => {
    for (const name of opts.recapture ?? []) check(cd.runInputsRecapture(raw, name))
    check(cd.rerunLast(ctx, raw))
  })
}
