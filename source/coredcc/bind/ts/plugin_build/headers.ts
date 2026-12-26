/** The headers that a compile read, and their hashes. */
import {createHash} from 'node:crypto'
import {readFile, realpath} from 'node:fs/promises'
import {dirname, resolve} from 'node:path'

import type {BuildDescription} from './description.ts'

export const sha256 = (data: string | Uint8Array) => createHash('sha256').update(data).digest('hex')
export const slashes = (path: string) => path.replaceAll('\\', '/')
/** Paths are compared without case. */
export const pathKey = (path: string) => slashes(resolve(path)).toLowerCase()

/** The hash of a file, or '' if it can't be read. */
export async function hashOf(path: string): Promise<string> {
  try {
    return sha256(await readFile(path))
  } catch {
    return ''
  }
}

/** Header paths with their hashes, sorted by path. */
export type HeaderHashes = [path: string, hash: string][]

/** Whether every header is still what it was. */
export async function unchanged(headers: HeaderHashes): Promise<boolean> {
  const now = await Promise.all(headers.map(([path]) => hashOf(path)))
  return headers.every(([, hash], i) => hash === now[i])
}

/** The files in a dependency file that the compiler wrote, which is a rule for make. */
export function readDependencies(text: string): string[] {
  const rule = text.replace(/\\\r?\n/g, ' ')
  const files = rule.slice(rule.search(/:\s/) + 1)
  return [...files.matchAll(/(?:\\[ #]|\$\$|\S)+/g)].map(([file]) => file.replace(/\\([ #])/g, '$1').replaceAll('$$', '$'))
}

/** The description's headers, for lookups. */
export class HostHeaders {
  readonly description: BuildDescription
  readonly #hashes: Map<string, string>
  readonly #system: string[]

  constructor(description: BuildDescription) {
    this.description = description
    this.#hashes = new Map(Object.entries(description.headers).map(([path, hash]) => [pathKey(path), hash]))
    const folders = (description.environment.INCLUDE ?? '').split(';').filter(Boolean)
    this.#system = [...folders, dirname(dirname(description.compiler.path))].map((dir) => pathKey(dir) + '/')
  }

  /** The compiler's own headers and the system's. The compiler's version covers them. */
  isSystem(path: string) {
    const key = pathKey(path)
    return this.#system.some((dir) => key.startsWith(dir))
  }

  /** The hash that `path` had when the host was built, or undefined if the host's image doesn't
   * have it. A path through a link is followed. */
  async hostHash(path: string): Promise<string | undefined> {
    return this.#hashes.get(pathKey(path)) ?? this.#hashes.get(pathKey(await realpath(path).catch(() => path)))
  }

  /** Of `headers`, those that changed after the host was built. */
  async changedSince(headers: HeaderHashes): Promise<string[]> {
    const host = await Promise.all(headers.map(([path]) => this.hostHash(path)))
    return headers.filter(([, hash], i) => host[i] !== undefined && host[i] !== hash).map(([path]) => path)
  }

  /** All of the host's headers that aren't what they were. */
  async changed(): Promise<string[]> {
    const all = Object.entries(this.description.headers)
    const now = await Promise.all(all.map(([path]) => hashOf(path)))
    return all.filter(([, hash], i) => hash !== now[i]).map(([path]) => path)
  }
}
