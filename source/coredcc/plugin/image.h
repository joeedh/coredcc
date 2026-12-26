#pragma once

/** \file
 * Internal: a plugin's compiled file, and getting it into the process.
 */

#include "coredcc/base/status.h"
#include "coredcc/plugin/plugin.h"

#include <string>
#include <string_view>

namespace coredcc::detail {

struct PluginImage {
  const PluginEntry *entry = nullptr;
  /** The file's absolute path. */
  std::string path;
};

/**
 * Loads the plugin file `path` (UTF-8), or finds it if it is loaded already. It stays in
 * the process until that ends: the history's records and coredcc's registries point into
 * it. That is also so when this returns an error after loading it, since its static
 * initializers have run by then and may have given the host pointers into it.
 *
 * Before any of its code runs, the build id in the file `<path>.build` is compared with
 * `hostBuild`. What is checked after that is what a file beside it can't show.
 */
Result<PluginImage> openPluginImage(std::string_view path, const std::string &hostBuild);

} // namespace coredcc::detail
