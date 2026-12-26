// Run after a host's image is linked (coredcc_plugin_host in CoredccPluginHost.cmake). Writes the
// build description that buildPlugin needs to compile plugins for this image
// (source/coredcc/bind/ts/plugin_build/description.ts has its fields), and a new build id into
// both. docs/plugins.md, "For a host".
//
// Everything about the build comes from ninja: the image's object files, the headers that each
// of them read, when each was compiled, and the command line of one of them.
// plugin_host_ninja.mjs gets it, and says what is kept between links.
//
// Without a description the image has no build id either, and refuses plugins. That is what is
// left, without failing the build, when a header changed while the build ran.
import {createHash, randomBytes} from 'node:crypto'
import {closeSync, openSync, readFileSync, readSync, renameSync, rmSync, statSync, writeFileSync, writeSync} from 'node:fs'
import {basename, dirname, join, resolve} from 'node:path'
import {parseArgs} from 'node:util'

import {askManifest, depsFromLog, depsFromNinja, ninjaOf, slashes, startTimes} from './plugin_host_ninja.mjs'

const {values: opts} = parseArgs({
  options: {
    ninja: {type: 'string'},
    'build-dir': {type: 'string'},
    config: {type: 'string'},
    name: {type: 'string'},
    image: {type: 'string'},
    'import-library': {type: 'string'},
    compiler: {type: 'string'},
    linker: {type: 'string'},
    'flags-target': {type: 'string'},
    'flags-source': {type: 'string'},
    'max-exports': {type: 'string'},
    output: {type: 'string'},
  },
})
const buildDir = resolve(opts['build-dir'])
const image = resolve(opts.image)
const output = resolve(opts.output)
const fail = (message) => {
  console.error(`plugin_host: ${opts.name}: ${message}`)
  process.exit(1)
}

rmSync(output, {force: true})

/* ---- the exports ---- */

/** How many names a PE image exports. */
function exportCount(bytes) {
  const pe = bytes.readUInt32LE(0x3c)
  const sections = bytes.readUInt16LE(pe + 6)
  const optional = pe + 24
  const sectionTable = optional + bytes.readUInt16LE(pe + 20)
  const directory = bytes.readUInt32LE(optional + 112) /* PE32+; the first directory is the exports */
  for (let i = 0; directory && i < sections; i++) {
    const at = sectionTable + 40 * i
    const [size, address, , raw] = [8, 12, 16, 20].map((o) => bytes.readUInt32LE(at + o))
    if (directory >= address && directory < address + size) return bytes.readUInt32LE(raw + directory - address + 24)
  }
  return 0
}

const bytes = readFileSync(image)
const exported = exportCount(bytes)
if (exported === 0) fail(`${image} exports nothing, so plugins can't link to it`)
if (exported > Number(opts['max-exports'])) {
  fail(`${image} exports ${exported} symbols. The limit is ${opts['max-exports']}, and a DLL holds 65,535`)
}
const marker = Buffer.from('coredcc-plugin-host:' + '0'.repeat(32), 'latin1')
const markerAt = bytes.indexOf(marker)
if (markerAt < 0) fail(`${image} has no place for a build id: it has to link coredcc_plugin`)
if (bytes.indexOf(marker, markerAt + 1) >= 0) fail(`${image} has coredcc_plugin twice`)

/* ---- what ninja knows ---- */

const ninja = ninjaOf(opts.ninja, buildDir, opts.config ? `build-${opts.config}.ninja` : 'build.ninja')
const asked = {image, target: opts['flags-target'], source: opts['flags-source']}
let objects, commandLine, deps
try {
  ;({objects, command: commandLine} = askManifest(ninja, asked, `${output}.manifest`))
  if (objects.length === 0) fail('ninja lists no object files for it')
  deps = depsFromLog(buildDir, objects) ?? depsFromNinja(ninja, objects)
} catch (e) {
  fail(e.message)
}

/* ---- the headers ---- */

const folders = (process.env.INCLUDE ?? '').split(';').filter(Boolean)
const system = [...folders, dirname(dirname(opts.compiler))].map((dir) => slashes(resolve(dir)).toLowerCase() + '/')
const isSource = (path) => /\.(c|cc|cpp|cxx)$/i.test(path)
const isSystem = (path) => system.some((dir) => path.toLowerCase().startsWith(dir))

/* Read before its time is: an edit in between then makes it newer, and isn't taken for what was
 * compiled. */
function readHeader(path) {
  const hash = createHash('sha256').update(readFileSync(path)).digest('hex')
  return {hash, time: statSync(path).mtimeMs}
}

