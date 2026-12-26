/**
 * What a kit adds to the builds of plugins that use it. A kit with headers of its own, such as
 * a mesh library, registers it once for the process.
 */

export interface PluginBuildHandler {
  /** Include folders, besides the host's. */
  includes?: string[]
  /** Macros, by name; `true` for one without a value. */
  definitions?: Record<string, string | true>
  /** Libraries to link, besides the host's import library. */
  libraries?: string[]
  /** Headers for the precompiled header, as they would be written in an #include. */
  headers?: string[]
}

const handlers = new Map<string, PluginBuildHandler>()

/** Registers the handler of the kit `kit`. Returns a function that takes it back. Throws when
 * the kit has one. */
export function addPluginBuildHandler(kit: string, handler: PluginBuildHandler): () => void {
  if (handlers.has(kit)) throw new Error(`addPluginBuildHandler: the kit '${kit}' has a handler`)
  handlers.set(kit, handler)
  return () => {
    if (handlers.get(kit) === handler) handlers.delete(kit)
  }
}

/** The handlers of `kits`, or all of them, put together. */
export function handlersOf(kits?: string[]): Required<PluginBuildHandler> {
  const all: Required<PluginBuildHandler> = {includes: [], definitions: {}, libraries: [], headers: []}
  for (const kit of [...(kits ?? handlers.keys())].sort()) {
    const handler = handlers.get(kit)
    if (!handler) {
      const known = [...handlers.keys()].sort().join(', ')
      throw new Error(`buildPlugin: the kit '${kit}' has no build handler (${known ? `these have: ${known}` : 'no kit has one'})`)
    }
    all.includes.push(...(handler.includes ?? []))
    all.libraries.push(...(handler.libraries ?? []))
    all.headers.push(...(handler.headers ?? []))
    for (const [name, value] of Object.entries(handler.definitions ?? {})) {
      if (name in all.definitions && all.definitions[name] !== value) {
        throw new Error(`buildPlugin: two kits define ${name} differently; the second is '${kit}'`)
      }
      all.definitions[name] = value
    }
  }
  return all
}
