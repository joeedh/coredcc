/**
 * cmake/plugin_host.mjs: what it keeps between links, and that it finds every changed header.
 *
 * Runs the real ninja on a project of two small files, laid out as CMake does it. The compiler
 * is this file: it copies its source and names the headers as cl does. The image is a few bytes
 * that count as a DLL with exports. So all of it takes a few seconds and needs no build.
 * tests/plugin/compile/CMakeLists.txt runs it. PLUGIN_NINJA is ninja, PLUGIN_OUT a folder.
 */
import assert from 'node:assert/strict'
import {spawnSync} from 'node:child_process'
import {createHash} from 'node:crypto'
import {appendFileSync, copyFileSync, existsSync, mkdirSync, readFileSync, rmSync, statSync, utimesSync, writeFileSync} from 'node:fs'
import {dirname, join, resolve} from 'node:path'
import {test} from 'node:test'
import {fileURLToPath} from 'node:url'

import {askManifest, depsFromLog, depsFromNinja, manifestKey, ninjaOf} from '../../../cmake/plugin_host_ninja.mjs'

const here = fileURLToPath(import.meta.url)
const script = resolve(dirname(here), '../../../cmake/plugin_host.mjs')

/* ---- the compiler and the linker of the project, run by ninja in the build folder ---- */

