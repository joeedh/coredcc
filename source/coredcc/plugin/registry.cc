#include "coredcc/plugin/registry.h"

#include "coredcc/base/kit.h"
#include "coredcc/plugin/image.h"

#include <algorithm>

namespace coredcc {

namespace {

Status error(StatusCode code, const std::string &message)
{
  return Status::error(code, message.c_str());
}

/* `s` with what it is about before it. */
Status about(const std::string &what, const Status &s)
{
  return error(s.code(), what + ": " + s.message());
}

} // namespace

Status PluginRegistry::supported()
{
#if !defined(_WIN32)
  return error(StatusCode::Unsupported, "C++ plugins work only on Windows so far");
#else
  if (!pluginHostBuildId().empty()) {
    return Status();
  }
#if !defined(__clang__)
  const char *why = "it was compiled with MSVC";
#elif !defined(NDEBUG)
  const char *why = "it is a Debug build";
#else
  const char *why = "it was linked without a build description";
#endif
  return error(StatusCode::Unsupported,
               std::string("C++ plugins aren't supported in this build: ") + why +
                   ". They need a host built with clang-cl in RelWithDebInfo that calls "
                   "coredcc_plugin_host in CMake");
#endif
}

PluginRegistry::Slot *PluginRegistry::slotOf(std::string_view id) const
{
  for (const std::unique_ptr<Slot> &slot : slots_) {
    if (slot->plugin.id == id) {
      return slot.get();
    }
  }
  return nullptr;
}

const Plugin *PluginRegistry::find(std::string_view id) const
{
  const Slot *slot = slotOf(id);
  return slot && slot->entry ? &slot->plugin : nullptr;
}

int PluginRegistry::size() const
{
  return int(std::count_if(
      slots_.begin(), slots_.end(), [](const auto &slot) { return slot->entry; }));
}

const Plugin &PluginRegistry::at(int i) const
{
  for (const std::unique_ptr<Slot> &slot : slots_) {
    if (slot->entry && i-- == 0) {
      return slot->plugin;
    }
  }
  CDCC_CHECK(false, "PluginRegistry::at: no such plugin");
  return slots_[0]->plugin;
}

bool PluginRegistry::owns(const Kit *kit, std::string_view id) const
{
  return kit && rt_.kits().ownerOf<CommandRegistry>(id) == kit;
}

Result<const Plugin *> PluginRegistry::load(std::string_view path)
{
  CDCC_TRY(supported());
  CDCC_TRY(rt_.ext<CommandRegistry>().checkIdle("loadPlugin"));
  Result<detail::PluginImage> image = detail::openPluginImage(path, pluginHostBuildId());
  if (!image.ok()) {
    return image.status();
  }
  return add(*image->entry, image->path);
}

/* Everything that `apply` could stumble over. With the kit's scope open, if there is one.
 */
Status PluginRegistry::checkItems(const PluginSetup &setup, const Kit *kit) const
{
  const CommandRegistry &commands = rt_.ext<CommandRegistry>();
  for (const PluginSetup::Item &item : setup.items_) {
    const std::string id = item.def.name().c_str();
    if (owns(kit, id)) {
      CDCC_TRY(commands.checkReplace(item.def));
    } else {
      if (const Kit *other = rt_.kits().ownerOf<CommandRegistry>(id)) {
        return error(StatusCode::AlreadyExists,
                     "command '" + id + "': it belongs to the kit '" +
                         other->name().c_str() + "'");
      }
      CDCC_TRY(commands.checkDef(item.def));
    }
  }
  return Status();
}

/* After checkItems, only a mistake in coredcc can make this fail. */
Status PluginRegistry::apply(PluginSetup &setup, Slot &slot)
{
  KitScope scope(rt_, slot.kit);
  CommandRegistry &commands = rt_.ext<CommandRegistry>();
  std::vector<std::string> now;
  for (PluginSetup::Item &item : setup.items_) {
    const std::string id = item.def.name().c_str();
    const PluginSetup::RegisterFn put = owns(slot.kit, id) ? item.replace : item.add;
    CDCC_TRY(put(rt_, std::move(item.def)).status());
    now.push_back(id);
  }
  for (const std::string &id : slot.plugin.commands) {
    if (std::find(now.begin(), now.end(), id) == now.end() && owns(slot.kit, id)) {
      CDCC_TRY(commands.remove(id));
    }
  }
  slot.plugin.commands = std::move(now);
  return Status();
}

Result<const Plugin *> PluginRegistry::add(const PluginEntry &entry,
                                           std::string_view path)
{
  const std::string id = entry.id;
  const std::string what = "plugin '" + id + "'";
  CommandRegistry &commands = rt_.ext<CommandRegistry>();
  CDCC_TRY(commands.checkIdle("loadPlugin"));
  if (!detail::isPluginId(id)) {
    return error(StatusCode::InvalidArgument,
                 what + ": an id is dotted lower-case parts, each [a-z][a-z0-9_]*");
  }
  Slot *slot = slotOf(id);
  const auto isThere = [&](const std::string &command) {
    return owns(slot->kit, command);
  };
  if (slot && slot->entry == &entry &&
      std::all_of(slot->plugin.commands.begin(), slot->plugin.commands.end(), isThere))
  {
    return static_cast<const Plugin *>(&slot->plugin);
  }

  KitDef kitDef("plugin." + id);
  kitDef.uiName(id).description("A C++ plugin.").registerFn([](Runtime &) {
    return Status();
  });
  if (!slot) {
    if (Status s = rt_.kits().checkDef(kitDef); !s.ok()) {
      return about(what, s);
    }
  }
  PluginSetup setup;
  Status status = entry.setup(setup);
  if (!setup.error_.ok()) {
    status = setup.error_;
  } else if (status.ok() && setup.items_.empty()) {
    status = error(StatusCode::InvalidArgument, "its setup function gave no command");
  }
  if (!status.ok()) {
    return about(what, status);
  }
  {
    /* Without a kit there is no scope to open yet, and the scope of the derived kind
     * keeps strict mode from refusing what the kit will own. */
    KitScope scope(rt_, slot ? slot->kit : nullptr, true);
    status = checkItems(setup, slot ? slot->kit : nullptr);
  }
  if (!status.ok()) {
    return about(what, status);
  }

  if (!slot) {
    Result<const Kit *> kit = rt_.kits().add(std::move(kitDef));
    if (!kit.ok()) {
      return about(what, kit.status());
    }
    slots_.push_back(std::make_unique<Slot>());
    slot = slots_.back().get();
    slot->plugin.id = id;
    slot->kit = *kit;
  }
  if (Status s = apply(setup, *slot); !s.ok()) {
    return about(what, s);
  }
  slot->entry = &entry;
  slot->plugin.path = std::string(path);
  slot->plugin.loads++;
  return static_cast<const Plugin *>(&slot->plugin);
}

Status PluginRegistry::remove(std::string_view id)
{
  Slot *slot = slotOf(id);
  if (!slot || !slot->entry) {
    return error(StatusCode::NotFound,
                 "removePlugin: no plugin '" + std::string(id) + "' is loaded");
  }
  CommandRegistry &commands = rt_.ext<CommandRegistry>();
  CDCC_TRY(commands.checkIdle("removePlugin"));
  KitScope scope(rt_, slot->kit);
  /* Nothing here can fail: `owns` says that the command is registered and this kit's, and
   * the rest is what checkIdle checked. If a mistake in coredcc made it fail all the same,
   * a second call would pass over those that are gone. */
  for (const std::string &command : slot->plugin.commands) {
    if (owns(slot->kit, command)) {
      CDCC_TRY(commands.remove(command));
    }
  }
  slot->plugin.commands.clear();
  slot->plugin.path.clear();
  slot->entry = nullptr;
  return Status();
}

} // namespace coredcc
