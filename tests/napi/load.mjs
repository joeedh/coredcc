#!/usr/bin/env node
// The ctest napi_load (tests/napi/CMakeLists.txt): loads coredcc.node in this Node, runs
// checks.cjs on it, and compares the TypeScript the addon generates with coredcc_gen_ts's,
// file for file, so the two backends' types can't drift.
//
//   node load.mjs --addon <coredcc.node> --gen-exe <coredcc_gen_ts> --out <scratch dir>
import {spawnSync} from 'node:child_process'
import {mkdirSync, readdirSync, readFileSync, rmSync} from 'node:fs'
import {createRequire} from 'node:module'
import {join, relative, resolve, sep} from 'node:path'
import {parseArgs} from 'node:util'

const require = createRequire(import.meta.url)
const {values: opts} = parseArgs({options: {addon: {type: 'string'}, 'gen-exe': {type: 'string'}, out: {type: 'string'}}})
if (!opts.addon || !opts['gen-exe'] || !opts.out) {
  console.error('usage: node load.mjs --addon <coredcc.node> --gen-exe <coredcc_gen_ts> --out <dir>')
  process.exit(2)
}
const addonPath = resolve(opts.addon)

const seen = require('./checks.cjs').check(addonPath)
console.log(`loaded ${addonPath}: ${seen.bindings} bindings`)

const native = join(resolve(opts.out), 'gen-native')
rmSync(native, {recursive: true, force: true})
mkdirSync(native, {recursive: true})
const r = spawnSync(resolve(opts['gen-exe']), [native], {stdio: 'inherit'})
if (r.status !== 0) {
  console.error(`coredcc_gen_ts failed (${r.status ?? r.error?.message})`)
  process.exit(1)
}
const files = (dir) =>
  readdirSync(dir, {recursive: true, withFileTypes: true})
    .filter((e) => e.isFile())
    .map((e) => relative(native, join(e.parentPath, e.name)).split(sep).join('/'))

const fromAddon = require(addonPath).generateTypeScript()
const fromExe = files(native)
const problems = []
for (const name of fromExe) {
  if (!(name in fromAddon)) problems.push(`${name}: only coredcc_gen_ts writes it`)
  else if (fromAddon[name] !== readFileSync(join(native, name), 'utf8')) problems.push(`${name}: differs`)
}
for (const name of Object.keys(fromAddon)) {
  if (!fromExe.includes(name)) problems.push(`${name}: only the addon writes it`)
}
if (problems.length) {
  console.error(`the addon's TypeScript differs from coredcc_gen_ts's:\n  ${problems.slice(0, 20).join('\n  ')}`)
  process.exit(1)
}
console.log(`the addon's TypeScript matches coredcc_gen_ts's (${fromExe.length} files)`)
