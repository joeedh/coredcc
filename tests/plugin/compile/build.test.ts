/**
 * Compiles plugins from counter.cc, and loads them with host.cc's program, whose image is the
 * tests' shared library (docs/plugins.md). tests/plugin/compile/CMakeLists.txt runs it with plain
 * Node, which leaves the types out. Every test that compiles takes a few seconds, so the cases
 * that need no compiler are in tests/plugin/test_plugin_registry.cc.
 */
import assert from 'node:assert/strict'
import {spawn, spawnSync} from 'node:child_process'
import {copyFileSync, existsSync, mkdirSync, readdirSync, readFileSync, rmSync, utimesSync, writeFileSync} from 'node:fs'
import {basename, dirname, join} from 'node:path'
import {after, test} from 'node:test'
import {fileURLToPath} from 'node:url'

import {addPluginBuildHandler, buildPlugin, readBuildDescription, type BuildDescription, type PluginBuild, type PluginBuildOptions} from '../../../source/coredcc/bind/ts/plugin_build/index.ts'

const here = dirname(fileURLToPath(import.meta.url))
const descriptionFile = process.env.PLUGIN_DESCRIPTION ?? ''
const program = process.env.PLUGIN_HOST ?? ''
const out = process.env.PLUGIN_OUT ?? ''
for (const [what, path] of [['build description', descriptionFile], ['test program', program]]) {
  if (!existsSync(path)) {
    console.error(`skipped: no ${what} (${path || 'not given'}): build test_plugin_host in RelWithDebInfo with clang-cl`)
    process.exit(77)
  }
}
const description: BuildDescription = await readBuildDescription(descriptionFile)
if (!existsSync(description.compiler.path)) {
  console.error(`skipped: no compiler ${description.compiler.path}`)
  process.exit(77)
}

/* The precompiled header stays there between runs; the plugins are deleted at the end. */
const folder = join(out, 'kept')
const kept = join(folder, description.hostBuild)
/* A space, and letters that no single code page has. */
const sources = join(out, 'plugin sources žЖ語')
rmSync(sources, {recursive: true, force: true})
const builds = () => (existsSync(kept) ? readdirSync(kept).filter((name) => !name.startsWith('pch-')) : [])
const deleteBuilds = () => {
  for (const name of builds()) rmSync(join(kept, name), {recursive: true, force: true})
}
deleteBuilds()
after(() => {
  /* Every build either is kept or leaves nothing. */
  assert.deepEqual(builds().filter((name) => name.startsWith('tmp-')), [])
  deleteBuilds()
})

const counter = readFileSync(join(here, 'counter.cc'), 'utf8')
/** counter.cc with its two lines changed, as a file of its own. */
function plugin(name: string, version: number, step = '1'): string {
  const file = join(sources, name, 'counter.cc')
  mkdirSync(dirname(file), {recursive: true})
  writeFileSync(file, counter.replace('#define VERSION 1', `#define VERSION ${version}`).replace('#define STEP 1', `#define STEP ${step}`))
  return file
}
const build = (path: string, more: Partial<PluginBuildOptions> = {}, of = description) => buildPlugin(of, {path, folder, ...more})
async function built(path: string, more: Partial<PluginBuildOptions> = {}, of = description) {
  const result = await build(path, more, of)
  assert.ok(result.ok, JSON.stringify(result, null, 1))
  return result
}
function refused(result: PluginBuild) {
  assert.ok(!result.ok, JSON.stringify(result))
  return result.diagnostics
}
/** Runs the test program. */
function host(...args: string[]) {
  const r = spawnSync(program, args, {encoding: 'utf8', timeout: 60000})
  return {status: r.status, stdout: r.stdout, stderr: r.stderr}
}
/** What `load` printed for each file: the plugin or the error, and whether the file is in the
 * process. */
function load(...dlls: string[]) {
  const r = host('load', ...dlls)
  assert.equal(r.status, 0, r.stderr)
  return r.stdout.trim().split(/\r?\n/).map((line) => ({text: line.slice(0, line.lastIndexOf(' | ')), loaded: line.endsWith('| in')}))
}

/* Used by several tests. The first one makes the precompiled header, if it isn't there. */
const first = await built(plugin('first', 1))

test('versions replace each other, and steps of all of them are undone', async () => {
  const [v2, half] = await Promise.all([built(plugin('second', 2)), built(plugin('half', 3))])
  const r = host('versions', first.dll, v2.dll, half.dll)
  assert.equal(r.status, 0, r.stdout + r.stderr)
})

