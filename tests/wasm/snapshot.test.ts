/**
 * Script commands with `snapshotUndo: true` (retired plan 2026-12-02-block-snapshot-undo §11, stage
 * S4): classes without undo or redo, their own undo after the blocks', a throw in exec, and drags.
 * run.mjs builds and runs it, on both backends.
 */
import assert from 'node:assert/strict'
import {afterEach, beforeEach, test} from 'node:test'

import * as cdcc from 'coredcc-script'
import {CommandFlags, Session, StatusCode, type Context, type Ref} from 'coredcc-script'
import type {Host} from 'coredcc-gen/testapp/Host'
import * as app from 'coredcc-gen/testapp/functions'

import {fails, validate} from './fixture.ts'

let session: Session
let ctx: Context
let a: Ref

const loc = (name: string) => `scene.objects["${name}"].transform.location`
const at = (name: string) => cdcc.get(ctx, loc(name))

beforeEach(() => {
  const host = app.create() as Host
  session = new Session(host, app.context(host) as Context)
  ctx = session.ctx
  cdcc.setScene(ctx, cdcc.newScene(ctx, 'Scene'))
  a = cdcc.invoke(ctx, 'core.object.new(name="a")').object as Ref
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

test('a throw in undo or redo after sub-commands on the same block', () => {
  let broken = false
  const slot = () => {
    if (broken) throw new Error('not now')
  }
  cdcc.defineCommand(
    ctx,
    {id: 'ts.mixed', snapshotUndo: true},
    class {
      exec(ctx: Context) {
        cdcc.willChange(ctx, loc('a'))
        cdcc.write(ctx, loc('a'), [1, 0, 0])
        cdcc.set(ctx, loc('a'), [2, 0, 0])
        cdcc.write(ctx, loc('a'), [3, 0, 0])
      }
      undo() {
        slot()
      }
      redo() {
        slot()
      }
    }
  )
  cdcc.run(ctx, 'ts.mixed')
  broken = true
  assert.throws(() => cdcc.undo(ctx), fails(StatusCode.Internal, /not now/))
  assert.deepEqual(at('a'), [3, 0, 0])
  broken = false
  cdcc.undo(ctx)
  assert.deepEqual(at('a'), [0, 0, 0])
  broken = true
  assert.throws(() => cdcc.redo(ctx), fails(StatusCode.Internal, /not now/))
  assert.deepEqual(at('a'), [0, 0, 0])
  broken = false
  cdcc.redo(ctx)
  assert.deepEqual(at('a'), [3, 0, 0])
})

test('an exec that throws after a sub-command gave the block an attachment reports only the throw', () => {
  cdcc.defineCommand(
    ctx,
    {id: 'ts.attach', snapshotUndo: true},
    class {
      exec(ctx: Context) {
        cdcc.willChange(ctx, loc('a'))
        cdcc.write(ctx, loc('a'), [1, 2, 3])
        cdcc.run(ctx, 'core.customProperty.add', {block: a, name: 'p', kind: 'FLOAT'})
        throw new Error('half done')
      }
    }
  )
  assert.throws(
    () => cdcc.run(ctx, 'ts.attach'),
    (e: unknown) => e instanceof cdcc.ScriptError && /half done/.test(e.message) && !/putting|attachments/.test(e.message)
  )
  assert.deepEqual(at('a'), [0, 0, 0])
  assert.equal(cdcc.get(ctx, 'scene.objects["a"].custom.length'), 0)
  validate(ctx)
})

test('without snapshotUndo, a class without undo fails its undo', () => {
  class Bare {
    exec(ctx: Context) {
      cdcc.write(ctx, loc('a'), [1, 2, 3])
    }
  }
  cdcc.defineCommand(ctx, {id: 'ts.forgot'}, Bare as unknown as new () => cdcc.ScriptCommand)
  cdcc.run(ctx, 'ts.forgot')
  assert.throws(() => cdcc.undo(ctx), fails(StatusCode.Internal, /undo/))
  assert.deepEqual(at('a'), [1, 2, 3])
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

/* ---- folds (docs/plans/2026-12-17-script-command-folding.md) ---- */

/** `my.nudge` of the plan's example, with `extra` as more of the class. */
const defineNudge = (id: string, extra: object = {}, spec: Partial<cdcc.CommandSpec> = {}) => {
  let execs = 0
  class Nudge {
    exec(ctx: Context) {
      execs++
      const x = cdcc.commandInput(ctx, 'x') as number
      cdcc.willChange(ctx, loc('a'))
      const [ax, ay, az] = cdcc.get(ctx, loc('a')) as number[]
      cdcc.write(ctx, loc('a'), [ax + x, ay, az])
    }
  }
  Object.assign(Nudge.prototype, extra)
  const full = {id, snapshotUndo: true, folds: true, inputs: {x: cdcc.float(1)}, ...spec}
  cdcc.defineCommand(ctx, full as cdcc.CommandSpec & {snapshotUndo: true}, Nudge)
  return () => execs
}

test('runs of one gesture fold into one step', () => {
  const execs = defineNudge('my.nudge')
  const gesture = cdcc.beginGesture(ctx)
  for (let i = 0; i < 10; i++) cdcc.run(ctx, 'my.nudge', {x: 1}, {gesture})
  assert.deepEqual(at('a'), [10, 0, 0])
  cdcc.undo(ctx)
  assert.deepEqual(at('a'), [0, 0, 0])
  assert.equal(cdcc.canUndo(ctx), false)
  cdcc.redo(ctx)
  assert.deepEqual(at('a'), [10, 0, 0])
  assert.equal(execs(), 10)
  /* Without a gesture, or with another, a step each. */
  cdcc.run(ctx, 'my.nudge', {x: 1})
  cdcc.run(ctx, 'my.nudge', {x: 1})
  cdcc.run(ctx, 'my.nudge', {x: 1}, {gesture: cdcc.beginGesture(ctx)})
  for (const x of [12, 11, 10]) {
    cdcc.undo(ctx)
    assert.deepEqual(at('a'), [x, 0, 0])
  }
  validate(ctx)
})

test('repeating the last command after a fold is a step of its own', () => {
  defineNudge('my.nudge')
  const gesture = cdcc.beginGesture(ctx)
  for (let i = 0; i < 3; i++) cdcc.run(ctx, 'my.nudge', {x: 2}, {gesture})
  const last = cdcc.lastCommand(ctx)
  assert.deepEqual(last, {id: 'my.nudge', inputs: {x: 2}, folded: true})
  /* rerunLast would undo all three and run once. */
  assert.throws(() => cdcc.rerunLast(ctx, {x: 1}), fails(StatusCode.FailedPrecondition, /folded/))
  assert.deepEqual(at('a'), [6, 0, 0])
  cdcc.run(ctx, last.id, last.inputs)
  assert.deepEqual(at('a'), [8, 0, 0])
  /* That run has no gesture, and didn't fold. */
  assert.deepEqual(cdcc.lastCommand(ctx), {id: 'my.nudge', inputs: {x: 2}})
  cdcc.undo(ctx)
  assert.deepEqual(at('a'), [6, 0, 0])
  cdcc.undo(ctx)
  assert.deepEqual(at('a'), [0, 0, 0])
})

test('cancelGesture takes back the folded runs', () => {
  defineNudge('my.nudge')
  cdcc.run(ctx, 'my.nudge', {x: 1})
  const gesture = cdcc.beginGesture(ctx)
  for (let i = 0; i < 3; i++) cdcc.run(ctx, 'my.nudge', {x: 1}, {gesture})
  cdcc.cancelGesture(ctx, gesture)
  assert.deepEqual(at('a'), [1, 0, 0])
  assert.equal(cdcc.canRedo(ctx), false)
})

test('a gesture is a positive integer from beginGesture', () => {
  defineNudge('my.nudge')
  for (const gesture of [1.5, NaN, null, 0, -1]) {
    assert.throws(() => cdcc.run(ctx, 'my.nudge', {}, {gesture: gesture as number}), TypeError)
  }
  assert.throws(
    () => cdcc.run(ctx, 'my.nudge', {}, {gesture: cdcc.beginGesture(ctx) + 1}),
    fails(StatusCode.InvalidArgument, /isn't from beginGesture/)
  )
  assert.equal(cdcc.canUndo(ctx), false)
  /* A drag is one step already. */
  cdcc.defineCommand(
    ctx,
    {id: 'ts.drag', snapshotUndo: true, flags: CommandFlags.Interactive},
    class {
      exec() {}
    }
  )
  assert.throws(
    () => cdcc.beginInteractive(ctx, 'ts.drag', {}, {gesture: cdcc.beginGesture(ctx)}),
    fails(StatusCode.InvalidArgument, /gesture/)
  )
  assert.equal(cdcc.interactiveId(ctx), undefined)
})

test('a command with folds has no undo, redo or checks of its own', () => {
  const noop = () => {}
  for (const slot of ['undo', 'redo', 'checkUndo', 'checkRedo']) {
    assert.throws(() => defineNudge(`my.${slot}`, {[slot]: noop}), TypeError)
  }
  /* Inherited. */
  class Base {
    undo() {}
  }
  class Derived extends Base {
    exec() {}
  }
  assert.throws(() => cdcc.defineCommand(ctx, {id: 'my.derived', snapshotUndo: true, folds: true}, Derived), TypeError)
  /* As a field, the run fails. */
  cdcc.defineCommand(
    ctx,
    {id: 'my.field', snapshotUndo: true, folds: true},
    class {
      undo = noop
      exec() {}
    }
  )
  assert.throws(() => cdcc.run(ctx, 'my.field'), /folds can't have undo/)
  /* Assigned in exec, the run fails, and its blocks are put back. */
  cdcc.defineCommand(
    ctx,
    {id: 'my.late', snapshotUndo: true, folds: true},
    class {
      exec(ctx: Context) {
        cdcc.willChange(ctx, loc('a'))
        cdcc.write(ctx, loc('a'), [5, 0, 0])
        ;(this as unknown as Record<string, unknown>).redo = noop
      }
    }
  )
  assert.throws(() => cdcc.run(ctx, 'my.late'), /folds can't have redo/)
  assert.deepEqual(at('a'), [0, 0, 0])
  assert.equal(cdcc.canUndo(ctx), false)
  /* Assigned later, it is never called. */
  let called = false
  defineNudge('my.later', {
    byteSize(this: Record<string, unknown>) {
      this.undo = () => (called = true)
      return 0
    },
  })
  const gesture = cdcc.beginGesture(ctx)
  cdcc.run(ctx, 'my.later', {x: 1}, {gesture})
  cdcc.run(ctx, 'my.later', {x: 1}, {gesture})
  cdcc.undo(ctx)
  assert.deepEqual(at('a'), [0, 0, 0])
  assert.equal(called, false)
  /* folds needs snapshotUndo. */
  assert.throws(
    () => defineNudge('my.bare', {}, {snapshotUndo: false}),
    fails(StatusCode.InvalidArgument, /needs `snapshotUndo`/)
  )
})

test('a run that says it changed nothing adds no step', () => {
  cdcc.defineCommand(
    ctx,
    {id: 'my.put', snapshotUndo: true, inputs: {x: cdcc.float(0)}},
    class {
      exec(ctx: Context) {
        const x = cdcc.commandInput(ctx, 'x') as number
        if ((at('a') as number[])[0] === x) {
          cdcc.changedNothing(ctx)
          return
        }
        cdcc.willChange(ctx, loc('a'))
        cdcc.write(ctx, loc('a'), [x, 0, 0])
      }
    }
  )
  const x = (at('a') as number[])[0] + 1
  cdcc.run(ctx, 'my.put', {x})
  const before = cdcc.historyState(ctx)
  cdcc.run(ctx, 'my.put', {x})
  assert.deepEqual(cdcc.historyState(ctx), before)
  cdcc.undo(ctx)
  assert.deepEqual(at('a'), [x - 1, 0, 0])
  assert.throws(() => cdcc.changedNothing(ctx), fails(StatusCode.FailedPrecondition, /only from a command's exec/))
})

test('the types of folds and gestures', () => {
  class Bare {
    exec(_ctx: Context) {}
  }
  cdcc.defineCommand(ctx, {id: 'ts.folds', snapshotUndo: true, folds: true}, Bare)
  const gesture: number = cdcc.beginGesture(ctx)
  cdcc.run(ctx, 'ts.folds', {}, {gesture})
  const folded: true | undefined = cdcc.lastCommand(ctx)?.folded
  assert.equal(folded, undefined)
  /* @ts-expect-error: a gesture is a number */
  assert.throws(() => cdcc.run(ctx, 'ts.folds', {}, {gesture: 'one'}), TypeError)
})
