/**
 * Blocks whose kit isn't loaded (plan A5, stage F4): a file saved by the test app, whose kit
 * `testapp` registers `testapp.Fields`, loads into a document of coredcc's own; `listPlaceholders`
 * names the kit, and `readFields` and `fieldDefs` read the fields without the provider.
 * run.mjs builds and runs it, on both backends.
 */
import assert from 'node:assert/strict'
import {afterEach, test} from 'node:test'

import * as cdcc from 'coredcc-script'
import {ScriptError, Session, StatusCode, type Context} from 'coredcc-script'
import type {Host} from 'coredcc-gen/testapp/Host'
import * as app from 'coredcc-gen/testapp/functions'

import './fixture.ts' /* loads the module or the addon */

const sessions: Session[] = []
afterEach(() => {
  for (const s of sessions.splice(0)) if (!s.disposed) s[Symbol.dispose]()
})

/** A test app document with one Fields block, saved. */
function saved(): {bytes: Uint8Array; block: string} {
  const host = app.create() as Host
  const s = new Session(host, app.context(host) as Context)
  sessions.push(s)
  const block = app.addFieldsBlock(host, 'first', 2.5) as string
  assert.ok(block.length > 0)
  return {bytes: cdcc.saveLibrary(s.ctx).bytes, block}
}

const fails = (code: StatusCode, re: RegExp) => (e: unknown) =>
  e instanceof ScriptError && e.code === code && re.test(e.message)

test('a file of a kit that is not loaded: listed, its fields and defs read', () => {
  const {bytes} = saved()
  const doc = cdcc.openDocument()
  sessions.push(doc)
  const report = cdcc.loadLibrary(doc.ctx, bytes)
  assert.ok(report.issues.first.some((i) => /from the kit 'testapp', version 1, which isn't loaded/.test(i.message)))

  const listed = cdcc.listPlaceholders(doc.ctx)
  assert.equal(listed.truncated, false)
  /* The document doesn't know the client `testapp` by name, so the id's text is its own. */
  const entry = listed.entries.find((p) => p.type === 'testapp.Fields')
  assert.ok(entry, JSON.stringify(listed))
  const block = entry.block
  assert.equal(entry.type, 'testapp.Fields')
  assert.equal(entry.placeholder, true)
  assert.equal(entry.kit, 'testapp')
  assert.equal(entry.kitVersion, 1)
  assert.deepEqual(entry.attachments, [])

  const {fields, typed} = cdcc.readFields(doc.ctx, block)
  assert.equal(fields.label, 'first')
  assert.equal(fields.size, 2.5)
  assert.equal(fields.mode, 1) /* a static enum: its number */
  assert.deepEqual(fields.tags, ['a', 'b'])
  assert.equal('box' in fields, false)
  assert.deepEqual({...typed}, {label: true, size: true, mode: true, tags: true}) /* typed has no prototype */

  const defs = cdcc.fieldDefs(doc.ctx, block)
  assert.deepEqual(
    defs.map((d) => d.name),
    ['label', 'size', 'mode', 'tags', 'box']
  )
  const byName = Object.fromEntries(defs.map((d) => [d.name, d]))
  assert.equal(byName.label.def?.description, 'What it is called')
  assert.equal(byName.size.def?.kind, 'Float')
  assert.equal(byName.size.def?.hardMax, 100)
  assert.equal(byName.size.def?.unit, 'Length')
  assert.deepEqual(
    (byName.mode.def?.items as {key: string}[]).map((i) => i.key),
    ['LOW', 'HIGH']
  )
  /* Joined by position: one entry per field, `box` (a later type) without a value. */
  const {byField} = cdcc.readFields(doc.ctx, block)
  assert.equal(byField.length, defs.length)
  assert.equal(byField[0].value, 'first')
  assert.equal(byField[1].value, 2.5)
  assert.equal(byField[1].typed, true)
  assert.equal('value' in byField[4], false)
  assert.equal(byField[4].typed, false)
  for (const d of defs) {
    assert.equal(d.why, null)
    assert.equal(d.ignored, false)
    assert.equal(d.isLaterType, false)
    assert.equal(d.isNamedEntry, false)
  }

  /* Saved again without the kit: the same bytes. */
  assert.deepEqual(cdcc.saveLibrary(doc.ctx).bytes, bytes)
})

test('readFields and fieldDefs refuse what they cannot read', () => {
  const {bytes} = saved()
  const doc = cdcc.openDocument()
  sessions.push(doc)
  cdcc.loadLibrary(doc.ctx, bytes)
  assert.throws(() => cdcc.readFields(doc.ctx, 'not an id'), ScriptError)
  assert.throws(() => cdcc.fieldDefs(doc.ctx, cdcc.listPlaceholders(doc.ctx).entries[0].block, 'acme.None'), fails(StatusCode.NotFound, /attachment/))
})

test('a document with the kit lists nothing', () => {
  const host = app.create() as Host
  const s = new Session(host, app.context(host) as Context)
  sessions.push(s)
  const block = app.addFieldsBlock(host, 'live', 1) as string
  assert.deepEqual(cdcc.listPlaceholders(s.ctx), {entries: [], truncated: false})
  /* A live block reads through its provider's payload. */
  assert.equal(cdcc.readFields(s.ctx, block).fields.label, 'live')
})
