# A host project as UberTopo is one: it adds litestl itself, then coredcc. Configured, never
# built, by the host_litestl_config tests (tests/CMakeLists.txt).
cmake_minimum_required(VERSION 3.25)
project(coredcc_host_probe C CXX)

set(CMAKE_CXX_STANDARD 20)
set(LITESTL_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(COREDCC_NAPI OFF CACHE BOOL "" FORCE)
add_subdirectory(../../extern/litestl litestl EXCLUDE_FROM_ALL)
add_subdirectory(../.. coredcc EXCLUDE_FROM_ALL)
