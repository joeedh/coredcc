/**
 * Undo groups from scripts (`cdcc.undoGroup` in source/coredcc/bind/ts/run.ts, over the facades beginGroup,
 * endGroup, rewindGroup and groupDepth; forgedcc's script geometry plan, §3.12): a group of two commands is one
 * step, nested groups record once, a throw rewinds the body, an interactive command left open is cancelled, undo is
 * refused while a group is open, and a group inside a script command's exec is refused. run.mjs runs it, on both
 * backends.
 */
import assert from 'node:assert/strict'
import {afterEach, beforeEach, test} from 'node:test'

import * as cdcc from 'coredcc-script'
import {CommandFlags, ScriptError, Session, StatusCode, type Context} from 'coredcc-script'
import type {Host} from 'coredcc-gen/testapp/Host'
import * as app from 'coredcc-gen/testapp/functions'

import {fails, validate} from './fixture.ts'

let session: Session
let ctx: Context

const loc = (name: string) => `scene.objects["${name}"].transform.location`
const at = (name: string) => cdcc.get(ctx, loc(name))
const both = () => [at('a'), at('b')]
const origin = [
  [0, 0, 0],
  [0, 0, 0],
]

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
  assert.equal(cdcc.groupDepth(ctx), 0)
  validate(ctx)
  if (!session.disposed) session[Symbol.dispose]()
})

test('a group of two commands is one step; one of none records nothing', () => {
  const got = cdcc.undoGroup(ctx, 'Move both', () => {
    assert.equal(cdcc.groupDepth(ctx), 1)
    cdcc.set(ctx, loc('a'), [1, 0, 0])
    cdcc.set(ctx, loc('b'), [0, 2, 0])
    return 'done'
  })
  assert.equal(got, 'done')
  cdcc.undo(ctx)
  assert.deepEqual(both(), origin)
  assert.equal(cdcc.canUndo(ctx), false)
  cdcc.redo(ctx)
  assert.deepEqual(both(), [[1, 0, 0], [0, 2, 0]])
  const before = cdcc.historyState(ctx)
  cdcc.undoGroup(ctx, 'Nothing', () => {})
  assert.deepEqual(cdcc.historyState(ctx), before)
})

test('nested groups record once, as one step', () => {
  cdcc.undoGroup(ctx, 'Outer', () => {
    cdcc.set(ctx, loc('a'), [1, 0, 0])
    cdcc.undoGroup(ctx, 'Inner', () => {
      assert.equal(cdcc.groupDepth(ctx), 2)
      cdcc.set(ctx, loc('b'), [0, 2, 0])
    })
    assert.equal(cdcc.groupDepth(ctx), 1)
    cdcc.set(ctx, loc('a'), [3, 0, 0])
  })
  assert.deepEqual(both(), [[3, 0, 0], [0, 2, 0]])
  cdcc.undo(ctx)
  assert.deepEqual(both(), origin)
  assert.equal(cdcc.canUndo(ctx), false)
})

test('a throw rewinds the body: nothing changed, nothing to redo, and the same error', () => {
  cdcc.set(ctx, loc('b'), [0, 0, 5])
  const oops = new Error('oops')
  assert.throws(
    () =>
      cdcc.undoGroup(ctx, 'Broken', () => {
        cdcc.set(ctx, loc('a'), [1, 0, 0])
        cdcc.set(ctx, loc('b'), [0, 2, 0])
        throw oops
      }),
    (e) => e === oops
  )
  assert.deepEqual(both(), [[0, 0, 0], [0, 0, 5]])
  assert.equal(cdcc.canRedo(ctx), false)
  /* The step before the group is still the one to undo. */
  cdcc.undo(ctx)
  assert.deepEqual(both(), origin)

  /* An inner group's throw caught inside the outer rewinds the inner level only. */
  cdcc.undoGroup(ctx, 'Outer', () => {
    cdcc.set(ctx, loc('a'), [1, 0, 0])
    assert.throws(() =>
      cdcc.undoGroup(ctx, 'Inner', () => {
        cdcc.set(ctx, loc('b'), [0, 2, 0])
        throw oops
      })
    )
  })
  assert.deepEqual(both(), [[1, 0, 0], [0, 0, 0]])
  cdcc.undo(ctx)
  assert.deepEqual(both(), origin)
})

test('an interactive command the body left open is cancelled before the rewind', () => {
  cdcc.defineCommand(
    ctx,
    {id: 'ts.drag', snapshotUndo: true, flags: CommandFlags.Interactive},
    class {
      exec(ctx: Context) {
        cdcc.willChange(ctx, loc('a'))
      }
    }
  )
  assert.throws(
    () =>
      cdcc.undoGroup(ctx, 'Drag', () => {
        cdcc.set(ctx, loc('b'), [0, 2, 0])
        cdcc.beginInteractive(ctx, 'ts.drag')
        cdcc.writeInteractive(ctx, loc('a'), [4, 0, 0])
        throw new Error('dropped')
      }),
    /dropped/
  )
  assert.equal(cdcc.interactiveId(ctx), undefined)
  assert.deepEqual(both(), origin)
  assert.equal(cdcc.canUndo(ctx), false)
})

test('undo and redo are refused while a group is open; a promise body is rewound', () => {
  cdcc.set(ctx, loc('b'), [0, 0, 5])
  cdcc.undoGroup(ctx, 'Busy', () => {
    cdcc.set(ctx, loc('a'), [1, 0, 0])
    assert.throws(() => cdcc.undo(ctx), fails(StatusCode.FailedPrecondition, /a group is open/))
    assert.throws(() => cdcc.redo(ctx), fails(StatusCode.FailedPrecondition, /a group is open/))
  })
  assert.throws(
    () =>
      cdcc.undoGroup(ctx, 'Later', () => {
        cdcc.set(ctx, loc('a'), [9, 0, 0])
        return Promise.resolve()
      }),
    /the body returned a promise/
  )
  assert.deepEqual(at('a'), [1, 0, 0])
})

test("inside a script command's exec, a group is refused with coredcc's message", () => {
  let seen: unknown
  cdcc.defineCommand(
    ctx,
    {id: 'ts.grouped'},
    class {
      exec(ctx: Context) {
        try {
          cdcc.undoGroup(ctx, 'Inside', () => cdcc.set(ctx, loc('a'), [1, 0, 0]))
        } catch (e) {
          seen = e
          throw e
        }
      }
      undo() {}
      redo() {}
    }
  )
  assert.throws(() => cdcc.run(ctx, 'ts.grouped'))
  assert.ok(seen instanceof ScriptError && seen.code === StatusCode.Busy, String(seen))
  assert.match(seen.message, /beginGroup: not from a script's coredcc::Command\.exec/)
  assert.deepEqual(at('a'), [0, 0, 0])
})
