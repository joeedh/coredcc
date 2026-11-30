# The UberTopo spike (P6b steps 6 and 7, docs/plans/2026-11-29-p6b-integration-spikes.md):
# UberTopo as the host, coredcc as its library. tools/ubertopo-spike.mjs configures it with
#   -DUT_SPIKE_SOURCE=<the clone at the pin> -DCOREDCC_SOURCE=<this checkout>
# UberTopo's root adds its litestl and its FP flags; coredcc then takes the host's litestl
# (`if(NOT TARGET util)`), which is architecture §3's host layout.
cmake_minimum_required(VERSION 3.25)
project(coredcc_ubertopo_spike C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
enable_testing()

if(NOT UT_SPIKE_SOURCE OR NOT COREDCC_SOURCE)
  message(FATAL_ERROR "set UT_SPIKE_SOURCE and COREDCC_SOURCE (tools/ubertopo-spike.mjs does)")
endif()

# UberTopo: none of its tests, nor litestl's.
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(UT_LITESTL_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${UT_SPIKE_SOURCE}" ubertopo EXCLUDE_FROM_ALL)

# coredcc: its tests can be built by name (a subset runs under UberTopo's flags). Its /WX
# stays off: with COREDCC_LITESTL_SYSTEM off, litestl's header warnings reach it.
set(COREDCC_BUILD_TESTS ON CACHE BOOL "" FORCE)
set(COREDCC_NAPI OFF CACHE BOOL "" FORCE)
# Off unless the tool asks (UT_SPIKE_WERROR), to see what COREDCC_LITESTL_SYSTEM off does to /WX.
option(UT_SPIKE_WERROR "Build coredcc's targets with /WX" OFF)
set(COREDCC_WERROR ${UT_SPIKE_WERROR} CACHE BOOL "" FORCE)
add_subdirectory("${COREDCC_SOURCE}" coredcc EXCLUDE_FROM_ALL)

# The S0 warning probe: a header in the clone's ubertopo/ tree, included from a spike TU.
# It warns where UberTopo's headers aren't system headers (COREDCC_LITESTL_SYSTEM off).
set(UT_SPIKE_PROBE "${UT_SPIKE_SOURCE}/source/ubertopo/coredcc_spike_probe.h")
file(WRITE "${UT_SPIKE_PROBE}"
  "#pragma once\n/* Written by coredcc's UberTopo spike: a warning when not a system header. */\n"
  "inline int coredcc_spike_probe(unsigned a, int b) { int unused_probe; return a < b; }\n")
add_library(ubertopo_spike_probe OBJECT probe.cc)
target_link_libraries(ubertopo_spike_probe PRIVATE ubertopo_topo coredcc_scene)
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  target_compile_options(ubertopo_spike_probe PRIVATE /W4)
else()
  target_compile_options(ubertopo_spike_probe PRIVATE -Wall -Wextra)
endif()

# The adapter (step 7) and its tests.
add_library(ubertopo_spike STATIC adapter.cc)
target_include_directories(ubertopo_spike PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ubertopo_spike PUBLIC ubertopo_topo coredcc_scene coredcc_command)

# The tests use litestl's harness and coredcc's test documents (tests/scene/command_doc.h).
function(ubertopo_spike_test name)
  add_executable(${name} ${name}.cc "${COREDCC_SOURCE}/tests/support/no_dialogs.cc")
  target_link_libraries(${name} PRIVATE ubertopo_spike)
  target_include_directories(${name} PRIVATE "${COREDCC_SOURCE}/tests"
    "${COREDCC_SOURCE}/tests/support")
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES ENVIRONMENT "LITESTL_TEST_NO_BREAK=1")
endfunction()
ubertopo_spike_test(test_ubertopo_spike_link)
ubertopo_spike_test(test_ubertopo_spike_adapter)
