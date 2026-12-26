/** Starting the compiler and the linker: with their own environment, at most four at a time, and
 * ended with everything they started when the build is cancelled. */
import {spawn} from 'node:child_process'
import {writeFile} from 'node:fs/promises'
import {dirname} from 'node:path'

import type {BuildDescription} from './description.ts'

export interface RunResult {
  ok: boolean
  /** Both of the program's streams. */
  output: string
}

const kMost = 4
let free = kMost
const waiting: (() => void)[] = []

/** `work` when fewer than four others run in this process. */
async function limited<T>(work: () => Promise<T>): Promise<T> {
  if (free > 0) free--
  else await new Promise<void>((go) => waiting.push(go))
  try {
    return await work()
  } finally {
    const next = waiting.shift()
    if (next) next()
    else free++
  }
}

/** An argument in a response file, by the rules of Windows' C runtime. */
const quoted = (arg: string) =>
  /^[^\s"]+$/.test(arg) ? arg : `"${arg.replace(/(\\*)"/g, '$1$1\\"').replace(/(\\+)$/, '$1$1')}"`

/* Nothing of the caller's environment that could change a build: CL and _CL_ hold flags. */
function environmentOf(description: BuildDescription): Record<string, string> {
  const env: Record<string, string> = {...description.environment}
  for (const name of ['SystemRoot', 'SystemDrive', 'TEMP', 'TMP', 'ComSpec']) {
    const value = process.env[name]
    if (value) env[name] = value
  }
  const folders = [dirname(description.compiler.path), dirname(description.linker.path)]
  if (env.SystemRoot) folders.push(`${env.SystemRoot}\\System32`)
  env.PATH = folders.join(';')
  return env
}

/* The process and those it started. clang-cl compiles in a second process, now and then. */
function endTree(pid: number): Promise<void> {
  const taskkill = `${process.env.SystemRoot ?? 'C:\\Windows'}\\System32\\taskkill.exe`
  return new Promise((done) => {
    const killer = spawn(taskkill, ['/pid', String(pid), '/T', '/F'], {stdio: 'ignore', windowsHide: true})
    killer.on('error', () => done())
    killer.on('close', () => done())
  })
}

/**
 * Runs a tool of the description in the folder `cwd`, with its arguments in the file `argsFile`,
 * since a command line holds 32,767 characters. Rejects with the signal's reason if that is
 * aborted, once the processes have ended.
 */
export function runTool(
  description: BuildDescription,
  tool: 'compiler' | 'linker',
  args: string[],
  argsFile: string,
  cwd: string,
  signal?: AbortSignal
): Promise<RunResult> {
  return limited(async () => {
    signal?.throwIfAborted()
    await writeFile(argsFile, args.map(quoted).join(' '))
    signal?.throwIfAborted()
    return await new Promise<RunResult>((resolve, reject) => {
      const child = spawn(description[tool].path, [`@${argsFile}`], {
        cwd,
        env: environmentOf(description),
        stdio: ['ignore', 'pipe', 'pipe'],
        windowsHide: true,
      })
      const parts: Buffer[] = []
      const abort = () => {
        if (child.pid !== undefined) void endTree(child.pid).then(() => child.kill())
      }
      signal?.addEventListener('abort', abort, {once: true})
      child.stdout.on('data', (part: Buffer) => parts.push(part))
      child.stderr.on('data', (part: Buffer) => parts.push(part))
      child.on('error', (e) => {
        signal?.removeEventListener('abort', abort)
        reject(new Error(`can't start ${description[tool].path}: ${e.message}`))
      })
      child.on('close', (code) => {
        signal?.removeEventListener('abort', abort)
        if (signal?.aborted) reject(signal.reason)
        else resolve({ok: code === 0, output: Buffer.concat(parts).toString('utf8')})
      })
    })
  })
}
