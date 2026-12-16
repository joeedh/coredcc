# The N-API addons (docs/plans/2026-11-28-p6a-napi-addon.md): the init every addon calls,
# and coredcc.node itself. COREDCC_NAPI builds them; cmake/CoredccNapi.cmake has the rest.
coredcc_library(coredcc_bind_napi STATIC_ONLY
  SOURCES
    addon.cc
    scan.cc
  DEPS
    coredcc_bind
    binding_napi
)

coredcc_napi_addon(coredcc_napi OUTPUT_NAME coredcc SOURCES coredcc_addon.cc)
