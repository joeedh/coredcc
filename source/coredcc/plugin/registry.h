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

/** A part of a loaded plugin (plugin/part.h). */
struct PluginPartInfo {
  /** Its class's name, such as "acme.brushes". */
  std::string name;
  /** The names of what it has. */
  std::vector<std::string> items;
};

/** A plugin that is loaded. */
struct Plugin {
  std::string id;
  /** The file of the version that is loaded, absolute. */
  std::string path;
  /** The ids of its commands, in the order it has them. */
  std::vector<std::string> commands;
  /** What it has besides commands, in the order of its setup function. */
  std::vector<PluginPartInfo> parts;
  /** How many versions of it were put in place, also before a removal. */
  int loads = 0;
};

/**
 * The plugins of one Runtime. A Runtime extension.
 *
 * - **Each plugin is a kit,** `plugin.<id>`, and owns its commands and what its parts
 *   register. The kit stays when the plugin is removed.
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
   * those it no longer has are removed. The same goes for its parts (plugin/part.h). The
   * version that is loaded already is left as it is, unless something of it is gone.
   *
   * Errors, all of which change nothing:
   * - Unsupported (`supported`);
   * - Busy while a command runs, a group or an interactive command is open, or a graph
   *   evaluates, or for a reason of one of the parts;
   * - NotFound without the file or its .build file, and FailedPrecondition if it was
   * built for another build of the host. None of its code has run then;
   * - the setup function's own error, or what is wrong with a command: another kit has
   * its id, its inputs aren't valid, its class doesn't implement Command; or with a
   * part.
   *
   * If registering fails after all of these checks, which takes a mistake in the host,
   * the plugin is removed, its loaded version too.
   */
  Result<const Plugin *> load(std::string_view path);
  /** The part of `load` after the file is in the process, for an entry that is linked
   * into the host. `entry` must live as long as the process. */
  Result<const Plugin *> add(const PluginEntry &entry, std::string_view path);
  /** Removes the commands and parts of the plugin `id`. What the commands did can still
   * be undone. NotFound if it isn't loaded, Busy as for `load`, and what a part says that
   * can't be removed now: then nothing changed. */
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
    /** That version's. */
    detail::PluginParts parts;
  };
  Slot *slotOf(std::string_view id) const;
  PluginPartContext contextOf(const std::string &id, const Slot *slot) const;
  bool isThere(const Slot &slot) const;
  Status checkItems(const PluginSetup &setup, const Slot *slot) const;
  Status apply(PluginSetup &setup, Slot &slot);
  Status put(PluginSetup &setup, Slot &slot);
  Status takeOff(Slot &slot);

  Runtime &rt_;
  std::vector<std::unique_ptr<Slot>> slots_;
};

} // namespace coredcc
