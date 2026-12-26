// Run after a host's image is linked (coredcc_plugin_host in CoredccPluginHost.cmake). Writes the
// build description that buildPlugin needs to compile plugins for this image
// (source/coredcc/bind/ts/plugin_build/description.ts has its fields), and a new build id into
// both. docs/plugins.md, "For a host".
//
// Everything about the build comes from ninja: the image's object files, the headers that each
// of them read, when each was compiled, and the command line of one of them.
//
// Without a description the image has no build id either, and refuses plugins. That is what is
// left, without failing the build, when a header changed while the build ran.
import {createHash, randomBytes} from 'node:crypto'
import {spawnSync} from 'node:child_process'
import {closeSync, openSync, readFileSync, readSync, renameSync, rmSync, statSync, writeFileSync, writeSync} from 'node:fs'
import {basename, dirname, join, relative, resolve} from 'node:path'
import {parseArgs} from 'node:util'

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
const slashes = (path) => path.replaceAll('\\', '/')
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

const manifest = opts.config ? `build-${opts.config}.ninja` : 'build.ninja'
/* -n: the outer ninja is running, and this one must not write its logs. */
function ninja(args) {
  const r = spawnSync(opts.ninja, ['-f', manifest, '-n', '-t', ...args], {cwd: buildDir, encoding: 'utf8', maxBuffer: 1 << 30})
  if (r.error || r.status !== 0) fail(`ninja -t ${args[0]}: ${r.error?.message ?? r.stderr}`)
  return r.stdout
}

const objects = ninja(['inputs', slashes(relative(buildDir, image))])
  .split(/\r?\n/)
  .map(slashes)
  .filter((line) => line.endsWith('.obj'))
if (objects.length === 0) fail('ninja lists no object files for it')

/** For each object, the files it was compiled from. Asked for in parts, since a command line
 * holds 32,767 characters. */
function depsOf(objects) {
  const deps = new Map()
  for (let i = 0; i < objects.length; ) {
    const part = []
    for (let room = 24000; i < objects.length && (part.length === 0 || room > objects[i].length); i++) {
      room -= objects[i].length + 1
      part.push(objects[i])
    }
    let files
    for (const line of ninja(['deps', ...part]).split(/\r?\n/)) {
      const head = /^(.+?): (?:#deps|deps not found)/.exec(line)
      if (head) {
        if (!line.includes('(VALID)')) fail(`ninja has no up-to-date dependencies of ${head[1]}`)
        deps.set(slashes(head[1]), (files = []))
      } else if (line.startsWith('    ')) {
        files.push(slashes(resolve(buildDir, line.trim())))
      }
    }
  }
  return deps
}

/** When each output's command started, in ms since 1970: ninja's log has 100 ns steps since
 * about 2001 there. */
function startTimes() {
  const starts = new Map()
  for (const line of readFileSync(join(buildDir, '.ninja_log'), 'utf8').split('\n')) {
    const [, , time, path] = line.split('\t')
    if (path) starts.set(slashes(path), Number(BigInt(time) / 10000n) + 978296800000)
  }
  return starts
}

/* ---- the headers ---- */

const folders = (process.env.INCLUDE ?? '').split(';').filter(Boolean)
const system = [...folders, dirname(dirname(opts.compiler))].map((dir) => slashes(resolve(dir)).toLowerCase() + '/')
const isSource = (path) => /\.(c|cc|cpp|cxx)$/i.test(path)
const isSystem = (path) => system.some((dir) => path.toLowerCase().startsWith(dir))

const starts = startTimes()
const headers = new Map()
let newer = ''
for (const [object, files] of depsOf(objects)) {
  const started = starts.get(object) ?? statSync(join(buildDir, object)).mtimeMs
  for (const path of files) {
    let header = headers.get(path)
    if (header === undefined) {
      const wanted = !isSource(path) && !isSystem(path)
      header = wanted ? {time: statSync(path).mtimeMs, hash: createHash('sha256').update(readFileSync(path)).digest('hex')} : null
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

const flagsObject = objects.find((o) => o.includes(`/${opts['flags-target']}.dir/`) && o.endsWith(`/${opts['flags-source']}.obj`))
if (!flagsObject) fail(`it has no object of ${opts['flags-source']} in ${opts['flags-target']}`)
/* A compile cache may be in front of the compiler. */
const command = splitCommand(ninja(['commands', '-s', flagsObject]).trim())
const compilerName = basename(opts.compiler).toLowerCase()
const compilerAt = command.findIndex((arg) => basename(slashes(arg)).toLowerCase() === compilerName)
if (compilerAt < 0) fail(`no ${compilerName} in the command of ${flagsObject}`)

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
