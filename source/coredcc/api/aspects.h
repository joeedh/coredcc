#pragma once

/** \file
 * ChangeAspects: which aspects of an owner a change touched. Its own header so that
 * `struct.h` (ApiMember::posts) and `change_bus.h` can both see it.
 */

#include <cstdint>

namespace coredcc {

/**
 * Which aspects of an owner changed, as bits. A change listener (ChangeBus) hears them;
 * watchers don't go by them.
 *
 * - Bits 0 to 4 are InvalidateKinds (base/invalidate.h): Topology, Positions, Attributes,
 *   Selection, Materials.
 * - Bit 14 is kOtherAspect, bit 15 kDrivenAspect. Bits 5 to 13 are free for finer
 *   aspects of coredcc's.
 * - Bits 16 to 31 are the client's, whose owners it is.
 *
 * A change that doesn't say posts kAllAspects. A datapath write posts what its member
 * says (ApiMember::posts), which is kAllAspects unless the member was tagged.
 */
using ChangeAspects = uint32_t;
inline constexpr ChangeAspects kAllAspects = ~ChangeAspects(0);

/**
 * Stored data of the owner changed that is none of the InvalidateKinds, and that no
 * coredcc capability is made from: not Spatial, RenderGeometry or Transformable, nor
 * anything else the scene evaluator reads. A name, a lock, a material's roughness.
 *
 * - **Why a bit and not zero aspects:** a graph kernel that follows a block with every
 *   aspect (the default) may read anything, a name included, and runs again: it shares
 *   this bit. A kernel that follows only Positions doesn't run again.
 * - **Tag a member with kOtherAspect only if no capability of the owner's type is
 *   computed from that member:** none of Spatial, RenderGeometry or Transformable, and
 *   nothing that the scene evaluator reads. A wrong tag gives stale results (a box, the
 *   BVH, picking) with no error. A type whose capabilities may read anything of the block
 *   (a script's object type) has no member that may be tagged.
 * - **Its meaning doesn't narrow.** A finer bit is added beside it later, and a member
 *   then posts both; never in place of it, which would stop the kernels that follow
 *   kOtherAspect alone.
 */
inline constexpr ChangeAspects kOtherAspect = 1u << 14;

/** An object's driven channels (OverrideProvider) have other values. Its stored data
 * didn't change. */
inline constexpr ChangeAspects kDrivenAspect = 1u << 15;

} // namespace coredcc
