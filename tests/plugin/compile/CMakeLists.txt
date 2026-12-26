# Plugins that are compiled and loaded: buildPlugin and the loader, with the tests' shared
# library as the host's image. Needs the image's build description, which
# coredcc_plugin_host writes only with clang-cl, in RelWithDebInfo; elsewhere there is no such
# test. It is run by plain Node, without `npm ci`.
get_property(description TARGET coredcc_shared PROPERTY COREDCC_PLUGIN_HOST_DESCRIPTION)
if(NOT description)
  return()
endif()
# The step that writes it, on a project of its own.
add_test(NAME plugin_host_step CONFIGURATIONS RelWithDebInfo
  COMMAND "${COREDCC_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/plugin_host.test.mjs")
set_tests_properties(plugin_host_step PROPERTIES
  ENVIRONMENT "PLUGIN_NINJA=${CMAKE_MAKE_PROGRAM};PLUGIN_OUT=${CMAKE_CURRENT_BINARY_DIR}/out"
  TIMEOUT 120)

add_executable(test_plugin_host host.cc)
target_link_libraries(test_plugin_host PRIVATE coredcc_shared $<COMPILE_ONLY:coredcc_bind>)
coredcc_target_flags(test_plugin_host)
# Beside the shared library.
set_target_properties(test_plugin_host PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/tests")
_coredcc_test_support(test_plugin_host)

add_test(NAME plugin_build CONFIGURATIONS RelWithDebInfo
  COMMAND "${COREDCC_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/build.test.ts")
set_tests_properties(plugin_build PROPERTIES
  ENVIRONMENT "PLUGIN_DESCRIPTION=${description};PLUGIN_HOST=$<TARGET_FILE:test_plugin_host>;PLUGIN_OUT=${CMAKE_CURRENT_BINARY_DIR}/out;LITESTL_TEST_NO_BREAK=1"
  SKIP_RETURN_CODE 77 TIMEOUT 300 PROCESSORS 2)
