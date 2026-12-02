/**
 * Kits for scripts (bind/kit_facades.h; docs/kits.md). A kit is a unit of code
 * that registers things under one id, and coredcc records the kit of each thing: the catalog
 * names it on every struct and command. Exported by index.ts, whose rules hold here too.
 *
 * - `defineKit` loads a kit whose body is a function: what the body defines is the kit's.
 * - `withKit` is for what a loaded kit defines later, and for a script that is run again.
 * - What a script defines outside both belongs to no kit, and a host in strict mode
 *   (`setStrictKits`) refuses it.
 */
import type {Context} from 'coredcc-gen/coredcc/Context'
import * as cd from 'coredcc-gen/coredcc/functions'

import {check, checkCtx, take} from './core.ts'

export interface KitDependency {
  id: string
  /** The least version that will do. */
  minVersion: number
}

/** A kit's manifest (C++ `KitDef`). */
export interface KitSpec {
  /** Dotted, each part `[a-z][a-z0-9_]*`. `core` and ids under `core.` are coredcc's. */
  id: string
  /** One whole number that only grows; 1 unless given. */
  version?: number
  uiName?: string
  description?: string
  /** Kits that must be loaded first. `minVersion` is 1 unless given. */
  dependencies?: {id: string; minVersion?: number}[]
  /** Host features (`addHostFeature`) the kit can't load without. */
  needs?: string[]
}

export interface KitInfo {
  id: string
  version: number
  uiName: string
  description?: string
  dependencies: KitDependency[]
  needs: string[]
  /** 'Failed' is final: the kit keeps what it registered, and its id stays taken. */
  state: 'Loading' | 'Loaded' | 'Failed'
  /** Why it failed. */
  error?: string
}

export interface KitList {
  /** The kits in the order loaded; the first is coredcc's own, `core`. */
  kits: KitInfo[]
  /** Kits that could not load here, with nothing of them registered. */
  refused: {id: string; version: number; reason: string}[]
  hostFeatures: string[]
  strict: boolean
}

const isThenable = (v: unknown) =>
  (typeof v === 'object' || typeof v === 'function') && v !== null && typeof (v as {then?: unknown}).then === 'function'

const wholeVersion = (what: string, v: number) => {
  if (!Number.isInteger(v) || v < 1 || v > 0x7fffffff) throw new TypeError(`${what} must be a whole number, 1 or more`)
  return v
}

/**
 * Loads the kit `spec.id`: everything `body` defines is the kit's. Throws a ScriptError, with
 * `body` not run, when the id is taken or malformed, a dependency is missing or too old
 * (FailedPrecondition), or the host lacks a feature the kit needs (Unsupported).
 *
 * `body` is synchronous: what would be defined after an `await` would not be the kit's, so a
 * body that returns a promise fails the kit. If `body` throws, the kit has failed for good, it
 * keeps what it had defined, and the error is thrown on.
 */
export function defineKit(ctx: Context, spec: KitSpec, body: () => void): void {
  checkCtx(ctx)
  if (typeof body !== 'function') throw new TypeError(`defineKit: ${spec.id}: the body must be a function`)
  const def = cd.newKitDef(spec.id)
  if (!def) throw new Error(`defineKit: no def for ${spec.id}`)
  try {
    if (spec.version !== undefined) check(cd.kitDefVersion(def, wholeVersion(`defineKit: ${spec.id}: version`, spec.version)))
    if (spec.uiName !== undefined) check(cd.kitDefUiName(def, spec.uiName))
    if (spec.description !== undefined) check(cd.kitDefDescription(def, spec.description))
    for (const dep of spec.dependencies ?? []) {
      const least = wholeVersion(`defineKit: ${spec.id}: the least version of ${dep.id}`, dep.minVersion ?? 1)
      check(cd.kitDefDependency(def, dep.id, least))
    }
    for (const feature of spec.needs ?? []) check(cd.kitDefNeeds(def, feature))
    check(cd.beginKit(ctx, def))
  } finally {
    def[Symbol.dispose]()
  }
  let error = ''
  try {
    if (isThenable(body() as unknown)) {
      error = `defineKit: ${spec.id}: the body returned a promise; a kit defines everything before it returns`
      throw new TypeError(error)
    }
  } catch (e) {
    error ||= (e instanceof Error ? e.message : String(e)) || 'the body threw'
    throw e
  } finally {
    check(cd.endKit(ctx, spec.id, error))
  }
}

/**
 * Runs `body` in the scope of the loaded kit `id`: what it defines is the kit's. For a
 * definition made after the kit loaded, and for a script that runs again, whose `defineKit`
 * would be refused. `body` is synchronous, as `defineKit`'s is.
 */
export function withKit<T>(ctx: Context, id: string, body: () => T): T {
  checkCtx(ctx)
  check(cd.enterKit(ctx, id))
  try {
    const result = body()
    if (isThenable(result)) throw new TypeError(`withKit: ${id}: the body returned a promise`)
    return result
  } finally {
    check(cd.leaveKit(ctx, id))
  }
}

/** The kits of the context's Runtime, the refused ones, and the host's features. */
export function kits(ctx: Context): KitList {
  return JSON.parse(take(cd.kitList(ctx), (json) => json)) as KitList
}

/** Declares something this host provides, which a kit may name in `needs`. For a host that is
 * a script; call it before loading kits. */
export function addHostFeature(ctx: Context, name: string) {
  check(cd.addHostFeature(ctx, name))
}

/** From now on, what is defined outside a kit is refused (FailedPrecondition). It can't be
 * turned off. */
export function setStrictKits(ctx: Context) {
  check(cd.setStrictKits(ctx))
}
