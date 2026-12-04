/**
 * Kits from scripts (source/coredcc/bind/ts/kit.ts, bind/kit_facades.h): defineKit, withKit,
 * the kit list, the catalog's `kit` fields, and a host in strict mode. run.mjs builds and
 * runs it, on both backends.
 */
import assert from 'node:assert/strict'
import {afterEach, beforeEach, describe, test} from 'node:test'

import * as cdcc from 'coredcc-script'
import {ScriptError, Session, StatusCode, type Context, type ScriptCommand, type ToolSpec} from 'coredcc-script'
import * as cd from 'coredcc-gen/coredcc/functions'

import {backend, hostOf, open, validate} from './fixture.ts'
import * as app from 'coredcc-gen/testapp/functions'

/* `detail` is the Status's message, without the code's name in front. */
const fails = (code: StatusCode, re: RegExp) => (e: unknown) =>
  e instanceof ScriptError && e.code === code && re.test(e.detail)

class Nothing implements ScriptCommand {
  exec() {}
  undo() {}
  byteSize() {
    return 0
  }
}
const tool = (id: string): ToolSpec => ({id, settings: {radius: cdcc.float(1)}, onEvent: () => false})
const kitOf = (ctx: Context, id: string) => cdcc.apiCatalog(ctx).commands.find((c) => c.id === id)?.kit
const structKit = (ctx: Context, name: string) => cdcc.apiCatalog(ctx).structs.find((s) => s.name === name)?.kit
const kit = (ctx: Context, id: string) => cdcc.kits(ctx).kits.find((k) => k.id === id)

