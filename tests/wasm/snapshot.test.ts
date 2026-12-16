/**
 * Script commands with `snapshotUndo: true` (docs/plans/2026-12-02-block-snapshot-undo.md §11, stage
 * S4): classes without undo or redo, their own undo after the blocks', a throw in exec, and drags.
 * run.mjs builds and runs it, on both backends.
 */
import assert from 'node:assert/strict'
import {afterEach, beforeEach, test} from 'node:test'

import * as cdcc from 'coredcc-script'
import {CommandFlags, Session, StatusCode, type Context} from 'coredcc-script'
import type {Host} from 'coredcc-gen/testapp/Host'
import * as app from 'coredcc-gen/testapp/functions'

import {fails, validate} from './fixture.ts'

let session: Session
let ctx: Context

const loc = (name: string) => `scene.objects["${name}"].transform.location`
const at = (name: string) => cdcc.get(ctx, loc(name))

beforeEach(() => {
  const host = app.create() as Host
  session = new Session(host, app.context(host) as Context)
  ctx = session.ctx
  cdcc.setScene(ctx, cdcc.newScene(ctx, 'Scene'))
  cdcc.invoke(ctx, 'core.object.new(name="a")')
  cdcc.invoke(ctx, 'core.object.new(name="b")')
  cdcc.clearHistory(ctx)
})
afterEach(() => {
  if (!session.disposed) session[Symbol.dispose]()
})

test('a command without undo or redo', () => {
  let execs = 0
  cdcc.defineCommand(
    ctx,
    {id: 'ts.move', snapshotUndo: true, inputs: {x: cdcc.float(1)}},
    class {
      exec(ctx: Context) {
        execs++
        const x = cdcc.commandInput(ctx, 'x') as number
        cdcc.willChange(ctx, 'scene.objects["a"]')
        cdcc.willChange(ctx, loc('b'))
        cdcc.write(ctx, loc('a'), [x, 0, 0])
        cdcc.write(ctx, loc('b'), [0, x, 0])
        cdcc.set(ctx, loc('b'), [0, 0, x])
      }
    }
  )
  cdcc.run(ctx, 'ts.move', {x: 3})
  for (let i = 0; i < 2; i++) {
    assert.deepEqual([at('a'), at('b')], [[3, 0, 0], [0, 0, 3]])
    cdcc.undo(ctx)
    assert.deepEqual([at('a'), at('b')], [[0, 0, 0], [0, 0, 0]])
    cdcc.redo(ctx)
  }
  assert.equal(execs, 1)
  validate(ctx)
})

test('its undo and redo are for the rest, and a throw keeps the step', () => {
  const seen: unknown[] = []
  let broken = true
  cdcc.defineCommand(
    ctx,
    {id: 'ts.count', snapshotUndo: true},
    class {
      exec(ctx: Context) {
        cdcc.willChange(ctx, loc('a'))
        cdcc.write(ctx, loc('a'), [1, 2, 3])
      }
      undo(ctx: Context) {
        seen.push(cdcc.get(ctx, loc('a')))
        if (broken) throw new Error('no undo today')
      }
      redo(ctx: Context) {
        seen.push(cdcc.get(ctx, loc('a')))
      }
    }
  )
  cdcc.run(ctx, 'ts.count')
  assert.throws(() => cdcc.undo(ctx), fails(StatusCode.Internal, /no undo today/))
  assert.deepEqual(at('a'), [1, 2, 3])
  broken = false
  cdcc.undo(ctx)
  assert.deepEqual(at('a'), [0, 0, 0])
  cdcc.redo(ctx)
  assert.deepEqual(at('a'), [1, 2, 3])
  assert.deepEqual(seen, [[0, 0, 0], [0, 0, 0], [1, 2, 3]])
})

test('an exec that throws leaves no change', () => {
  cdcc.defineCommand(
    ctx,
    {id: 'ts.broken', snapshotUndo: true},
    class {
      exec(ctx: Context) {
        cdcc.willChange(ctx, loc('a'))
        cdcc.write(ctx, loc('a'), [1, 2, 3])
        throw new Error('half done')
      }
    }
  )
  assert.throws(() => cdcc.run(ctx, 'ts.broken'), fails(StatusCode.Internal, /half done/))
  assert.deepEqual(at('a'), [0, 0, 0])
  assert.equal(cdcc.canUndo(ctx), false)
})

test('willChange outside such an exec, and for a path in no block', () => {
  const only = fails(StatusCode.FailedPrecondition, /defined with snapshotUndo/)
  assert.throws(() => cdcc.willChange(ctx, loc('a')), only)
  cdcc.defineCommand(
    ctx,
    {id: 'ts.plain'},
    class {
      exec(ctx: Context) {
        assert.throws(() => cdcc.willChange(ctx, loc('a')), only)
      }
      undo() {}
    }
  )
  cdcc.run(ctx, 'ts.plain')
  cdcc.defineCommand(
    ctx,
    {id: 'ts.tool', snapshotUndo: true},
    class {
      exec(ctx: Context) {
        assert.throws(() => cdcc.willChange(ctx, 'count'), fails(StatusCode.InvalidArgument, /isn't in a block/))
      }
    }
  )
  cdcc.run(ctx, 'ts.tool')
})

test('a drag without undo, redo or finishInteractive', () => {
  cdcc.defineCommand(
    ctx,
    {id: 'ts.drag', snapshotUndo: true, flags: CommandFlags.Interactive},
    class {
      exec(ctx: Context) {
        cdcc.willChange(ctx, loc('a'))
      }
    }
  )
  const drag = (x: number) => {
    cdcc.beginInteractive(ctx, 'ts.drag')
    cdcc.writeInteractive(ctx, loc('a'), [x, 0, 0])
  }
  drag(1)
  cdcc.cancelInteractive(ctx)
  assert.deepEqual(at('a'), [0, 0, 0])
  drag(2)
  cdcc.commitInteractive(ctx)
  cdcc.undo(ctx)
  assert.deepEqual(at('a'), [0, 0, 0])
  cdcc.redo(ctx)
  assert.deepEqual(at('a'), [2, 0, 0])
})

test('the types: undo is optional only with snapshotUndo', () => {
  class Bare {
    exec(_ctx: Context) {}
  }
  /* @ts-expect-error: a command without snapshotUndo needs undo */
  cdcc.defineCommand(ctx, {id: 'ts.bare'}, Bare)
  cdcc.defineCommand(ctx, {id: 'ts.bare2', snapshotUndo: true}, Bare)
})
