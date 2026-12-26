/**
 * The folder where builds are kept. The host names it, one for each of its images.
 *
 *     <folder>/<host build id>/
 *       <request>-<headers>/        a plugin: its DLL, <DLL>.build and record.json
 *       pch-<request>.h, .cc        what a precompiled header is made of
 *       pch-<request>-<headers>/    a precompiled header, and record.json
 *       tmp-<random>/               a build that is running, or was ended
 *
 * `request` is the hash of all that is known before compiling, and `headers` that of the headers
 * that were read. A folder is made complete under a `tmp-` name and then renamed, so another
 * process sees all of it or nothing. If two build the same at once, the first one's stays.
 */
import {randomBytes} from 'node:crypto'
import {mkdir, readdir, readFile, rename, rm, stat, utimes, writeFile} from 'node:fs/promises'
import {join, resolve} from 'node:path'

import type {BuildDescription} from './description.ts'
import type {Diagnostic} from './diagnostics.ts'
import {sha256, unchanged, type HeaderHashes} from './headers.ts'

/** What record.json has. */
export interface KeptRecord {
  headers: HeaderHashes
  /** The file that the folder is for. */
  file: string
  /** The plugin's id; '' for a precompiled header. */
  id: string
  /** Warnings. */
  diagnostics: Diagnostic[]
  output: string
}

export interface Kept {
  folder: string
  record: KeptRecord
}

const kDay = 24 * 3600 * 1000
const kKeepDays = 30
const short = (hash: string) => hash.slice(0, 24)

export class KeptBuilds {
  readonly root: string
  readonly #all: string

  constructor(folder: string, description: BuildDescription) {
    this.#all = resolve(folder)
    this.root = join(this.#all, description.hostBuild)
  }

  /** A new folder for one build. */
  async temporary(): Promise<string> {
    const folder = join(this.root, `tmp-${randomBytes(8).toString('hex')}`)
    await mkdir(folder, {recursive: true})
    return folder
  }

  /** The kept build of `request` whose headers are as they were, if there is one. */
  async find(prefix: string, request: string): Promise<Kept | null> {
    const start = `${prefix}${short(request)}-`
    const names = await readdir(this.root).catch(() => [])
    for (const name of names.filter((n) => n.startsWith(start))) {
      const kept = await this.#read(name)
      if (kept && (await unchanged(kept.record.headers))) {
        await this.#use(kept)
        return kept
      }
    }
    return null
  }

  /** Puts the finished folder `temporary` in place, or takes the one that is there. */
  async publish(prefix: string, request: string, temporary: string, record: KeptRecord): Promise<Kept> {
    await writeFile(join(temporary, 'record.json'), JSON.stringify(record))
    const name = `${prefix}${short(request)}-${short(sha256(JSON.stringify(record.headers)))}`
    const folder = join(this.root, name)
    /* A virus scanner may have the new files open for a moment. */
    for (let tries = 0; ; tries++) {
      try {
        await rename(temporary, folder)
        return {folder, record}
      } catch (e) {
        const other = await this.#read(name)
        if (other) {
          await rm(temporary, {recursive: true, force: true}).catch(() => {})
          return other
        }
        if (tries === 40) throw e
        await new Promise((go) => setTimeout(go, 50))
      }
    }
  }

  async #read(name: string): Promise<Kept | null> {
    const folder = join(this.root, name)
    try {
      const record = JSON.parse(await readFile(join(folder, 'record.json'), 'utf8')) as KeptRecord
      await stat(join(folder, record.file))
      return {folder, record}
    } catch {
      return null
    }
  }

  /* Remembers, to the day, when a build was last used. */
  async #use(kept: Kept) {
    const file = join(kept.folder, 'record.json')
    try {
      if (Date.now() - (await stat(file)).mtimeMs > kDay) await utimes(file, new Date(), new Date())
    } catch {
      /* It only matters for clean. */
    }
  }

  /**
   * Deletes what the class comment calls old: builds for another build of the host, builds not
   * used for 30 days, and what ended builds left. A DLL that some process has loaded can't be
   * deleted, and stays for the next time.
   */
  async clean(): Promise<void> {
    const old: string[] = []
    for (const name of await readdir(this.#all).catch(() => [])) {
      const folder = join(this.#all, name)
      if (/^[0-9a-f]{32}$/.test(name) && folder !== this.root) old.push(folder)
    }
    for (const name of await readdir(this.root).catch(() => [])) {
      const folder = join(this.root, name)
      const temporary = name.startsWith('tmp-')
      if (/\.(h|cc)$/.test(name)) continue
      const used = await stat(temporary ? folder : join(folder, 'record.json')).catch(() => null)
      if (used && Date.now() - used.mtimeMs > (temporary ? 1 : kKeepDays) * kDay) old.push(folder)
    }
    for (const folder of old) {
      /* Renamed first, so that no build is left with some of its files. */
      const gone = join(this.root, `tmp-${randomBytes(8).toString('hex')}`)
      await rename(folder, gone)
        .then(() => rm(gone, {recursive: true, force: true}))
        .catch(() => {})
    }
  }
}
