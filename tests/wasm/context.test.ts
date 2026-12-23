// Script command inputs captured from the context (retired plan 2026-12-02-script-inputs §4.2, stage
// O6): `fromContext`'s def derived from the path, the capture, a given value winning, `lastCommand`'s
// `captured`, and `rerunLast` with `recapture`. inputs.types.ts checks the types;
// tests/command/test_command_context.cc the C++ side.
//
// Runs on both backends: the WASM module and the N-API addon.

import assert from 'node:assert/strict'
import {afterEach, beforeEach, test} from 'node:test'

import * as cdcc from 'coredcc-script'
import {fromContext, inputsOf, Ref, Session, StatusCode, type Context, type SpecEntries, type Value, type Writable} from 'coredcc-script'
import type {Host} from 'coredcc-gen/testapp/Host'
import * as app from 'coredcc-gen/testapp/functions'

import {fails} from './fixture.ts'

let session: Session
let ctx: Context

beforeEach(() => {
  const host = app.create() as Host
  session = new Session(host, app.context(host) as Context)
  ctx = session.ctx
  cdcc.setScene(ctx, cdcc.newScene(ctx, 'Scene'))
})
afterEach(() => {
  if (!session.disposed) session[Symbol.dispose]()
})

let seen: Record<string, Value> = {}
const define = (id: string, inputs: SpecEntries) => {
  const spec = {id, inputs}
  cdcc.defineCommand(
    ctx,
    spec,
    class {
      exec(c: Context) {
        seen = {...inputsOf(c, spec)} as Record<string, Value>
      }
      undo() {}
    }
  )
}
const run = (id: string, inputs: Record<string, Writable | undefined> = {}) => {
  seen = {}
  cdcc.run(ctx, id, inputs, {lastUsed: false})
  return seen
}
const catalogInput = (id: string, name: string) =>
  cdcc.apiCatalog(ctx).commands.find((c) => c.id === id)?.inputs.find((m) => m.name === name)
const addObject = (name: string) => cdcc.invoke(ctx, `core.object.new(name="${name}")`).object as Ref
const same = (a: Value, b: Ref) => a instanceof Ref && cdcc.blockIdText(ctx, [a]) === cdcc.blockIdText(ctx, [b])
const setActive = (o: Ref | null) => cdcc.set(ctx, 'scene.activeObject', o)

test('captured when not given; a given value wins; lastCommand says which were captured', () => {
  define('ts.nudge', {target: fromContext('scene.objects.active', {required: true}), count: 1})
  const input = catalogInput('ts.nudge', 'target')
  assert.equal(input?.fromContext, 'scene.objects.active')
  assert.equal(input?.target, 'coredcc.SceneObject')
  assert.equal(input?.required, true)
  const a = addObject('A')
  const b = addObject('B')
  setActive(a)
  assert.ok(same(run('ts.nudge').target, a))
  assert.deepEqual(cdcc.lastCommand(ctx)?.captured, ['target'])
  assert.ok(same(run('ts.nudge', {target: b}).target, b))
  const last = cdcc.lastCommand(ctx)
  assert.ok(last !== undefined && !('captured' in last))
  /* Nothing active: required, the run is refused, naming the path. */
  setActive(null)
  assert.throws(
    () => run('ts.nudge'),
    fails(StatusCode.FailedPrecondition, /'ts.nudge' needs input 'target': fromContext\('scene.objects.active'\) found nothing: 'objects' has no active item now/)
  )
  assert.match(cdcc.canRun(ctx, 'ts.nudge', {}, {lastUsed: false}) ?? '', /found nothing/)
  /* Explicit null on a required input is refused. */
  assert.throws(() => run('ts.nudge', {target: null}), fails(StatusCode.InvalidArgument, /target/))
})

test('an Optional input: Undefined when nothing is there, or when given as unset', () => {
  define('ts.pivot', {pivot: fromContext('scene.objects.active')})
  assert.equal(catalogInput('ts.pivot', 'pivot')?.required, undefined)
  assert.equal(run('ts.pivot').pivot, undefined)
  assert.deepEqual(cdcc.lastCommand(ctx)?.captured, ['pivot'])
  const a = addObject('A')
  setActive(a)
  assert.ok(same(run('ts.pivot').pivot, a))
  /* Given as unset while something is active: Undefined, not captured. */
  assert.equal(run('ts.pivot', {pivot: null}).pivot, undefined)
  assert.equal(cdcc.lastCommand(ctx)?.captured, undefined)
  /* `optional: true` makes a member that isn't Optional so. */
  define('ts.frame', {frame: fromContext('scene.frame', {optional: true})})
  assert.equal(catalogInput('ts.frame', 'frame')?.required, undefined)
  assert.throws(() => define('ts.both', {x: fromContext('scene.frame', {optional: true, required: true})}), fails(StatusCode.InvalidArgument, /together/))
})