const starts = startTimes(buildDir)
const headers = new Map()
let newer = ''
for (const [object, files] of deps) {
  const started = starts.get(object) ?? statSync(join(buildDir, object)).mtimeMs
  for (const path of files) {
    let header = headers.get(path)
    if (header === undefined) {
      header = isSource(path) || isSystem(path) ? null : readHeader(path)
      headers.set(path, header)
    }
    if (header && header.time > started) newer = path
  }
}
if (newer) {
  console.log(`plugin_host: ${newer} changed while ${opts.name} was built. Build it again: until then it can't load plugins.`)
  process.exit(0)
}

/* ---- the flags ---- */

/** A command line's arguments, by the rules of Windows' C runtime. */
function splitCommand(line) {
  const args = []
  let arg = null
  let quoted = false
  for (let i = 0; i < line.length; i++) {
    const c = line[i]
    if (c === '\\') {
      let n = 1
      while (line[i + n] === '\\') n++
      const quote = line[i + n] === '"'
      arg = (arg ?? '') + '\\'.repeat(quote ? n >> 1 : n)
      i += n - 1
      if (quote && n % 2) {
        arg += '"'
        i++
      }
    } else if (c === '"') {
      quoted = !quoted
      arg ??= ''
    } else if (!quoted && /\s/.test(c)) {
      if (arg !== null) args.push(arg)
      arg = null
    } else {
      arg = (arg ?? '') + c
    }
  }
  if (arg !== null) args.push(arg)
  return args
}

if (!commandLine) fail(`it has no object of ${asked.source} in ${asked.target}`)
/* A compile cache may be in front of the compiler. */
const command = splitCommand(commandLine)
const compilerName = basename(opts.compiler).toLowerCase()
const compilerAt = command.findIndex((arg) => basename(slashes(arg)).toLowerCase() === compilerName)
if (compilerAt < 0) fail(`no ${compilerName} in the command that compiles ${asked.source}`)

/* What belongs to that one file or to CMake: outputs, dependency files, a precompiled header,
 * and /WX, since a plugin shouldn't fail for an unused parameter. */
const notForPlugins = /^([-/](WX|c|showIncludes|FS|F[a-z].*|Y[cu].*)|-clang:-M.*|-DCMAKE_INTDIR=.*)$/
const flags = []
const includes = []
for (let i = compilerAt + 1; i < command.length && command[i] !== '--'; i++) {
  const include = /^(-I|\/I|-imsvc|\/imsvc|-external:I|\/external:I)(.*)$/.exec(command[i])
  if (include) {
    includes.push({path: slashes(resolve(buildDir, include[2] || command[++i])), system: !/^.I/.test(include[1])})
  } else if (command[i].startsWith('-') || command[i].startsWith('/')) {
    if (!notForPlugins.test(command[i])) flags.push(command[i])
  }
}

/* ---- writing it ---- */

const tool = (path) => ({path: slashes(resolve(path)), size: statSync(path).size, time: Math.floor(statSync(path).mtimeMs)})
const importLibrary = resolve(opts['import-library'])
statSync(importLibrary)
const hostBuild = randomBytes(16).toString('hex')
const description = {
  format: 1,
  name: opts.name,
  hostBuild,
  image: slashes(image),
  importLibrary: slashes(importLibrary),
  compiler: tool(opts.compiler),
  linker: tool(opts.linker),
  environment: Object.fromEntries(['INCLUDE', 'LIB', 'LIBPATH'].map((name) => [name, process.env[name] ?? ''])),
  flags,
  includes,
  headers: Object.fromEntries([...headers].filter(([, h]) => h).map(([path, h]) => [path, h.hash]).sort()),
}

/** Virus scanners open a new image for a moment. */
function openForWriting(path) {
  for (let tries = 0; ; tries++) {
    try {
      return openSync(path, 'r+')
    } catch (e) {
      if (tries === 20) throw e
      Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 100)
    }
  }
}
const file = openForWriting(image)
const idAt = markerAt + marker.length - 32
writeSync(file, Buffer.from(hostBuild, 'latin1'), 0, 32, idAt)
const written = Buffer.alloc(32)
readSync(file, written, 0, 32, idAt)
closeSync(file)
if (written.toString('latin1') !== hostBuild) fail(`can't write the build id into ${image}`)

const temporary = `${output}.${process.pid}.tmp`
writeFileSync(temporary, JSON.stringify(description, null, 1))
renameSync(temporary, output)
console.log(`plugin_host: ${opts.name} can load plugins (${exported} exports, ${Object.keys(description.headers).length} headers)`)
