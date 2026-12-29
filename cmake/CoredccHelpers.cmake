# Shared CMake helpers for coredcc targets and tests.

# Turn off C++ exceptions and RTTI for everything configured after this call (directory
# scope), stripping the defaults CMake puts in CMAKE_CXX_FLAGS first.
macro(coredcc_disable_exceptions_and_rtti)
  if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    string(REGEX REPLACE "/EHsc|/EHs|/GR( |$)" " " CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/GR-> $<$<COMPILE_LANGUAGE:CXX>:/EHs-c->)
    add_compile_definitions(_HAS_EXCEPTIONS=0)
  else()
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions> $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>)
  endif()
endmacro()

# litestl's include roots become system include directories of `target` alone. A host may
# have added litestl without SYSTEM (ubertopo's layout), and its headers warn at /W4.
function(_coredcc_litestl_system_includes target)
  set(_dirs)
  foreach(_lt util platform math binding binding_napi io lz4)
    if(TARGET ${_lt})
      get_target_property(_inc ${_lt} INTERFACE_INCLUDE_DIRECTORIES)
      if(_inc)
        list(APPEND _dirs ${_inc})
      endif()
    endif()
  endforeach()
  list(REMOVE_DUPLICATES _dirs)
  if(_dirs)
    target_include_directories(${target} SYSTEM PRIVATE ${_dirs})
  endif()
endfunction()

# Warning and conformance flags for coredcc's own targets (never litestl's).
function(coredcc_target_flags target)
  _coredcc_litestl_system_includes(${target})
  if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    target_compile_options(${target} PRIVATE /W4 /utf-8)
    if(COREDCC_WERROR)
      target_compile_options(${target} PRIVATE /WX)
    endif()
    # clang-cl rejects /Zc:preprocessor as an unused argument.
    target_compile_options(${target} PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/Zc:preprocessor>)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra)
    if(COREDCC_WERROR)
      target_compile_options(${target} PRIVATE -Werror)
    endif()
  endif()
endfunction()

# coredcc_library(name [STATIC_ONLY] SOURCES... [DEPS targets...] [PRIVATE_DEPS targets...])
# With COREDCC_TEST_SHARED, the sources are compiled once into the object library
# <name>_objects. The static library <name> (for hosts, tools and benchmarks) and the tests'
# shared library (coredcc_define_test_dll) both take those objects. STATIC_ONLY keeps a
# library out of the shared one (the N-API runtime, which needs node's symbols).
function(coredcc_library name)
  cmake_parse_arguments(ARG "STATIC_ONLY" "" "SOURCES;DEPS;PRIVATE_DEPS" ${ARGN})
  if(NOT COREDCC_TEST_SHARED OR ARG_STATIC_ONLY)
    add_library(${name} STATIC ${ARG_SOURCES})
    target_include_directories(${name} PUBLIC "${PROJECT_SOURCE_DIR}/source")
    target_link_libraries(${name} PUBLIC ${ARG_DEPS} PRIVATE ${ARG_PRIVATE_DEPS})
    coredcc_target_flags(${name})
    return()
  endif()

  set(objects ${name}_objects)
  add_library(${objects} OBJECT ${ARG_SOURCES})
  target_include_directories(${objects} PUBLIC "${PROJECT_SOURCE_DIR}/source")
  foreach(dep ${ARG_DEPS} ${ARG_PRIVATE_DEPS})
    target_link_libraries(${objects} PRIVATE $<COMPILE_ONLY:${dep}>)
  endforeach()
  coredcc_target_flags(${objects})

  add_library(${name} STATIC $<TARGET_OBJECTS:${objects}>)
  set_target_properties(${name} PROPERTIES LINKER_LANGUAGE CXX COREDCC_OBJECTS ${objects})
  target_include_directories(${name} PUBLIC "${PROJECT_SOURCE_DIR}/source")
  target_link_libraries(${name} PUBLIC ${ARG_DEPS} PRIVATE ${ARG_PRIVATE_DEPS})
  set_property(GLOBAL APPEND PROPERTY COREDCC_SHARED_OBJECTS ${objects})
  set_property(GLOBAL APPEND PROPERTY COREDCC_SHARED_PRIVATE_DEPS ${ARG_PRIVATE_DEPS})
  set_property(GLOBAL APPEND PROPERTY COREDCC_SHARED_LIBRARIES ${name})
