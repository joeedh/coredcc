#!/usr/bin/env node
/**
 * The ctests `testapp` (wasm-st, tests/wasm/CMakeLists.txt) and `testapp_napi` (native,
 * tests/napi/CMakeLists.txt): build the page against the given modules or addon and run
 * the test files (run-tests.mjs: four at a time, then the ones in its `alone` list by
 * themselves).
 *
 *   node ctest.mjs --node-module <coredcc_testapp_node.mjs> --module <coredcc_testapp.mjs>
 *   node ctest.mjs --addon <coredcc_testapp.node>
 *
 * Exits 77 (a ctest skip) when the app can't run here: no `pnpm install`, no NW.js
 * binary, or a node too old to run `.ts` tests. Missing modules are a failure: ctest
 * built them.
 */
import {spawnSync} from 'node:child_process'
import {existsSync} from 'node:fs'
import {createRequire} from 'node:module'
import {dirname, join, resolve} from 'node:path'
import {fileURLToPath} from 'node:url'
import {parseArgs} from 'node:util'
import {runTests} from './run-tests.mjs'

const here = dirname(fileURLToPath(import.meta.url))
const skip = (why) => {
  console.error(`skipped: ${why}`)
  process.exit(77)
}

const {values: opts} = parseArgs({
  options: {'node-module': {type: 'string'}, module: {type: 'string'}, addon: {type: 'string'}},
})
const wasm = opts['node-module'] !== undefined && opts.module !== undefined
if (wasm === (opts.addon !== undefined) || (!wasm && (opts['node-module'] || opts.module))) {
  console.error('usage: node ctest.mjs (--node-module <coredcc_testapp_node.mjs> --module <coredcc_testapp.mjs> | --addon <coredcc_testapp.node>)')
  process.exit(2)
}
for (const m of wasm ? [opts['node-module'], opts.module] : [opts.addon]) {
  if (!existsSync(m)) {
    console.error(`missing module: ${m}`)
    process.exit(1)
  }
}

/* Type stripping, which runs the .ts tests, is on by default from 22.18 and 23.6. */
const [major, minor] = process.versions.node.split('.').map(Number)
if (major < 22 || (major === 22 && minor < 18) || (major === 23 && minor < 6)) {
  skip(`node ${process.versions.node} can't run .ts tests (22.18+, or 23.6+)`)
}
if (!existsSync(join(here, 'node_modules', 'esbuild'))) skip(`run "pnpm install" in ${here}`)
try {
  const nw = await createRequire(import.meta.url)('nw').findpath()
  if (!existsSync(nw)) skip(`no NW.js binary at ${nw} (pnpm install with nw's postinstall allowed)`)
} catch (err) {
  skip(`no NW.js: ${err.message}`)
}

const node = (args, env = {}) =>
  spawnSync(process.execPath, args, {cwd: here, stdio: 'inherit', env: {...process.env, ...env}}).status ?? 1

const source = wasm ? ['--node-module', resolve(opts['node-module'])] : ['--addon', resolve(opts.addon)]
if (node([join(here, 'build.mjs'), ...source]) !== 0) process.exit(1)
if (!existsSync(join(here, 'dist', wasm ? 'backend-wasm.js' : 'backend-native.js'))) {
  console.error('the build produced no coredcc backend')
  process.exit(1)
}
const backendEnv = wasm
  ? {COREDCC_TESTAPP_MODULE: resolve(opts.module)}
  : {COREDCC_TESTAPP_ADDON: resolve(opts.addon), COREDCC_TESTAPP_BACKEND: 'native'}
/* TA1's tests fail rather than skip when the page has no backend. */
process.exit(runTests({...backendEnv, COREDCC_TESTAPP_REQUIRE_BACKEND: '1'}))
