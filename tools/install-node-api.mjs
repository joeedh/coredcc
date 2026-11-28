#!/usr/bin/env node
// Installs the pinned node-api-headers package into build/deps/node-api-headers
// (gitignored), the main checkout's if this is a worktree. The native presets build the
// N-API addons against it (cmake/CoredccNapi.cmake).
//
//   node tools/install-node-api.mjs           download, check and unpack
//   node tools/install-node-api.mjs --check   report whether the pinned headers are there
//
// The version is litestl's pin (extern/litestl/configureEnv.mjs). The tarball's hash must
// match tools/node-api.json's integrity, which is npm's.

import {execFileSync} from 'node:child_process'
import crypto from 'node:crypto'
import fs from 'node:fs'
import path from 'node:path'
import {mainCheckout, root} from './checkout.mjs'

const pin = JSON.parse(fs.readFileSync(path.join(root, 'tools', 'node-api.json'), 'utf8'))
const target = path.join(mainCheckout() ?? root, 'build', 'deps', 'node-api-headers')
const url = `https://registry.npmjs.org/node-api-headers/-/node-api-headers-${pin.version}.tgz`

function installedVersion(dir) {
  const f = path.join(dir, 'package.json')
  if (!fs.existsSync(f) || !fs.existsSync(path.join(dir, 'include', 'node_api.h'))) return null
  return JSON.parse(fs.readFileSync(f, 'utf8')).version ?? null
}

if (process.argv[2] === '--check') {
  const v = installedVersion(target)
  console.log(v === pin.version ? `node-api-headers ${v} ready at ${target}` : `node-api-headers: ${v ?? 'missing'}, want ${pin.version}`)
  process.exit(v === pin.version ? 0 : 1)
}
if (installedVersion(target) === pin.version) {
  console.log(`node-api-headers ${pin.version} is already installed at ${target}`)
  process.exit(0)
}

const res = await fetch(url)
if (!res.ok) throw new Error(`${url}: HTTP ${res.status}`)
const bytes = Buffer.from(await res.arrayBuffer())
const [algorithm, want] = pin.integrity.split('-')
const got = crypto.createHash(algorithm).update(bytes).digest('base64')
if (got !== want) throw new Error(`${url}: ${algorithm} is ${got}, want ${want}`)

/* Unpacked next to the target, then renamed into place: a failure leaves nothing half done. */
const deps = path.dirname(target)
fs.mkdirSync(deps, {recursive: true})
const tmp = fs.mkdtempSync(path.join(deps, '.node-api-'))
try {
  const archive = path.join(tmp, 'package.tgz')
  fs.writeFileSync(archive, bytes)
  // Windows' own bsdtar: a Git Bash tar earlier on the PATH reads "C:\..." as a remote host.
  const tar = process.platform === 'win32' ? path.join(process.env.SystemRoot ?? 'C:\Windows', 'System32', 'tar.exe') : 'tar'
  execFileSync(tar, ['-xzf', archive, '-C', tmp], {stdio: 'inherit'})
  fs.rmSync(target, {recursive: true, force: true})
  fs.renameSync(path.join(tmp, 'package'), target)
} finally {
  fs.rmSync(tmp, {recursive: true, force: true})
}
console.log(`node-api-headers ${pin.version} installed at ${target}`)
