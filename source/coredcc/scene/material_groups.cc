#include "coredcc/scene/material_groups.h"

#include <algorithm>

namespace coredcc {

using litestl::util::Vector;

bool groupByMaterial(std::span<const uint32_t> indices,
                     std::span<const uint32_t> numbers,
                     Vector<MaterialGroup> &groups,
                     Vector<uint32_t> &sorted)
{
  groups.resize(0);
  sorted.resize(0);
  if (indices.empty() || numbers.empty()) {
    if (!indices.empty()) {
      groups.append(MaterialGroup{0, 0, uint32_t(indices.size())});
    }
    sorted.clear_and_contract();
    return false;
  }

  const size_t triangles = numbers.size();
  const uint32_t *number = numbers.data();
  /* How many counters the numbers need. kGeometryNoMaterial wraps to 0 here, and is the
   * largest number in the order below, which puts it last. */
  uint32_t counters = number[0] + 1;
  uint32_t misplaced = 0;
  for (size_t t = 1; t < triangles; t++) {
    counters = (std::max)(counters, number[t] + 1);
    misplaced |= uint32_t(number[t - 1] > number[t]);
  }
  if (misplaced == 0) {
    const uint32_t *end = number + triangles;
    for (const uint32_t *from = number; from != end;) {
      const uint32_t *to = std::upper_bound(from, end, *from);
      groups.append(MaterialGroup{
          *from, uint32_t(from - number) * 3, uint32_t(to - from) * 3});
      from = to;
    }
    sorted.clear_and_contract();
    return false;
  }

  /* A counting sort, with one counter more for the triangles without a material. */
  const uint32_t none = counters;
  Vector<uint32_t> next;
  next.resize(size_t(counters) + 1);
  uint32_t *at = next.data();
  for (size_t t = 0; t < triangles; t++) {
    at[(std::min)(number[t], none)]++;
  }
  uint32_t first = 0;
  for (uint32_t n = 0; n <= none; n++) {
    const uint32_t count = at[n] * 3;
    at[n] = first;
    if (count != 0) {
      groups.append(MaterialGroup{n == none ? kGeometryNoMaterial : n, first, count});
    }
    first += count;
  }
  sorted.reserve_exact(indices.size());
  sorted.resize<true, true>(indices.size()); /* every one is written below */
  const uint32_t *from = indices.data();
  uint32_t *out = sorted.data();
  for (size_t t = 0; t < triangles; t++, from += 3) {
    uint32_t &place = at[(std::min)(number[t], none)];
    out[place] = from[0];
    out[place + 1] = from[1];
    out[place + 2] = from[2];
    place += 3;
  }
  return true;
}

} // namespace coredcc
