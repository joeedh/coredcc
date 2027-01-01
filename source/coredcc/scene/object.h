#pragma once

#include "coredcc/api/context.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/field_layout.h"
#include "coredcc/scene/capabilities.h"
#include "coredcc/scene/overrides.h"
#include "coredcc/scene/transform_registry.h"

#include <memory>
#include <span>
#include <utility>

namespace coredcc {

namespace detail {

struct ObjectReadPlan; /* scene/object_layouts.h */

/** Nothing, or a T of its own: copies have copies. */
template <class T> class OwnCopy {
public:
  OwnCopy() = default;
  OwnCopy(const OwnCopy &b) : p_(b.p_ ? std::make_unique<T>(*b.p_) : nullptr)
  {
  }
  OwnCopy(OwnCopy &&) noexcept = default;
  OwnCopy &operator=(OwnCopy b) noexcept
  {
    p_ = std::move(b.p_);
    return *this;
  }
  void make()
  {
    p_ = std::make_unique<T>();
  }
  void reset()
  {
    p_.reset();
  }
  explicit operator bool() const
  {
    return p_ != nullptr;
  }
  T *operator->() const
  {
    return p_.get();
  }
  T *get() const
  {
    return p_.get();
  }

private:
  std::unique_ptr<T> p_;
};

} // namespace detail

/** coredcc's own object: a block of type kObjectType. */
inline constexpr const char *kObjectType = "coredcc.Object";
/** An empty struct. Blocks whose structs have it as their parent can be set as an
 * object's `data` through the datapath. */
inline constexpr const char *kObjectDataStruct = "coredcc.ObjectData";

/** What a Transformable block has by path: `name`, `flags`, `parent`, `data`,
 * `transform`, `transformType` and `locks`, through its Transformable. Blocks whose
 * structs have it as their parent, coredcc.Object among them, can be set as a parent or
 * an active object through the datapath, and are what a scene's collections have. Setting
 * what the Transformable has no slot for is Unsupported. */
inline constexpr const char *kSceneObjectStruct = "coredcc.SceneObject";

/** The data of a `coredcc.Object`. Implements Transformable. */
class Object {
  struct FileData;
  /* First, with `flags`: evaluating reads them, and the members up to `channels`, of
   * every object. */
  TypeId type_;
  uint64_t locks_ = 0;
  detail::OwnCopy<FileData> file_;

public:
  ObjectFlags flags = ObjectFlags::None;
  /** Kept alive by its children, also when it is in no scene. Deleting it doesn't delete
   * them. */
  OptRef<Object> parent;
  OptRef<void> data;
  /** Empty for an object of a file until its transform type is registered: read() has
   * them, and the locks. */
  ChannelBlock channels;

  /** The transform type's name, kept also while no such type is registered. */
  const litestl::util::string &transformType() const
  {
    return typeName_;
  }
  TypeId transformTypeId() const
  {
    return type_;
  }
  /** Any name. The Runtime learns it, so setTransformTypeId can come back to it. */
  void setTransformType(std::string_view name);

  /* Transformable. */
  void read(ObjectInfo &info, ChannelBlock &out) const;
  Status writeChannels(const ChannelBlock &in);
  Status setParentId(const BlockId &id);
  Status setTransformTypeId(const TypeId &type);
  Status setFlags(uint32_t f);
  Status setLocks(uint64_t locks);

  /* Files: fields of a schema, a layout per transform type and version
   * (scene/object_layouts.h, docs/schemas.md). What this build doesn't know is kept, and
   * written again: fields of a newer build, channels of a transform type that isn't there
   * or is of another version. The names `dataMatrix` (an offset of the data that children
   * don't have) and `parentKey` (a part of the parent) are reserved. */

