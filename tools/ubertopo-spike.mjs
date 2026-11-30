#!/usr/bin/env node
// The UberTopo spike (docs/plans/2026-11-29-p6b-integration-spikes.md, steps 6 and 7): builds
// apps/ubertopo-spike, a host project in which UberTopo (a clone at the pin in tools/ubertopo.json)
// supplies litestl and its FP flags and coredcc is the library, runs the spike's tests and a subset of
// coredcc's under UberTopo's flags, and writes build/ubertopo-spike/report.txt. Outside the gates and CI.
//
//   node tools/ubertopo-spike.mjs [--jobs N] [--repo <UberTopo checkout>] [--fetch-litestl] [--skip-build]
//
// - Reads UberTopo only: it clones with --no-hardlinks into build/ubertopo-spike/src, so UberTopo's
//   uncommitted work and later commits can't change a run.
// - The clone's source/litestl comes from coredcc's extern/litestl when the two gitlinks are the same
//   commit; otherwise it refuses, unless --fetch-litestl lets the clone fetch its own from its remote.
// - Waits for 6 GB of free memory before building, and builds with 2 jobs unless told otherwise.
// - Run it from a Developer shell, or it runs cmake and ctest through tools/devshell.cmd.
import {spawnSync} from 'node:child_process'
import {existsSync, mkdirSync, readFileSync, writeFileSync} from 'node:fs'
import {freemem} from 'node:os'
import path from 'node:path'
import {fileURLToPath} from 'node:url'
import {parseArgs} from 'node:util'

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..')
const pin = JSON.parse(readFileSync(path.join(root, 'tools', 'ubertopo.json'), 'utf8'))
const {values: opts} = parseArgs({
  options: {
    jobs: {type: 'string', default: '2'},
    repo: {type: 'string', default: path.resolve(root, '..', pin.repository)},
    'fetch-litestl': {type: 'boolean', default: false},
    'skip-build': {type: 'boolean', default: false},
  },
})
const out = path.join(root, 'build', 'ubertopo-spike')
const src = path.join(out, 'src')
const project = path.join(root, 'apps', 'ubertopo-spike')
mkdirSync(out, {recursive: true})

const report = []
const note = (line) => {
  console.log(`[ubertopo-spike] ${line}`)
  report.push(line)
}

function run(exe, args, {cwd = root, devshell = false, log, allowFail = false} = {}) {
  const [cmd, list] = devshell ? ['cmd.exe', ['/c', path.join(root, 'tools', 'devshell.cmd'), exe, ...args]] : [exe, args]
  const r = spawnSync(cmd, list, {cwd, encoding: 'utf8', maxBuffer: 1 << 28, env: {...process.env, MSYS_NO_PATHCONV: '1'}})
  const text = (r.stdout ?? '') + (r.stderr ?? '')
  if (log) writeFileSync(path.join(out, log), text)
  if (r.status !== 0 && !allowFail) {
    console.error(text.split('\n').slice(-40).join('\n'))
    throw new Error(`${exe} ${args.slice(0, 2).join(' ')} exited ${r.status}${log ? ` (log: build/ubertopo-spike/${log})` : ''}`)
  }
  return {status: r.status, text}
}
const git = (args, cwd = root) => run('git', args, {cwd}).text.trim()
const sleep = (ms) => Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms)

function waitForMemory() {
  const need = 6 * 1024 ** 3
  for (;;) {
    const free = freemem()
    if (free >= need) return
    console.log(`[ubertopo-spike] ${(free / 1024 ** 3).toFixed(1)} GB free, waiting for 6`)
    sleep(60_000)
  }
}

/* 1. The clone at the pin, and its litestl. */
function prepareSource() {
  run('git', ['-C', opts.repo, 'cat-file', '-e', `${pin.commit}^{commit}`])
  if (!existsSync(path.join(src, '.git'))) {
    run('git', ['clone', '--no-hardlinks', '--no-checkout', opts.repo, src])
  } else {
    run('git', ['-C', src, 'fetch', opts.repo])
  }
  run('git', ['-C', src, '-c', 'advice.detachedHead=false', 'checkout', '--force', pin.commit])
  const theirs = git(['-C', src, 'rev-parse', `${pin.commit}:source/litestl`])
  const ours = git(['rev-parse', 'HEAD:extern/litestl'])
  note(`UberTopo ${git(['-C', src, 'rev-parse', '--short', 'HEAD'])}, its litestl ${theirs.slice(0, 7)}, coredcc's ${ours.slice(0, 7)}`)
  const lit = path.join(src, 'source', 'litestl')
  if (theirs === ours) {
    if (!existsSync(path.join(lit, '.git'))) {
      run('git', ['clone', '--no-hardlinks', '--no-checkout', path.join(root, 'extern', 'litestl'), lit])
    }
    run('git', ['-C', lit, 'fetch', path.join(root, 'extern', 'litestl')])
    run('git', ['-C', lit, '-c', 'advice.detachedHead=false', 'checkout', '--force', theirs])
  } else if (opts['fetch-litestl']) {
    run('git', ['-C', src, 'submodule', 'update', '--init', 'source/litestl'])
  } else {
    throw new Error(`the clone's litestl (${theirs.slice(0, 7)}) isn't coredcc's (${ours.slice(0, 7)}): pass --fetch-litestl`)
  }
}

function configure(dir, extra, log) {
  return run('cmake', ['-S', project, '-B', dir, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=RelWithDebInfo',
    '-DCMAKE_C_COMPILER=clang-cl', '-DCMAKE_CXX_COMPILER=clang-cl', `-DUT_SPIKE_SOURCE=${src}`,
    `-DCOREDCC_SOURCE=${root}`, ...extra], {devshell: true, log})
}
const build = (dir, targets, log, allowFail = false) =>
  run('cmake', ['--build', dir, '-j', opts.jobs, '--target', ...targets], {devshell: true, log, allowFail})