test('rerunLast keeps what was captured, and captures again the names in recapture', () => {
  define('ts.nudge', {target: fromContext('scene.objects.active', {required: true}), count: 1})
  define('ts.pivot', {pivot: fromContext('scene.objects.active')})
  /* Two scenes, each with its active object: setScene changes the context without a step. */
  const first = cdcc.get(ctx, 'scene') as Ref
  const a = addObject('A')
  setActive(a)
  const second = cdcc.newScene(ctx, 'Second')
  cdcc.setScene(ctx, second)
  const b = addObject('B')
  setActive(b)
  cdcc.setScene(ctx, first)
  run('ts.nudge')
  cdcc.setScene(ctx, second)
  cdcc.rerunLast(ctx, {count: 2})
  assert.ok(same(seen.target, a))
  assert.equal(seen.count, 2)
  cdcc.rerunLast(ctx, {}, {recapture: ['target']})
  assert.ok(same(seen.target, b))
  assert.deepEqual(cdcc.lastCommand(ctx)?.captured, ['target'])
  /* A value the run was given gives way to a recapture, too. */
  run('ts.nudge', {target: a})
  cdcc.rerunLast(ctx, {}, {recapture: ['target']})
  assert.ok(same(seen.target, b))
  /* Recapture and a given value for one name; a name that isn't a fromContext input. */
  assert.throws(() => cdcc.rerunLast(ctx, {target: a}, {recapture: ['target']}), fails(StatusCode.InvalidArgument, /target/))
  assert.throws(() => cdcc.rerunLast(ctx, {}, {recapture: ['count']}), fails(StatusCode.InvalidArgument, /no fromContext input 'count'/))
  assert.ok(same(seen.target, b))
  /* An Optional input that captured nothing isn't captured again. */
  const third = cdcc.newScene(ctx, 'Third')
  cdcc.setScene(ctx, third)
  run('ts.pivot')
  assert.equal(seen.pivot, undefined)
  cdcc.setScene(ctx, first)
  cdcc.rerunLast(ctx, {})
  assert.equal(seen.pivot, undefined)
  cdcc.rerunLast(ctx, {}, {recapture: ['pivot']})
  assert.ok(same(seen.pivot, a))
})

test('value members: derived defs, and a captured value is not remembered', () => {
  define('ts.values', {
    strength: fromContext('strength'),
    y: fromContext('offset[1]'),
    hide: fromContext('flags[HIDE]'),
    mode: fromContext('mode'),
    level: fromContext('level'),
    radius: fromContext('toolSettings["core.tool.stroke"].radius'),
    weights: fromContext('weights'),
  })
  assert.equal(catalogInput('ts.values', 'strength')?.kind, 'Float')
  assert.equal(catalogInput('ts.values', 'hide')?.kind, 'Bool')
  assert.deepEqual(
    catalogInput('ts.values', 'mode')?.items?.map((i) => i.key),
    ['OBJECT', 'EDIT']
  )
  /* A dynamic numeric member: its kind, without its hook (test_command_context.cc checks the range). */
  assert.equal(catalogInput('ts.values', 'level')?.kind, 'Float')
  assert.equal(catalogInput('ts.values', 'level')?.dynamic, undefined)
  cdcc.set(ctx, 'strength', 0.25)
  cdcc.set(ctx, 'offset', [1, 2, 3])
  cdcc.set(ctx, 'flags', ['HIDE'])
  cdcc.set(ctx, 'mode', 'EDIT')
  cdcc.set(ctx, 'toolSettings["core.tool.stroke"].radius', 12)
  cdcc.set(ctx, 'weights', [0.5, 1])
  seen = {}
  cdcc.run(ctx, 'ts.values')
  assert.deepEqual(
    {...seen, level: undefined},
    {strength: 0.25, y: 2, hide: true, mode: 1, level: undefined, radius: 12, weights: [0.5, 1]}
  )
  /* Not remembered: a later run without it captures again. */
  cdcc.set(ctx, 'strength', 0.5)
  seen = {}
  cdcc.run(ctx, 'ts.values')
  assert.equal(seen.strength, 0.5)
})

test('paths that are refused when the command is defined', () => {
  const refused = (path: string, code: StatusCode, re: RegExp) =>
    assert.throws(() => define('ts.bad', {x: fromContext(path)}), fails(code, re))
  refused('toolSettings["typo"].radius', StatusCode.NotFound, /has no such path/)
  refused('scene.objekts.active', StatusCode.NotFound, /context root 'TestApp' has no such path.*objects/s)
  refused('weights[0]', StatusCode.InvalidArgument, /a path into a value isn't captured/)
  refused('stops[0].position', StatusCode.InvalidArgument, /a path into a value/)
  refused('focus', StatusCode.InvalidArgument, /'focus' is a dynamic Enum/)
  refused('scene.objects', StatusCode.InvalidArgument, /is a collection/)
  refused('strength[[', StatusCode.InvalidArgument, /strength\[\[/)
  /* On an output. */
  assert.throws(
    () =>
      cdcc.defineCommand(ctx, {id: 'ts.out', outputs: {x: fromContext('strength')}}, class {
        exec() {}
        undo() {}
      }),
    fails(StatusCode.InvalidArgument, /only a command input takes fromContext/)
  )
})

test("one target for scene.objects.active after a script's object type", () => {
  cdcc.defineTransformType(ctx, {
    id: 'host.ts',
    channels: {x: cdcc.float(0)},
    distances: ['x'],
    evaluate({channels: [x]}, parent) {
      const local = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, 0, 0, 1]
      return {world: local, rotation: parent.rotation, localScale: [1, 1, 1]}
    },
    setWorld(_, target) {
      return [target[12]]
    },
  })
  cdcc.defineObjectType(ctx, {
    id: 'host.object',
    transformType: 'host.ts',
    read: () => [0],
    writeChannels() {},
  })
  define('ts.nudge', {target: fromContext('scene.objects.active', {required: true})})
  assert.equal(catalogInput('ts.nudge', 'target')?.target, 'coredcc.SceneObject')
  const o = cdcc.newForeignObject(ctx, 'host.object', 1, 'h')
  cdcc.invoke(ctx, `core.scene.link(object="${o.text}")`)
  setActive(o)
  assert.ok(same(run('ts.nudge').target, o))
})
