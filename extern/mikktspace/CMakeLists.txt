# MikkTSpace (zlib licence; README.md says where it is from and what was changed).
# Plain add_library and not coredcc_library: it isn't coredcc's code, and doesn't build under
# coredcc's warning flags.
add_library(coredcc_mikktspace STATIC mikktspace.c)
target_include_directories(coredcc_mikktspace SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# Its two entry points get coredcc's names, so that a host which links a MikkTSpace of its
# own has no second definition. PUBLIC: whoever includes the header sees the same names.
target_compile_definitions(coredcc_mikktspace PUBLIC
  genTangSpaceDefault=cdcc_genTangSpaceDefault
  genTangSpace=cdcc_genTangSpace)
