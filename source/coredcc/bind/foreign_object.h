#pragma once

/** \file
 * Object types whose objects are a script host's (P6b step 5): faberforge's scene objects
 * seen by coredcc. A C++ shim implements BlockProvider, Transformable, Spatial and
 * Invalidation for the type, and forwards to one script object per type, the type's
 * ObjectModel, which gets the object's key as an argument.
 *
 * - **Data:** a block's data is a small C++ record holding the key, the parent, the flags
 *   and the locks. The script keeps a map from key to its own object.
 * - **Channels** are those of the type's transform type, which may be a script's too
 *   (registerForeignTransformType).
 * - **Bounds** are `localBounds`, in the object's own space: coredcc applies the world
 *   matrix. They are kept until the host calls invalidateData on the block.
 * - **Inside a slot** everything that takes a Context is Busy, as in a transform model's.
 *   A host whose own change listeners call coredcc must keep `writeChannels` from
 *   reaching them.
 * - **Files:** the type has no `serialize`, and BlockStorage::Unspecified, so a save of a
 *   library holding one fails and names the type. The host saves its objects, and calls
 *   onHostDestroyed and onHostRestored.
 * - **release(key)** is called once, when the block is destroyed for good (a collection,
 *   or the Library going). Not at Node exit after the foreign host is gone.
 * - **Threads:** the slots are called on the thread that calls coredcc.
 */

#include "coredcc/base/iface/iface.h"
#include "coredcc/bind/facades.h"
#include "coredcc/bvh/box.h"
#include "coredcc/scene/eval_context.h"

namespace coredcc {

/** What a script implements for an object type: one per type, told which object by key. */
struct ObjectModel : IfaceRef {
  /** Fills `channels`, which has the transform type's count of them. */
  void read(double key, ChannelBlock &channels) const
  {
    CDCC_CALL(read, key, channels);
  }
  Status writeChannels(double key, const ChannelBlock &channels) const
  {
    return CDCC_CALL(writeChannels, key, channels);
  }
  bool hasLocalBounds() const
  {
    return CDCC_HAS(localBounds);
  }
  /** The bounds of the object's data in its own space; empty for none. */
  Box3d localBounds(double key) const
  {
    return CDCC_CALL(localBounds, key);
  }
  bool hasRelease() const
  {
    return CDCC_HAS(release);
  }
  void release(double key) const
  {
    CDCC_CALL(release, key);
  }

  CDCC_INTERFACE(ObjectModel, "coredcc::ObjectModel")
  {
    BIND_STRUCT_METHOD(st, read, MARGS("key", "channels"));
    BIND_STRUCT_METHOD(st, writeChannels, MARGS("key", "channels"));
    BIND_OPTIONAL_METHOD(st, localBounds, MARGS("key"));
    BIND_OPTIONAL_METHOD(st, release, MARGS("key"));
  }
};

} // namespace coredcc

namespace coredcc::script {

/**
 * Registers the object type `name` (dotted; the `core.` namespace is reserved), whose
 * objects have the transform type `transformType`, with the script object `model`, which
 * implements the space-separated ObjectModel slots in `slots`: `read`, `writeChannels`
 * and optionally `localBounds` and `release`.
 *
 * - Takes one count of `model`, whatever the outcome, and releases it on failure, else
 * with the Runtime.
 * - The transform type must be registered. A struct of the type's name is registered for
 * the datapath, under coredcc.SceneObject.
 * - Busy while a scene or a graph evaluates. A refused registration leaves nothing behind.
 */
Status registerForeignObjectType(Context &ctx,
                                 const string &name,
                                 const string &transformType,
                                 uint32_t model,
                                 const string &slots);

/** A new object of the foreign type `type` for the host's object `key` (a whole number
 * within +-2^53), named `name`: a pointer to it. It is a Root block, made without undo:
 * the host's object exists already. Link it into a scene with core.scene.link. */
ValueResult newObject(Context &ctx, const string &type, double key, const string &name);

/** The key of a foreign object (pointer text). NotFound for another block. */
FloatResult foreignObjectKey(Context &ctx, const string &object);

} // namespace coredcc::script