describe('kits', () => {
  let session: Session
  let ctx: Context
  /** Whether a test left a failed kit, which fails the Runtime's validation by design. */
  let failed: RegExp | null
  const handlesBefore = backend.foreignCount()

  beforeEach(() => {
    session = open()
    ctx = session.ctx
    failed = null
  })
  afterEach(() => {
    if (failed) {
      const st = app.validate(hostOf(ctx))
      try {
        assert.ok(!st.ok() && failed.test(st.message()), st.message())
      } finally {
        st[Symbol.dispose]()
      }
    } else {
      validate(ctx)
    }
    session[Symbol.dispose]()
    assert.equal(backend.foreignCount(), handlesBefore)
  })

  test('a host starts with core and its own kit, and everything has one', () => {
    const list = cdcc.kits(ctx)
    assert.deepEqual(list.kits.map((k) => `${k.id} ${k.version} ${k.state}`), ['core 1 Loaded', 'testapp 1 Loaded'])
    assert.deepEqual(list.refused, [])
    assert.equal(list.strict, false)
    const catalog = cdcc.apiCatalog(ctx)
    assert.deepEqual(catalog.kits, list.kits)
    assert.ok(catalog.structs.length > 20 && catalog.commands.length > 20)
    for (const s of catalog.structs) assert.ok(s.kit === 'core' || s.kit === 'testapp', `${s.name}: ${s.kit}`)
    for (const c of catalog.commands) assert.ok(c.kit === 'core' || c.kit === 'testapp', `${c.id}: ${c.kit}`)
    assert.equal(structKit(ctx, 'TestApp'), 'testapp')
    assert.equal(structKit(ctx, 'TestItem'), 'testapp')
    /* coredcc's, though the host asked for it while building its own root. */
    assert.equal(structKit(ctx, 'coredcc.CommandDefaults'), 'core')
    assert.equal(structKit(ctx, 'coredcc.ToolSettings'), 'core')
  })

  test('defineKit owns what its body defines', () => {
    let ran = 0
    cdcc.defineKit(
      ctx,
      {id: 'ts.kit', version: 2, uiName: 'TS Kit', description: 'A kit.', dependencies: [{id: 'testapp'}]},
      () => {
        ran++
        assert.equal(kit(ctx, 'ts.kit')?.state, 'Loading')
        cdcc.defineCommand(ctx, {id: 'ts.kit.command', inputs: {amount: 1}}, Nothing)
        cdcc.defineTool(ctx, tool('ts.kit.tool'))
        /* An edit inside the body registers coredcc's own command, which stays coredcc's. */
        cdcc.set(ctx, 'count', 3)
      },
    )
    assert.equal(ran, 1)
    assert.deepEqual(kit(ctx, 'ts.kit'), {
      id: 'ts.kit', version: 2, uiName: 'TS Kit', description: 'A kit.',
      dependencies: [{id: 'testapp', minVersion: 1}], needs: [], state: 'Loaded',
    })
    assert.equal(kitOf(ctx, 'ts.kit.command'), 'ts.kit')
    /* What coredcc derives from the kit's command and tool is the kit's too. */
    assert.equal(structKit(ctx, 'coredcc.CommandDefaults:ts.kit.command'), 'ts.kit')
    assert.equal(cdcc.get(ctx, 'toolSettings["ts.kit.tool"].radius'), 1)
    assert.equal(structKit(ctx, 'coredcc.ToolSettings:ts.kit.tool'), 'ts.kit')
    /* Outside a kit: nobody's. */
    cdcc.defineCommand(ctx, {id: 'ts.free'}, Nothing)
    assert.equal(kitOf(ctx, 'ts.free'), undefined)
    assert.equal(structKit(ctx, 'coredcc.CommandDefaults:ts.free'), undefined)

    /* The id is taken, and a second body doesn't run. */
    assert.throws(() => cdcc.defineKit(ctx, {id: 'ts.kit'}, () => void ran++), fails(StatusCode.AlreadyExists, /ts\.kit/))
    assert.equal(ran, 1)
  })

  test('withKit is for what a loaded kit defines later', () => {
    cdcc.defineKit(ctx, {id: 'ts.kit'}, () => {})
    assert.equal(
      cdcc.withKit(ctx, 'ts.kit', () => {
        cdcc.defineCommand(ctx, {id: 'ts.kit.later'}, Nothing)
        return 7
      }),
      7,
    )
    assert.equal(kitOf(ctx, 'ts.kit.later'), 'ts.kit')
    /* The scope closes when the body throws. */
    assert.throws(() => cdcc.withKit(ctx, 'ts.kit', () => { throw new Error('boom') }), /boom/)
    cdcc.defineCommand(ctx, {id: 'ts.after'}, Nothing)
    assert.equal(kitOf(ctx, 'ts.after'), undefined)
    /* Scopes nest, and the innermost one decides. */
    cdcc.defineKit(ctx, {id: 'ts.other'}, () => {})
    cdcc.withKit(ctx, 'ts.kit', () => {
      cdcc.withKit(ctx, 'ts.other', () => cdcc.defineCommand(ctx, {id: 'ts.inner'}, Nothing))
      cdcc.defineCommand(ctx, {id: 'ts.outer'}, Nothing)
    })
    assert.equal(kitOf(ctx, 'ts.inner'), 'ts.other')
    assert.equal(kitOf(ctx, 'ts.outer'), 'ts.kit')

    assert.throws(() => cdcc.withKit(ctx, 'ts.nobody', () => {}), fails(StatusCode.NotFound, /ts\.nobody/))
    assert.throws(() => cdcc.withKit(ctx, 'ts.kit', async () => {}), /returned a promise/)
    /* Not inside the body that is loading it, and no kit loads inside another's body. */
    cdcc.defineKit(ctx, {id: 'ts.third'}, () => {
      assert.throws(() => cdcc.withKit(ctx, 'ts.third', () => {}), fails(StatusCode.FailedPrecondition, /loading/))
      assert.throws(() => cdcc.defineKit(ctx, {id: 'ts.fourth'}, () => {}), fails(StatusCode.FailedPrecondition, /loading/))
    })
    assert.equal(kit(ctx, 'ts.fourth'), undefined)
  })

  test('a kit that cannot load here registers nothing', () => {
    let ran = 0
    const body = () => void ran++
    assert.throws(
      () => cdcc.defineKit(ctx, {id: 'ts.part', dependencies: [{id: 'ts.base', minVersion: 2}]}, body),
      fails(StatusCode.FailedPrecondition, /needs kit 'ts\.base', which is not loaded/),
    )
    cdcc.defineKit(ctx, {id: 'ts.base'}, () => {})
    assert.throws(
      () => cdcc.defineKit(ctx, {id: 'ts.part', dependencies: [{id: 'ts.base', minVersion: 2}]}, body),
      fails(StatusCode.FailedPrecondition, /version 2 or later, and version 1 is loaded/),
    )
    assert.throws(
      () => cdcc.defineKit(ctx, {id: 'ts.gpu', version: 4, needs: ['host.gpu']}, body),
      fails(StatusCode.Unsupported, /host feature 'host\.gpu'/),
    )
    assert.equal(ran, 0)
    const list = cdcc.kits(ctx)
    assert.deepEqual(list.refused.map((r) => `${r.id} ${r.version}`), ['ts.part 1', 'ts.gpu 4'])
    assert.match(list.refused[1].reason, /host\.gpu/)
    assert.equal(kit(ctx, 'ts.part'), undefined)

    /* A refused id is free: with the feature, the part loads and leaves the list. */
    cdcc.addHostFeature(ctx, 'host.gpu')
    cdcc.defineKit(ctx, {id: 'ts.gpu', version: 4, needs: ['host.gpu']}, body)
    assert.equal(ran, 1)
    assert.deepEqual(cdcc.kits(ctx).hostFeatures, ['host.gpu'])
    assert.deepEqual(cdcc.kits(ctx).refused.map((r) => r.id), ['ts.part'])

    /* Malformed manifests, before anything is asked of the Runtime's kits. */
    for (const id of ['', 'Ts', 'ts..x', 'core', 'core.x', 'ts\0x']) {
      assert.throws(() => cdcc.defineKit(ctx, {id}, body), fails(StatusCode.InvalidArgument, /kit id/), id)
    }
    assert.throws(() => cdcc.defineKit(ctx, {id: 'ts.v', version: 1.5}, body), /whole number/)
    assert.throws(() => cdcc.defineKit(ctx, {id: 'ts.v', version: 0}, body), /whole number/)
    assert.throws(() => cdcc.defineKit(ctx, {id: 'ts.v', dependencies: [{id: 'ts.v'}]}, body), fails(StatusCode.InvalidArgument, /itself/))
    assert.throws(() => cdcc.addHostFeature(ctx, 'Host'), fails(StatusCode.InvalidArgument, /host feature/))
    assert.equal(ran, 1)
  })

  test('a body that throws fails the kit for good', () => {
    assert.throws(
      () =>
        cdcc.defineKit(ctx, {id: 'ts.broken'}, () => {
          cdcc.defineCommand(ctx, {id: 'ts.broken.kept'}, Nothing)
          throw new Error('half way')
        }),
      /half way/,
    )
    assert.equal(kit(ctx, 'ts.broken')?.state, 'Failed')
    assert.equal(kit(ctx, 'ts.broken')?.error, 'half way')
    /* What it had defined stays, and is its own. */
    assert.equal(kitOf(ctx, 'ts.broken.kept'), 'ts.broken')
    /* Its scope is closed. */
    cdcc.defineCommand(ctx, {id: 'ts.after'}, Nothing)
    assert.equal(kitOf(ctx, 'ts.after'), undefined)
    /* Final: the id is taken, it can't define more, and a kit that needs it is refused. */
    assert.throws(() => cdcc.defineKit(ctx, {id: 'ts.broken'}, () => {}), fails(StatusCode.AlreadyExists, /failed to load earlier/))
    assert.throws(() => cdcc.withKit(ctx, 'ts.broken', () => {}), fails(StatusCode.FailedPrecondition, /failed/))
    assert.throws(
      () => cdcc.defineKit(ctx, {id: 'ts.user', dependencies: [{id: 'ts.broken'}]}, () => {}),
      fails(StatusCode.FailedPrecondition, /failed to load/),
    )
    failed = /kit 'ts\.broken' failed to load: half way/
  })

  test('a body that returns a promise fails the kit', () => {
    assert.throws(() => cdcc.defineKit(ctx, {id: 'ts.async'}, (async () => {}) as () => void), /returned a promise/)
    assert.equal(kit(ctx, 'ts.async')?.state, 'Failed')
    assert.match(kit(ctx, 'ts.async')?.error ?? '', /returned a promise/)
    failed = /kit 'ts\.async' failed to load/
  })

  test('a strict host refuses what is defined outside a kit', () => {
    cdcc.setStrictKits(ctx)
    assert.equal(cdcc.kits(ctx).strict, true)
    const outside = fails(StatusCode.FailedPrecondition, /is registered outside a kit/)
    assert.throws(() => cdcc.defineCommand(ctx, {id: 'ts.free'}, Nothing), outside)
    assert.throws(() => cdcc.defineTool(ctx, tool('ts.free.tool')), outside)
    assert.equal(kitOf(ctx, 'ts.free'), undefined)
    /* The refusal left nothing behind: the same ids register in a kit. */
    cdcc.defineKit(ctx, {id: 'ts.kit'}, () => {
      cdcc.defineCommand(ctx, {id: 'ts.free', inputs: {amount: 1}}, Nothing)
      cdcc.defineTool(ctx, tool('ts.free.tool'))
    })
    cdcc.withKit(ctx, 'ts.kit', () => cdcc.defineCommand(ctx, {id: 'ts.later'}, Nothing))
    assert.equal(kitOf(ctx, 'ts.free'), 'ts.kit')
    /* coredcc's own late registrations aren't refused: the first edit, a command's
     * last-used values, a tool's settings, the whole catalog. */
    cdcc.set(ctx, 'count', 5)
    cdcc.undo(ctx)
    assert.equal(cdcc.get(ctx, 'commandDefaults["ts.free"].amount'), 1)
    assert.equal(cdcc.get(ctx, 'toolSettings["ts.free.tool"].radius'), 1)
    const catalog = cdcc.apiCatalog(ctx)
    for (const s of catalog.structs) assert.ok(['core', 'testapp', 'ts.kit'].includes(s.kit ?? ''), `${s.name}: ${s.kit}`)
    for (const c of catalog.commands) assert.ok(['core', 'testapp', 'ts.kit'].includes(c.kit ?? ''), `${c.id}: ${c.kit}`)
  })

  test('the facades under defineKit keep their rules', () => {
    /* Ending or leaving what was never begun or entered. */
    const refused = (s: {ok(): boolean; [Symbol.dispose](): void}) => {
      try {
        return !s.ok()
      } finally {
        s[Symbol.dispose]()
      }
    }
    assert.ok(refused(cd.endKit(ctx, 'ts.nobody', '')))
    assert.ok(refused(cd.endKit(ctx, 'core', '')))
    assert.ok(refused(cd.leaveKit(ctx, 'core')))
    assert.equal(cdcc.kits(ctx).kits.length, 2)
  })
})
