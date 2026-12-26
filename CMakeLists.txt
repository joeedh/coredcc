cmake_minimum_required(VERSION 3.25)
project(coredcc C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(COREDCC_WERROR "Treat warnings in coredcc's own targets as errors" ${PROJECT_IS_TOP_LEVEL})
option(COREDCC_BUILD_TESTS "Build coredcc's tests" ${PROJECT_IS_TOP_LEVEL})

# The native tests link one DLL of coredcc and litestl, not the static libraries: that keeps
# each test's PDB from holding the libraries' debug info again. Hosts keep static linking.
set(_coredcc_shared_default OFF)
if(PROJECT_IS_TOP_LEVEL AND WIN32 AND NOT EMSCRIPTEN AND NOT CMAKE_VERSION VERSION_LESS 3.27)
  set(_coredcc_shared_default ON)
endif()
option(COREDCC_TEST_SHARED "Link the native tests to one shared library (Windows, CMake 3.27)"
  ${_coredcc_shared_default})
if(COREDCC_TEST_SHARED AND (NOT WIN32 OR EMSCRIPTEN OR CMAKE_VERSION VERSION_LESS 3.27))
  message(FATAL_ERROR "COREDCC_TEST_SHARED needs native Windows and CMake 3.27")
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(CoredccHelpers)
include(CoredccPluginHost)

# The N-API addons (coredcc.node and the test app's), in coredcc's own native builds.
set(_coredcc_napi_default OFF)
if(PROJECT_IS_TOP_LEVEL AND NOT EMSCRIPTEN)
  set(_coredcc_napi_default ON)
endif()
option(COREDCC_NAPI "Build the N-API addons (needs node tools/install-node-api.mjs)"
  ${_coredcc_napi_default})
if(COREDCC_NAPI)
  include(CoredccNapi)
endif()
if(PROJECT_IS_TOP_LEVEL AND WIN32 AND NOT EMSCRIPTEN)
  include(CoredccCache)
endif()

# No exceptions and no RTTI, for litestl too, so _HAS_EXCEPTIONS agrees across every
# translation unit (Unreal builds this way). Only when we own the build: a host project
# such as ubertopo decides its own flags.
if(PROJECT_IS_TOP_LEVEL)
  coredcc_disable_exceptions_and_rtti()
endif()

# link.exe's incremental linking fails at random with LNK1235 ("corrupt or invalid COFF symbol
# table") after a rebase changes many files (docs/debugging.md).
if(PROJECT_IS_TOP_LEVEL AND MSVC)
  foreach(_kind EXE SHARED MODULE)
    foreach(_config DEBUG RELWITHDEBINFO)
      string(APPEND CMAKE_${_kind}_LINKER_FLAGS_${_config} " /INCREMENTAL:NO")
    endforeach()
  endforeach()
endif()

# WASM (Emscripten): litestl needs BUILD_WASM and -DWASM in every TU, or its Vector
# layout and MemHead disagree between TUs and platform/wasm.cc isn't built.
if(EMSCRIPTEN)
  set(BUILD_WASM ON CACHE BOOL "" FORCE)
  add_compile_definitions(WASM)
  option(COREDCC_WASM_THREADS "Build with pthreads and shared memory (wasm-mt)" OFF)
  if(COREDCC_WASM_THREADS)
    add_compile_options(-pthread)
    add_link_options(-pthread -sSHARED_MEMORY=1)
  endif()
  # emcc's default stack is 64 KB; litestl's TS runtime patches memory.grow through
  # wasmMemory and HEAPU8.
  add_link_options(-sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=8388608
                   "-sEXPORTED_RUNTIME_METHODS=wasmMemory,HEAPU8")
endif()

# litestl lives in extern/, not source/: it adds its parent directory as an include root,
# and under source/ adding it SYSTEM would silence warnings in coredcc's own headers.
set(_coredcc_host_litestl OFF)
if(TARGET util)
  set(_coredcc_host_litestl ON)
endif()
if(NOT TARGET util)
  set(LITESTL_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  add_subdirectory(extern/litestl EXCLUDE_FROM_ALL SYSTEM)
  # binding.cc's offsetof on descriptor classes is by design (litestl sets this for
  # WASM), and it uses POSIX strdup.
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(binding PRIVATE -Wno-invalid-offsetof -Wno-deprecated-declarations)
  endif()
endif()
# Marks a host-supplied litestl's targets SYSTEM, which is for the host's targets: coredcc's
# own take litestl's headers as system headers either way (coredcc_target_flags).
# A host whose own include root is litestl's parent (ubertopo's source/) turns this off:
# SYSTEM on those targets would hide warnings in every one of the host's headers.
option(COREDCC_LITESTL_SYSTEM "Mark a host-supplied litestl's targets SYSTEM" ON)
if(COREDCC_LITESTL_SYSTEM)
  foreach(_lt util platform math binding binding_napi io lz4)
    if(TARGET ${_lt})
      set_property(TARGET ${_lt} PROPERTY SYSTEM ON)
    endif()
  endforeach()
endif()

# The litestl this build uses, the host's or extern/litestl: the tests that need its sources
# (its TS runtime, tests/host) take it from here.
get_target_property(_coredcc_util_dir util SOURCE_DIR)
cmake_path(GET _coredcc_util_dir PARENT_PATH COREDCC_LITESTL_DIR)

if(COREDCC_NAPI AND NOT TARGET binding_napi)
  message(FATAL_ERROR "COREDCC_NAPI needs litestl's binding_napi, which this litestl didn't configure")
endif()

# MikkTSpace, for computed tangents (scene/geometry_tangents.cc).
add_subdirectory(extern/mikktspace EXCLUDE_FROM_ALL)

add_subdirectory(source/coredcc)

if(COREDCC_TEST_SHARED AND COREDCC_BUILD_TESTS)
  coredcc_define_test_dll()
  coredcc_plugin_host(coredcc_shared FLAGS_FROM coredcc_plugin_objects setup.cc)
endif()

if(COREDCC_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
  if(COREDCC_TEST_SHARED)
    coredcc_check_shared_tests()
  endif()
endif()
