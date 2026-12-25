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
 * - **Files:** a type whose model has `save` and `load` (both or neither) is saved with the
 *   library (BlockStorage::Payload, its `version` the payload's). The payload holds the
 *   parent, the flags, the locks, the channels (`read`) and the bytes `save` gives. A load
 *   and a duplicate call `load` with those bytes and the version they were written with;
 *   it makes the host's object, from the bytes alone, and returns its key, which must be
 *   free. coredcc then writes the channels back (`writeChannels`) and keeps the parent,
 *   flags and locks, without telling the host (`setParent` and the like): a host that
 *   needs them saves them itself. A duplicate is `load(save(key))`. A type without the
 *   slots is BlockStorage::Unspecified: a save of a library holding one fails, naming the
 *   type and the two slots (FailedPrecondition), and so does a duplicate (Unsupported).
 *   The host saves those objects. When it removes one and puts it back with its own undo, it calls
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
#include "coredcc/bind/library_facades.h"
#include "coredcc/bvh/box.h"
#include "coredcc/scene/eval_context.h"
#include "coredcc/scene/render_geometry.h"

namespace coredcc {

/** What an ObjectModel's `save` writes an object's bytes to, through objectBytesWrite.
 * Valid during that call only. */
class ObjectBytesSink {
public:
  litestl::util::Vector<uint8_t> bytes;
  /** Opaque. */
  static const litestl::binding::types::Struct<ObjectBytesSink> *defineBindings();
};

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
   * `geometryChanges` and `geometryMaterialNames` only with them. */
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
  bool hasGeometryMaterialNames() const
  {
    return CDCC_HAS(geometryMaterialNames);
  }
  void geometryMaterialNames(double key, MaterialNames &names) const
  {
    CDCC_CALL(geometryMaterialNames, key, names);
  }
  /** Saving (see "Files" above): `save` and `load` come together. */
  bool hasSave() const
  {
    return CDCC_HAS(save) && CDCC_HAS(load);
  }
  /** Writes the object's own state to `out`: what `load` needs to make it again. */
  Status save(double key, ObjectBytesSink &out) const
  {
    return CDCC_CALL(save, key, out);
  }
  /** Makes an object from what `save` wrote, with `version` (at most the type's), and
   * returns its new key. A throw is taken as the runtime's sticky error. */
  double load(const script::ScriptBytes &bytes, uint32_t version) const
  {
    return CDCC_CALL(load, bytes, version);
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
    BIND_OPTIONAL_METHOD(st, geometryMaterialNames, MARGS("key", "names"));
    BIND_OPTIONAL_METHOD(st, save, MARGS("key", "out"));
    BIND_OPTIONAL_METHOD(st, load, MARGS("bytes", "version"));
  }
};

} // namespace coredcc

namespace coredcc::script {

/**
 * Registers the object type `name` (dotted; the `core.` namespace is reserved), whose
 * objects have the transform type `transformType`, with the script object `model`, which
 * implements the space-separated ObjectModel slots in `slots`: `read`, `writeChannels`
 * and optionally `localBounds`, `release`, `setParent`, `setFlags`, `setLocks`, the
 * four of render geometry, and `save` with `load`. `version` (1 or more) is what `save`
 * writes; `load` gets that or an older one.
 *
 * - InvalidArgument for `geometryVersion` without `geometryFill` or the reverse, for
 * `geometryChanges` or `geometryMaterialNames` without them, for `save` without `load` or
 * the reverse, and for a version of 0.
 * - Under strict kits, FailedPrecondition outside a kit, before anything is registered.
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
                                 const string &slots,
                                 uint32_t version);

/** ObjectBytesSink: appends `bytes`. OutOfRange past 1 GiB. */
Status objectBytesWrite(ObjectBytesSink &sink, std::span<const uint8_t> bytes);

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
