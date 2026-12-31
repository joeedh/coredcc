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

PluginPartContext PluginRegistry::contextOf(const std::string &id, const Slot *slot) const
{
  return {rt_, id, slot ? slot->kit : nullptr};
}

/* Whether all that the loaded version registered is still registered. */
bool PluginRegistry::isThere(const Slot &slot) const
{
  const PluginPartContext cx = contextOf(slot.plugin.id, &slot);
  for (const std::string &command : slot.plugin.commands) {
    if (!cx.owns<CommandRegistry>(command)) {
      return false;
    }
  }
  return std::all_of(slot.parts.begin(), slot.parts.end(), [&](const auto &part) {
    return part.part->isThere(cx);
  });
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
Status PluginRegistry::checkItems(const PluginSetup &setup, const Slot *slot) const
{
  const CommandRegistry &commands = rt_.ext<CommandRegistry>();
  const PluginPartContext cx = contextOf(setup.id_, slot);
  for (const PluginSetup::Item &item : setup.items_) {
    const std::string id = item.def.name().c_str();
    if (cx.owns<CommandRegistry>(id)) {
      CDCC_TRY(commands.checkReplace(item.def));
    } else {
      CDCC_TRY(cx.checkNotOthers<CommandRegistry>(id, "command '" + id + "'"));
      CDCC_TRY(commands.checkDef(item.def));
    }
  }
  static const detail::PluginParts kNone;
  const detail::PluginParts &loaded = slot ? slot->parts : kNone;
  for (const detail::NamedPluginPart &part : setup.parts_) {
    const detail::NamedPluginPart *before = detail::findPart(loaded, part.name);
    if (before && before->type != part.type) {
      return error(StatusCode::FailedPrecondition,
                   "the loaded version's part '" + part.name +
                       "' is another library's: remove the plugin first");
    }
    CDCC_TRY(part.part->checkApply(cx, before ? before->part.get() : nullptr));
  }
  for (const detail::NamedPluginPart &part : loaded) {
    if (!detail::findPart(setup.parts_, part.name)) {
      CDCC_TRY(part.part->checkRemove(cx));
    }
  }
  return Status();
}

/* Removes the slot's parts and commands. Those that are gone are passed over. */
Status PluginRegistry::takeOff(Slot &slot)
{
  KitScope scope(rt_, slot.kit);
  const PluginPartContext cx = contextOf(slot.plugin.id, &slot);
  Status status;
  for (; !slot.parts.empty(); slot.parts.pop_back()) {
    slot.parts.back().part->remove(cx);
  }
  for (const std::string &command : slot.plugin.commands) {
    if (cx.owns<CommandRegistry>(command)) {
      Status s = rt_.ext<CommandRegistry>().remove(command);
      if (status.ok()) {
        status = std::move(s);
      }
    }
  }
  slot.plugin.commands.clear();
  slot.plugin.parts.clear();
  slot.plugin.path.clear();
  slot.entry = nullptr;
  return status;
}

/* Registers what the setup function gave. Until it is through, the slot has all commands
 * that may be registered, for takeOff. */
Status PluginRegistry::put(PluginSetup &setup, Slot &slot)
{
  CommandRegistry &commands = rt_.ext<CommandRegistry>();
  const PluginPartContext cx = contextOf(slot.plugin.id, &slot);
  /* First, so that what they had is free for the rest. */
  for (int i = int(slot.parts.size()) - 1; i >= 0; i--) {
    if (!detail::findPart(setup.parts_, slot.parts[size_t(i)].name)) {
      slot.parts[size_t(i)].part->remove(cx);
      slot.parts.erase(slot.parts.begin() + i);
    }
  }

  const std::vector<std::string> before = slot.plugin.commands;
  std::vector<std::string> now;
  for (PluginSetup::Item &item : setup.items_) {
    const std::string id = item.def.name().c_str();
    const PluginSetup::RegisterFn fn =
        cx.owns<CommandRegistry>(id) ? item.replace : item.add;
    CDCC_TRY(fn(rt_, std::move(item.def)).status());
    now.push_back(id);
    slot.plugin.commands.push_back(id);
  }
  for (const std::string &id : before) {
    if (std::find(now.begin(), now.end(), id) == now.end() &&
        cx.owns<CommandRegistry>(id))
    {
      CDCC_TRY(commands.remove(id));
    }
  }

  std::vector<PluginPartInfo> infos;
  for (const detail::NamedPluginPart &part : setup.parts_) {
    const detail::NamedPluginPart *loaded = detail::findPart(slot.parts, part.name);
    CDCC_TRY(part.part->apply(cx, loaded ? loaded->part.get() : nullptr));
    infos.push_back({part.name, part.part->items()});
  }
  slot.plugin.commands = std::move(now);
  slot.plugin.parts = std::move(infos);
  slot.parts = std::move(setup.parts_);
  return Status();
}

/* After checkItems, only a mistake in coredcc or in a part's class can make this fail.
 * What is there then is neither version, so both are taken off. */
Status PluginRegistry::apply(PluginSetup &setup, Slot &slot)
{
  KitScope scope(rt_, slot.kit);
  Status status = put(setup, slot);
  if (status.ok()) {
    return status;
  }
  const PluginPartContext cx = contextOf(slot.plugin.id, &slot);
  for (; !setup.parts_.empty(); setup.parts_.pop_back()) {
    setup.parts_.back().part->remove(cx);
  }
  takeOff(slot).ignore();
  return error(status.code(),
               std::string(status.message()) +
                   ". The checks before didn't find this, so the plugin was removed");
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
  if (slot && slot->entry == &entry && isThere(*slot)) {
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
  PluginSetup setup(id);
  Status status = entry.setup(setup);
  if (!setup.error_.ok()) {
    status = setup.error_;
  } else if (status.ok() && setup.items_.empty() &&
             std::all_of(setup.parts_.begin(),
                         setup.parts_.end(),
                         [](const auto &part) { return part.part->items().empty(); }))
  {
    status =
        error(StatusCode::InvalidArgument,
              "its setup function gave no command, and nothing that a library of the "
              "host offers");
  }
  if (!status.ok()) {
    return about(what, status);
  }
  {
    /* Without a kit there is no scope to open yet, and the scope of the derived kind
     * keeps strict mode from refusing what the kit will own. */
    KitScope scope(rt_, slot ? slot->kit : nullptr, true);
    status = checkItems(setup, slot);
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
  {
    KitScope scope(rt_, slot->kit);
    const PluginPartContext cx = contextOf(slot->plugin.id, slot);
    for (const detail::NamedPluginPart &part : slot->parts) {
      if (Status s = part.part->checkRemove(cx); !s.ok()) {
        return about("plugin '" + slot->plugin.id + "'", s);
      }
    }
  }
  return takeOff(*slot);
}

} // namespace coredcc
