#include "coredcc/plugin/part.h"

#include "coredcc/base/kit.h"
#include "coredcc/base/runtime.h"

namespace coredcc {

PluginPart::~PluginPart() = default;

bool PluginPartContext::owns(std::string_view registry, std::string_view name) const
{
  return kit && rt.kits().ownerOf(registry, name) == kit;
}

Status PluginPartContext::checkNotOthers(std::string_view registry,
                                         std::string_view name,
                                         const std::string &what) const
{
  const Kit *owner = rt.kits().ownerOf(registry, name);
  if (!owner || owner == kit) {
    return Status();
  }
  return Status::error(
      StatusCode::AlreadyExists,
      (what + ": it belongs to the kit '" + owner->name().c_str() + "'").c_str());
}

const detail::NamedPluginPart *detail::findPart(const PluginParts &parts,
                                                std::string_view name)
{
  for (const NamedPluginPart &part : parts) {
    if (part.name == name) {
      return &part;
    }
  }
  return nullptr;
}

} // namespace coredcc
