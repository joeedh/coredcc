#pragma once

/* Finding the objects below others without reading every block: a child whose type
 * declares its parent a reported reference (declareParentReported) is a user of its
 * parent in the Library's relations index, and every other block that may be
 * Transformable is read as before (retired plan 2026-12-08-relations-index §4.7).
 * Internal. */

#include "coredcc/scene/state_cache.h"

#include "litestl/util/set.h"
#include "litestl/util/vector.h"

#include <span>

namespace coredcc::detail {

/** The block types that declared their Transformable's parent a reported reference
 * (declareParentReported). A Runtime extension. */
class ReportedParents {
public:
  static constexpr const char *kExtName = "coredcc.ReportedParents";

  explicit ReportedParents(Runtime *)
  {
  }
  void add(TypeId type)
  {
    types_.add(type);
  }
  bool contains(TypeId type) const
  {
    return types_.contains(type);
  }

private:
  litestl::util::Set<TypeId> types_;
};

/**
 * The Live blocks whose parent, if they are Transformable, the relations index may not
 * know: those with a Transformable override, those of a type whose provider has
 * queryInterface, and those of a type that implements Transformable without declaring its
 * parent reported. By ascending handle index. O(their number + the types in use).
 */
litestl::util::Vector<BlockHandle> unreportedParents(const Library &lib);

/**
 * The Live blocks that may have one of `parents` as their parent, by ascending handle
 * index, each once: the blocks that may reference one of them (Library::mayReference),
 * and unreportedParents. A superset: the caller reads each. False when the relations
 * index can't answer; `out` is then every Live block, as the walks before the index read.
 */
bool mayBeChildren(const Library &lib,
                   std::span<const BlockHandle> parents,
                   litestl::util::Vector<BlockHandle> &out);

/** A child of a deleted object that stays, and where it goes. */
struct DeletedChild {
  BlockHandle object;
  /** Its nearest ancestor that isn't deleted, or null (also on a cycle). */
  BlockHandle parent;
  TransformState world;
  int depth = 0;
};

/** Lists the Transformables with setParentId whose parent is in `gone` (but which aren't
 * in it), parents first. core.object.delete moves these objects when it keeps children's
 * worlds. */
Status deletedChildren(const Library &lib,
                       const HandleSet &gone,
                       double time,
                       litestl::util::Vector<DeletedChild> &out);

} // namespace coredcc::detail
