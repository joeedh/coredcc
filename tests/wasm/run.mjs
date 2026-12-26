// Runs the TS suites (spike.test.ts, the P1f TS spike, ui.test.ts, scene.test.ts, drive.test.ts, tool.test.ts, object.test.ts, geometry.test.ts, values.test.ts, inputs.test.ts, context.test.ts, kit.test.ts, custom.test.ts, fields.test.ts, snapshot.test.ts, attachments.test.ts, object_save.test.ts, undo_group.test.ts and plugin.test.ts) against the test app's wasm-st module, node
// variant, or against its N-API addon (source/coredcc/testapp):
//
//   node run.mjs (--module <coredcc_testapp_node.mjs> | --addon <coredcc_testapp.node>) [--out <scratch dir>]
//
// Exits 77 (a ctest skip) when the dev dependencies aren't installed (`npm ci` here).
// A run in which a test reports a skip or a todo fails: tests that belong to one backend are
// registered only for it.
//
// 1. generates the bindings' TS with the generator inside the module;
// 2. generates the test app's typed paths (gen-paths);
// 3. type-checks all of it with coredcc's TS layer (source/coredcc/bind/ts) and the suites;
// 4. bundles the suites with esbuild, and runs them under node:test.
import {spawnSync} from 'node:child_process'
import {existsSync, mkdirSync, readFileSync, rmSync, writeFileSync} from 'node:fs'
import {tmpdir} from 'node:os'
import {dirname, join, resolve} from 'node:path'
import {fileURLToPath} from 'node:url'
import {parseArgs} from 'node:util'

const here = dirname(fileURLToPath(import.meta.url))
const root = resolve(here, '../..')
/* COREDCC_LITESTL_DIR: the litestl of the build under test, when a host supplied it. */
const litestl = process.env.COREDCC_LITESTL_DIR || join(root, 'extern/litestl')
const runtime = join(litestl, 'binding/typescriptRuntime/index.ts')
const script = join(root, 'source/coredcc/bind/ts/index.ts')
const genPaths = join(root, 'source/coredcc/bind/ts/gen_paths.ts')
const genScript = join(root, 'source/coredcc/bind/ts/gen.ts')
/* An entry point of its own, which plain Node runs (tests/plugin/compile): only type-checked here. */
const pluginBuild = [join(root, 'source/coredcc/bind/ts/plugin_build/index.ts'), join(root, 'tests/plugin/compile/build.test.ts')]

const suites = ['spike.test.ts', 'ui.test.ts', 'scene.test.ts', 'drive.test.ts', 'tool.test.ts', 'object.test.ts', 'geometry.test.ts', 'values.test.ts', 'inputs.test.ts', 'context.test.ts', 'kit.test.ts', 'custom.test.ts', 'fields.test.ts', 'snapshot.test.ts', 'attachments.test.ts', 'object_save.test.ts', 'undo_group.test.ts', 'plugin.test.ts']
/* Not a suite: the child process of spike.test.ts's teardown test. */
const helpers = ['teardown.ts']

const {values: opts} = parseArgs({options: {module: {type: 'string'}, addon: {type: 'string'}, out: {type: 'string'}}})
if (!opts.module === !opts.addon) {
  console.error('usage: node run.mjs (--module <coredcc_testapp_node.mjs> | --addon <coredcc_testapp.node>) [--out <dir>]')
  process.exit(2)
}
const modulePath = resolve(opts.module ?? opts.addon)
const out = resolve(opts.out ?? join(tmpdir(), 'coredcc-spike'))
const gen = join(out, 'gen')
rmSync(gen, {recursive: true, force: true})
mkdirSync(gen, {recursive: true})

// tsc's JS entry point, run by node itself: no shell, so no quoting or %VAR% expansion of
// paths. esbuild is called through its API, for the same reason.
const tsc = join(here, 'node_modules', 'typescript', 'bin', 'tsc')
/* A step that hangs is stopped here, with its name, well inside the 600 s ctest gives the run. */
const stepSeconds = 120
const suitesSeconds = 360
const run = (args, env = {}, seconds = stepSeconds) => {
  const r = spawnSync(process.execPath, args, {stdio: 'inherit', env: {...process.env, ...env}, timeout: seconds * 1000})
  if (r.error?.code === 'ETIMEDOUT') {
    console.error(`timed out after ${seconds} s: node ${args.slice(0, 2).join(' ')}`)
    return 124
  }
  return r.status ?? 1
}
/* The suites still running under `out`, each named with its pid; it stops them, since
 * killing `node --test` leaves the process of each suite file behind. Windows only. */
const stopLeftSuites = () => {
  if (process.platform !== 'win32') {
    return
  }
  const dir = out.replaceAll("'", "''")
  const ps = `Get-CimInstance Win32_Process -Filter "Name='node.exe'" | Where-Object { $_.CommandLine -and $_.CommandLine.Contains('${dir}') -and $_.ProcessId -ne ${process.pid} } | ForEach-Object { Write-Output ("still running: pid " + $_.ProcessId + ": " + $_.CommandLine); Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }`
  const r = spawnSync('powershell.exe', ['-NoProfile', '-NonInteractive', '-Command', ps], {encoding: 'utf8', timeout: 60000})
  console.error((r.stdout || '').trim() || 'no suite process was left running')
}
if (!existsSync(tsc) || !existsSync(join(here, 'node_modules', 'esbuild'))) {
  console.error(`skipped: missing dev dependencies; run "npm ci" in ${here}`)
  process.exit(77)
}
const {build} = await import('esbuild')
const alias = {
  '@litestl/typescript-runtime': runtime,
  'coredcc-script/gen_paths.ts': genPaths,
  'coredcc-script': script,
  'coredcc-gen': gen,
}
/* The native esbuild, as apps/testapp has. Its WebAssembly build now and then never exited in
 * CI (2026-12-11; docs/debugging.md). A bundle that doesn't end is named, and isn't tried again. */