  /** An error only for unread values that can't be written (UnreadFields::withPlain). */
  Status write(BlockWriter &out) const;
  /** An error for a payload that is wrong, or of the form before objects had a schema
   * (payload version 1). */
  Status readFrom(BlockReader &in);
  /**
   * BlockProvider::assign: what write() wrote, read into this object. Everything the
   * payload holds is replaced, the fields kept whole too (every write holds them, so a
   * payload without them is of a state without them). On an error nothing has changed.
   */
  Status assign(BlockReader &in);
  /** Reads the file's channels, if the transform type is there and can
   * (TransformModel::upgrade). An error is sticky. True if the references the object holds
   * changed (an upgrade removed a field that held some): the caller reports that to the
   * Library (noteRefsChanged(block)). readObject does all of this; read(), which is const,
   * resolves only when no reference would change. */
  bool resolve();
  /** Whether its channels wait for the transform type: reading the object may resolve them,
   * which changes what write() writes. */
  bool waiting() const
  {
    return file_ && file_->pending;
  }
  /**
   * The fields of a file that this build doesn't consume, kept whole (their bytes, field
   * type and def or none, present or absent): of a newer build, holding pointers, values a
   * channel or an own field refuses, and, while the object waits for its transform type,
   * the type's channels. They are written back first, in their order, before the object's
   * own fields, and an own field one of them is named like is written present, so a reader
   * that takes the last field of a name takes the object's. They stay with the object
   * whatever its transform type, and every write writes them.
   *
   * A payload whose schema ends in the layout this build writes for its record is read by
   * position: the fields before that layout stay kept, whatever their names, so nothing
   * drops them in this build: not an edit, a change of transform type, a save and reload,
   * a copy or an undo. Any other payload is read by name: another build's file, an upgrade
   * (which may also remove or rewrite fields), and the transform type's arrival in place.
   * By name, the two kinds of field differ:
   * - An own field (and a numbered `channels`) takes only the last field of its name, the
   *   writer's own, which it writes present when it keeps one of that name. Every earlier
   *   one is kept whole, though the own field would take it. If that last one is absent
   *   (a writer before the own fields were written present, or a hand-built file), the own
   *   field keeps its default, and the earlier ones are still kept.
   * - A channel takes each field of its name in turn: each one it accepts is consumed, and
   *   the last accepted stands. Only those it refuses are kept.
   *
   * A waiting object's type arrives one of two ways, which differ only in such an earlier
   * field. Saved while it waits, it writes the type's channels it kept, then its own fields:
   * a load where the type exists finds that layout at the end and reads by position, so an
   * earlier kept field named like a channel (a Float `size` 2.5 before the channel `size`)
   * stays kept. When the type is registered while the object waits (readObject then), the
   * kept fields are read by name, and the channel `size` consumes that 2.5, the later
   * `size` standing. The channels' values are the same either way.
   *
   * A pointer field among them counts the object as a user of its target for as long as
   * the object has it: the target survives garbage collection and save-time pruning.
   */
  const UnreadFields &unreadFields() const
  {
    static const UnreadFields none;
    return file_ ? file_->fields : none;
  }
  /** What an upgrade of the file's channels (TransformModel::upgrade) added or rewrote that
   * no channel takes: plain values by name, written plain whatever the type. Everything else
   * this build doesn't consume is in unreadFields(). */
  std::span<const BlockEntry> unread() const
  {
    return file_ ? std::span<const BlockEntry>(file_->unread.data(), size_t(file_->unread.size()))
                 : std::span<const BlockEntry>();
  }
  /** Every reference, for the provider. */
  template <class Fn> void forEachCell(Fn &&fn)
  {
    fn(parent.cell());
    fn(data.cell());
    if (file_) {
      file_->fields.forEachCell(fn);
      forEachCellOf(file_->unread, fn);
    }
  }
  uint64_t byteSize() const;

  explicit Object(Runtime *rt) : rt_(rt)
  {
  }
  static litestl::binding::types::Struct<Object> *defineBindings();

private:
  template <class Entries, class Fn> static void forEachCellOf(Entries &entries, Fn &&fn)
  {
    for (BlockEntry &e : entries) {
      for (RefCell &c : e.refs) {
        fn(c);
      }
    }
  }
  /* What few objects have. In the object itself it took 1.8 KB of each one, and
   * evaluating many was slower by half. */
  struct FileData {
    UnreadFields fields;

    /* The transform type its version, locks and plan are of. After a change to another
     * type those aren't the object's; the kept fields are, whatever the type. */
    litestl::util::string type;
    /* What an upgrade of the file's channels left that no channel takes. */
    litestl::util::Vector<BlockEntry, 1> unread; /* rare: one inline entry, not four */
    /* Names of locked channels that this build doesn't know. */
    litestl::util::string locks;
    uint32_t version = 0;
    /* The type's channels are in `fields`, not read yet. */
    bool pending = false;
    bool upgradeFailed = false;
    /* While pending: how the payload was read, and is written back. */
    std::shared_ptr<const detail::ObjectReadPlan> plan;
  };
  /* If there is something of the type that the object has now. */
  const FileData *fileOfType() const
  {
    return file_ && file_->type == typeName_ ? file_.get() : nullptr;
  }
  bool upgrade(const TransformType &type, litestl::util::Vector<BlockEntry> &entries);
  /* resolve(); with `keepRefs`, an upgrade that would change the references held isn't
   * kept, since read(), which is const, can't report it. */
  bool resolveFile(bool keepRefs);
  void takeLocks(const TransformType *type);
  void dropFileData(bool versionKnown);
  friend class ObjectReadView;