/* The coredcc tests that run under UberTopo's flags. */
function coredccSubset() {
  const text = readFileSync(path.join(root, 'tests', 'CMakeLists.txt'), 'utf8')
  return [...text.matchAll(/coredcc_test\((test_(?:command|lib)_\w+|test_scene_eval)\b/g)].map((m) => m[1])
}

/* 0 warnings means UberTopo's own headers were hidden as SYSTEM. */
const probeWarnings = (text) => (text.match(/coredcc_spike_probe\.h\(\d+,\d+\): warning/g) ?? []).length

/* FP flags by group of TUs, from compile_commands.json. */
function fpReport(dir) {
  const db = JSON.parse(readFileSync(path.join(dir, 'compile_commands.json'), 'utf8'))
  const norm = (p) => p.replace(/\\/g, '/').toLowerCase()
  const groups = [
    ['UberTopo', norm(path.join(src, 'source', 'ubertopo'))],
    ['its litestl', norm(path.join(src, 'source', 'litestl'))],
    ['coredcc', norm(path.join(root, 'source', 'coredcc'))],
    ['coredcc tests', norm(path.join(root, 'tests'))],
    ['the spike', norm(project)],
  ]
  const seen = new Map(groups.map(([name]) => [name, new Map()]))
  const bad = []
  for (const e of db) {
    const file = norm(e.file)
    const group = groups.find(([, prefix]) => file.startsWith(prefix))
    if (!group) continue
    const words = (e.command ?? e.arguments.join(' ')).split(/\s+/)
    const fp = words.filter((w) => /^(\/fp:|-ffp-|-fno-fast-math|-ffast-math|\/arch:|-mfma|-march)/.test(w))
    if (fp.some((w) => /^(\/arch:|-mfma|-march)/.test(w))) bad.push(e.file)
    const key = [...new Set(fp)].sort().join(' ') || '(none: the compiler default, precise)'
    const counts = seen.get(group[0])
    counts.set(key, (counts.get(key) ?? 0) + 1)
  }
  for (const [name, counts] of seen) {
    note(`FP ${name}: ${[...counts].map(([k, n]) => `${n} TUs ${k}`).join('; ') || 'no TUs'}`)
  }
  note(bad.length ? `FP: /arch:, -mfma or -march in ${bad.join(', ')}` : 'FP: no TU has /arch:, -mfma or -march')
}

const t0 = Date.now()
prepareSource()
const on = path.join(out, 'on')
const off = path.join(out, 'off')
const subset = coredccSubset()
if (!opts['skip-build']) {
  waitForMemory()
  configure(on, [], 'configure-on.log')
  const spike = ['ubertopo_spike_probe', 'test_ubertopo_spike_link', 'test_ubertopo_spike_adapter']
  const b = build(on, [...spike, ...subset], 'build-on.log')
  note(`S0 probe, COREDCC_LITESTL_SYSTEM ON: ${probeWarnings(b.text)} warnings from the probe header`)
  waitForMemory()
  configure(off, ['-DCOREDCC_LITESTL_SYSTEM=OFF'], 'configure-off.log')
  const p = build(off, ['ubertopo_spike_probe'], 'build-off.log')
  note(`S0 probe, COREDCC_LITESTL_SYSTEM OFF: ${probeWarnings(p.text)} warnings from the probe header`)
  /* Before coredcc refused it, this built coredcc_command with 26 errors in litestl's headers. */
  const w = run('cmake', ['-S', project, '-B', path.join(out, 'off-werror'), '-G', 'Ninja',
    '-DCMAKE_C_COMPILER=clang-cl', '-DCMAKE_CXX_COMPILER=clang-cl', `-DUT_SPIKE_SOURCE=${src}`,
    `-DCOREDCC_SOURCE=${root}`, '-DCOREDCC_LITESTL_SYSTEM=OFF', '-DUT_SPIKE_WERROR=ON'],
  {devshell: true, log: 'configure-off-werror.log', allowFail: true})
  const refused = w.status !== 0 && /COREDCC_LITESTL_SYSTEM=OFF with COREDCC_WERROR=ON/.test(w.text)
  note(`COREDCC_LITESTL_SYSTEM OFF with COREDCC_WERROR ON: ${refused ? 'refused at configure' : 'NOT refused'}`)
}
fpReport(on)
/* ctest beside the cmake that configured the build, run directly: through cmd.exe the regex's | is a pipe. */
const cmakeExe = /CMAKE_COMMAND:INTERNAL=(.*)/.exec(readFileSync(path.join(on, 'CMakeCache.txt'), 'utf8'))[1].trim()
const tests = run(path.join(path.dirname(cmakeExe), 'ctest.exe'),
  ['--test-dir', on, '-R', `^(test_ubertopo_spike_.*|${subset.join('|')})$`, '--output-on-failure', '-V'],
  {log: 'ctest.log', allowFail: true})
const summary = /(\d+)% tests passed, (\d+) tests failed out of (\d+)/.exec(tests.text)
note(`tests: ${summary ? `${summary[3] - summary[2]} of ${summary[3]} passed` : 'no summary (see ctest.log)'}`)
for (const line of tests.text.split(/\r?\n/)) {
  const m = /REPORT (.*)/.exec(line)
  if (m) note(m[1])
}
note(`took ${((Date.now() - t0) / 60000).toFixed(1)} min`)
writeFileSync(path.join(out, 'report.txt'), report.join('\n') + '\n')
process.exit(tests.status === 0 ? 0 : 1)
