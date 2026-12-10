#pragma once

/* The relations index around one operation (docs/plans/2026-12-08-relations-index.md):
 * that the reports reached it as deltas or rescans, without a full rebuild, and that it
 * agrees with a fresh enumeration afterwards. */

#include "coredcc/lib/library.h"

#include "litestl/tests/test_util.h"

#include <cstdio>

namespace coredcc_test {

/** Settles and audits the index when made; `check` measures from then. */
struct RelationsWatch {
  const coredcc::Library &lib;
  coredcc::RelationsStats before;

  explicit RelationsWatch(const coredcc::Library &l) : lib(l)
  {
    audit("before");
    before = lib.relationsStats();
  }
  void audit(const char *when) const
  {
    const coredcc::Status s = lib.auditRelations();
    if (!s.ok()) {
      fprintf(stderr, "audit %s: %s\n", when, s.message());
    }
    test_assert(s.ok());
  }
  /** Since the last check (or the start): the audit passes, no full build ran, and at
   * least `deltas` deltas and `rescans` rescans were made. Starts the next measure. */
  void check(const char *what, int deltas, int rescans)
  {
    audit(what);
    const coredcc::RelationsStats now = lib.relationsStats();
    const int d = int(now.deltas - before.deltas);
    const int r = int(now.rescans - before.rescans);
    const int full = int(now.fullBuilds - before.fullBuilds);
    if (full != 0 || d < deltas || r < rescans) {
      fprintf(stderr,
              "%s: full builds %d, deltas %d (want %d+), rescans %d (want %d+)\n",
              what,
              full,
              d,
              deltas,
              r,
              rescans);
    }
    test_assert(full == 0 && d >= deltas && r >= rescans);
    before = now;
  }
};

} // namespace coredcc_test