  Runtime *rt_;
  litestl::util::string typeName_;
};

/** A new Object with a transform type's defaults. */
Result<BlockHandle>
newObject(Library &lib, std::string_view name, std::string_view transformType);

/** How an object's evaluation went. */
enum class EvalStatus : int32_t {
  Ok = 0,
  /** Its transform isn't finite, or its channels are another type's. It is where its
     parent is. */
  Invalid = 1,
  /** Its transform model, its Transformable, or what drives it failed. It is where its
     parent is. */
  ModelFailed = 2,
  /** Its transform type isn't registered. It is where its parent is. */
  MissingModel = 3,
  /** It is its own ancestor. It has no parent until that changes. */
  Cycle = 4,
  /** It isn't Transformable. It is at the origin. */
  NoTransform = 5,
  /** A place that holds no object: the one that was there left the scene, and no other
     took the place yet. Its handle in Scene::evaluatedObjects is null; it is no member,
     has no parent, no data and no bounds. */
  Vacant = 6,
};

/** A model's answer, with what stands in for a bad one. `error` gets the first exception.
 */
EvalStatus evaluateObject(Runtime &rt,
                          const TransformType *type,
                          const EvalContext &ctx,
                          const TransformState &parent,
                          TransformState &out,
                          Status &error);

/* What commands use: computed from the objects themselves, and what drives them, never
 * from the last evaluation. They are Busy while a scene or a graph evaluates, and fail
 * while an error is pending. A parent that isn't Live counts as none. `time` is in
 * seconds. */

/** The state of an object. */
Result<TransformState> computeState(const Library &lib, BlockHandle object, double time);
/** The state of an object's parent: the identity without one. */
Result<TransformState>
computeParentState(const Library &lib, BlockHandle object, double time);
/** The point that an object turns about, in world space: where a gizmo for it belongs. */
Result<double3> computePivot(const Library &lib, BlockHandle object, double time);
/** Channels that put an object at `target` (see solveWorld). Writes nothing. Locked
 * channels stay. */
Result<ChannelBlock> setWorldOf(const Library &lib,
                                BlockHandle object,
                                const mat4d &target,
                                SetWorldMode mode,
                                double time);
/** Whether `ancestor` is `object` or above it. */
bool isSelfOrAncestor(const Library &lib, BlockHandle ancestor, BlockHandle object);

/** An object's Transformable, read. */
struct ObjectRead {
  Transformable iface;
  ObjectInfo info;
  ChannelBlock channels;
  /** Null if it isn't registered. */
  const TransformType *type = nullptr;
  OwnerKey owner;
  /* Of readObjectAt. */
  ChannelOverrides overrides;
  double time = 0.0;

  /** What its model is given. */
  EvalContext ctx() const
  {
    return overrides.any() ? EvalContext(channels, time, overrides.values, overrides.mask)
                           : EvalContext(channels, time);
  }
  /** The context that a tool moving the object gives to a solver: ctx() plus the
   * locks. */
  EvalContext solveContext() const
  {
    return ctx().withLocks(info.locks);
  }
};
Result<ObjectRead> readObject(const Library &lib, BlockHandle object);
/** The same, with what drives its channels at `time` (OverrideProvider). */
Result<ObjectRead> readObjectAt(const Library &lib, BlockHandle object, double time);

/** Stores an object's channels, and posts a change of its `transform`. */
Status writeTransform(Context &ctx, BlockHandle object, const ChannelBlock &channels);
/** Stores another transform type and its channels. */
Status writeTransformType(Context &ctx,
                          BlockHandle object,
                          TypeId type,
                          const ChannelBlock &channels);
/** Stores an object's flags, and posts a change of its `flags`. Unsupported for one that
 * can't. */
Status writeFlags(Context &ctx, BlockHandle object, ObjectFlags flags);
/** Stores which of an object's channels are locked, and posts a change of its `locks`. */
Status writeLocks(Context &ctx, BlockHandle object, uint64_t locks);
/** Stores an object's parent (null for none), and posts a change of its `parent`. Doesn't
 * look for cycles. */
Status writeParent(Context &ctx, BlockHandle object, const BlockId &parent);

/** Registers the scene's types (idempotent): the transform types, the capabilities, the
 * blocks coredcc.Object and coredcc.Scene, their structs, and the owner of the results.
 * When one of the names is taken it fails, and again each time. */
Status registerSceneTypes(Runtime &rt);

namespace detail {
Status registerObjectType(Runtime &rt);
Status registerSceneType(Runtime &rt);
Status registerEvaluated(Runtime &rt);
/** Whether that was done: the last thing registerSceneTypes does. */
bool evaluatedRegistered(Runtime &rt);
/** The struct of coredcc.SceneObject: what any Transformable block has by path. Its
 * `attachments` keep a pointer to `rt`. */
ApiStruct sceneObjectStruct(Runtime &rt);
/** The struct of coredcc.Object. */
ApiStruct objectStruct();
/** The Live block an id names, or null. */
BlockHandle liveBlock(const Library &lib, const BlockId &id);
/** The root of the block that `cell` names, or a null PointerRef unless it is Live. */
PointerRef blockRoot(Context &ctx, BlockHandle h);
} // namespace detail

} // namespace coredcc

namespace litestl::binding {
/** EvalStatus, bound as an enum (scene/bindings.cc). */
template <> struct Binder<coredcc::EvalStatus> {
  static const BindingBase *bind();
};
} // namespace litestl::binding