const esbuild = async (options) => {
  let timer
  const late = new Promise((_, reject) => {
    timer = setTimeout(() => reject(new Error(`esbuild timed out after ${stepSeconds} s`)), stepSeconds * 1000)
  })
  try {
    await Promise.race([build({...options, bundle: true, platform: 'node', format: 'esm', target: 'node20', alias, logLevel: 'warning'}), late])
    return true
  } catch (e) {
    console.error(e.message)
    return false
  } finally {
    clearTimeout(timer)
  }
}
const bundle = (entry, outfile) => esbuild({entryPoints: [entry], outfile})

console.log('== generating the bindings TS')
const genBundle = join(out, 'gen.mjs')
if (!(await bundle(genScript, genBundle)) || run([genBundle, modulePath, gen, 'TESTAPP_GetManager']) !== 0) {
  process.exit(1)
}

console.log('== gen-paths')
const paths = join(gen, 'paths.ts')
const oddPaths = join(gen, 'odd_paths.ts')
const pathsBundle = join(out, 'gen_paths.mjs')
if (!(await bundle(join(here, 'gen_paths.ts'), pathsBundle)) || run([pathsBundle, modulePath, paths, oddPaths]) !== 0) {
  process.exit(1)
}

console.log('== tsc: generated TS + coredcc TS layer + suites')
const tsconfig = join(out, 'tsconfig.json')
writeFileSync(
  tsconfig,
  JSON.stringify(
    {
      compilerOptions: {
        target: 'ES2022',
        module: 'ESNext',
        moduleResolution: 'bundler',
        strict: true,
        noEmit: true,
        skipLibCheck: true,
        isolatedModules: true,
        allowImportingTsExtensions: true,
        lib: ['ES2022', 'DOM', 'ESNext.Disposable'],
        types: ['node'],
        typeRoots: [join(here, 'node_modules', '@types')],
        paths: {
          '@litestl/typescript-runtime': [runtime],
          'coredcc-script': [script],
          'coredcc-script/gen_paths.ts': [genPaths],
          'coredcc-paths': [paths],
          'coredcc-odd-paths': [oddPaths],
          'coredcc-gen/*': [join(gen, '*')],
        },
      },
      files: [...suites.map((s) => join(here, s)), ...helpers.map((s) => join(here, s)), join(here, 'gen_paths.ts'), join(here, 'paths.types.ts'), join(here, 'inputs.types.ts'), join(here, 'enums.types.ts'), genScript, ...pluginBuild],
      include: [join(gen, '**', '*.ts')],
    },
    null,
    2
  )
)
if (run([tsc, '-p', tsconfig]) !== 0) {
  process.exit(1)
}

console.log('== suites')
const mjs = (s) => join(out, s.replace(/\.ts$/, '.mjs'))
for (const s of [...suites, ...helpers]) {
  rmSync(mjs(s), {force: true})
}
/* One esbuild for all of them: each entry is still its own bundle, named after it. */
if (!(await esbuild({entryPoints: [...suites, ...helpers].map((s) => join(here, s)), outdir: out, outExtension: {'.js': '.mjs'}}))) {
  process.exit(1)
}
if (![...suites, ...helpers].every((s) => existsSync(mjs(s)))) {
  console.error('esbuild did not write every suite')
  process.exit(1)
}
const tap = join(out, 'results.tap')
rmSync(tap, {force: true})
const status = run(
  ['--test', '--test-reporter=spec', '--test-reporter-destination=stdout', '--test-reporter=tap', `--test-reporter-destination=${tap}`, ...suites.map(mjs)],
  {SPIKE_MODULE: modulePath, SPIKE_TEARDOWN: mjs('teardown.ts')},
  suitesSeconds
)
if (status === 124) {
  /* Which suite hung: the ones still running, and what the others had reported. */
  stopLeftSuites()
  console.error(`== ${tap}, as far as it got:`)
  console.error(existsSync(tap) ? readFileSync(tap, 'utf8').split('\n').filter((l) => /^(not ok|ok|# Subtest)/.test(l)).slice(-60).join('\n') : '(not written)')
  process.exit(1)
}
/* A todo is a skip that passes: both fail the run. */
const summary = readFileSync(tap, 'utf8')
for (const [kind, re] of [['skipped', /^# skipped (\d+)/m], ['todo', /^# todo (\d+)/m]]) {
  const n = Number(re.exec(summary)?.[1] ?? NaN)
  if (status === 0 && n !== 0) {
    console.error(Number.isNaN(n) ? `no ${kind} count in ${tap}` : `${n} tests were ${kind}: that is a failure here`)
    process.exit(1)
  }
}
process.exit(status)
