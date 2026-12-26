/** Compiling a plugin. index.ts exports it. */
import {randomBytes} from 'node:crypto'
import {mkdir, readdir, readFile, rename, rm, stat, writeFile} from 'node:fs/promises'
import {basename, join, resolve} from 'node:path'

import type {BuildDescription} from './description.ts'
import {readDiagnostics, type Diagnostic} from './diagnostics.ts'
import {handlersOf, type PluginBuildHandler} from './handlers.ts'
import {hashOf, HostHeaders, pathKey, readDependencies, sha256, slashes, type HeaderHashes} from './headers.ts'
import {KeptBuilds, type Kept} from './kept.ts'
import {runTool, type RunResult} from './run.ts'

export interface PluginBuildOptions {
  /** The plugin: one source file, or a folder, whose .cc and .cpp files are compiled (not those
   * in folders inside it). */
  path: string
  /** Where builds are kept: one folder for each image of the host, used for nothing else. */
  folder: string
  /** The id the plugin has to have. Any will do without it. */
  id?: string
  /** For work on large data: the host's own optimization, which takes the compiler about twice
   * as long. */
  optimize?: boolean
  /** The kits whose build handlers are used; all that have one, unless given. */
  kits?: string[]
  /** Ends the build with all of its processes. The promise is then rejected with the signal's
   * reason. */
  signal?: AbortSignal
}

export type PluginBuild =
  | {
      ok: true
      /** The file for `loadPlugin`. */
      dll: string
      /** The plugin's id, from its COREDCC_PLUGIN. */
      id: string
      /** Nothing was compiled: this build was there. */
      kept: boolean
      /** Warnings. */
      diagnostics: Diagnostic[]
      /** All that the compiler and the linker printed. */
      output: string
    }
  | {ok: false; diagnostics: Diagnostic[]; output: string}

/* Changes whenever the same inputs would give another file. */
const kBuilderVersion = 1
const kRetries = 3
const kPluginHeader = 'coredcc/plugin/plugin.h'

/** A file that is known before the compiler runs. */
interface Source {
  path: string
  hash: string
}

type Needs = Required<PluginBuildHandler>

/** What a failed step throws inside this file; `buildPlugin` returns it. */
class Refused {
  readonly diagnostics: Diagnostic[]
  readonly output: string
  constructor(diagnostics: Diagnostic[], output = '') {
    this.diagnostics = diagnostics
    this.output = output
  }
}

/** Compiles again when a file changed while the compiler ran. */
class Changed {}

async function sourcesOf(path: string): Promise<Source[]> {
  const info = await stat(path).catch(() => null)
  if (!info) throw new Error(`buildPlugin: no file or folder ${path}`)
  let files = [path]
  if (info.isDirectory()) {
    files = (await readdir(path)).filter((name) => /\.(cc|cpp)$/i.test(name)).sort().map((name) => join(path, name))
    if (files.length === 0) throw new Error(`buildPlugin: no .cc or .cpp file in ${path}`)
  }
  return Promise.all(files.map(async (file) => ({path: file, hash: await hashOf(file)})))
}

/** The arguments that every compile of a plugin has. */
function commonFlags(description: BuildDescription, needs: Needs, optimize: boolean): string[] {
  /* No debug information: it takes time, and nothing reads it. */
  const flags = description.flags.filter((flag) => !/^[-/]Z[7iI]$/.test(flag) && (optimize || !/^[-/]O/.test(flag)))
  if (!optimize) flags.push('/Od')
  for (const {path, system} of description.includes) flags.push(system ? `-imsvc${path}` : `-I${path}`)
  for (const path of needs.includes) flags.push(`-I${resolve(path)}`)
  for (const [name, value] of Object.entries(needs.definitions)) flags.push(value === true ? `-D${name}` : `-D${name}=${value}`)
  flags.push('-clang:-fdiagnostics-absolute-paths', '-clang:-fno-color-diagnostics')
  return flags
}

/** What a build of one plugin works with. */
class Builder {
  readonly description: BuildDescription
  readonly host: HostHeaders
  readonly kept: KeptBuilds
  readonly needs: Needs
  readonly flags: string[]
  readonly signal?: AbortSignal
  /** The request's part that is the same for every plugin. */
  readonly #common: unknown[]

