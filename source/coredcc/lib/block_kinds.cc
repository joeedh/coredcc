/* Records by type, and records with overrides (lib/block_kinds.h). */
#include "coredcc/lib/block_kinds.h"

#include "coredcc/lib/library.h"

#include <string>

namespace coredcc::detail {

void BlockKinds::update(BlockHandle h, const Datablock &b)
{
  while (known_.size() <= h.index) {
    known_.append(Known());
  }
  Known &k = known_[h.index];
  const bool overrides = b.hasFlag(BlockFlags::HasOverrides);
  if (k.generation == h.generation && k.type == b.type() && k.overrides == overrides) {
    return;
  }
  if (k.generation != 0) {
    remove(BlockHandle{h.index, k.generation});
  }
  k.generation = h.generation;
  k.type = b.type();
  k.overrides = overrides;
  byType_[k.type].add(h);
  if (overrides) {
    overridden_.add(h);
  }
}

void BlockKinds::remove(BlockHandle h)
{
  if (h.index >= known_.size() || known_[h.index].generation != h.generation ||
      h.generation == 0)
  {
    return;
  }
  Known &k = known_[h.index];
  if (litestl::util::Set<BlockHandle> *s = byType_.lookup_ptr(k.type)) {
    s->remove(h);
  }
  if (k.overrides) {
    overridden_.remove(h);
  }
  k = Known();
}

Status BlockKinds::audit(const Library &lib) const
{
  Status status;
  size_t count = 0, overridden = 0;
  const auto fail = [&](const Datablock &b, const char *what) {
    if (status.ok()) {
      status = Status::error(StatusCode::Internal,
                             ("Library: block '" + std::string(b.name().c_str()) +
                              "' is missing from the index of " + what)
                                 .c_str());
    }
  };
  lib.forEach([&](BlockHandle h, const Datablock &b) {
    count++;
    const litestl::util::Set<BlockHandle> *s = byType_.lookup_ptr(b.type());
    if (!s || !s->contains(h)) {
      fail(b, "types");
    }
    if (b.hasFlag(BlockFlags::HasOverrides)) {
      overridden++;
      if (!overridden_.contains(h)) {
        fail(b, "overrides");
      }
    }
  });
  size_t indexed = 0;
  for (const auto &pair : byType_) {
    indexed += pair.value.size();
  }
  if (status.ok() && (indexed != count || overridden_.size() != overridden)) {
    status = Status::error(StatusCode::Internal,
                           "Library: the index of types or overrides has blocks that "
                           "are gone or Doomed");
  }
  return status;
}

} // namespace coredcc::detail
