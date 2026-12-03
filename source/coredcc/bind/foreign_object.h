#pragma once

/** \file
 * Object types whose objects are a script host's (P6b step 5): faberforge's scene objects
 * seen by coredcc. A C++ shim implements BlockProvider, Transformable, Spatial and
 * Invalidation for the type, and forwards to one script object per type, the type's
 * ObjectModel, which gets the object's key as an argument.
 *
 * - **Data:** a block's data is a small C++ record holding the key, the parent, the flags
 *   and the locks. The script keeps a map from key to its own object. A key names one
 *   object of its type in a Runtime, across its Libraries.
 * - **Parent, flags and locks** are coredcc's. The optional slots `setParent`, `setFlags`
 *   and `setLocks` tell the host of each change (a command, its undo and redo) before it
 *   is kept, so the host can follow it, or refuse it with an error.
 * - **Channels** are those of the type's transform type, which may be a script's too
 *   (registerForeignTransformType).
 * - **Bounds** are `localBounds`, in the object's own space: coredcc applies the world
 *   matrix. The scene evaluator keeps them until a notice of the block's positions or
 *   topology (invalidateData, notifyChanged, or coredcc's own change of the object, whose
 *   notice covers every aspect), a notice of everything, or a new epoch.
 * - **Inside a slot** everything that takes a Context is Busy, as in a transform model's.
 *   A host whose own change listeners call coredcc must keep `writeChannels` from
 *   reaching them.
 * - **Files:** the type has no `serialize`, and BlockStorage::Unspecified, so a save of a
 *   library holding one fails and names the type (FailedPrecondition), and so does a
 *   duplicate (Unsupported). The host saves its objects. When it removes one and puts it back with its own undo, it calls
 *   blockHostDestroyed and blockHostRestored, which push no undo.
 * - **release(key)** is called once, when the block is destroyed for good: the Library
 *   going, or the record of the command that deleted it leaving the history
 *   (clearHistory, or eviction when a new command or a smaller budget pushes it out). So
 *   it can run inside `invoke`, `clearHistory` and the like, where every coredcc call is
 *   Busy. Not at Node exit after the foreign
 *   host is gone: the first failure per type is written to stderr, the rest are not.
 * - **Render geometry** (scene/render_geometry.h): a type whose model has
 *   `geometryVersion` and `geometryFill` gives triangles, written through the facades of
 *   bind/geometry_facades.h. `geometryChanges` is optional: without it every other version
 *   is a fill of everything. The script keeps the geometry in its own state.
 * - **Threads:** the slots are called on the thread that calls coredcc.
 */

#include "coredcc/base/iface/iface.h"
#include "coredcc/bind/facades.h"
#include "coredcc/bvh/box.h"
#include "coredcc/scene/eval_context.h"
#include "coredcc/scene/render_geometry.h"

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
  /** The object's parent is now `parent` (pointer text, "" for none). `parentKey` is the
   * parent's key if it is a script's object too, else NaN. An error refuses the change. */
  bool hasSetParent() const
  {
    return CDCC_HAS(setParent);
  }
  Status setParent(double key, const litestl::util::string &parent, double parentKey) const
  {
    return CDCC_CALL(setParent, key, parent, parentKey);
  }
  /** Its ObjectFlags are now `flags`. An error refuses the change. */
  bool hasSetFlags() const
  {
    return CDCC_HAS(setFlags);
  }
  Status setFlags(double key, uint32_t flags) const
  {
    return CDCC_CALL(setFlags, key, flags);
  }
  /** Its locks (ObjectLocks bits, which fit in 53) are now `locks`. */
  bool hasSetLocks() const
  {
    return CDCC_HAS(setLocks);
  }
  Status setLocks(double key, double locks) const
  {
    return CDCC_CALL(setLocks, key, locks);
  }
  /** RenderGeometry's slots, told which object. The first two come together, and
   * `geometryChanges` only with them. */
  bool hasGeometry() const
  {
    return CDCC_HAS(geometryVersion) && CDCC_HAS(geometryFill);
  }
  double geometryVersion(double key) const
  {
    return CDCC_CALL(geometryVersion, key);
  }
  Status geometryFill(double key, GeometrySink &sink) const
  {
    return CDCC_CALL(geometryFill, key, sink);
  }
  bool hasGeometryChanges() const
  {
    return CDCC_HAS(geometryChanges);
  }
  void geometryChanges(double key, double since, GeometryChangeSink &sink) const
  {
    CDCC_CALL(geometryChanges, key, since, sink);
  }

  CDCC_INTERFACE(ObjectModel, "coredcc::ObjectModel")
  {
    BIND_STRUCT_METHOD(st, read, MARGS("key", "channels"));
    BIND_STRUCT_METHOD(st, writeChannels, MARGS("key", "channels"));
    BIND_OPTIONAL_METHOD(st, localBounds, MARGS("key"));
    BIND_OPTIONAL_METHOD(st, release, MARGS("key"));
    BIND_OPTIONAL_METHOD(st, setParent, MARGS("key", "parent", "parentKey"));
    BIND_OPTIONAL_METHOD(st, setFlags, MARGS("key", "flags"));
    BIND_OPTIONAL_METHOD(st, setLocks, MARGS("key", "locks"));
    BIND_OPTIONAL_METHOD(st, geometryVersion, MARGS("key"));
    BIND_OPTIONAL_METHOD(st, geometryFill, MARGS("key", "sink"));
    BIND_OPTIONAL_METHOD(st, geometryChanges, MARGS("key", "since", "sink"));
  }
};

} // namespace coredcc

namespace coredcc::script {

/**
 * Registers the object type `name` (dotted; the `core.` namespace is reserved), whose
 * objects have the transform type `transformType`, with the script object `model`, which
 * implements the space-separated ObjectModel slots in `slots`: `read`, `writeChannels`
 * and optionally `localBounds`, `release`, `setParent`, `setFlags`, `setLocks`, and the
 * three of render geometry.
 *
 * - InvalidArgument for `geometryVersion` without `geometryFill` or the reverse, and for
 * `geometryChanges` without them.
 * - Takes one count of `model`, whatever the outcome, and releases it on failure, else
 * with the Runtime.
 * - The transform type must be registered. A struct of the type's name is registered for
 * the datapath, under coredcc.SceneObject.
 * - Busy while a scene or a graph evaluates.
 * - Errors start with the facade's name. A refused registration leaves nothing of the
 * type's behind; its client (the name's first part) may stay registered, which is
 * harmless.
 */
Status registerForeignObjectType(Context &ctx,
                                 const string &name,
                                 const string &transformType,
                                 uint32_t model,
                                 const string &slots);

/** A new object of the foreign type `type` for the host's object `key` (a whole number
 * within +-2^53), named `name`: a pointer to it. It is a Root block, made without undo:
 * the host's object exists already. Link it into a scene with core.scene.link.
 * AlreadyExists while an object of the type has the key, in any Library of the Runtime;
 * the key is free again once that block is destroyed (release). */
ValueResult
newForeignObject(Context &ctx, const string &type, double key, const string &name);

/** The key of a foreign object (pointer text). NotFound for another block. */
FloatResult foreignObjectKey(Context &ctx, const string &object);

} // namespace coredcc::script