  constructor(description: BuildDescription, options: PluginBuildOptions) {
    this.description = description
    this.host = new HostHeaders(description)
    this.kept = new KeptBuilds(options.folder, description)
    this.needs = handlersOf(options.kits)
    this.flags = commonFlags(description, this.needs, options.optimize ?? false)
    this.signal = options.signal
    this.#common = [kBuilderVersion, description.hostBuild, description.compiler, description.linker, this.flags, this.needs]
  }

  request(sources: Source[]): string {
    return sha256(JSON.stringify([...this.#common, sources]))
  }

  compile(source: string, args: string[], folder: string, name: string): Promise<RunResult> {
    const dependencies = join(folder, `${name}.d`)
    const all = [...this.flags, ...args, '-clang:-MD', `-clang:-MF${dependencies}`, `/Fo${join(folder, name)}.obj`, '-c', '--', source]
    return runTool(this.description, 'compiler', all, join(folder, `${name}.rsp`), folder, this.signal)
  }

  /** The headers that the compile `name` in `folder` read, without `skip` and the system's. One
   * that was written after `started` may have been read before or after that. */
  async headersRead(folder: string, name: string, skip: Set<string>, started: number): Promise<HeaderHashes> {
    const files = readDependencies(await readFile(join(folder, `${name}.d`), 'utf8')).map((file) => slashes(resolve(folder, file)))
    const wanted = [...new Set(files)].filter((file) => !skip.has(pathKey(file)) && !this.host.isSystem(file))
    return Promise.all(
      wanted.map(async (file) => {
        const hash = await hashOf(file)
        const written = await stat(file).then((s) => s.mtimeMs, () => Date.now())
        if (written > started && written <= Date.now()) throw new Changed()
        return [file, hash] as [string, string]
      })
    )
  }

  /** Refuses a build that used a header which isn't what the host was compiled with. */
  async checkHeaders(headers: HeaderHashes) {
    const changed = await this.host.changedSince(headers)
    if (changed.length > 0) throw new Refused(changed.map((file) => this.changedHeader(file, 'error')))
  }

  changedHeader(file: string, severity: 'error' | 'note'): Diagnostic {
    const {name} = this.description
    return {file, severity, text: `this header changed after ${name} was built: build ${name} again first`}
  }

  /** A failed compile. A changed header may be why, so those are named too. */
  async failed(results: RunResult[]): Promise<Refused> {
    const output = results.map((r) => r.output).join('')
    const diagnostics = readDiagnostics(output)
    if (!diagnostics.some((d) => d.severity === 'error')) {
      diagnostics.push({severity: 'error', text: output.trim() || 'the compiler failed and printed nothing'})
    }
    for (const file of await this.host.changed()) diagnostics.push(this.changedHeader(file, 'note'))
    return new Refused(diagnostics, output)
  }
}

/* ---- the precompiled header ---- */

const headerLocks = new Map<string, Promise<void>>()

/** One at a time for each precompiled header in this process: the others then find it. */
async function alone<T>(key: string, signal: AbortSignal | undefined, work: () => Promise<T>): Promise<T> {
  const before = headerLocks.get(key) ?? Promise.resolve()
  let done = () => {}
  const mine = before.then(() => new Promise<void>((go) => (done = go)))
  headerLocks.set(key, mine)
  try {
    await new Promise<void>((go, stop) => {
      const abort = () => stop(signal!.reason)
      if (signal?.aborted) return abort()
      signal?.addEventListener('abort', abort, {once: true})
      void before.then(() => {
        signal?.removeEventListener('abort', abort)
        go()
      })
    })
    return await work()
  } finally {
    void before.then(() => done())
    if (headerLocks.get(key) === mine) headerLocks.delete(key)
  }
}

/** Writes `file` unless it has the text already, by way of `temporary`: another process may do
 * the same. */
async function writeOnce(file: string, text: string, temporary: string) {
  if ((await hashOf(file)) === sha256(text)) return
  await writeFile(temporary, text)
  await rename(temporary, file).catch(async (e) => {
    if ((await hashOf(file)) !== sha256(text)) throw e
  })
}

/** The precompiled header with coredcc's plugin header and those of the build handlers. It is
 * made for the first plugin after each build of the host. */
async function precompiledHeader(builder: Builder): Promise<{text: string; source: string; kept: Kept}> {
  const {kept} = builder
  const request = builder.request([])
  const text = join(kept.root, `pch-${request.slice(0, 24)}.h`)
  const source = join(kept.root, `pch-${request.slice(0, 24)}.cc`)
  return alone(text, builder.signal, async () => {
    const found = await kept.find('pch-', request)
    if (found) return {text, source, kept: found}

    const folder = await kept.temporary()
    try {
      /* The compiler wants to see these two again whenever the header is used, so they aren't in
       * the folder that is renamed. Their names have all that decides their text. */
      const lines = [kPluginHeader, ...builder.needs.headers].map((h) => (/^["<]/.test(h) ? `#include ${h}\n` : `#include "${h}"\n`))
      await writeOnce(text, lines.join(''), join(folder, 'first.h'))
      await writeOnce(source, `/* Compiled with ${basename(text)}. */\n`, join(folder, 'first.cc'))
      /* Headers are compared by their hashes, so a time stamp must not matter. */
      const args = [`/Yc${text}`, `/FI${text}`, `/Fp${join(folder, 'pch.pch')}`, '-Xclang', '-fno-pch-timestamp']
      const started = Date.now()
      const result = await builder.compile(source, args, folder, 'pch')
      if (!result.ok) throw await builder.failed([result])
      const headers = await builder.headersRead(folder, 'pch', new Set([pathKey(source), pathKey(text)]), started)
      await builder.checkHeaders(headers)
      const record = {headers, file: 'pch.pch', id: '', diagnostics: readDiagnostics(result.output), output: result.output}
      return {text, source, kept: await kept.publish('pch-', request, folder, record)}
    } finally {
      await rm(folder, {recursive: true, force: true}).catch(() => {})
    }
  })
}

/* ---- the plugin ---- */

/** The id that COREDCC_PLUGIN put into the file. */
function pluginIdIn(dll: Buffer): string | null {
  const marker = 'coredcc-plugin-id:'
  const at = dll.indexOf(marker, 0, 'latin1')
  if (at < 0) return null
  const start = at + marker.length
  return dll.toString('latin1', start, dll.indexOf(0, start))
}

async function compilePlugin(builder: Builder, sources: Source[], request: string, id?: string): Promise<Kept> {
  const {description, kept} = builder
  const pch = await precompiledHeader(builder)
  const folder = await kept.temporary()
  try {
    /* A plugin's types have other names in each build, as coredcc tells types apart by them. */
    const pluginNamespace = `coredcc_plugin_${randomBytes(6).toString('hex')}`
    const own = [`-DCOREDCC_PLUGIN_NAMESPACE=${pluginNamespace}`, `-DCOREDCC_PLUGIN_HOST_BUILD=${description.hostBuild}`]
    /* The precompiled header doesn't have the two macros, which is what that warning is for. */
    const usePch = ['-Wno-clang-cl-pch', `/Yu${pch.text}`, `/FI${pch.text}`, `/Fp${join(pch.kept.folder, pch.kept.record.file)}`]
    const started = Date.now()
    /* All of them have to end before the folder can be deleted, also when one is cancelled. */
    const ended = await Promise.allSettled(sources.map((source, i) => builder.compile(source.path, [...own, ...usePch], folder, `s${i}`)))
    const results = ended.map((r) => {
      if (r.status === 'rejected') throw r.reason
      return r.value
    })
    if (results.some((r) => /malformed or corrupted precompiled file|precompiled file '.*' (?:is|was)/.test(r.output))) {
      await rm(pch.kept.folder, {recursive: true, force: true})
      throw new Changed()
    }
    if (results.some((r) => !r.ok)) throw await builder.failed(results)

    const skip = new Set([...sources.map((s) => pathKey(s.path)), pathKey(pch.text), pathKey(pch.source), pathKey(join(pch.kept.folder, 'pch.pch'))])
    const headers = new Map(pch.kept.record.headers)
    for (let i = 0; i < sources.length; i++) {
      for (const [path, hash] of await builder.headersRead(folder, `s${i}`, skip, started)) headers.set(path, hash)
    }
    const read: HeaderHashes = [...headers].sort(([a], [b]) => (a < b ? -1 : 1))
    await builder.checkHeaders(read)

    const dll = join(folder, 'plugin.dll')
    const objects = [...sources.map((_, i) => join(folder, `s${i}.obj`)), join(pch.kept.folder, 'pch.obj')]
    const libraries = [description.importLibrary, ...builder.needs.libraries]
    const linkArgs = ['/nologo', '/dll', '/noimplib', '/incremental:no', '/opt:ref', `/out:${dll}`, ...objects, ...libraries]
    const linked = await runTool(description, 'linker', linkArgs, join(folder, 'link.rsp'), folder, builder.signal)
    results.push(linked)
    if (!linked.ok) throw await builder.failed(results)

    const output = results.map((r) => r.output).join('')
    const found = pluginIdIn(await readFile(dll))
    if (found === null) throw new Refused([{severity: 'error', text: 'the plugin has no COREDCC_PLUGIN("id", setup)'}], output)
    if (id !== undefined && id !== found) {
      throw new Refused([{severity: 'error', text: `the plugin's id is '${found}', and '${id}' was asked for`}], output)
    }
    const sourcesNow = await Promise.all(sources.map((source) => hashOf(source.path)))
    if (sources.some((source, i) => source.hash !== sourcesNow[i])) throw new Changed()

    const name = `${found}-${sha256(request + JSON.stringify(read)).slice(0, 24)}.dll`
    await rename(dll, join(folder, name))
    await writeFile(join(folder, `${name}.build`), `coredcc-plugin 1\n${description.hostBuild}\n`)
    for (const file of await readdir(folder)) if (/\.(obj|rsp|d)$/.test(file)) await rm(join(folder, file), {force: true})
    return await kept.publish('', request, folder, {headers: read, file: name, id: found, diagnostics: readDiagnostics(output), output})
  } finally {
    await rm(folder, {recursive: true, force: true}).catch(() => {})
  }
}

/**
 * Compiles the plugin at `options.path` for the host that `description` is of, or finds the
 * build that was kept, whose sources and headers are the same. Throws for wrong options, a
 * missing file or a compiler that can't be started; what is wrong with the plugin is in the
 * result.
 */
export async function buildPlugin(description: BuildDescription, options: PluginBuildOptions): Promise<PluginBuild> {
  if (process.platform !== 'win32') throw new Error('buildPlugin: C++ plugins work only on Windows so far')
  options.signal?.throwIfAborted()
  const builder = new Builder(description, options)
  const path = resolve(options.path)
  await mkdir(builder.kept.root, {recursive: true})
  for (let tries = 1; ; tries++) {
    const sources = await sourcesOf(path)
    /* A library that is named without a folder is the system's, and has no hash. */
    const libraries = await Promise.all(builder.needs.libraries.map(async (path) => ({path, hash: await hashOf(path)})))
    const request = builder.request([...sources, ...libraries])
    let build = await builder.kept.find('', request)
    const wasKept = build !== null
    if (build && options.id !== undefined && options.id !== build.record.id) {
      const text = `the plugin's id is '${build.record.id}', and '${options.id}' was asked for`
      return {ok: false, diagnostics: [{severity: 'error', text}], output: build.record.output}
    }
    if (!build) {
      try {
        build = await compilePlugin(builder, sources, request, options.id)
      } catch (e) {
        if (e instanceof Changed && tries < kRetries) continue
        if (e instanceof Changed) {
          return {ok: false, diagnostics: [{severity: 'error', text: "the plugin's files keep changing while it is compiled"}], output: ''}
        }
        if (e instanceof Refused) return {ok: false, diagnostics: e.diagnostics, output: e.output}
        throw e
      }
      await builder.kept.clean()
    }
    const {folder, record} = build
    return {ok: true, dll: join(folder, record.file), id: record.id, kept: wasKept, diagnostics: record.diagnostics, output: record.output}
  }
}
