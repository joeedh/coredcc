# Test executables that hold many test files (coredcc_test, CoredccHelpers.cmake). A test file keeps its own main();
# compiled for a group, its main is renamed to <test>_main (and test_util.h's global `retval` to <test>_retval), and
# tests/support/group_main.cc runs the one named on the command line:   test_scene test_scene_io
#
# Files of one group share a program, so a test file's types and helpers belong in an unnamed namespace. The linker
# reports functions that clash, but it merges inline ones, methods of structs included, without a message:
# tools/check-test-groups.mjs finds those (the test check_test_groups).
# litestl has the same thing for hosts, build_files/test_group.cmake, but coredcc also builds with older litestls.

# _coredcc_group_source(<group> <test> <file.cc>): adds the file to the executable <group>, which must exist.
function(_coredcc_group_source group test file)
  cmake_path(ABSOLUTE_PATH file BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE OUTPUT_VARIABLE path)
  # `int main()` or `int main(int argc, char **argv)`. A changed signature needs a new configure.
  file(STRINGS "${path}" found REGEX "^int main ?\\(")
  if(found MATCHES "main ?\\((void)?\\)")
    set(kind COREDCC_TEST_PLAIN)
  elseif(found MATCHES "main ?\\(int")
    set(kind COREDCC_TEST_ARGS)
  else()
    message(FATAL_ERROR "${file}: no main() that a test group can call")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
  set_property(TARGET ${group} APPEND PROPERTY COREDCC_GROUP_TESTS "${kind}(${test})")
  set_property(TARGET ${group} APPEND PROPERTY COREDCC_GROUP_FILES "${path}")
  set_property(SOURCE "${file}" APPEND PROPERTY COMPILE_DEFINITIONS "main=${test}_main" "retval=${test}_retval")
endfunction()

# _coredcc_add_group(<group>): the executable, with the main() that picks a test.
function(_coredcc_add_group group)
  set(table "${CMAKE_CURRENT_BINARY_DIR}/test_groups/${group}.inc")
  add_executable(${group} "${PROJECT_SOURCE_DIR}/tests/support/group_main.cc")
  file(GENERATE OUTPUT "${table}" CONTENT "$<JOIN:$<TARGET_PROPERTY:${group},COREDCC_GROUP_TESTS>,\n>\n")
  target_compile_definitions(${group} PRIVATE COREDCC_GROUP_TABLE="${table}")
  set(files "${CMAKE_CURRENT_BINARY_DIR}/test_groups/${group}.files")
  file(GENERATE OUTPUT "${files}" CONTENT "$<JOIN:$<TARGET_PROPERTY:${group},COREDCC_GROUP_FILES>,\n>\n")
  set_property(GLOBAL APPEND PROPERTY COREDCC_GROUP_LISTS "${files}")
endfunction()

# Call after the last coredcc_test: the test check_coredcc_test_groups.
function(coredcc_check_test_groups)
  get_property(lists GLOBAL PROPERTY COREDCC_GROUP_LISTS)
  find_program(COREDCC_GROUP_NODE node)
  if(COREDCC_GROUP_NODE)
    add_test(NAME check_coredcc_test_groups
      COMMAND "${COREDCC_GROUP_NODE}" "${PROJECT_SOURCE_DIR}/tools/check-test-groups.mjs" ${lists})
  endif()
endfunction()
