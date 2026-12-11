# Benchmarks: not in `all`, not tests. tools/bench.mjs builds and runs them, and tools/bench-bvh.mjs
# bench_bvh. Don't run a program by itself: nothing else builds it, so it may be an old one.
foreach(bench bvh graph scene)
  add_executable(bench_${bench} EXCLUDE_FROM_ALL bench_${bench}.cc)
  target_link_libraries(bench_${bench} PRIVATE coredcc_${bench})
  coredcc_target_flags(bench_${bench})
  if(EMSCRIPTEN)
    target_link_options(bench_${bench} PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1)
  endif()
endforeach()

add_executable(bench_drive EXCLUDE_FROM_ALL bench_drive.cc)
target_link_libraries(bench_drive PRIVATE coredcc_drive)
coredcc_target_flags(bench_drive)
if(EMSCRIPTEN)
  target_link_options(bench_drive PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1)
endif()

add_executable(bench_scene_commands EXCLUDE_FROM_ALL bench_scene_commands.cc)
target_link_libraries(bench_scene_commands PRIVATE coredcc_scene)
coredcc_target_flags(bench_scene_commands)
if(EMSCRIPTEN)
  target_link_options(bench_scene_commands PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1)
endif()

add_executable(bench_tool_drag EXCLUDE_FROM_ALL bench_tool_drag.cc)
target_link_libraries(bench_tool_drag PRIVATE coredcc_tool)
coredcc_target_flags(bench_tool_drag)
if(EMSCRIPTEN)
  target_link_options(bench_tool_drag PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1)
endif()

add_executable(bench_custom EXCLUDE_FROM_ALL bench_custom.cc)
target_link_libraries(bench_custom PRIVATE coredcc_scene)
coredcc_target_flags(bench_custom)
if(EMSCRIPTEN)
  target_link_options(bench_custom PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1)
endif()

add_executable(bench_geometry EXCLUDE_FROM_ALL bench_geometry.cc)
target_link_libraries(bench_geometry PRIVATE coredcc_scene)
coredcc_target_flags(bench_geometry)
if(EMSCRIPTEN)
  target_link_options(bench_geometry PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1)
endif()

add_executable(bench_values EXCLUDE_FROM_ALL bench_values.cc bench_values_kept.cc)
target_link_libraries(bench_values PRIVATE coredcc_command)
coredcc_target_flags(bench_values)
if(EMSCRIPTEN)
  target_link_options(bench_values PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1)
endif()

add_executable(bench_files EXCLUDE_FROM_ALL bench_files.cc)
target_link_libraries(bench_files PRIVATE coredcc_command)
coredcc_target_flags(bench_files)
if(EMSCRIPTEN)
  target_link_options(bench_files PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1)
endif()

# All of them, for tools/gate.mjs.
add_custom_target(benchmarks)
add_dependencies(benchmarks bench_bvh bench_custom bench_drive bench_files bench_geometry bench_graph bench_scene
  bench_scene_commands bench_tool_drag bench_values)
