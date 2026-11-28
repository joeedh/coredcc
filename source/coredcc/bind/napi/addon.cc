#include "coredcc/bind/napi/addon.h"

#include "coredcc/bind/napi/scan.h"

#include "litestl/binding/manager.h"
#include "litestl/binding/napi/napi_runtime.h"
#include "litestl/util/alloc.h"

#include <atomic>

namespace coredcc::script::napi {

namespace {

/* The env the addon serves. Process-wide on purpose: it guards litestl's process globals
 * (docs/embedding.md), which one env at a time may use, whichever thread it is on. */
std::atomic<napi_env> g_env{nullptr};

constexpr int kMaxListed = 20;

} // namespace

napi_value
install(napi_env env, napi_value exports, litestl::binding::BindingManager *mgr)
{
  /* Before claiming the env: a refused manager must leave the addon free to try again. */
  const litestl::util::Vector<litestl::util::string> issues = unsupportedSignatures(*mgr);
  if (issues.size() > 0) {
    litestl::util::string msg("coredcc: signatures the N-API runtime can't marshal:");
    for (int i = 0; i < int(issues.size()) && i < kMaxListed; i++) {
      msg += "\n  " + issues[i];
    }
    if (int(issues.size()) > kMaxListed) {
      msg += "\n  ...";
    }
    napi_throw_error(env, nullptr, msg.c_str());
    return nullptr;
  }

  napi_env none = nullptr;
  if (!g_env.compare_exchange_strong(none, env)) {
    napi_throw_error(env,
                     nullptr,
                     "coredcc's addon is already in use by another environment (one per "
                     "process; a process.dlopen of the loaded file makes a second)");
    return nullptr;
  }

  /* Never freed: litestl's wrappers and finalizers point at it until the env is gone. */
  litestl::alloc::PermanentGuard guard;
  auto *rt = new litestl::binding::napi::Runtime(env, mgr);
  rt->installExports(exports);
  bool pending = false;
  napi_is_exception_pending(env, &pending);
  if (pending) {
    napi_env mine = env;
    g_env.compare_exchange_strong(mine, nullptr);
    return nullptr;
  }
  /* Only once installed, so once per env: a repeated (fn, arg) pair aborts Node. */
  napi_add_env_cleanup_hook(
      env,
      [](void *arg) {
        napi_env mine = static_cast<napi_env>(arg);
        g_env.compare_exchange_strong(mine, nullptr);
      },
      env);
  return exports;
}

} // namespace coredcc::script::napi
