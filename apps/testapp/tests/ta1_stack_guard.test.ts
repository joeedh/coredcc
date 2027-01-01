/**
 * The stack guard on calls into scripts (docs/plans/2026-12-20-script-call-stack-guard.md, section
 * 5.4), natively only: under WASM coredcc's frames are in linear memory, not on V8's stack.
 *
 * Each sweep puts a script call at a different depth by recursing in plain JS first (`pad`), and
 * checks what it ends in. A run may end in coredcc's own error (OutOfRange, "too little stack
 * left") or in V8's RangeError, but the process must survive every run. litestl can also refuse
 * (Internal, with the same words). The test fails then, because coredcc's guard didn't act.
 */
import assert from 'node:assert/strict'
import {after, before, describe, test} from 'node:test'
import {decodeReply, encodeReply} from '../wire.mjs'
import {type App, ok, startApp} from './harness.ts'

const NATIVE = (process.env.COREDCC_TESTAPP_BACKEND ?? 'wasm-st') === 'native'
const KB = 1024
/** Runs in each sweep; each takes about 10 ms. */
const SWEEP_RUNS = Number(process.env.COREDCC_STACK_SWEEP_RUNS ?? 100)

interface Outcome {
  kind: 'ok' | 'guard' | 'v8' | 'cap' | 'other'
  text: string
}

