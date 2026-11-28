import {gpuState, initGpu, readPixel, renderNow, setRenderer} from './gpu.ts'
import {installLogMirror} from './log.ts'
import {argValue, hasArg, isNw} from './node.ts'
import {installTestbus, registerMethod, setBackendInfo} from './testbus.ts'

installLogMirror()

if (isNw && !hasArg('apptest-headless')) {
  const win = (globalThis as any).nw.Window.get()
  win.show()
  if (hasArg('devtools')) win.showDevTools()
}

/*
 * Each backend is its own bundle (src/backend/wasm.ts, src/backend/native.ts). The
 * launcher passes --apptest-module (wasm-st), --apptest-addon (native), or
 * --apptest-no-backend when the build has none (then TA1's tests skip); any other
 * failure to load is reported, and TA1's tests fail.
 */
async function loadBackend(): Promise<void> {
  const missing = argValue('apptest-no-backend')
  if (missing !== undefined) {
    setBackendInfo({backend: 'none', backendMissing: true, backendError: missing})
    return
  }
  try {
    const gpu = {gpuState, setRenderer, renderNow, readPixel}
    const addonPath = argValue('apptest-addon')
    if (addonPath !== undefined) {
      const backend = await import(new URL('./backend-native.js', import.meta.url).href)
      setBackendInfo(await backend.install(registerMethod, addonPath, setBackendInfo, gpu, argValue('apptest-log')))
      return
    }
    const modulePath = argValue('apptest-module')
    if (!modulePath) throw new Error('no --apptest-module or --apptest-addon given (launch through nwjs/launcher.mjs)')
    const backend = await import(new URL('./backend-wasm.js', import.meta.url).href)
    setBackendInfo(await backend.install(registerMethod, modulePath, setBackendInfo, gpu))
  } catch (err) {
    console.error('[testapp] the coredcc backend failed to load:', err)
    setBackendInfo({backend: 'none', backendError: String(err)})
  }
}

const canvas = document.getElementById('viewport') as HTMLCanvasElement
const gpu = initGpu(canvas).catch((err) => console.error('WebGPU init failed', err))
// Ready only once the adapter report and the backend are final, so info() is never
// half-initialized.
Promise.allSettled([gpu, loadBackend()]).then(() => {
  installTestbus()
  console.log('[testapp] ready')
})
