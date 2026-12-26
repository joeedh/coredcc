// What plugin_host.mjs asks of ninja, without waiting for ninja where that can be avoided: each
// start of it reads the whole manifest again, 1.5 s for a large host.
//
// - The objects of the image, and one compile command, depend on the manifest alone. They are
//   kept between links under a hash of the manifest's contents.
// - The files that each object read change with every compile. They are read from ninja's log of
//   them, each time. If the log isn't as expected, ninja is asked.
//
// Nothing about a header is kept: plugin_host.mjs reads all of them after each link.
import {createHash} from 'node:crypto'
import {spawnSync} from 'node:child_process'
import {readFileSync, renameSync, rmSync, statSync, writeFileSync} from 'node:fs'
import {join, relative, resolve} from 'node:path'
import {fileURLToPath} from 'node:url'

export const slashes = (path) => path.replaceAll('\\', '/')
const sha256 = (data) => createHash('sha256').update(data).digest('hex')

/** Ninja for one build folder: `run` gives what a tool of it prints, and throws if it fails.
 * -n, because the outer ninja is running and this one must not write its logs. */
export function ninjaOf(program, buildDir, manifest) {
  const run = (args) => {
    const r = spawnSync(program, ['-f', manifest, '-n', '-t', ...args], {cwd: buildDir, encoding: 'utf8', maxBuffer: 1 << 30})
    if (r.error || r.status !== 0) throw new Error(`ninja -t ${args[0]}: ${r.error?.message ?? r.stderr}`)
    return r.stdout
  }
  return {program, buildDir, manifest, run}
}

/* ---- the manifest ---- */

/** A hash of the manifest with every file it includes, of ninja, this script and `question`. Null
 * if an included file can't be found, which happens when a variable is in its name. */
export function manifestKey(ninja, question) {
  const {size, mtimeMs} = statSync(ninja.program)
  const parts = [question, resolve(ninja.program), size, mtimeMs, sha256(readFileSync(fileURLToPath(import.meta.url)))]
  const files = [ninja.manifest]
  try {
    for (const file of files) {
      const bytes = readFileSync(resolve(ninja.buildDir, file))
      parts.push(file, sha256(bytes))
      for (const [, name] of bytes.toString('utf8').matchAll(/^(?:include|subninja) +(.+?) *\r?$/gm)) {
        if (name.includes('$')) return null
        if (!files.includes(name)) files.push(name)
      }
    }
  } catch (e) {
    if (e.code === 'ENOENT') return null
    throw e
  }
  return sha256(JSON.stringify(parts))
}

/** The object files that `image` is linked from, and the command that compiles `source` of
 * `target`, one of them (empty if it isn't). From `keptFile` if the manifest is the same. */
export function askManifest(ninja, {image, target, source}, keptFile) {
  const question = [slashes(relative(ninja.buildDir, image)), target, source]
  const key = manifestKey(ninja, question)
  try {
    const kept = JSON.parse(readFileSync(keptFile, 'utf8'))
    if (key !== null && kept.key === key) return {objects: kept.objects, command: kept.command, kept: true}
  } catch {
    /* None yet, or not whole: ninja is asked. */
  }
  const objects = ninja
    .run(['inputs', question[0]])
    .split(/\r?\n/)
    .map(slashes)
    .filter((line) => line.endsWith('.obj'))
  const object = objects.find((o) => o.includes(`/${target}.dir/`) && o.endsWith(`/${source}.obj`))
  const command = object ? ninja.run(['commands', '-s', object]).trim() : ''
  /* Unless the manifest was written again meanwhile: then these may be another one's answers. */
  if (key !== null && manifestKey(ninja, question) === key) {
    const temporary = `${keptFile}.${process.pid}.tmp`
    writeFileSync(temporary, JSON.stringify({key, objects, command}))
    renameSync(temporary, keptFile)
  } else {
    rmSync(keptFile, {force: true})
  }
  return {objects, command, kept: false}
}

/* ---- the files that objects read ---- */

