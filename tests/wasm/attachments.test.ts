/**
 * Attachments on the datapath from a script (the attachments plan, stage A3): the test app's
 * `testapp.Note` on a box, read and written with undo and redo, watched, a pointer of the wrong
 * type refused, and `attachments` in the catalog. run.mjs builds and runs it, on both backends.
 */
import assert from 'node:assert/strict'
import {afterEach, beforeEach, test} from 'node:test'

import * as cdcc from 'coredcc-script'
import {Ref, ScriptError, Session, StatusCode, type Context, type Value} from 'coredcc-script'
import type {Host} from 'coredcc-gen/testapp/Host'
import * as app from 'coredcc-gen/testapp/functions'

import './fixture.ts' /* loads the module or the addon */

let session: Session
let ctx: Context
let box: Ref
let other: Ref

beforeEach(() => {
  const host = app.create() as Host
  session = new Session(host, app.context(host) as Context)
  ctx = session.ctx
  cdcc.setScene(ctx, cdcc.newScene(ctx, 'Scene'))
  box = new Ref(app.addBox(host, 0.5))
  cdcc.invoke(ctx, `core.object.new(name="o", data="${box.text}")`)
  other = cdcc.invoke(ctx, 'core.object.new(name="t")').object as Ref
})
afterEach(() => {
  if (!session.disposed) session[Symbol.dispose]()
})

const list = 'scene.objects["o"].data.attachments'
const note = `${list}["testapp.Note"]`
const attach = () => cdcc.run(ctx, 'core.block.attach', {block: box, type: 'testapp.Note'})
const fails = (code: StatusCode, re: RegExp) => (e: unknown) =>
  e instanceof ScriptError && e.code === code && re.test(e.message)
const same = (a: Value, b: Ref) => a instanceof Ref && cdcc.blockIdText(ctx, [a]) === cdcc.blockIdText(ctx, [b])

test('read and written with undo and redo; gone with the attachment', () => {
  assert.equal(cdcc.get(ctx, `${list}.length`), 0)
  assert.throws(() => cdcc.get(ctx, `${note}.text`), fails(StatusCode.NotFound, /no such item in 'attachments'/))
  attach()
  assert.equal(cdcc.get(ctx, `${list}.length`), 1)
  assert.equal(cdcc.get(ctx, `${note}.text`), '')
  cdcc.set(ctx, `${note}.text`, 'hello')
  assert.equal(cdcc.get(ctx, `${note}.text`), 'hello')
  assert.equal(cdcc.get(ctx, `${list}[0].text`), 'hello')
  cdcc.undo(ctx)
  assert.equal(cdcc.get(ctx, `${note}.text`), '')
  cdcc.redo(ctx)
  assert.equal(cdcc.get(ctx, `${note}.text`), 'hello')
  /* Undone past the attach and back. */
  cdcc.undo(ctx)
  cdcc.undo(ctx)
  assert.equal(cdcc.get(ctx, `${list}.length`), 0)
  cdcc.redo(ctx)
  cdcc.redo(ctx)
  assert.equal(cdcc.get(ctx, `${note}.text`), 'hello')
  /* Without undo too. */
  cdcc.write(ctx, `${note}.text`, 'quiet')
  assert.equal(cdcc.get(ctx, `${note}.text`), 'quiet')
})

test('watched: a write, and a detach and its undo', () => {
  attach()
  cdcc.set(ctx, `${note}.text`, 'a')
  const reader = new cdcc.PathReader(ctx, [`${note}.text`])
  reader.watch()
  cdcc.flushChanges(ctx)
  reader.takeChanged()
  cdcc.set(ctx, `${note}.text`, 'b')
  cdcc.flushChanges(ctx)
  assert.deepEqual(reader.takeChanged(), [0])
  assert.equal(reader.value(0), 'b')
  cdcc.run(ctx, 'core.block.detach', {block: box, type: 'testapp.Note'})
  cdcc.flushChanges(ctx)
  const gone = reader.takeChanges()
  assert.equal(gone.length, 1)
  assert.ok(gone[0].error instanceof ScriptError)
  cdcc.undo(ctx)
  cdcc.flushChanges(ctx)
  assert.deepEqual(reader.takeChanged(), [0])
  assert.equal(reader.value(0), 'b')
  reader[Symbol.dispose]()
})

test('a pointer: the wrong struct is refused, the right one written and undone', () => {
  attach()
  assert.throws(() => cdcc.set(ctx, `${note}.target`, box), fails(StatusCode.TypeMismatch, /./))
  assert.equal(cdcc.get(ctx, `${note}.target`), undefined)
  cdcc.set(ctx, `${note}.target`, other)
  assert.ok(same(cdcc.get(ctx, `${note}.target`), other))
  assert.equal(cdcc.get(ctx, `${note}.target.name`), 't')
  cdcc.undo(ctx)
  assert.equal(cdcc.get(ctx, `${note}.target`), undefined)
  cdcc.redo(ctx)
  assert.ok(same(cdcc.get(ctx, `${note}.target`), other))
})

test('the catalog: `attachments` on the three structs, and the note\'s struct under the test app', () => {
  const catalog = cdcc.apiCatalog(ctx)
  for (const name of ['coredcc.ObjectData', 'coredcc.SceneObject', 'coredcc.Scene']) {
    const member = catalog.structs.find((s) => s.name === name)?.members.find((m) => m.name === 'attachments')
    assert.equal(member?.kind, 'Collection', name)
    /* Its item struct, coredcc.Attachment, isn't registered: no target, and TS types items `unknown`. */
    assert.equal(member?.target, undefined, name)
  }
  const noteStruct = catalog.structs.find((s) => s.name === 'testapp.Note')
  assert.equal(noteStruct?.kit, 'testapp')
  assert.deepEqual(noteStruct?.members.map((m) => m.name), ['text', 'target'])
})
