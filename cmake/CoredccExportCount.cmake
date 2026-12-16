# Run after the tests' shared library links (cmake -DDEF=<exports.def> -DLIMIT=<n> -P this):
# fails when the library exports more than LIMIT symbols. A DLL holds 65,535 at most, and the
# linker's own error at that point says nothing about what to do.
file(STRINGS "${DEF}" lines)
list(LENGTH lines count)
math(EXPR count "${count} - 1") # the EXPORTS line
if(count GREATER LIMIT)
  message(FATAL_ERROR
    "coredcc_shared exports ${count} symbols; the bar is ${LIMIT} and a DLL holds 65,535. "
    "Export only what the tests import: docs/plans/2026-12-16-tests-on-a-shared-library.md, "
    "\"Results\".")
endif()
