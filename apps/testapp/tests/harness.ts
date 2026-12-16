/**
 * Test harness: launch the app on a throwaway profile, connect over CDP, record logs,
 * and tear down. On failure (or a crash) the profile's crash dumps and the logs are
 * copied to `apps/testapp/test-artifacts/<name>/` before the profile is deleted.
 *
 * Tests import values only from `.mjs` modules here; page modules are `import type` only
 * (Node's type stripping can't load them).
 */
import {spawnSync} from 'node:child_process'
import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import {CdpClient} from '../cdp.mjs'
import {APP_DIR, launch} from '../nwjs/launcher.mjs'
import {crashReportsDir, deleteProfile, gcThrowawayProfiles} from '../nwjs/profile_dir.mjs'

export const ARTIFACTS_ROOT = path.join(APP_DIR, 'test-artifacts')

export interface AppOptions {
  name: string
  headless?: boolean
  webgpu?: 'swiftshader'
  appArgs?: string[]
}

export interface App {
  client: CdpClient
  port: number
  pid: number
  profileDir: string
  artifactsDir: string
  logFile: string
  /** True once the CDP socket closed without close() being called. */
  crashed(): boolean
  exited: Promise<{code: number | null; signal: string | null}>
  /** Quit, wait for exit, keep artifacts if `failed` or crashed, delete the profile. */
  close(opts?: {failed?: boolean}): Promise<void>
}

/** How long NW.js has to exit after `quit` before close() kills it. A clean exit of a Debug
 * build takes well under a second; this is long enough that what it catches is a hang. */
const QUIT_MS = 15_000

/** The processes of the NW.js that runs on `profileDir`, as text: which of them a hang at exit
 * left alive (browser, renderer, GPU) is the first thing to know about it. Windows only. */
function processesOf(profileDir: string): string {
  if (process.platform !== 'win32') return 'not collected on this platform'
  const name = path.basename(profileDir)
  const script =
    `Get-CimInstance Win32_Process -Filter "Name='nw.exe'" | Where-Object { $_.CommandLine -like '*${name}*' } | ` +
    `ForEach-Object { '{0} parent {1} {2}' -f $_.ProcessId, $_.ParentProcessId, $_.CommandLine }`
  const r = spawnSync('powershell', ['-NoProfile', '-Command', script], {encoding: 'utf8', timeout: 20_000})
  return r.status === 0 ? r.stdout : `not collected: ${r.error ?? r.stderr}`
}

let gcDone = false

export async function startApp(opts: AppOptions): Promise<App> {
  if (!gcDone) {
    gcThrowawayProfiles()
    gcDone = true
  }
  const artifactsDir = path.join(ARTIFACTS_ROOT, `${opts.name}-${process.pid}-${Date.now().toString(36)}`)
  const inst = await launch({
    headless: opts.headless ?? true,
    webgpu: opts.webgpu,
    appArgs: opts.appArgs,
    artifactsDir,
  })
  let closing = false
  let crashed = false
  let client: CdpClient
  try {
    client = await CdpClient.connect(inst.port)
    client.on('$close', () => {
      if (!closing) crashed = true
    })
    await client.recordLogs()
    await client.waitReady()
  } catch (err) {
    inst.child.kill()
    await inst.exited
    deleteProfile(inst.profileDir)
    throw err
  }

  const close = async ({failed = false}: {failed?: boolean} = {}) => {
    closing = true
    if (!client.closed) await client.call('quit', [], {timeoutMs: 3000})
    client.close()
    /* NW.js sometimes hangs at exit (docs/debugging.md, "exit code `null` after a clean quit").
     * A killed child exits with code null, which says nothing, so say what was left alive. */
    let hung = ''
    const timer = setTimeout(() => {
      /* Free memory too: one sighting was on a machine that had run out. */
      const gb = (bytes: number) => (bytes / 2 ** 30).toFixed(1)
      hung =
        `free memory: ${gb(os.freemem())} of ${gb(os.totalmem())} GB\n` +
        (processesOf(inst.profileDir) || 'no nw.exe process was found')
      inst.child.kill()
    }, QUIT_MS)
    await inst.exited
    clearTimeout(timer)
    const killed = hung !== ''
    const keep = failed || crashed || killed
    if (keep) {
      fs.mkdirSync(artifactsDir, {recursive: true})
      if (killed) fs.writeFileSync(path.join(artifactsDir, 'quit-timeout.txt'), hung)
      fs.writeFileSync(
        path.join(artifactsDir, 'cdp-log.json'),
        JSON.stringify(client.logs, null, 2),
      )
      const dumps = crashReportsDir(inst.profileDir)
      if (fs.existsSync(dumps)) {
        fs.cpSync(dumps, path.join(artifactsDir, 'crash-reports'), {recursive: true})
      }
    }
    deleteProfile(inst.profileDir)
    /* Windows may hold the folder a moment after NW.js exits, as it does the profile. */
    const again = {maxRetries: 30, retryDelay: 20}
    if (!keep) fs.rmSync(artifactsDir, {recursive: true, force: true, ...again})
    if (killed) {
      console.warn(`NW.js did not exit within ${QUIT_MS / 1000} s of quit, and was killed; see ${artifactsDir}`)
    }
  }

  return {
    client,
    port: inst.port,
    pid: inst.pid!,
    profileDir: inst.profileDir,
    artifactsDir,
    logFile: inst.logFile,
    crashed: () => crashed,
    exited: inst.exited,
    close,
  }
}

/** Unwrap a testbus reply, throwing with the remote error if it failed. */
export function ok<T = any>(reply: {ok: boolean; value?: unknown; error?: any}): T {
  if (!reply.ok) throw new Error(`testbus call failed: ${reply.error?.name}: ${reply.error?.message}`)
  return reply.value as T
}