endfunction()

# The litestl libraries in the tests' shared library, whose sources go into it.
set(COREDCC_LITESTL_IN_DLL util platform math binding binding_generators io litestl_path)

# The one shared library the tests link (COREDCC_TEST_SHARED): every coredcc library's
# objects, and litestl's compiled again here with litestl's own flags. Call it once, after
# litestl and source/coredcc, before the tests. Exports everything (Windows only).
function(coredcc_define_test_dll)
  set(litestl_sources)
  foreach(lt ${COREDCC_LITESTL_IN_DLL})
    get_target_property(files ${lt} SOURCES)
    get_target_property(dir ${lt} SOURCE_DIR)
    foreach(file ${files})
      if(file MATCHES "\\.cc$")
        cmake_path(ABSOLUTE_PATH file BASE_DIRECTORY "${dir}" NORMALIZE OUTPUT_VARIABLE abs)
        list(APPEND litestl_sources "${abs}")
      endif()
    endforeach()
  endforeach()
  add_library(coredcc_litestl_objects OBJECT ${litestl_sources})
  foreach(lt ${COREDCC_LITESTL_IN_DLL} lz4)
    target_link_libraries(coredcc_litestl_objects PRIVATE $<COMPILE_ONLY:${lt}>)
  endforeach()
  # What the litestl directory sets on its own targets (litestl/CMakeLists.txt, binding/).
  target_compile_options(coredcc_litestl_objects PRIVATE
    $<$<COMPILE_LANG_AND_ID:CXX,Clang>:-fno-delayed-template-parsing>)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(coredcc_litestl_objects PRIVATE
      -Wno-invalid-offsetof -Wno-deprecated-declarations)
  endif()
  # lz4 is C, and the C++ flags above would not suit it.
  get_target_property(lz4_files lz4 SOURCES)
  get_target_property(lz4_dir lz4 SOURCE_DIR)
  set(lz4_sources)
  foreach(file ${lz4_files})
    cmake_path(ABSOLUTE_PATH file BASE_DIRECTORY "${lz4_dir}" NORMALIZE OUTPUT_VARIABLE abs)
    list(APPEND lz4_sources "${abs}")
  endforeach()
  add_library(coredcc_lz4_objects OBJECT ${lz4_sources})
  target_link_libraries(coredcc_lz4_objects PRIVATE $<COMPILE_ONLY:lz4>)

  get_property(objects GLOBAL PROPERTY COREDCC_SHARED_OBJECTS)
  set(sources)
  foreach(object ${objects} coredcc_litestl_objects coredcc_lz4_objects)
    list(APPEND sources $<TARGET_OBJECTS:${object}>)
  endforeach()
  add_library(coredcc_shared SHARED EXCLUDE_FROM_ALL ${sources})
  set_target_properties(coredcc_shared PROPERTIES
    LINKER_LANGUAGE CXX
    WINDOWS_EXPORT_ALL_SYMBOLS ON
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/tests")
  get_property(private_deps GLOBAL PROPERTY COREDCC_SHARED_PRIVATE_DEPS)
  list(REMOVE_DUPLICATES private_deps)
  if(private_deps)
    target_link_libraries(coredcc_shared PRIVATE ${private_deps})
  endif()
  # Well under the 65,535 a DLL holds, so that this speaks before the linker does.
  add_custom_command(TARGET coredcc_shared POST_BUILD VERBATIM
    COMMAND "${CMAKE_COMMAND}"
      "-DDEF=${PROJECT_BINARY_DIR}/CMakeFiles/coredcc_shared.dir/$<CONFIG>/exports.def"
      -DLIMIT=55000 -P "${PROJECT_SOURCE_DIR}/cmake/CoredccExportCount.cmake")
endfunction()

# Configure fails when a shared test links a static coredcc or litestl library: it would
# have a second copy of the allocator, the registries and the leak tracker.
function(_coredcc_check_shared_closure test)
  get_property(statics GLOBAL PROPERTY COREDCC_SHARED_LIBRARIES)
  list(APPEND statics ${COREDCC_LITESTL_IN_DLL} lz4)
  set(todo ${test})
  set(seen)
  while(todo)
    list(POP_FRONT todo item)
    if(item MATCHES "^\\$<LINK_ONLY:(.*)>$")
      set(item "${CMAKE_MATCH_1}")
    endif()
    if(NOT TARGET ${item} OR item IN_LIST seen OR item STREQUAL "coredcc_shared")
      continue()
    endif()
    list(APPEND seen ${item})
    if(NOT item STREQUAL test AND item IN_LIST statics)
      message(FATAL_ERROR "${test} is linked to the shared library, and also to the static "
        "library ${item}. Give it COMPILE_ONLY access through coredcc_test's DEPS, or STATIC.")
    endif()
    if(item STREQUAL test)
      get_target_property(next ${item} LINK_LIBRARIES)
    else()
      get_target_property(next ${item} INTERFACE_LINK_LIBRARIES)
    endif()
    if(next)
      list(APPEND todo ${next})
    endif()
  endwhile()
endfunction()

# Call after the last coredcc_test.
function(coredcc_check_shared_tests)
  get_property(tests GLOBAL PROPERTY COREDCC_SHARED_TESTS)
  foreach(test ${tests})
    _coredcc_check_shared_closure(${test})
  endforeach()
endfunction()

# Test support: tests/support (fuzz.h, and a stub for the dtl header litestl's harness
# used to include). Tests include the harness itself as "litestl/tests/test_util.h",
# through the parent of litestl, which litestl's targets put on the include path.
function(_coredcc_test_support target)
  target_include_directories(${target} SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
  # A failed assert or abort() exits instead of opening a dialog (tests/support/no_dialogs.cc).
  if(WIN32)
    target_sources(${target} PRIVATE "${PROJECT_SOURCE_DIR}/tests/support/no_dialogs.cc")
  endif()
endfunction()

# coredcc_test(name [GROUP group] [SERIAL] SOURCES test.cc [more.cc...] [DEPS targets...])
# A test file with its own main(), registered with CTest under `name`. The files of a group make one executable,
# test_<group>; the group is the file's directory unless GROUP names one (CoredccTestGroup.cmake). It links what any of
# them needs. By hand: test_<group> <name>. LITESTL_TEST_NO_BREAK stops a failing
# test_assert from calling __debugbreak (6.5 s per failure under ctest otherwise).
# Tests run at the same time (CMakePresets.json). SERIAL is for those whose time limits are
# relative, or near what they take: no two of them run at once, and each takes two of
# ctest's four slots, so at most two other tests run beside it.
#
# With COREDCC_TEST_SHARED a test links the shared library (coredcc_define_test_dll) alone,
# and takes only the include directories and definitions of its DEPS that are coredcc's or
# litestl's. STATIC keeps a test on the static libraries, in an executable of its own: for one that
# replaces operator new, or needs a static-only dependency.
include("${CMAKE_CURRENT_LIST_DIR}/CoredccTestGroup.cmake")
function(coredcc_test name)
  cmake_parse_arguments(ARG "SERIAL;STATIC" "GROUP" "SOURCES;DEPS" ${ARGN})
  list(POP_FRONT ARG_SOURCES file)
  if(ARG_STATIC)
    set(exe ${name}_alone)
  elseif(ARG_GROUP)
    set(exe test_${ARG_GROUP})
  else()
    cmake_path(GET file PARENT_PATH group)
    set(exe test_${group})
  endif()
  if(NOT TARGET ${exe})
    _coredcc_add_group(${exe})
    if(COREDCC_TEST_SHARED AND NOT ARG_STATIC)
      target_link_libraries(${exe} PRIVATE coredcc_shared)
      set_property(GLOBAL APPEND PROPERTY COREDCC_SHARED_TESTS ${exe})
    endif()
    coredcc_target_flags(${exe})
    _coredcc_test_support(${exe})
    _coredcc_wasm_test_options(${exe})
  endif()
  _coredcc_group_source(${exe} ${name} ${file})
  get_target_property(sources ${exe} SOURCES)
  foreach(source "${file}" ${ARG_SOURCES})
    if(NOT source IN_LIST sources)
      target_sources(${exe} PRIVATE "${source}")
    endif()
  endforeach()
  get_property(ours GLOBAL PROPERTY COREDCC_SHARED_LIBRARIES)
  list(APPEND ours ${COREDCC_LITESTL_IN_DLL})
  foreach(dep ${ARG_DEPS})
    if(COREDCC_TEST_SHARED AND NOT ARG_STATIC AND dep IN_LIST ours)
      target_link_libraries(${exe} PRIVATE $<COMPILE_ONLY:${dep}>)
    else()
      target_link_libraries(${exe} PRIVATE ${dep})
    endif()
  endforeach()
  add_test(NAME ${name} COMMAND ${exe} ${name})
  set_tests_properties(${name} PROPERTIES ENVIRONMENT "LITESTL_TEST_NO_BREAK=1")
  if(ARG_SERIAL)
    set_tests_properties(${name} PROPERTIES RESOURCE_LOCK coredcc_timing PROCESSORS 2)
  endif()
endfunction()

# Under Emscripten a test runs in node (the toolchain's CROSSCOMPILING_EMULATOR):
# EXIT_RUNTIME so main's return value is the exit code, and a pre-js that copies
# process.env into the C environment (COREDCC_TEST_SCALE, LITESTL_TEST_NO_BREAK).
function(_coredcc_wasm_test_options target)
  if(EMSCRIPTEN)
    target_link_options(${target} PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1
      "--pre-js=${PROJECT_SOURCE_DIR}/tests/support/node_env.js")
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS
      "${PROJECT_SOURCE_DIR}/tests/support/node_env.js")
  endif()
endfunction()

# coredcc_compile_fail(name SOURCE src REGEX regex [DEPS targets...] [DEFINE macro])
# Passes when building SOURCE fails with output matching REGEX. The same source built
# without DEFINE must compile, which is checked by a companion "compile_ok_" test, so a
# typo elsewhere in the file can't make the failing case pass vacuously.
function(coredcc_compile_fail name)
  cmake_parse_arguments(ARG "" "SOURCE;REGEX;DEFINE" "DEPS" ${ARGN})
  if(NOT ARG_DEFINE)
    set(ARG_DEFINE COREDCC_COMPILE_FAIL)
  endif()
  foreach(kind fail ok)
    set(t cf_${kind}_${name})
    add_library(${t} OBJECT EXCLUDE_FROM_ALL ${ARG_SOURCE})
    target_link_libraries(${t} PRIVATE ${ARG_DEPS})
    coredcc_target_flags(${t})
    _coredcc_test_support(${t})
    if(kind STREQUAL "fail")
      target_compile_definitions(${t} PRIVATE ${ARG_DEFINE})
    endif()
    add_test(NAME compile_${kind}_${name}
      COMMAND ${CMAKE_COMMAND} --build "${CMAKE_BINARY_DIR}" --config $<CONFIG> --target ${t})
    set_tests_properties(compile_${kind}_${name} PROPERTIES RESOURCE_LOCK coredcc_build_tree)
  endforeach()
  set_tests_properties(compile_fail_${name} PROPERTIES PASS_REGULAR_EXPRESSION "${ARG_REGEX}")
endfunction()
