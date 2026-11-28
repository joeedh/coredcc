/* The test app as an N-API addon, coredcc_testapp.node (CMakeLists.txt): the same host
 * and bindings as the WASM module, for the Node suites (tests/wasm, spike_napi) and the
 * native backend of the NW.js test app. */
#include "coredcc/bind/napi/addon.h"
#include "coredcc/testapp/host.h"

namespace {

napi_value init(napi_env env, napi_value exports)
{
  return coredcc::script::napi::install(env, exports, testapp::manager());
}

} // namespace

NAPI_MODULE(coredcc_testapp, init)