if (process.argv[2] === 'compile') {
  const [source, object] = [process.argv.at(-1), process.argv.find((arg) => arg.startsWith('/Fo')).slice(3)]
  const read = new Set()
  const include = (file) => {
    for (const [, name] of readFileSync(file, 'utf8').matchAll(/^#include "(.*)"/gm)) {
      const header = resolve('../inc', name)
      if (read.has(header)) continue
      read.add(header)
      console.log(`Note: including file: ${header}`)
      include(header)
    }
  }
  include(source)
  writeFileSync(object, 'an object')
  /* An edit while the build runs, after the compiler has read the file. */
  if (existsSync('edit') && read.has(readFileSync('edit', 'utf8'))) {
    appendFileSync(readFileSync('edit', 'utf8'), '// edited\n')
    rmSync('edit')
  }
  process.exit(0)
}
if (process.argv[2] === 'link') {
  copyFileSync('../image', process.argv[3])
  const r = spawnSync(process.execPath, [script, ...process.argv.slice(4)], {stdio: 'inherit'})
  process.exit(r.status ?? 1)
}

/* ---- the project ---- */

const program = process.env.PLUGIN_NINJA ?? ''
assert.ok(existsSync(program), `PLUGIN_NINJA isn't there: ${program}`)
const root = join(process.env.PLUGIN_OUT, 'plugin host')
const buildDir = join(root, 'build')
const manifest = 'build-RelWithDebInfo.ninja'
const rules = join(buildDir, 'CMakeFiles', 'rules.ninja')
const header = (name) => join(root, 'inc', name)
const compiler = join(root, 'tools', 'bin', 'clang-cl.exe')
const [objectA, objectB] = ['a', 'b'].map((name) => `source/CMakeFiles/host.dir/RelWithDebInfo/${name}.cc.obj`)
const objects = [objectA, objectB]
const image = join(buildDir, 'bin', 'host.dll')
const output = join(buildDir, 'bin', 'host.plugin-host.json')
const question = {image, target: 'host', source: 'a.cc'}

/** As much of a DLL as the script reads: one section, with a table of five exports. */
function fakeImage() {
  const bytes = Buffer.alloc(1024)
  const [pe, section] = [64, 64 + 24 + 240]
  bytes.writeUInt32LE(pe, 0x3c)
  bytes.writeUInt16LE(1, pe + 6)
  bytes.writeUInt16LE(240, pe + 20)
  bytes.writeUInt32LE(0x1000, pe + 24 + 112)
  for (const [at, value] of [[8, 512], [12, 0x1000], [20, 512]]) bytes.writeUInt32LE(value, section + at)
  bytes.writeUInt32LE(5, 512 + 24)
  bytes.write('coredcc-plugin-host:' + '0'.repeat(32), 700, 'latin1')
  return bytes
}

const quoted = (...args) => args.map((arg) => (/[ ]/.test(arg) ? `"${arg}"` : arg)).join(' ')
function writeRules(define) {
  const step = ['--name', 'host', '--ninja', program, '--build-dir', buildDir, '--config', 'RelWithDebInfo', '--image', image]
  step.push('--import-library', join(root, 'host.lib'), '--compiler', compiler, '--linker', compiler)
  step.push('--flags-target', 'host', '--flags-source', 'a.cc', '--max-exports', '100', '--output', output)
  writeFileSync(
    rules,
    `rule cc
  deps = msvc
  command = ${quoted(process.execPath, here, 'compile', compiler)} /nologo -D${define} -I../inc /showIncludes /Fo$out /c -- $in
rule link
  command = ${quoted(process.execPath, here, 'link')} $out ${quoted(...step)}
`
  )
}

rmSync(root, {recursive: true, force: true})
for (const dir of ['src', 'inc', 'tools/bin', 'build/CMakeFiles', 'build/bin']) mkdirSync(join(root, dir), {recursive: true})
writeFileSync(join(root, 'image'), fakeImage())
writeFileSync(join(root, 'host.lib'), '')
writeFileSync(compiler, '')
writeFileSync(join(root, 'src', 'a.cc'), '#include "a.h"\n')
writeFileSync(join(root, 'src', 'b.cc'), '#include "shared.h"\n')
writeFileSync(header('a.h'), '#include "shared.h"\n')
writeFileSync(header('shared.h'), 'struct S { int a; };\n')
writeFileSync(join(buildDir, manifest), 'include CMakeFiles/rules.ninja\ninclude CMakeFiles/impl.ninja\n')
const windows = (path) => path.replaceAll('/', '\\')
writeFileSync(
  join(buildDir, 'CMakeFiles', 'impl.ninja'),
  `build ${windows(objectA)}: cc ../src/a.cc
build ${windows(objectB)}: cc ../src/b.cc
build bin\\host.dll: link ${windows(objectA)} ${windows(objectB)}
`
)
writeRules('ONE')

/** Builds the project, and gives what ninja printed. */
function build() {
  const r = spawnSync(program, ['-f', manifest], {cwd: buildDir, encoding: 'utf8'})
  assert.equal(r.status, 0, r.stdout + r.stderr)
  return r.stdout
}
const describe = () => JSON.parse(readFileSync(output, 'utf8'))
const hashOf = (path) => createHash('sha256').update(readFileSync(path)).digest('hex')
const hashes = () => Object.fromEntries(['a.h', 'shared.h'].map((name) => [header(name).replaceAll('\\', '/'), hashOf(header(name))]))
/** askManifest, and which tools of ninja it ran. */
function ask(more = {}) {
  const ran = []
  const ninja = ninjaOf(program, buildDir, manifest)
  const answer = askManifest({...ninja, run: (args) => (ran.push(args[0]), ninja.run(args))}, {...question, ...more}, `${output}.manifest`)
  return {...answer, ran}
}
const none = {ran: [], kept: true}
const both = {ran: ['inputs', 'commands'], kept: false}
const how = ({ran, kept}) => ({ran, kept})

build()

test('the description is right with nothing kept, and with the answers kept', () => {
  const first = describe()
  assert.deepEqual(first.headers, hashes())
  assert.deepEqual(first.flags, ['/nologo', '-DONE'])
  assert.deepEqual(how(ask()), none)
  assert.deepEqual(ask().objects, objects)

  rmSync(image)
  build()
  const second = describe()
  assert.notEqual(second.hostBuild, first.hostBuild)
  assert.ok(readFileSync(image).includes(second.hostBuild))
  assert.deepEqual({...second, hostBuild: ''}, {...first, hostBuild: ''})
})

test('ninja is asked again after any change of the manifest', () => {
  const [{atime, mtime}, before] = [statSync(rules), ask().command]
  /* The same size and the same time. */
  writeRules('TWO')
  utimesSync(rules, atime, mtime)
  const changed = ask()
  assert.deepEqual(how(changed), both)
  assert.equal(changed.command, before.replace('-DONE', '-DTWO'))
  assert.deepEqual(how(ask()), none)

  /* Written again with the same contents. */
  writeRules('TWO')
  assert.deepEqual(how(ask()), none)

  /* Another question, for the same file. */
  assert.match(ask({source: 'b.cc'}).command, /b\.cc$/)
  assert.deepEqual(how(ask()), both)
  assert.equal(ask({source: 'missing.cc'}).command, '')

  writeRules('ONE')
  assert.deepEqual(how(ask()), both)
  build()
  assert.deepEqual(describe().flags, ['/nologo', '-DONE'])
})

test('what is kept is not used when it is damaged, or when the manifest has a file it cannot find', () => {
  ask()
  const kept = `${output}.manifest`
  writeFileSync(kept, readFileSync(kept, 'utf8').slice(0, -20))
  assert.deepEqual(how(ask()), both)
  assert.deepEqual(how(ask()), none)

  const main = join(buildDir, manifest)
  const text = readFileSync(main, 'utf8')
  writeFileSync(main, `folder = CMakeFiles\n${text.replace('CMakeFiles/rules', '$folder/rules')}`)
  assert.equal(manifestKey(ninjaOf(program, buildDir, manifest), []), null)
  assert.deepEqual(how(ask()), both)
  assert.deepEqual(how(ask()), both)
  assert.ok(!existsSync(kept))
  writeFileSync(main, text)
})

test('a header edited after a build has its new hash after the next one', () => {
  build()
  appendFileSync(header('shared.h'), '// more\n')
  build()
  assert.deepEqual(describe().headers, hashes())
  assert.deepEqual(how(ask()), none)
})

test('a header edited while the build runs leaves no description', () => {
  writeFileSync(join(buildDir, 'edit'), header('shared.h'))
  appendFileSync(join(root, 'src', 'a.cc'), '// compiled again\n')
  assert.match(build(), /shared\.h changed while host was built/)
  assert.ok(!existsSync(output))
  assert.ok(readFileSync(image).includes('0'.repeat(32)))

  build()
  assert.deepEqual(describe().headers, hashes())
})

test('the log of dependencies is read as ninja reads it', () => {
  const ninja = ninjaOf(program, buildDir, manifest)
  const log = join(buildDir, '.ninja_deps')
  const whole = readFileSync(log)
  const expected = depsFromNinja(ninja, objects)
  const files = (...names) => names.map((name) => join(root, name).replaceAll('\\', '/'))
  assert.deepEqual(expected, new Map([[objectA, files('inc/a.h', 'inc/shared.h')], [objectB, files('inc/shared.h')]]))
  assert.deepEqual(depsFromLog(buildDir, objects), expected)

  /* A record that is being written, of any length, belongs to another object. */
  for (const part of [2, 4, 9]) {
    writeFileSync(log, Buffer.concat([whole, whole.subarray(16, 16 + part)]))
    assert.deepEqual(depsFromLog(buildDir, objects), expected)
  }
  /* The last record cut off: the object has an older one or none, never a wrong one. */
  writeFileSync(log, whole.subarray(0, whole.length - 4))
  assert.equal(depsFromLog(buildDir, objects), null)
  /* Another version, a wrong number of a path, and no log. */
  for (const at of [12, 16 + 4 + whole.readUInt32LE(16) - 4]) {
    const wrong = Buffer.from(whole)
    wrong[at] ^= 1
    writeFileSync(log, wrong)
    assert.equal(depsFromLog(buildDir, objects), null)
  }
  rmSync(log)
  assert.equal(depsFromLog(buildDir, objects), null)
  writeFileSync(log, whole)

  assert.equal(depsFromLog(buildDir, [...objects, 'source/other.obj']), null)
  /* An object that is newer than its record. */
  const time = new Date(Date.now() + 5000)
  utimesSync(join(buildDir, objectB), time, time)
  assert.equal(depsFromLog(buildDir, objects), null)
  assert.throws(() => depsFromNinja(ninja, objects), /no up-to-date dependencies of .*b\.cc\.obj/)
})
