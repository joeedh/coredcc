#pragma once

/** \file
 * The header of a C++ plugin: a few commands that are compiled and loaded while a host
 * runs (docs/plugins.md). A plugin is one .cc file, or a folder of them:
 *
 *     #include "coredcc/plugin/plugin.h"
 *
 *     namespace COREDCC_PLUGIN_NAMESPACE {
 *
 *     struct Poke { ... }; // a Command (command/command.h)
 *
 *     coredcc::Status setup(coredcc::PluginSetup &p)
 *     {
 *       coredcc::CommandDef def("mytools.poke");
 *       def.uiName("Poke");
 *       return p.command<Poke>(std::move(def));
 *     }
 *
 *     } // namespace COREDCC_PLUGIN_NAMESPACE
 *     COREDCC_PLUGIN("mytools", setup)
 *
 * `buildPlugin` (bind/ts/plugin_build) compiles it, and defines COREDCC_PLUGIN_NAMESPACE
 * as another name for each build. coredcc tells C++ types apart by their names, so
 * without that a new version's class would be taken for the old one's.
 */

#include "coredcc/api/context.h"
#include "coredcc/api/resolve.h"
#include "coredcc/base/status.h"
#include "coredcc/command/command.h"
#include "coredcc/command/executor.h"
#include "coredcc/plugin/host_build.h"

#include "litestl/util/alloc.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace coredcc {

class PluginSetup;

/** What a plugin's one exported function, `coredccPlugin`, gives. COREDCC_PLUGIN makes
 * it. */
struct PluginEntry {
  static constexpr uint32_t kVersion = 1;
  uint32_t version = kVersion;
  /** The host that the plugin is linked to, as it knows it (pluginHostKey). */
  const void *host = nullptr;
  /** The build id of the host that the plugin was compiled for. */
  const char *hostBuild = "";
  const char *id = "";
  Status (*setup)(PluginSetup &p) = nullptr;
};
using PluginEntryFn = const PluginEntry *(*)();

namespace detail {

/** Dotted, each part [a-z][a-z0-9_]*, as a kit's id. */
constexpr bool isPluginId(std::string_view id)
{
  bool partStart = true;
  for (const char c : id) {
    const bool lower = c >= 'a' && c <= 'z';
    const bool later = (c >= '0' && c <= '9') || c == '_';
    if (c == '.' ? partStart : !(lower || (later && !partStart))) {
      return false;
    }
    partStart = c == '.';
  }
  return !partStart;
}

/** The function's own signature, which has T's name in it. */
template <class T> constexpr std::string_view signatureWith()
{
#if defined(__clang__) || defined(__GNUC__)
  return __PRETTY_FUNCTION__;
#else
  return __FUNCSIG__;
#endif
}

/** Whether T is in a namespace whose name begins as those that buildPlugin makes. */
template <class T> constexpr bool inPluginNamespace()
{
  const std::string_view name = signatureWith<T>();
  for (const std::string_view before : {"T = ", "With<struct ", "With<class "}) {
    if (const size_t at = name.find(before); at != std::string_view::npos) {
      return name.substr(at + before.size()).starts_with("coredcc_plugin_");
    }
  }
  return false;
}

} // namespace detail

/**
 * What a plugin's setup function gets: it collects what the plugin wants to register. The
 * host checks all of it after the function returned, and registers it if nothing is wrong
 * (PluginRegistry::load). It gives no access to the Runtime on purpose.
 */
class PluginSetup {
public:
  /**
   * A command of the plugin. `Impl` implements Command as for addNativeCommand, and is in
   * COREDCC_PLUGIN_NAMESPACE. An error is also kept: the plugin isn't loaded then, even
   * if the setup function ignores it.
   */
  template <class Impl> Status command(CommandDef def)
  {
    static_assert(
        detail::inPluginNamespace<Impl>(),
        "a plugin's command class has to be in COREDCC_PLUGIN_NAMESPACE, and the "
        "plugin has to be compiled by buildPlugin (docs/plugins.md)");
    const lbt::_StructBase *impl = nullptr;
    {
      litestl::alloc::PermanentGuard guard; /* as registerImpl does */
      impl = Impl::defineBindings();
    }
    return collect(
        Item{std::move(def), impl, &addNativeCommand<Impl>, &replaceNativeCommand<Impl>});
  }

  PluginSetup() = default;
  PluginSetup(const PluginSetup &) = delete;
  PluginSetup &operator=(const PluginSetup &) = delete;

private:
  friend class PluginRegistry;
  using RegisterFn = Result<const CommandDef *> (*)(Runtime &rt, CommandDef def);
  struct Item {
    CommandDef def;
    const lbt::_StructBase *impl;
    RegisterFn add, replace;
  };
  Status collect(Item item);

  std::vector<Item> items_;
  Status error_;
};

} // namespace coredcc

#if defined(_WIN32)
#define COREDCC_PLUGIN_EXPORT __declspec(dllexport)
#else
#define COREDCC_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif
#define COREDCC_PLUGIN_TEXT_(x) #x
#define COREDCC_PLUGIN_TEXT(x) COREDCC_PLUGIN_TEXT_(x)

/**
 * Declares the plugin `ID`, a string literal such as "mytools" or "acme.tools", whose
 * setup function is `SETUP` in COREDCC_PLUGIN_NAMESPACE. Once in a plugin, outside every
 * namespace. buildPlugin reads the id from the compiled file, where it follows
 * "coredcc-plugin-id:".
 */
#define COREDCC_PLUGIN(ID, SETUP)                                                        \
  static_assert(::coredcc::detail::isPluginId(ID),                                       \
                "a plugin's id is dotted lower-case parts, each [a-z][a-z0-9_]*");       \
  extern "C" COREDCC_PLUGIN_EXPORT const ::coredcc::PluginEntry *coredccPlugin()         \
  {                                                                                      \
    static const char marked[] = "coredcc-plugin-id:" ID;                                \
    static const ::coredcc::PluginEntry entry = {                                        \
        ::coredcc::PluginEntry::kVersion,                                                \
        ::coredcc::pluginHostKey(),                                                      \
        COREDCC_PLUGIN_TEXT(COREDCC_PLUGIN_HOST_BUILD),                                  \
        marked + sizeof("coredcc-plugin-id:") - 1,                                       \
        &::COREDCC_PLUGIN_NAMESPACE::SETUP};                                             \
    return &entry;                                                                       \
  }