test('an unchanged plugin is not compiled again, and a changed or restored one is right', async () => {
  assert.ok(!first.kept && first.id === 'counter' && first.diagnostics.length === 0)
  assert.match(basename(first.dll), /^counter-[0-9a-f]{24}\.dll$/)
  assert.deepEqual(readdirSync(dirname(first.dll)).sort(), [basename(first.dll), `${basename(first.dll)}.build`, 'record.json'])
  const file = plugin('first', 1)
  const again = await built(file)
  assert.ok(again.kept && again.dll === first.dll)
  assert.match(refused(await build(file, {id: 'other'}))[0].text, /the plugin's id is 'counter', and 'other' was asked for/)
})

test('a folder of files, with headers of its own and of a kit', async () => {
  const main = plugin('folder', 1, 'kStep')
  const own = join(dirname(main), 'step.h')
  const shared = join(out, 'shared kit', 'kit_step.h')
  mkdirSync(dirname(shared), {recursive: true})
  writeFileSync(own, '#include "kit_step.h"\nnamespace COREDCC_PLUGIN_NAMESPACE { extern const int kStep; }\n')
  writeFileSync(join(dirname(main), 'step.cc'), '#include "step.h"\nnamespace COREDCC_PLUGIN_NAMESPACE { const int kStep = KIT_STEP; }\n')
  writeFileSync(shared, '#define KIT_STEP (KIT_BASE + 1)\n')
  const remove = addPluginBuildHandler('test.kit', {includes: [dirname(shared)], definitions: {KIT_BASE: '1'}})
  try {
    assert.throws(() => addPluginBuildHandler('test.kit', {}), /has a handler/)
    await assert.rejects(build(dirname(main), {kits: ['nothing']}), /'nothing' has no build handler.*test\.kit/)
    /* The host's image was compiled with the kit's header, as it is now. */
    const {createHash} = await import('node:crypto')
    const hash = createHash('sha256').update(readFileSync(shared)).digest('hex')
    const withKit = {...description, headers: {...description.headers, [shared]: hash}}
    const one = await built(dirname(main), {}, withKit)
    assert.ok(!one.kept)
    assert.match(load(one.dll)[0].text, /"commands":\["plug\.bump","plug\.extra"\],"parts":\[\]/)

    /* Changed after the host was built: refused, and right again when it is restored. */
    const text = readFileSync(shared)
    writeFileSync(shared, '#define KIT_STEP (KIT_BASE + 2)\n')
    const [wrong] = refused(await build(dirname(main), {}, withKit))
    assert.match(wrong.text, /this header changed after coredcc_shared was built: build coredcc_shared again first/)
    assert.equal(wrong.file?.toLowerCase(), shared.replaceAll('\\', '/').toLowerCase())
    writeFileSync(shared, text)
    const restored = await built(dirname(main), {}, withKit)
    assert.ok(restored.kept && restored.dll === one.dll)

    /* The host doesn't have the plugin's own header, so it may change. */
    writeFileSync(own, readFileSync(own, 'utf8') + '/* more */\n')
    const two = await built(dirname(main), {}, withKit)
    assert.ok(!two.kept && two.dll !== one.dll)
  } finally {
    remove()
  }
})

test('an error in the plugin has its place', async () => {
  const file = plugin('error', 4)
  const line = readFileSync(file, 'utf8').split('\n').findIndex((l) => l.includes('before = nothing')) + 1
  const [error] = refused(await build(file))
  assert.equal(error.file?.replaceAll('\\', '/'), file.replaceAll('\\', '/'))
  assert.deepEqual({...error, file: ''}, {file: '', line, column: 14, severity: 'error', text: "use of undeclared identifier 'nothing'"})

  const outside = refused(await build(plugin('outside', 6)))
  for (const text of ['has to be in COREDCC_PLUGIN_NAMESPACE', "a plugin can't have parts of its own"]) {
    assert.ok(outside.some((d) => d.severity === 'error' && d.text.includes(text)), JSON.stringify(outside))
  }
})

test('a build for another build of the host is refused before its code runs', async () => {
  const [crash, abort] = await Promise.all([built(plugin('crash', 5)), built(plugin('abort', 7))])
  const dir = join(sources, 'copies')
  mkdirSync(dir, {recursive: true})
  const copy = (name: string, from: string, note: string | null, change = (b: Buffer) => b) => {
    const file = join(dir, name)
    writeFileSync(file, change(readFileSync(from)))
    if (note !== null) writeFileSync(`${file}.build`, note)
    return file
  }
  const other = '0123456789abcdef'.repeat(2)
  const right = `coredcc-plugin 1\n${description.hostBuild}\n`
  const files = [
    copy('abort.dll', abort.dll, `coredcc-plugin 1\n${other}\n`),
    copy('no_note.dll', abort.dll, null),
    copy('odd_note.dll', abort.dll, 'something else'),
    copy('text.dll', join(here, 'counter.cc'), right),
    /* The file beside it is wrong: found when the DLL is in the process. */
    copy('wrong_note.dll', first.dll, right, (b) => {
      const at = b.indexOf(description.hostBuild, 0, 'latin1')
      assert.ok(at > 0)
      b.write(other, at, 'latin1')
      return b
    }),
    crash.dll,
    first.dll,
  ]
  const lines = load(...files)
  const expected = [
    /for another build of this program/,
    /no_note\.dll\.build/,
    /for another build of this program/,
    /text\.dll' can't be loaded: /,
    /isn't the one that its \.build file is for/,
    /* Windows catches a crash in a static initializer, and takes the file out again. */
    /a static initializer of it crashed/,
    /"loads":1/,
  ]
  expected.forEach((text, i) => assert.match(lines[i].text, text))
  assert.deepEqual(lines.map((l) => l.loaded), [false, false, false, false, true, false, true])

  /* It doesn't catch abort, which takes this process with it. */
  const died = host('load', first.dll, abort.dll, first.dll)
  assert.notEqual(died.status, 0)
  assert.equal(died.stdout.trim().split('\n').length, 1, died.stdout)
  assert.match(load(first.dll)[0].text, /"loads":1/)
})

test('a cancelled build ends its processes and leaves nothing', async () => {
  const stop = new AbortController()
  const file = plugin('cancelled', 1, '7')
  /* Many times longer to compile than the test waits, on any machine. */
  const numbers = Array.from({length: 200}, (_, i) => `slow<${i}>`).join(' + ')
  const slow = `
constexpr unsigned count(unsigned n) { for (unsigned i = 0; i < 200000; i++) n = n * 31 + i; return n; }
template <unsigned N> constexpr unsigned slow = count(N);
extern const unsigned kSlow = ${numbers};
`
  writeFileSync(file, readFileSync(file, 'utf8') + slow)
  let ended = false
  const running = build(file, {signal: stop.signal}).finally(() => (ended = true))
  running.catch(() => {})
  /* Until the compiler has its arguments, and then a little longer, so that it runs. */
  const compiling = () => builds().some((name) => name.startsWith('tmp-') && existsSync(join(kept, name, 's0.rsp')))
  while (!ended && !compiling()) await new Promise((go) => setTimeout(go, 10))
  await new Promise((go) => setTimeout(go, 300))
  assert.ok(!ended, 'the build ended before it was cancelled')
  const at = performance.now()
  stop.abort(new Error('enough'))
  await assert.rejects(running, /enough/)
  assert.ok(performance.now() - at < 5000)
  assert.deepEqual(builds().filter((name) => name.startsWith('tmp-')), [])
  await assert.rejects(build(file, {signal: AbortSignal.abort(new Error('before'))}), /before/)
})

test('two processes that build the same plugin get the same file', async () => {
  const file = plugin('race', 1, '9')
  const index = new URL('../../../source/coredcc/bind/ts/plugin_build/index.ts', import.meta.url).href
  const script = `
    const {buildPlugin, readBuildDescription} = await import(${JSON.stringify(index)})
    const description = await readBuildDescription(${JSON.stringify(descriptionFile)})
    const r = await buildPlugin(description, ${JSON.stringify({path: file, folder})})
    console.log(JSON.stringify(r))`
  const results = await Promise.all(
    [0, 1].map(
      () =>
        new Promise<PluginBuild>((go, fail) => {
          const child = spawn(process.execPath, ['--input-type=module', '-e', script], {stdio: ['ignore', 'pipe', 'inherit']})
          let text = ''
          child.stdout.on('data', (part) => (text += part))
          child.on('close', (code) => (code === 0 ? go(JSON.parse(text)) : fail(new Error(`exit ${code}`))))
        })
    )
  )
  assert.ok(results[0].ok && results[1].ok && results[0].dll === results[1].dll, JSON.stringify(results))
  assert.match(load(results[0].dll)[0].text, /"id":"counter"/)
})

test('old builds are deleted', async () => {
  const old = new Date(Date.now() - 40 * 24 * 3600 * 1000)
  const otherHost = join(folder, 'f'.repeat(32), 'something')
  const unused = join(kept, 'unused')
  const ended = join(kept, 'tmp-ended')
  const mine = join(folder, 'not ours')
  for (const dir of [otherHost, unused, ended, mine]) mkdirSync(dir, {recursive: true})
  copyFileSync(join(dirname(first.dll), 'record.json'), join(unused, 'record.json'))
  utimesSync(join(unused, 'record.json'), old, old)
  utimesSync(ended, old, old)
  await built(plugin('clean', 1, '11'))
  assert.deepEqual([dirname(otherHost), unused, ended, mine, first.dll].map((path) => existsSync(path)), [false, false, false, true, true])
  rmSync(mine, {recursive: true})
})
