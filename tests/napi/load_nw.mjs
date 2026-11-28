#!/usr/bin/env node
// The ctest napi_load_nw (tests/napi/CMakeLists.txt): checks.cjs on coredcc.node inside
// NW.js, through the app in nw/, launched with the test app's launcher. This is where the
// delay-load hook matters: NW.js's N-API is in node.dll, not in its executable.
//
//   node load_nw.mjs --addon <coredcc.node>
//
// Exits 77 (a ctest skip, which the gates count as a failure) when NW.js isn't installed:
// `pnpm install` in apps/testapp.
import {existsSync, mkdtempSync, readFileSync, rmSync} from 'node:fs'
import {createRequire} from 'node:module'
import {tmpdir} from 'node:os'
import {dirname, join, resolve} from 'node:path'
import {fileURLToPath, pathToFileURL} from 'node:url'
import {parseArgs} from 'node:util'

const here = dirname(fileURLToPath(import.meta.url))
const testapp = resolve(here, '../../apps/testapp')
const {values: opts} = parseArgs({options: {addon: {type: 'string'}}})
if (!opts.addon) {
  console.error('usage: node load_nw.mjs --addon <coredcc.node>')
  process.exit(2)
}
try {
  const nw = await createRequire(join(testapp, 'package.json'))('nw').findpath()
  if (!existsSync(nw)) throw new Error(`no NW.js binary at ${nw}`)
} catch (err) {
  console.error(`skipped: ${err.message}; run "pnpm install" in ${testapp}`)
  process.exit(77)
}
const {launch} = await import(pathToFileURL(join(testapp, 'nwjs', 'launcher.mjs')).href)
const {deleteProfile} = await import(pathToFileURL(join(testapp, 'nwjs', 'profile_dir.mjs')).href)

const scratch = mkdtempSync(join(tmpdir(), 'coredcc-napi-load-'))
const out = join(scratch, 'result.json')
const inst = await launch({
  appDir: join(here, 'nw'),
  headless: true,
  artifactsDir: scratch,
  appArgs: [`--probe-addon=${resolve(opts.addon)}`, `--probe-checks=${join(here, 'checks.cjs')}`, `--probe-out=${out}`],
})
const deadline = Date.now() + 30000
let exitCode = null
inst.exited.then((e) => (exitCode = e.code ?? 1))
while (!existsSync(out) && exitCode === null && Date.now() < deadline) await new Promise((r) => setTimeout(r, 100))
inst.child.kill()
await inst.exited
deleteProfile(inst.profileDir)

let failed = true
if (!existsSync(out)) {
  console.error('NW.js wrote no result: the page died at the require (no delay-load hook?), or timed out')
} else {
  let result
  try {
    result = JSON.parse(readFileSync(out, 'utf8'))
  } catch (err) {
    result = {ok: false, error: `unreadable result (${err.message})`}
  }
  if (result.ok) {
    console.log(`loaded in NW.js ${result.versions.nw} (Node ${result.versions.node}): ${result.bindings} bindings`)
    failed = false
  } else {
    console.error(`in NW.js: ${result.error}`)
  }
}
rmSync(scratch, {recursive: true, force: true})
process.exit(failed ? 1 : 0)
