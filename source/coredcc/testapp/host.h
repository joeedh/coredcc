#pragma once

/** \file
 * The test app's bindings (host.cc), which wasm_entry.cc exports from the WASM module and
 * napi_entry.cc from the N-API addon.
 */

namespace litestl::binding {
struct BindingManager;
}

namespace testapp {

/** coredcc's bindings and the test app's own, built on first use. */
litestl::binding::BindingManager *manager();

} // namespace testapp
