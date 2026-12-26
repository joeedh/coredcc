/**
 * C++ plugins from scripts (source/coredcc/bind/ts/plugin.ts) on a host that can't load any:
 * neither the wasm module nor the test app's addon has a build description, so both say so
 * plainly. Loading for real is in tests/plugin/compile. run.mjs builds and runs it, on both
 * backends.
 */
import assert from 'node:assert/strict'
import {test} from 'node:test'

import * as cdcc from 'coredcc-script'
import {ScriptError, StatusCode} from 'coredcc-script'

import {open, validate} from './fixture.ts'

test('a host that can not load plugins says why', () => {
  const session = open()
  const ctx = session.ctx
  try {
    const list = cdcc.plugins(ctx)
    assert.deepEqual({...list, reason: ''}, {supported: false, reason: '', plugins: []})
    assert.match(list.reason ?? '', /^C\+\+ plugins (work only on Windows|aren't supported in this build)/)
    const refused = (code: StatusCode, text: string) => (e: unknown) =>
      e instanceof ScriptError && e.code === code && e.detail.includes(text)
    assert.throws(() => cdcc.loadPlugin(ctx, 'mytools.dll'), refused(StatusCode.Unsupported, list.reason!))
    assert.throws(() => cdcc.removePlugin(ctx, 'mytools'), refused(StatusCode.NotFound, "no plugin 'mytools' is loaded"))
    validate(ctx)
  } finally {
    session[Symbol.dispose]()
  }
})
