// What the ctests napi_load and napi_load_nw check of an addon, in Node and in NW.js (whose
// page, tests/napi/nw/index.html, requires this file). CommonJS, so both can require it.
'use strict'
const assert = require('node:assert/strict')

/** Loads the addon at `addonPath` and checks it. Returns what it saw; throws on a failure. */
exports.check = function check(addonPath) {
  const addon = require(addonPath)
  assert.equal(addon.kind, 'napi')
  const keys = addon.bindingKeys()
  for (const k of ['coredcc::Status', 'coredcc::Context']) assert.ok(keys.includes(k), `no binding ${k}`)

  const status = addon.construct('coredcc::Status')
  const text = addon.getFunction('coredcc::statusText')(status)
  status[Symbol.dispose]()
  assert.equal(typeof text, 'string')

  // A second env is refused: dlopen of a loaded file runs its init again (addon.h).
  assert.throws(() => process.dlopen({exports: {}}, addonPath), /already in use by another environment/)
  return {bindings: keys.length, statusText: text}
}
