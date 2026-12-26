# C++ plugins for a host's image (docs/plugins.md, "For a host").

# coredcc_plugin_host(<target> [NAME <name>] FLAGS_FROM <target> <source>
#   [IMPORT_LIBRARY <file>] [OUTPUT <file>])
#
# After each link of <target>, a DLL that links coredcc_plugin and exports its symbols, writes
# its build description: what buildPlugin needs to compile plugins for it. Also gives the image
# its build id.
# - NAME is for messages ("build <name> again first"); the target's name unless given.
# - FLAGS_FROM names one source file that is compiled into the image. Plugins are compiled with
#   its flags and include folders.
# - IMPORT_LIBRARY is for a target that has none in CMake, such as a MODULE.
# - OUTPUT is <image without its extension>.plugin-host.json unless given. It has local paths,
#   so it belongs in the build folder. <OUTPUT>.manifest is what the step keeps for the next link.
# - The target property COREDCC_PLUGIN_HOST_DESCRIPTION then has the description's path.
#
# It does nothing, and says why, except on Windows with clang-cl and Ninja, and Node on the
# PATH; and it acts only in RelWithDebInfo. Without it the image refuses plugins.
function(coredcc_plugin_host target)
  cmake_parse_arguments(ARG "" "NAME;IMPORT_LIBRARY;OUTPUT" "FLAGS_FROM" ${ARGN})
  list(LENGTH ARG_FLAGS_FROM flags_from)
  if(NOT flags_from EQUAL 2)
    message(FATAL_ERROR "coredcc_plugin_host(${target}): FLAGS_FROM needs a target and a source")
  endif()
  set(why)
  find_program(COREDCC_NODE node)
  if(NOT WIN32)
    set(why "it works only on Windows")
  elseif(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_LINKER MATCHES "lld-link")
    set(why "it needs clang-cl and lld-link")
  elseif(NOT CMAKE_GENERATOR MATCHES "Ninja")
    set(why "it needs Ninja")
  elseif(NOT COREDCC_NODE)
    set(why "it needs node on the PATH")
  endif()
  if(why)
    message(STATUS "${target} can't load C++ plugins: ${why}")
    return()
  endif()
  if(NOT ARG_NAME)
    set(ARG_NAME ${target})
  endif()
  if(NOT ARG_IMPORT_LIBRARY)
    set(ARG_IMPORT_LIBRARY "$<TARGET_LINKER_FILE:${target}>")
  endif()
  if(NOT ARG_OUTPUT)
    set(ARG_OUTPUT
      "$<PATH:REMOVE_EXTENSION,LAST_ONLY,$<TARGET_FILE:${target}>>.plugin-host.json")
  endif()
  get_property(multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  set(script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/plugin_host.mjs")
  set(script_parts "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/plugin_host_ninja.mjs")
  list(GET ARG_FLAGS_FROM 0 flags_target)
  list(GET ARG_FLAGS_FROM 1 flags_source)
  set(command "${COREDCC_NODE}" "${script}"
    --name "${ARG_NAME}"
    --ninja "${CMAKE_MAKE_PROGRAM}"
    --build-dir "${CMAKE_BINARY_DIR}"
    --image "$<TARGET_FILE:${target}>"
    --import-library "${ARG_IMPORT_LIBRARY}"
    --compiler "${CMAKE_CXX_COMPILER}"
    --linker "${CMAKE_LINKER}"
    --flags-target "${flags_target}"
    --flags-source "${flags_source}"
    --max-exports 50000
    --output "${ARG_OUTPUT}")
  if(multi)
    list(APPEND command --config "$<CONFIG>")
  endif()
  # Another configuration has an empty command, which CMake leaves out.
  add_custom_command(TARGET ${target} POST_BUILD VERBATIM COMMAND_EXPAND_LISTS
    COMMAND "$<$<CONFIG:RelWithDebInfo>:${command}>")
  set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${script}" "${script_parts}")
  set_property(TARGET ${target} PROPERTY COREDCC_PLUGIN_HOST_DESCRIPTION "${ARG_OUTPUT}")
endfunction()
