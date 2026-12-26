#pragma once

/** \file
 * The C++ plugins of a Runtime: loading, replacing and removing them (docs/plugins.md).
 * Building them is a part of the TypeScript library (bind/ts/plugin_build).
 */

#include "coredcc/base/status.h"
#include "coredcc/plugin/plugin.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace coredcc {

class Kit;

/** A plugin that is loaded. */
struct Plugin {
  std::string id;
  /** The file of the version that is loaded, absolute. */
  std::string path;
  /** The ids of its commands, in the order it has them. */
  std::vector<std::string> commands;
  /** How many versions of it were put in place, also before a removal. */
  int loads = 0;
};

/**
 * The plugins of one Runtime. A Runtime extension.
 *
 * - **Each plugin is a kit,** `plugin.<id>`, and owns its commands. The kit stays when
 * the plugin is removed.
 * - **All or nothing:** a plugin with anything wrong changes nothing, and can be
 * corrected and loaded again.
 * - **Code is never taken out of the process,** so steps of a plugin that was replaced or
 *   removed can still be undone. Each version costs its memory until the process ends.
 */
class PluginRegistry {
public:
  static constexpr const char *kExtName = "coredcc.PluginRegistry";

  explicit PluginRegistry(Runtime *rt) : rt_(*rt)
  {
  }
  PluginRegistry(const PluginRegistry &) = delete;
  PluginRegistry &operator=(const PluginRegistry &) = delete;

  /** Ok if this build of the host can load plugins, else Unsupported with the reason: it
   * needs Windows, and a build description (docs/plugins.md, "For a host"). */
  static Status supported();

  /**
   * Loads the plugin file `path` that buildPlugin made, or puts it in the place of the
   * version that is loaded. Commands that the new version still has are replaced, and
   * those it no longer has are removed. The version that is loaded already is left as it
   * is.
   *
   * Errors, all of which change nothing:
   * - Unsupported (`supported`);
   * - Busy while a command runs, a group or an interactive command is open, or a graph
   *   evaluates;
   * - NotFound without the file or its .build file, and FailedPrecondition if it was
   * built for another build of the host. None of its code has run then;
   * - the setup function's own error, or what is wrong with a command: another kit has
   * its id, its inputs aren't valid, its class doesn't implement Command.
   */
  Result<const Plugin *> load(std::string_view path);
  /** The part of `load` after the file is in the process, for an entry that is linked
   * into the host. `entry` must live as long as the process. */
  Result<const Plugin *> add(const PluginEntry &entry, std::string_view path);
  /** Removes the commands of the plugin `id`. What they did can still be undone. NotFound
   * if it isn't loaded; Busy as for `load`. */
  Status remove(std::string_view id);

  /** The loaded plugins, in the order they were first loaded. */
  int size() const;
  const Plugin &at(int i) const;
  const Plugin *find(std::string_view id) const;

private:
  struct Slot {
    Plugin plugin;
    const Kit *kit = nullptr;
    /** The version that is loaded; null after a removal. */
    const PluginEntry *entry = nullptr;
  };
  Slot *slotOf(std::string_view id) const;
  /* Whether the command `id` is registered, and this kit's. */
  bool owns(const Kit *kit, std::string_view id) const;
  Status checkItems(const PluginSetup &setup, const Kit *kit) const;
  Status apply(PluginSetup &setup, Slot &slot);

  Runtime &rt_;
  std::vector<std::unique_ptr<Slot>> slots_;
};

} // namespace coredcc
