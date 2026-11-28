/* Writes a module's generated TypeScript to <outdir>, with the generator linked into
 * the module: node gen.mjs <module> <outdir> <getManager export>. The module is a node
 * build of a WASM module, or an N-API addon (.node), whose backend generates it (the
 * export name is then unused). Uses litestl's runtime only: coredcc's TS layer imports
 * what this writes. */
import {mkdirSync, writeFileSync} from 'node:fs'
import {createRequire} from 'node:module'
import {dirname, join, resolve} from 'node:path'
import {pathToFileURL} from 'node:url'

import {BindingManager, createWasmHelpers, type IBindingBackend} from '@litestl/typescript-runtime'

const [modulePath, outDir, getManager] = process.argv.slice(2)
if (!getManager) throw new Error('usage: gen.mjs <module.mjs | addon.node> <outdir> <getManager>')

async function generated(): Promise<Iterable<[string, string]>> {
  if (modulePath.endsWith('.node')) {
    /* Resolved against the cwd, as the WASM branch's path is. */
    const addon = createRequire(import.meta.url)(resolve(modulePath)) as IBindingBackend
    return Object.entries(addon.generateTypeScript())
  }
  const create = (await import(pathToFileURL(modulePath).href)).default
  const wasm = createWasmHelpers(await create(), undefined) as any
  const manager = new BindingManager(wasm, wasm[getManager]())
  manager.load()
  return manager.generateTypeScript()
}

for (const [name, body] of await generated()) {
  const file = join(outDir, name)
  mkdirSync(dirname(file), {recursive: true})
  writeFileSync(file, body)
}
