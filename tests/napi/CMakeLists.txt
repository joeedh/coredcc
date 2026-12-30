# The N-API addons' tests (retired plan 2026-11-28-p6a-napi-addon). Each carries a label
# that says what it needs, and the gates leave labels out per preset (tools/gate.mjs):
# - napi: Node only;
# - napi-node: also `npm ci` in tests/wasm;
# - napi-nw: NW.js, from `pnpm install` in apps/testapp.
# Registered here, not under source/: an add_test there is dropped (tests/wasm/CMakeLists.txt).
find_program(COREDCC_NODE node)
if(NOT COREDCC_NODE)
  message(FATAL_ERROR "COREDCC_NAPI's tests need node on the PATH")
endif()

# An addon that install refuses (bad_addon.cc).
coredcc_napi_addon(coredcc_napi_bad_test OUTPUT_NAME coredcc_bad SOURCES bad_addon.cc)

add_test(NAME napi_load
  COMMAND "${COREDCC_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/load.mjs"
    --addon $<TARGET_FILE:coredcc_napi>
    --bad-addon $<TARGET_FILE:coredcc_napi_bad_test>
    --gen-exe $<TARGET_FILE:coredcc_gen_ts>
    --out "${CMAKE_CURRENT_BINARY_DIR}/load")
set_tests_properties(napi_load PROPERTIES LABELS napi)

add_test(NAME napi_load_nw
  COMMAND "${COREDCC_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/load_nw.mjs"
    --addon $<TARGET_FILE:coredcc_napi>)
set_tests_properties(napi_load_nw PROPERTIES LABELS napi-nw SKIP_RETURN_CODE 77 TIMEOUT 120 RESOURCE_LOCK coredcc_nw)

# The Node suites of tests/wasm on the test app's addon (tests/wasm/run.mjs); they need
# `npm ci` in tests/wasm.
add_test(NAME spike_napi
  COMMAND "${COREDCC_NODE}" "${PROJECT_SOURCE_DIR}/tests/wasm/run.mjs"
    --addon $<TARGET_FILE:coredcc_testapp_napi>
    --out "${CMAKE_CURRENT_BINARY_DIR}/spike")
set_tests_properties(spike_napi PROPERTIES LABELS napi-node SKIP_RETURN_CODE 77 TIMEOUT 600)
# litestl's TS runtime comes from the litestl this build uses, which may be a host's.
set_property(TEST spike_napi PROPERTY ENVIRONMENT "COREDCC_LITESTL_DIR=${COREDCC_LITESTL_DIR}")

# The NW.js test app on the native backend (TA4, apps/testapp/ctest.mjs). Not beside
# testapp: both build into apps/testapp/dist. Nor beside another NW.js, which has made its start time out.
add_test(NAME testapp_napi
  COMMAND "${COREDCC_NODE}" "${PROJECT_SOURCE_DIR}/apps/testapp/ctest.mjs"
    --addon $<TARGET_FILE:coredcc_testapp_napi>)
set_tests_properties(testapp_napi PROPERTIES LABELS napi-nw SKIP_RETURN_CODE 77 TIMEOUT 600
  RESOURCE_LOCK coredcc_nw PROCESSORS 3)
set_property(TEST testapp_napi PROPERTY ENVIRONMENT "COREDCC_LITESTL_DIR=${COREDCC_LITESTL_DIR}")
