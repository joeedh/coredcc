// Runs the TS suites (spike.test.ts, the P1f TS spike, ui.test.ts, scene.test.ts, drive.test.ts, tool.test.ts, object.test.ts, geometry.test.ts, values.test.ts, inputs.test.ts, context.test.ts, kit.test.ts, custom.test.ts and fields.test.ts) against the test app's wasm-st module, node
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

const suites = ['spike.test.ts', 'ui.test.ts', 'scene.test.ts', 'drive.test.ts', 'tool.test.ts', 'object.test.ts', 'geometry.test.ts', 'values.test.ts', 'inputs.test.ts', 'context.test.ts', 'kit.test.ts', 'custom.test.ts', 'fields.test.ts']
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

// The tools' JS entry points, run by node itself: no shell, so no quoting or %VAR%
// expansion of paths.
const tools = {
  tsc: join(here, 'node_modules', 'typescript', 'bin', 'tsc'),
  esbuild: join(here, 'node_modules', 'esbuild-wasm', 'bin', 'esbuild'),
}
const run = (args, env = {}) =>
  spawnSync(process.execPath, args, {stdio: 'inherit', env: {...process.env, ...env}}).status ?? 1
if (!existsSync(tools.tsc) || !existsSync(tools.esbuild)) {
  console.error(`skipped: missing dev dependencies; run "npm ci" in ${here}`)
  process.exit(77)
}
const aliases = [
  `--alias:@litestl/typescript-runtime=${runtime}`,
  `--alias:coredcc-script/gen_paths.ts=${genPaths}`,
  `--alias:coredcc-script=${script}`,
  `--alias:coredcc-gen=${gen}`,
]
const bundle = (entry, outfile) =>
  run([
    tools.esbuild,
    entry, '--bundle', '--platform=node', '--format=esm', '--target=node20',
    ...aliases, `--outfile=${outfile}`, '--log-level=warning',
  ])

console.log('== generating the bindings TS')
const genBundle = join(out, 'gen.mjs')
if (bundle(genScript, genBundle) !== 0 || run([genBundle, modulePath, gen, 'TESTAPP_GetManager']) !== 0) {
  process.exit(1)
}

console.log('== gen-paths')
const paths = join(gen, 'paths.ts')
const oddPaths = join(gen, 'odd_paths.ts')
const pathsBundle = join(out, 'gen_paths.mjs')
if (bundle(join(here, 'gen_paths.ts'), pathsBundle) !== 0 || run([pathsBundle, modulePath, paths, oddPaths]) !== 0) {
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
      files: [...suites.map((s) => join(here, s)), ...helpers.map((s) => join(here, s)), join(here, 'gen_paths.ts'), join(here, 'paths.types.ts'), join(here, 'inputs.types.ts'), join(here, 'enums.types.ts'), genScript],
      include: [join(gen, '**', '*.ts')],
    },
    null,
    2
  )
)
if (run([tools.tsc, '-p', tsconfig]) !== 0) {
  process.exit(1)
}

console.log('== suites')
const mjs = (s) => join(out, s.replace(/\.ts$/, '.mjs'))
if ([...suites, ...helpers].some((s) => bundle(join(here, s), mjs(s)) !== 0)) {
  process.exit(1)
}
const tap = join(out, 'results.tap')
const status = run(
  ['--test', '--test-reporter=spec', '--test-reporter-destination=stdout', '--test-reporter=tap', `--test-reporter-destination=${tap}`, ...suites.map(mjs)],
  {SPIKE_MODULE: modulePath, SPIKE_TEARDOWN: mjs('teardown.ts')}
)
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
