#pragma once

/** \file
 * Which bound signatures litestl's N-API runtime can't marshal. Loading an addon doesn't
 * show it: the runtime finds an unsupported type only when the function is called. So
 * `install` (addon.h) scans every function, method, constructor and interface slot first.
 */

#include "litestl/util/string.h"
#include "litestl/util/vector.h"

namespace litestl::binding {
struct BindingManager;
}

namespace coredcc::script::napi {

/**
 * One line for each parameter or return in `mgr` that the N-API runtime (litestl's
 * `binding/napi/`) can't marshal, naming the function and the type. Empty when all of
 * them cross. The rules follow `napi_runtime.cc` (calls from JS) and `napi_foreign.cc`
 * (calls of interface slots from C++).
 */
litestl::util::Vector<litestl::util::string>
unsupportedSignatures(const litestl::binding::BindingManager &mgr);

} // namespace coredcc::script::napi
