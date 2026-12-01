# A host project as UberTopo is one: it adds litestl itself, without SYSTEM, then coredcc with
# warnings as errors. The host_litestl_werror test (tests/CMakeLists.txt) builds host_probe.
cmake_minimum_required(VERSION 3.25)
project(coredcc_host_probe C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# The litestl of the build that runs the test; coredcc's own when configured by hand.
if(NOT COREDCC_HOST_LITESTL)
  set(COREDCC_HOST_LITESTL "${CMAKE_CURRENT_SOURCE_DIR}/../../extern/litestl")
endif()
# UberTopo's floating-point flag, on every TU under this directory, coredcc's included.
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  add_compile_options(/fp:precise)
endif()
set(LITESTL_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(COREDCC_NAPI OFF CACHE BOOL "" FORCE)
set(COREDCC_LITESTL_SYSTEM OFF CACHE BOOL "" FORCE)
set(COREDCC_WERROR ON CACHE BOOL "" FORCE)
add_subdirectory("${COREDCC_HOST_LITESTL}" litestl EXCLUDE_FROM_ALL)
add_subdirectory(../.. coredcc EXCLUDE_FROM_ALL)

# The host's own code. Linking it builds coredcc's libraries and the litestl ones under them.
add_executable(host_probe probe.cc)
# coredcc's command macros need the conforming preprocessor of a host's TUs (docs/embedding.md).
target_compile_options(host_probe PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/Zc:preprocessor>)
target_link_libraries(host_probe PRIVATE coredcc_command coredcc_bvh)
