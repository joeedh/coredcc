/* coredcc.node: coredcc's bindings as a Node-API addon, for hosts with no native types of
 * their own. A host that binds its own types builds its own addon the same way
 * (docs/script-hosts.md, "Node and NW.js"). */
#include "coredcc/bind/manager.h"
#include "coredcc/bind/napi/addon.h"

namespace {

napi_value init(napi_env env, napi_value exports)
{
  return coredcc::script::napi::install(env, exports, coredcc::script::bindings());
}

} // namespace

NAPI_MODULE(coredcc, init)