/** Ninja counts a file's time in 100 ns steps from about 2001. */
const NINJA_EPOCH = 9782968000000000n
export const msOfNinjaTime = (time) => Number((BigInt(time) + NINJA_EPOCH) / 10000n)

/**
 * For each object, the files it was compiled from, from .ninja_deps. Null if this can't tell:
 * another version of the format, a record that makes no sense, or an object that has no record or
 * is newer than its record.
 *
 * The format (ninja's deps_log.h, version 4): a line of text, the version, then records, each
 * after its size. In a record of a path, the path is padded with zeros and followed by the
 * complement of its number, which counts up from 0. In a record of dependencies (the highest bit
 * of the size is set) are the object's number, its time in 8 bytes, and the numbers of the files.
 * An object's last record counts.
 */
export function depsFromLog(buildDir, objects) {
  let bytes
  try {
    bytes = readFileSync(join(buildDir, '.ninja_deps'))
  } catch {
    return null
  }
  const title = '# ninjadeps\n'
  if (bytes.length < 16 || bytes.toString('latin1', 0, 12) !== title || bytes.readUInt32LE(12) !== 4) return null
  const paths = []
  const records = new Map()
  for (let at = 16; at + 4 <= bytes.length; ) {
    const head = bytes.readUInt32LE(at)
    const size = head & 0x7fffffff
    const start = at + 4
    at = start + size
    /* Ninja may be adding a record of another image's object. */
    if (at > bytes.length) break
    if (size % 4 !== 0 || size < 8) return null
    if (head >>> 31) {
      if (size < 12) return null
      records.set(bytes.readUInt32LE(start), {start, end: at})
    } else {
      if (~bytes.readInt32LE(at - 4) !== paths.length) return null
      let end = at - 4
      while (end > start && bytes[end - 1] === 0) end--
      paths.push(bytes.toString('utf8', start, end))
    }
  }

  const numbers = new Map(paths.map((path, number) => [slashes(path), number]))
  const full = []
  const deps = new Map()
  for (const object of objects) {
    const record = records.get(numbers.get(object))
    const file = statSync(join(buildDir, object), {bigint: true, throwIfNoEntry: false})
    if (!record || !file) return null
    if (file.mtimeNs / 100n - NINJA_EPOCH > bytes.readBigInt64LE(record.start + 4)) return null
    const files = []
    for (let at = record.start + 12; at < record.end; at += 4) {
      const number = bytes.readUInt32LE(at)
      if (number >= paths.length) return null
      files.push((full[number] ??= slashes(resolve(buildDir, paths[number]))))
    }
    deps.set(object, files)
  }
  return deps
}

/** The same from ninja itself. Throws if it has none for an object, or old ones. Asked for in
 * parts, since a command line holds 32,767 characters. */
export function depsFromNinja(ninja, objects) {
  const deps = new Map()
  for (let i = 0; i < objects.length; ) {
    const part = []
    for (let room = 24000; i < objects.length && (part.length === 0 || room > objects[i].length); i++) {
      room -= objects[i].length + 1
      part.push(objects[i])
    }
    let files
    for (const line of ninja.run(['deps', ...part]).split(/\r?\n/)) {
      const head = /^(.+?): (?:#deps|deps not found)/.exec(line)
      if (head) {
        if (!line.includes('(VALID)')) throw new Error(`ninja has no up-to-date dependencies of ${head[1]}`)
        deps.set(slashes(head[1]), (files = []))
      } else if (line.startsWith('    ')) {
        files.push(slashes(resolve(ninja.buildDir, line.trim())))
      }
    }
  }
  return deps
}

/** When each output's command started, in ms since 1970. */
export function startTimes(buildDir) {
  const starts = new Map()
  for (const line of readFileSync(join(buildDir, '.ninja_log'), 'utf8').split('\n')) {
    const [, , time, path] = line.split('\t')
    if (path) starts.set(slashes(path), msOfNinjaTime(time))
  }
  return starts
}
