#pragma once

/** \file
 * The test app's bindings (host.cc), which wasm_entry.cc exports from the WASM module and
 * napi_entry.cc from the N-API addon.
 */

namespace litestl::binding {
struct BindingManager;
}
namespace coredcc {
class Context;
}

namespace testapp {

/** coredcc's bindings and the test app's own, built on first use. */
litestl::binding::BindingManager *manager();

/** One document of the test app, with its items. Scripts make it through the bindings;
 * a native test (test_optional_inventory) with these. */
class Host;
Host *create();
void destroy(Host *h);
coredcc::Context *context(Host &h);

} // namespace testapp
