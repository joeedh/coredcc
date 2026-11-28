/**
 * The native backend's loader (TA4, docs/plans/2026-11-28-p6a-napi-addon.md): requires the
 * test app's N-API addon, `coredcc_testapp.node`, and makes it the active binding backend;
 * `methods.ts` adds the same testbus methods over it as over the wasm-st module.
 *
 * Bundled on its own (`dist/backend-native.js`), as `wasm.ts` is; `main.ts` imports it when
 * the launcher passes `--apptest-addon`.
 *
 * A failed `CDCC_CHECK` ends the renderer at once, so nothing is left to report it: the
 * harness sees the CDP socket close. Its message goes to `<--apptest-log>.stderr`, because
 * the renderer's stderr reaches no one.
 */
import * as cdcc from 'coredcc-script'
import * as ta from 'coredcc-gen/testapp/functions'
import type {GpuHooks} from '../overlay/renderer.ts'
import {installMethods, type LoadedBackend, type Register} from './methods.ts'
import type {BackendInfo} from './wasm.ts'

/** Loads the addon at `addonPath` (absolute) and registers the testbus methods. */
export async function install(
  register: Register,
  addonPath: string,
  report: (info: BackendInfo) => void,
  gpu?: GpuHooks,
  logPath?: string
): Promise<BackendInfo> {
  if (!/\.node$/.test(addonPath)) throw new Error(`${addonPath} is not an N-API addon (a .node file)`)
  const addon = (globalThis as any).require(addonPath) as object
  /* Once per page: load() refuses a second module, so reset() only replaces the doc. */
  const backend = cdcc.load(addon, 'TESTAPP_GetManager')
  if (logPath && !ta.redirectStderr(`${logPath}.stderr`)) {
    console.error(`[testapp] could not send the addon's stderr to ${logPath}.stderr`)
  }
  const info: BackendInfo = {backend: 'native', module: addonPath}
  const loaded: LoadedBackend = {
    kind: 'native',
    module: addonPath,
    backend,
    isFatal: () => false /* a fatal error ends the process before anyone can ask */,
    recentStderr: () => [],
  }
  installMethods(register, loaded, (s) => report({...info, ...s}), gpu)
  return info
}
