#pragma once

/** \file
 * Facades of C++ plugins for scripts (coredcc/plugin/registry.h). TS wraps them as
 * `loadPlugin`, `removePlugin` and `plugins` (ts/plugin.ts). Building a plugin isn't
 * here: ts/plugin_build does it, without the bindings.
 */

#include "coredcc/bind/facades.h"

#include "litestl/util/string.h"

namespace litestl::binding {
struct BindingManager;
}

namespace coredcc::script {

using litestl::util::string;

/** PluginRegistry::load. The plugin as a JSON object: `id`, `path`, `commands` (ids),
 * `parts` (each with its `name` and `items`, the names of what it has) and `loads`. */
StringResult loadPlugin(Context &ctx, const string &path);
/** PluginRegistry::remove. */
Status removePlugin(Context &ctx, const string &id);
/** The loaded plugins, as a JSON object: `supported`, `reason` when that is false,
 * `hostBuild` (the image's build id) when it is true, and `plugins`, each as from
 * loadPlugin. */
StringResult pluginList(Context &ctx);

/** Binds the facades above. Called by addBindings. */
void addPluginBindings(litestl::binding::BindingManager *mgr);

} // namespace coredcc::script
