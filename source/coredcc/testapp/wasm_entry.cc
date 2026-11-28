/* The test app's WASM module exports its manager: the TS runtime loads the descriptors
 * through it (source/coredcc/testapp/CMakeLists.txt). */
#include "coredcc/testapp/host.h"

#include <emscripten/emscripten.h>

extern "C" EMSCRIPTEN_KEEPALIVE litestl::binding::BindingManager *TESTAPP_GetManager()
{
  return testapp::manager();
}