/* Registered for the native backend alone: a skip elsewhere would look like a test that didn't run. */
if (NATIVE) describe('TA1: the stack guard', () => {
  let app: App
  let failed = false
  let seq = 0

  const value = async (method: string, ...args: unknown[]) => ok(await app.client.call(method, args))

  /**
   * Runs `method(...args)` from `gap` bytes above V8's stack limit (litestl's floor), and says how it
   * ended. The page recurses in plain JS until the native stack has that much left, checking every
   * few frames, so the depth doesn't depend on how V8 compiled the recursion.
   */
  async function padded(gap: number, method: string, args: unknown[]): Promise<Outcome | {lost: true}> {
    const enc = JSON.stringify(encodeReply({ok: true, value: args}))
    const bus = 'globalThis.coredccTest.$call'
    const expr =
      `(() => { /*${seq++}*/ let k = 0; function pad() { if ((++k & 7) === 0 && globalThis.coredccStackGap() < ${gap}) ` +
      `return ${bus}(${JSON.stringify(method)}, ${enc}); return pad() } ` +
      `try { return pad() } catch (e) { return 'PADTHREW:' + (e && e.message) } })()`
    let r
    try {
      r = await app.client.evaluate(expr, {timeoutMs: 30_000})
    } catch (e) {
      if (app.crashed()) return {lost: true}
      /* V8's error can come out of the evaluation itself when the padding fills the stack. */
      if (e instanceof Error && /Maximum call stack size exceeded/.test(e.message)) return {kind: 'v8', text: e.message}
      throw new Error(`the page did not answer at a gap of ${gap}: ${e instanceof Error ? e.message : e}`)
    }
    if (typeof r.value === 'string' && r.value.startsWith('PADTHREW:')) return {kind: 'v8', text: r.value}
    const rep = decodeReply(r.value)
    if (rep.ok) return {kind: 'ok', text: JSON.stringify(rep.value)}
    const text = `${rep.error.code}: ${rep.error.message}`
    if (/too little stack left/.test(rep.error.message)) {
      assert.equal(rep.error.code, 'OutOfRange', `litestl's refusal reached the caller, so coredcc's guard didn't act: ${text}`)
      return {kind: 'guard', text}
    }
    if (/Maximum call stack size exceeded/.test(rep.error.message)) return {kind: 'v8', text}
    if (/nested deeper than 32/.test(rep.error.message)) return {kind: 'cap', text}
    return {kind: 'other', text}
  }

  before(async () => {
    app = await startApp({name: 'ta1-stack-guard'})
    const info = ok(await app.client.call('info'))
    assert.equal(info.backend, 'native', `the backend failed to load: ${info.backendError}`)
    await value('reset')
    await value('defineCommand', 'ta1.recurse', {}, `class { exec(ctx) { cdcc.invoke(ctx, 'ta1.recurse') } undo() {} }`)
    assert.ok(Number.isFinite(await value('stackGap')), 'the addon has no stack floor, so there is no guard to test')
  })
  after(async () => {
    await app?.close({failed})
  })

  /** Runs `SWEEP_RUNS` gaps from `lo` to `hi` bytes above the limit. */
  async function sweep(lo: number, hi: number, run: (gap: number) => Promise<Outcome | {lost: true}>) {
    const counts: Record<string, number> = {}
    for (let i = 0; i < SWEEP_RUNS; i++) {
      const gap = Math.round(lo + ((hi - lo) * i) / (SWEEP_RUNS - 1))
      const o = await run(gap)
      assert.ok(!('lost' in o), `the process was lost at a gap of ${gap} bytes`)
      counts[o.kind] = (counts[o.kind] ?? 0) + 1
      assert.ok(o.kind !== 'other', `unexpected ending at a gap of ${gap} bytes: ${o.text}`)
    }
    return counts
  }

  const trace = (name: string, counts: Record<string, number>) => console.log(`stack guard sweep ${name}: ${JSON.stringify(counts)}`)

  test('deep JS first: a command that nests ends in the guard or in V8, never in a lost process', async () => {
    try {
      /* The 32 levels need 0.5 to 0.7 MB. Find the largest gap at which they no longer fit (the cap
       * is still reached above it), then sweep from the limit to 20 KB above that. */
      let fits = 0
      let capped = 1024 * KB
      while (capped - fits > 512) {
        const mid = (fits + capped) >> 1
        const o = await padded(mid, 'exec', ['ta1.recurse'])
        assert.ok(!('lost' in o), `the process was lost at a gap of ${mid} bytes`)
        if (o.kind === 'cap') capped = mid
        else fits = mid
      }
      const counts = await sweep(0, fits + 20 * KB, (gap) => padded(gap, 'exec', ['ta1.recurse']))
      trace('nesting', counts)
      assert.ok((counts.guard ?? 0) > 0, `the guard never ended a run: ${JSON.stringify(counts)}`)
      assert.equal((await value('history')).size, 0)
      assert.ok((await value('check')).valid)
    } catch (e) {
      failed = true
      throw e
    }
  })

  test('cleanup at low stack: a native command that works drops a script command and returns ok', async () => {
    try {
      const prepare = async () => {
        await value('reset')
        await value('exec', 'testapp.addCount(amount=2)')
        await value('undo') /* the script command's record is the redo tail */
      }
      const counts = await sweep(5 * KB, 110 * KB, async (gap) => {
        await prepare()
        const o = await padded(gap, 'set', ['strength', 0.75])
        /* Setting is native, and its history upkeep calls `discard` in the reserve: nothing refuses it. */
        if ('kind' in o && o.kind !== 'v8') assert.equal(o.kind, 'ok', `set at a gap of ${gap} bytes: ${o.text}`)
        return o
      })
      trace('cleanup', counts)
      assert.ok((counts.ok ?? 0) > 0, JSON.stringify(counts))
      assert.ok((await value('check')).valid)
    } catch (e) {
      failed = true
      throw e
    }
  })

  test("a script's transform called from C++ is refused the same way", async () => {
    try {
      const counts = await sweep(10 * KB, 200 * KB, async (gap) => {
        await value('reset')
        await value('scriptTransformScene')
        return padded(gap, 'evaluateScene', [])
      })
      trace('transform', counts)
      assert.ok((counts.guard ?? 0) > 0, `the guard never refused the transform: ${JSON.stringify(counts)}`)
      assert.ok((counts.ok ?? 0) > 0, JSON.stringify(counts))
      assert.ok((await value('check')).valid)
    } catch (e) {
      failed = true
      throw e
    }
  })
})
