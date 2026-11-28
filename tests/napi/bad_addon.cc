/* An addon whose manager has a signature the N-API runtime can't marshal, for napi_load
 * (load.mjs): install refuses it, and a second require gets the same answer, not "already in
 * use" (bind/napi/addon.h). */
#include "coredcc/bind/napi/addon.h"

#include "litestl/binding/binding.h"
#include "litestl/binding/manager.h"
#include "litestl/util/alloc.h"

#include <cstdint>

namespace {

void bumpByRef(int32_t &v)
{
  v++;
}

litestl::binding::BindingManager *badManager()
{
  static litestl::binding::BindingManager *mgr = nullptr;
  if (!mgr) {
    litestl::alloc::PermanentGuard guard;
    mgr = new litestl::binding::BindingManager();
    BIND_FUNCTION(mgr, "bad::bumpByRef", bumpByRef, MARGS("v"));
  }
  return mgr;
}

napi_value init(napi_env env, napi_value exports)
{
  return coredcc::script::napi::install(env, exports, badManager());
}

} // namespace

NAPI_MODULE(coredcc_bad, init)
