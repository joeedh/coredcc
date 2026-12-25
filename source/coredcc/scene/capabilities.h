#pragma once

/** \file
 * What blocks can do in a scene. Any block type may implement these, natively or in a
 * script (architecture, "Capabilities"); coredcc's own Object implements Transformable.
 */

#include "coredcc/base/flags.h"
#include "coredcc/base/iface/iface.h"
#include "coredcc/base/invalidate.h"
#include "coredcc/bvh/box.h"
#include "coredcc/lib/library.h"
#include "coredcc/scene/element_domain.h"
#include "coredcc/scene/nearest.h"
#include "coredcc/scene/pick.h"
#include "coredcc/scene/transform.h"

#include "litestl/util/vector.h"

#include <cstdint>

namespace coredcc {

class Context;

enum class ObjectFlags : uint32_t {
  None = 0,
  Hidden = 1 << 0,
  Unselectable = 1 << 1,
};
CDCC_FLAG_OPERATORS(ObjectFlags)

/** What Transformable::read says besides the channels. */
struct ObjectInfo {
  /** The transform type (TransformRegistry). */
  TypeId transformType;
  /** The parent, or null. */
  BlockId parent;
  /** The data block, or null. */
  BlockId data;
  /** ObjectFlags. */
  uint32_t flags = 0;
  /** Bit i: channel i is locked. A lock keeps tools from changing it (applyDelta,
   * setWorld); commands that keep an object where it is (keepWorld), the datapath and
   * scripts still change it. */
  uint64_t locks = 0;

  static litestl::binding::types::Struct<ObjectInfo> *defineBindings();
};

/**
 * A block that is placed in the world.
 *
 * - `read` gives everything at once; `info` and `channels` hold other objects' values
 * before.
 * - `writeChannels` stores channels. Callers use writeTransform, which also tells
 * watchers.
 * - `setParentId` (optional) and `setTransformTypeId` (optional) store an id; the caller
 * does the rest (writeParent, and writeTransform with the type's channels). Another
 * transform type has no locks.
 * - `setFlags` (optional) and `setLocks` (optional) store what ObjectInfo has
 * (writeFlags, writeLocks).
 */
struct Transformable : IfaceRef {
  void read(ObjectInfo &info, ChannelBlock &channels) const
  {
    CDCC_CALL(read, info, channels);
  }
  Status writeChannels(const ChannelBlock &channels)
  {
    return CDCC_CALL(writeChannels, channels);
  }
  bool hasSetParentId() const
  {
    return CDCC_HAS(setParentId);
  }
  Status setParentId(const BlockId &parent)
  {
    return CDCC_CALL(setParentId, parent);
  }
  bool hasSetTransformTypeId() const
  {
    return CDCC_HAS(setTransformTypeId);
  }
  Status setTransformTypeId(const TypeId &type)
  {
    return CDCC_CALL(setTransformTypeId, type);
  }

  bool hasSetFlags() const
  {
    return CDCC_HAS(setFlags);
  }
  Status setFlags(uint32_t flags)
  {
    return CDCC_CALL(setFlags, flags);
  }
  bool hasSetLocks() const
  {
    return CDCC_HAS(setLocks);
  }
  Status setLocks(uint64_t locks)
  {
    return CDCC_CALL(setLocks, locks);
  }

