/**
 * Building C++ plugins (docs/plugins.md): an entry point of its own, because it needs Node's
 * modules, which a browser doesn't have. It needs neither the bindings nor a loaded coredcc, so
 * a host may build in another process than the one that loads.
 *
 *     const description = await readBuildDescription('build/forge.plugin-host.json')
 *     const build = await buildPlugin(description, {path: 'plugins/mytools', folder: 'plugin-builds'})
 *     if (build.ok) loadPlugin(ctx, build.dll)
 *     else console.log(build.diagnostics)
 *
 * Node runs it as it is, since it has only types that can be left out.
 */
export {readBuildDescription, type BuildDescription, type BuildTool} from './description.ts'
export type {Diagnostic} from './diagnostics.ts'
export {addPluginBuildHandler, type PluginBuildHandler} from './handlers.ts'
export {buildPlugin, type PluginBuild, type PluginBuildOptions} from './build.ts'
