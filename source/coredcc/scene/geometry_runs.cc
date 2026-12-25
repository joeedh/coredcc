#include "coredcc/scene/geometry_runs.h"

#include <algorithm>

namespace coredcc::detail {

Status bufferError(StatusCode code, const std::string &what)
{
  return Status::error(code, ("GeometryBuffers: " + what).c_str());
}

void joinRuns(GeometryRuns &runs)
{
  if (runs.size() < 2) {
    return;
  }
  std::sort(runs.data(),
            runs.data() + runs.size(),
            [](const GeometryRun &a, const GeometryRun &b) { return a.first < b.first; });
  size_t last = 0;
  for (size_t i = 1; i < runs.size(); i++) {
    GeometryRun &into = runs[int(last)];
    const GeometryRun r = runs[int(i)];
    const uint64_t end = uint64_t(into.first) + into.count;
    if (r.first <= end) {
      const uint64_t rend = uint64_t(r.first) + r.count;
      into.count = uint32_t((rend > end ? rend : end) - into.first);
    } else {
      runs[int(++last)] = r;
    }
  }
  runs.resize(last + 1);
}

void clipRuns(GeometryRuns &runs, uint32_t size)
{
  size_t kept = 0;
  for (size_t i = 0; i < runs.size(); i++) {
    GeometryRun r = runs[int(i)];
    if (r.first >= size) {
      break;
    }
    r.count = r.count < size - r.first ? r.count : size - r.first;
    runs[int(kept++)] = r;
  }
  runs.resize(kept);
}

void addRuns(GeometryRuns &into, const GeometryRuns &from)
{
  for (const GeometryRun &r : from) {
    into.append(r);
  }
}

size_t totalOf(const GeometryRuns &runs)
{
  size_t total = 0;
  for (const GeometryRun &r : runs) {
    total += r.count;
  }
  return total;
}

} // namespace coredcc::detail
