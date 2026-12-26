#include "coredcc/plugin/host_build.h"

#include <string_view>

/* cmake/plugin_host.mjs looks for this text in the linked image and writes the build id
 * over the zeros. Volatile, so that the compiler doesn't read them at compile time. */
extern "C" {
extern const volatile char coredccPluginHostBuild[];
const volatile char coredccPluginHostBuild[] =
    "coredcc-plugin-host:00000000000000000000000000000000";
}

namespace coredcc {

std::string pluginHostBuildId()
{
  constexpr size_t kPrefix = std::string_view("coredcc-plugin-host:").size();
  std::string id;
  for (const volatile char *c = coredccPluginHostBuild + kPrefix; *c != 0; c = c + 1) {
    id += *c;
  }
  return id.find_first_not_of('0') == std::string::npos ? std::string() : id;
}

const void *pluginHostKey()
{
  return const_cast<const char *>(coredccPluginHostBuild);
}

} // namespace coredcc
