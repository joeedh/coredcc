#pragma once

/** \file
 * Parts: what a C++ plugin can have besides commands (docs/plugins.md, "Parts"). coredcc
 * has none itself. A library of the host offers one, for example nodes of its graphs.
 */

#include "coredcc/base/status.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace coredcc {

class Kit;
class Runtime;

/** The plugin that a part belongs to, as the part's functions get it. */
struct PluginPartContext {
  Runtime &rt;
  /** The plugin's id. */
  std::string plugin;
  /** The kit `plugin.<id>`, whose scope is open and which owns what the plugin
   * registers. Null while a plugin is checked that was never loaded: its kit isn't there
   * yet, and the open scope is one without a kit that strict mode lets through. */
  const Kit *kit = nullptr;

  /**
   * Whether the entry `name` of a registry is this plugin's, so that it is to be replaced
   * and not added. Ask this and not whether the entry is there: with no kit yet, the
   * registries would allow replacing an entry that nobody owns.
   */
  template <class Registry> bool owns(std::string_view name) const
  {
    return owns(std::string_view(Registry::kExtName), name);
  }
  bool owns(std::string_view registry, std::string_view name) const;
  /** AlreadyExists if another kit has the entry, naming that kit; `what` names the entry
   * in the message, as "node 'mytools.fin'". For an entry that nobody owns, the
   * registry's own check says that it is there. */
  template <class Registry>
  Status checkNotOthers(std::string_view name, const std::string &what) const
  {
    return checkNotOthers(std::string_view(Registry::kExtName), name, what);
  }
  Status checkNotOthers(std::string_view registry,
                        std::string_view name,
                        const std::string &what) const;
};

/**
 * One kind of thing that a plugin has besides commands. The class belongs to the library
 * that offers it. PluginSetup::part makes one for each load of a plugin, the setup
 * function fills it through functions of the library, and PluginRegistry calls the rest:
 *
 * - **Loading:** `checkApply` of every part of the new version, and `checkRemove` of the
 *   loaded version's parts that the new one lacks. Only if all of them and the commands
 *   are fine, those parts are removed, the commands are registered, and `apply` runs for
 *   each new part.
 * - **Removing:** `checkRemove` of all parts, then `remove`, the last part first.
 *
 * Nothing runs while a command does, an undo group is open, or a graph evaluates. A part
 * may refuse for reasons of its own, such as Busy, in `checkApply` and `checkRemove`.
 *
 * The class has a name for its parts, dotted and beginning with the library's:
 * `static constexpr const char *kPartName = "acme.brushes"`.
 *
 * A part lives until another version has taken its place or the plugin is removed, and
 * longer only if the plugin stays loaded until the Runtime ends. Then it is destroyed
 * without `remove`, maybe after the registries: its destructor must not use the Runtime.
 * It may keep functions and objects of the plugin, whose code stays in the process.
 */
class PluginPart {
public:
  PluginPart() = default;
  PluginPart(const PluginPart &) = delete;
  PluginPart &operator=(const PluginPart &) = delete;
  virtual ~PluginPart();

  /** The names of what it has, for people and scripts, in the plugin's order. */
  virtual std::vector<std::string> items() const = 0;

  /**
   * Finds everything that could go wrong in `apply`, and changes nothing outside of the
   * part. `loaded` is the part of the version that is loaded, of the same class, or null
   * if that one has no such part or none is loaded. It may be there although its things
   * aren't any more, so ask `cx.owns`. The part can keep what it made here for `apply`.
   */
  virtual Status checkApply(const PluginPartContext &cx, const PluginPart *loaded) = 0;
  /**
   * Registers what the part has, replaces what `loaded` has too, and removes what only
   * `loaded` has. `loaded` is as for `checkApply`, and is destroyed after this.
   *
   * It isn't expected to fail. If it does, the plugin is taken off as a whole: `remove`
   * is called for this part and for `loaded`, however far this came.
   */
  virtual Status apply(const PluginPartContext &cx, const PluginPart *loaded) = 0;

  /** Whether everything the part registered is still registered. If not, loading the same
   * version again puts it back; otherwise that does nothing. */
  virtual bool isThere(const PluginPartContext &cx) const = 0;
  /** What could go wrong in `remove`, which passes over the same things. Changes nothing.
   */
  virtual Status checkRemove(const PluginPartContext &cx) const = 0;
  /** Takes away what the part registered. It passes over what isn't there or isn't the
   * plugin's any more (`cx.owns`). */
  virtual void remove(const PluginPartContext &cx) = 0;
};

namespace detail {

/** A part with its class's name for it, and what tells the class apart from another one
 * with that name. */
struct NamedPluginPart {
  std::string name;
  const void *type = nullptr;
  std::unique_ptr<PluginPart> part;
};
using PluginParts = std::vector<NamedPluginPart>;

/** The part `name`, or null. */
const NamedPluginPart *findPart(const PluginParts &parts, std::string_view name);

} // namespace detail

} // namespace coredcc
