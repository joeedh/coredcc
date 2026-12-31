#include "coredcc/bind/plugin_facades.h"

#include "coredcc/base/json_writer.h"
#include "coredcc/bind/checked.h"
#include "coredcc/bind/detail.h"
#include "coredcc/plugin/registry.h"

#include "litestl/binding/binding.h"
#include "litestl/binding/manager.h"
#include "litestl/util/alloc.h"

#include <string>

namespace coredcc::script {

using detail::failed;
using detail::ok;
using detail::slotGate;

namespace {

void writePlugin(JsonWriter &out, const Plugin &plugin)
{
  out.beginObject();
  out.key("id").string(plugin.id);
  out.key("path").string(plugin.path);
  out.key("commands").beginArray();
  for (const std::string &command : plugin.commands) {
    out.string(command);
  }
  out.endArray();
  out.key("parts").beginArray();
  for (const PluginPartInfo &part : plugin.parts) {
    out.beginObject();
    out.key("name").string(part.name);
    out.key("items").beginArray();
    for (const std::string &item : part.items) {
      out.string(item);
    }
    out.endArray();
    out.endObject();
  }
  out.endArray();
  out.key("loads").integer(plugin.loads);
  out.endObject();
}

} // namespace

StringResult loadPlugin(Context &ctx, const string &path)
{
  if (Status s = slotGate(ctx, "loadPlugin", {}); !s.ok()) {
    return failed<StringResult>(std::move(s));
  }
  Result<const Plugin *> plugin =
      ctx.runtime().ext<PluginRegistry>().load(detail::withoutNul(path));
  if (!plugin.ok()) {
    return failed<StringResult>(plugin.status());
  }
  JsonWriter out;
  writePlugin(out, **plugin);
  return ok<StringResult>(string(out.take().c_str()));
}

Status removePlugin(Context &ctx, const string &id)
{
  CDCC_TRY(slotGate(ctx, "removePlugin", {}));
  return ctx.runtime().ext<PluginRegistry>().remove(detail::withoutNul(id));
}

StringResult pluginList(Context &ctx)
{
  if (Status s = detail::kernelGate(ctx, "plugins"); !s.ok()) {
    return failed<StringResult>(std::move(s));
  }
  const PluginRegistry &plugins = ctx.runtime().ext<PluginRegistry>();
  const Status supported = PluginRegistry::supported();
  JsonWriter out;
  out.beginObject();
  out.key("supported").boolean(supported.ok());
  if (supported.ok()) {
    out.key("hostBuild").string(pluginHostBuildId());
  } else {
    out.key("reason").string(supported.message());
  }
  out.key("plugins").beginArray();
  for (int i = 0; i < plugins.size(); i++) {
    writePlugin(out, plugins.at(i));
  }
  out.endArray();
  out.endObject();
  return ok<StringResult>(string(out.take().c_str()));
}

void addPluginBindings(litestl::binding::BindingManager *mgr)
{
  BIND_FACADE(mgr, "coredcc::loadPlugin", script::loadPlugin, MARGS("ctx", "path"));
  BIND_FACADE(mgr, "coredcc::removePlugin", script::removePlugin, MARGS("ctx", "id"));
  BIND_FACADE(mgr, "coredcc::pluginList", script::pluginList, MARGS("ctx"));
}

} // namespace coredcc::script
