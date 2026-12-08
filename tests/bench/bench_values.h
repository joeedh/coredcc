#pragma once

/* What bench_values' source files share: a check, a clock and a line of output. */

#include "coredcc/base/status.h"

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>

inline void must(const coredcc::Status &s)
{
  if (!s.ok()) {
    fprintf(stderr, "failed: %s\n", s.message());
    exit(1);
  }
}

template <class Fn> double timeOf(Fn &&fn)
{
  const auto from = std::chrono::steady_clock::now();
  fn();
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                   from)
      .count();
}

inline void line(const char *what, double ms)
{
  printf("  %-44s %9.3f ms\n", what, ms);
}

/* A list of pointers that a block keeps in a bag (bench_values_kept.cc). */
void keptPointers(size_t count);
