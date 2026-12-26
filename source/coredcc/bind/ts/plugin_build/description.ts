/**
 * The build description of a host: what it takes to compile a plugin that fits the host's
 * image. cmake/plugin_host.mjs writes it after the image is linked.
 */
import {readFile} from 'node:fs/promises'
import {resolve} from 'node:path'

/** A program, and what tells a later version of it apart. */
export interface BuildTool {
  path: string
  size: number
  /** When the file was changed, in ms since 1970. */
  time: number
}

export interface BuildDescription {
  format: 1
  /** The host's name, for messages. */
  name: string
  /** New for each link of the image, which has it too. 32 hex digits. */
  hostBuild: string
  image: string
  importLibrary: string
  compiler: BuildTool
  linker: BuildTool
  /** What the compiler and the linker need of the environment: INCLUDE, LIB, LIBPATH. */
  environment: Record<string, string>
  /** The compiler flags of one of the host's own files. */
  flags: string[]
  includes: {path: string; system: boolean}[]
  /** The SHA-256 of each header that the image was compiled with, by path, without the
   * compiler's and the system's. */
  headers: Record<string, string>
}

/** Reads a description. Throws when there is none, which is so when the host can't load
 * plugins, or when it has another format. */
export async function readBuildDescription(file: string): Promise<BuildDescription> {
  let text: string
  try {
    text = await readFile(resolve(file), 'utf8')
  } catch (e) {
    if ((e as NodeJS.ErrnoException).code !== 'ENOENT') throw e
    throw new Error(`no build description ${file}: this host can't build plugins, or has to be built again`)
  }
  const description = JSON.parse(text) as BuildDescription
  if (description.format !== 1 || !/^[0-9a-f]{32}$/.test(description.hostBuild)) {
    throw new Error(`${file} isn't a build description of format 1`)
  }
  return description
}
