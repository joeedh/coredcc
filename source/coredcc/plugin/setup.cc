#include "coredcc/plugin/plugin.h"

namespace coredcc {

namespace {

bool isCoredccs(std::string_view id)
{
  const auto lower = [](char c) {
    return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
  };
  std::string first;
  for (const char c : id.substr(0, id.find('.'))) {
    first += lower(c);
  }
  return first == "core";
}

} // namespace

/* What the def and the class alone can show. PluginRegistry checks the rest. */
Status PluginSetup::collect(Item item)
{
  const std::string id = item.def.name().c_str();
  const auto check = [&]() -> Status {
    const auto error = [&id](StatusCode code, const std::string &why) {
      return Status::error(code, ("command '" + id + "': " + why).c_str());
    };
    if (isCoredccs(id)) {
      return error(StatusCode::InvalidArgument, "ids under 'core.' are coredcc's");
    }
    if (item.def.has(CommandFlags::Interactive)) {
      return error(StatusCode::Unsupported, "a plugin can't have interactive commands");
    }
    for (const Item &other : items_) {
      if (other.def.id() == item.def.id()) {
        return error(StatusCode::AlreadyExists, "the plugin has it twice");
      }
    }
    return detail::checkNativeImpl(item.def, item.impl);
  };
  Status status = check();
  if (status.ok()) {
    items_.push_back(std::move(item));
  } else if (error_.ok()) {
    error_ = status;
  }
  return status;
}

} // namespace coredcc