  CDCC_INTERFACE(Transformable, "coredcc::Transformable")
  {
    BIND_STRUCT_METHOD(st, read, MARGS("info", "channels"));
    BIND_STRUCT_METHOD(st, writeChannels, MARGS("channels"));
    BIND_OPTIONAL_METHOD(st, setParentId, MARGS("parent"));
    BIND_OPTIONAL_METHOD(st, setTransformTypeId, MARGS("type"));
    BIND_OPTIONAL_METHOD(st, setFlags, MARGS("flags"));
    BIND_OPTIONAL_METHOD(st, setLocks, MARGS("locks"));
  }
};

/**
 * Declares that the Transformable registered for block type `blockType` keeps the parent
 * that `read` gives in a reference which the type's BlockProvider::forEachRef reports (of
 * any kind, the id as written). Commands that look for the objects below others (delete
 * with `keepChildrenWorld`; setParent and setTransformType when they keep the world of
 * those below) then find that type's children through the Library's relations index, in
 * O(children).
 *
 * Optional. Without it the blocks of the type are read on each such command, as every
 * block was before the index: correct, in O(blocks of the type). The same goes, whatever
 * is declared, for blocks whose Transformable comes from an override (setOverride) or from
 * a provider's queryInterface. Idempotent. coredcc.Object and script objects declare it.
 */
void declareParentReported(Runtime &rt, TypeId blockType);

/**
 * Geometry that can be found by position. All coordinates are the block's own.
 *
 * - `localBounds`: a box around the geometry; empty for none.
 * - `domains`: bit d is set for each ElementDomain d it has. Instance is for a block that
 * gives instances (RenderInstances), and whose `elementsInRegion` can name them.
 * - `closestElements`: gives the sink the elements of `query.domain()` within
 * `query.radius()` of `query.point()`, or at least those that are nearest in the world.
 * Others may be given too. Nothing for the domain Instance.
 * - `pick` (optional): gives the sink the shapes that may be near a pixel. Without it,
 * the bounds are what can be picked. InstanceIndex::pick gives those of instances.
 * - `elementsInRegion` (optional): the elements of a domain that may be in a region.
 * Without it, a region selects the object, by its bounds. For Instance: places in the
 * list (InstanceIndex::inRegion). For the other domains, only the block's own elements,
 * never those of its prototypes: a number alone wouldn't say which instance is meant.
 *
 * None of them may change anything.
 */
struct Spatial : IfaceRef {
  Box3d localBounds() const
  {
    return CDCC_CALL(localBounds);
  }
  uint32_t domains() const
  {
    return CDCC_CALL(domains);
  }
  void closestElements(const NearQuery &query, NearSink &sink) const
  {
    CDCC_CALL(closestElements, query, sink);
  }
  bool hasPick() const
  {
    return CDCC_HAS(pick);
  }
  void pick(const PickQuery &query, PickSink &sink) const
  {
    CDCC_CALL(pick, query, sink);
  }
  bool hasElementsInRegion() const
  {
    return CDCC_HAS(elementsInRegion);
  }
  litestl::util::Vector<int32_t> elementsInRegion(const RegionQuery &query,
                                                  ElementDomain domain) const
  {
    return CDCC_CALL(elementsInRegion, query, domain);
  }

  CDCC_INTERFACE(Spatial, "coredcc::Spatial")
  {
    BIND_STRUCT_METHOD(st, localBounds, MARGS());
    BIND_STRUCT_METHOD(st, domains, MARGS());
    BIND_STRUCT_METHOD(st, closestElements, MARGS("query", "sink"));
    BIND_OPTIONAL_METHOD(st, pick, MARGS("query", "sink"));
    BIND_OPTIONAL_METHOD(st, elementsInRegion, MARGS("query", "domain"));
  }
};

/** A block that keeps something made from its data, and has to hear of changes made by
 * others. Called by invalidateData only. */
struct Invalidation : IfaceRef {
  /** `kinds` are InvalidateKinds. */
  void invalidate(uint32_t kinds)
  {
    CDCC_CALL(invalidate, kinds);
  }

  CDCC_INTERFACE(Invalidation, "coredcc::Invalidation")
  {
    BIND_STRUCT_METHOD(st, invalidate, MARGS("kinds"));
  }
};

/**
 * Elements by handle. (Elements in the architecture, which is a graph's table in the
 * code.)
 *
 * - `topoStamp` changes whenever handles may mean other elements.
 * - `positions`: three numbers per handle, in the block's own space.
 */
struct ElementAccess : IfaceRef {
  double topoStamp() const
  {
    return CDCC_CALL(topoStamp);
  }
  int32_t elementCount(ElementDomain domain) const
  {
    return CDCC_CALL(elementCount, domain);
  }
  litestl::util::Vector<double> positions(const litestl::util::Vector<int32_t> &handles,
                                          ElementDomain domain) const
  {
    return CDCC_CALL(positions, handles, domain);
  }

  CDCC_INTERFACE(ElementAccess, "coredcc::ElementAccess")
  {
    BIND_STRUCT_METHOD(st, topoStamp, MARGS());
    BIND_STRUCT_METHOD(st, elementCount, MARGS("domain"));
    BIND_STRUCT_METHOD(st, positions, MARGS("handles", "domain"));
  }
};

/** Interface I of an object's data block, else of the object itself, else null. */
template <class I> I objectQuery(const Library &lib, BlockHandle object)
{
  if (const Transformable t = lib.query<Transformable>(object)) {
    ObjectInfo info;
    ChannelBlock channels;
    t.read(info, channels);
    if (I found = lib.query<I>(lib.find(info.data))) {
      return found;
    }
  }
  return lib.query<I>(object);
}

/** Tells everyone that a block's own data changed, other than through the datapath: its
 * Invalidation, if it has one, then the ChangeBus, where `kinds` are the change's
 * aspects: a graph kernel that uses others doesn't run. What isn't in a kind that a
 * kernel asked for isn't seen by it, so name all that changed. */
Status invalidateData(Context &ctx, BlockHandle block, InvalidateKinds kinds);

} // namespace coredcc
