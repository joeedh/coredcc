# The N-API addons (COREDCC_NAPI; docs/plans/2026-11-28-p6a-napi-addon.md). Included before
# litestl: it points litestl's binding_napi at the pinned node-api headers
# (tools/install-node-api.mjs), and defines coredcc_napi_addon(). Worktrees use the main
# checkout's headers, as they use its emsdk.
include("${CMAKE_CURRENT_LIST_DIR}/CoredccCheckout.cmake")

if(NOT COREDCC_NODE_API_HEADERS)
  if(DEFINED ENV{COREDCC_NODE_API_HEADERS})
    file(TO_CMAKE_PATH "$ENV{COREDCC_NODE_API_HEADERS}" COREDCC_NODE_API_HEADERS)
  else()
    get_filename_component(_coredcc_root "${CMAKE_CURRENT_LIST_DIR}" DIRECTORY)
    set(COREDCC_NODE_API_HEADERS "${_coredcc_root}/build/deps/node-api-headers")
    if(NOT EXISTS "${COREDCC_NODE_API_HEADERS}")
      coredcc_main_checkout(_coredcc_main)
      if(_coredcc_main)
        set(COREDCC_NODE_API_HEADERS "${_coredcc_main}/build/deps/node-api-headers")
      endif()
    endif()
  endif()
endif()
set(COREDCC_NODE_API_HEADERS "${COREDCC_NODE_API_HEADERS}" CACHE PATH "The node-api-headers package")
if(NOT EXISTS "${COREDCC_NODE_API_HEADERS}/include/node_api.h")
  message(FATAL_ERROR
    "No node-api headers in '${COREDCC_NODE_API_HEADERS}'. Run `node tools/install-node-api.mjs`, "
    "then configure again, or configure with -DCOREDCC_NAPI=OFF.")
endif()
# FORCE: litestl's is a cache variable, and an older tree holds litestl's own copy there.
set(LITESTL_NODE_API_HEADERS "${COREDCC_NODE_API_HEADERS}" CACHE PATH "node-api-headers package directory" FORCE)

# coredcc_napi_addon(target OUTPUT_NAME name SOURCES... [DEPS targets...])
# A loadable <name>.node over coredcc_bind_napi. It imports N-API through a delay-load hook
# (source/coredcc/bind/napi/delay_load.cc), so one binary loads in Node and in NW.js.
# A host calls it from its own project, so the path is relative to this file.
function(coredcc_napi_addon target)
  cmake_parse_arguments(ARG "" "OUTPUT_NAME" "SOURCES;DEPS" ${ARGN})
  lt_add_napi_addon(${target} ${ARG_SOURCES}
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../source/coredcc/bind/napi/delay_load.cc")
  target_link_libraries(${target} PRIVATE coredcc_bind_napi ${ARG_DEPS})
  set_target_properties(${target} PROPERTIES OUTPUT_NAME "${ARG_OUTPUT_NAME}")
  coredcc_target_flags(${target})
  if(WIN32)
    target_link_options(${target} PRIVATE "LINKER:/DELAYLOAD:node.exe")
    target_link_libraries(${target} PRIVATE delayimp.lib)
  endif()
endfunction()
