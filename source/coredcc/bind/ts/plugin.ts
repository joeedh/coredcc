/**
 * Loading C++ plugins (bind/plugin_facades.h; docs/plugins.md). A plugin is a few commands, and
 * things that libraries of the host offer, compiled into a file of its own that is loaded while
 * the host runs. Exported by index.ts, whose rules hold here too.
 *
 * `buildPlugin` compiles a plugin. It needs Node, so it is an entry point of its own,
 * plugin_build/index.ts, and nothing here imports it.
 */
import type {Context} from 'coredcc-gen/coredcc/Context'
import * as cd from 'coredcc-gen/coredcc/functions'

import {check, checkCtx, take} from './core.ts'

/** What a plugin has of one kind besides commands (docs/plugins.md, "Parts"). */
export interface PluginPart {
  /** The kind, as the library that offers it calls it: 'acme.brushes'. */
  name: string
  /** The names of the things. */
  items: string[]
}

export interface PluginInfo {
  id: string
  /** The file that is loaded, absolute. */
  path: string
  /** The ids of its commands. */
  commands: string[]
  /** The parts the plugin offers besides commands, in the plugin's order. Empty if it has none. */
  parts: PluginPart[]
  /** How many versions of it were put in place, also before a removal. */
  loads: number
}

export interface PluginList {
  /** Whether this build of the host can load plugins. */
  supported: boolean
  /** Why it can't. */
  reason?: string
  /** The host's build id, if it can. A plugin has to be built for it. */
  hostBuild?: string
  /** In the order they were first loaded. */
  plugins: PluginInfo[]
}

/**
 * Loads the file that `buildPlugin` made, or puts it in the place of the plugin's version that
 * is loaded: commands and parts that both have are replaced, and those that the new one lacks
 * are removed. Steps in the history that used the old version can still be undone.
 *
 * Throws a ScriptError with nothing changed: Unsupported where the host can't load plugins,
 * Busy while a command runs or a group is open, FailedPrecondition when it was built for
 * another build of the host, and otherwise what is wrong with the plugin.
 */
export function loadPlugin(ctx: Context, path: string): PluginInfo {
  checkCtx(ctx)
  return JSON.parse(take(cd.loadPlugin(ctx, path), (json) => json)) as PluginInfo
}

/** Removes the commands and parts of the plugin `id`. What the commands did can still be
 * undone. Throws a ScriptError: NotFound if it isn't loaded, Busy as for `loadPlugin`. */
export function removePlugin(ctx: Context, id: string) {
  checkCtx(ctx)
  check(cd.removePlugin(ctx, id))
}

/** The loaded plugins, and whether the host can load any. */
export function plugins(ctx: Context): PluginList {
  checkCtx(ctx)
  return JSON.parse(take(cd.pluginList(ctx), (json) => json)) as PluginList
}
