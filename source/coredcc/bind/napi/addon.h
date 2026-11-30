#pragma once

/** \file
 * The init of a coredcc N-API addon (docs/script-hosts.md, "Node and NW.js"). An addon's
 * module init is one call:
 *
 *   napi_value Init(napi_env env, napi_value exports)
 *   {
 *     return coredcc::script::napi::install(env, exports, coredcc::script::bindings());
 *   }
 *   NAPI_MODULE(my_addon, Init)
 *
 * Build it with `coredcc_napi_addon` (cmake/CoredccNapi.cmake), which adds the
 * delay-load hook that lets one binary load in Node and in NW.js.
 */

#include <node_api.h>

namespace litestl::binding {
struct BindingManager;
}

namespace coredcc::script::napi {

/**
 * Makes `exports` litestl's binding backend over `mgr` (`IBindingBackend`, with
 * `kind: 'napi'`), and installs its foreign host for this thread.
 *
 * Throws into JS, and returns null, when:
 * - the addon already serves another `napi_env`: one per process, on any thread, until
 *   that env is torn down (a `process.dlopen` of the loaded file makes a second env);
 * - a bound signature is one the N-API runtime can't marshal (scan.h);
 * - litestl's own checks of `mgr` fail.
 *
 * Only a successful install claims the env: after a refusal for `mgr`, a second attempt
 * reports the same reason.
 */
napi_value
install(napi_env env, napi_value exports, litestl::binding::BindingManager *mgr);

} // namespace coredcc::script::napi
