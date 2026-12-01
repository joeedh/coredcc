coredcc_library(coredcc_bvh
  SOURCES
    any_source.cc
    bindings.cc
    build.cc
    kernels.cc
  DEPS
    coredcc_base
)

# The triangle test needs unfused products; kernels.cc says why and has the pragmas too.
if(NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  set(_kernel_flags -fno-fast-math -ffp-contract=off)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  set(_kernel_flags /clang:-ffp-contract=off)
  # A host's /fp:precise (ubertopo's) implies contraction on, and clang warns that this
  # flag overrides it. The override is the point.
  if(CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 18)
    list(APPEND _kernel_flags -Wno-overriding-option)
  endif()
else()
  set(_kernel_flags /fp:precise)
endif()
set_source_files_properties(kernels.cc PROPERTIES COMPILE_OPTIONS "${_kernel_flags}")
