/**
 * What the suites share: the module, and documents of it. run.mjs bundles each suite with its
 * own copy, and runs it in a process of its own.
 */
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {resolve} from 'node:path'
import {pathToFileURL} from 'node:url'
import {setFlagsFromString} from 'node:v8'
import {runInNewContext} from 'node:vm'

import * as cdcc from 'coredcc-script'
import {ScriptError, Session, StatusCode, type Context, type Ref} from 'coredcc-script'
import type {Host} from 'coredcc-gen/testapp/Host'
import * as spike from 'coredcc-gen/testapp/functions'

const modulePath = process.env.SPIKE_MODULE as string
/** The suites run on the wasm-st module or on the N-API addon (run.mjs --addon). */
export const isNapi = modulePath.endsWith('.node')
/** A new instance of the WASM module; of the addon, Node's cached one. */
export const create = async (): Promise<object> =>
  isNapi
    ? (createRequire(import.meta.url)(resolve(modulePath)) as object)
    : await (await import(pathToFileURL(modulePath).href)).default()
export const module = await create()
export const backend = cdcc.load(module, {getManager: 'TESTAPP_GetManager'})

setFlagsFromString('--expose-gc')
export const gc = runInNewContext('gc') as () => void

/** A ScriptError with `code` whose message matches `re`. */
export const fails = (code: StatusCode, re: RegExp) => (e: unknown) =>
  e instanceof ScriptError && e.code === code && re.test(e.message)

/** Blocks as an invocation's list of references, for an `objects` or `blocks` input:
 * `objects=${refList([a, b])}`. */
export const refList = (refs: readonly Ref[]) => `[${refs.map((r) => JSON.stringify(r.text)).join(', ')}]`

export const open = () => {
  const host = spike.create() as Host
  return new Session(host, spike.context(host) as Context)
}

export const hostOf = (ctx: Context) => (ctx as unknown as {__host: Host}).__host

export const validate = (ctx: Context) => {
  const st = spike.validate(hostOf(ctx))
  try {
    assert.ok(st.ok(), st.message())
  } finally {
    st[Symbol.dispose]()
  }
}
