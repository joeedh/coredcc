#pragma once

/** \file
 * ApiStruct and ApiMember: the data model the datapath exposes, which need not match
 * the C++ layout (architecture §5), and ApiRegistry, where structs and runtime owners
 * are registered.
 */

#include "coredcc/api/aspects.h"
#include "coredcc/api/context.h"
#include "coredcc/lib/block.h"
#include "coredcc/lib/registry.h"
#include "coredcc/props/def.h"

#include "litestl/util/function.h"
#include "litestl/util/map.h"
#include "litestl/util/vector.h"

#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <type_traits>

namespace coredcc {

/** A value member's accessor. An empty `set` makes the member read-only. */
struct ValueAccessor {
  /** The value, of the def's kind; or Undefined, which only an Optional member may give
   * (any other reads as an Internal error). */
  litestl::util::function<PropValue(const PointerRef &self, Context &ctx)> get;
  /** Receives a value already coerced to the member's def: Undefined for an Optional
   * member that is being unset. Then `set(get())` puts an unset member back, and it needs
   * no `save` for undo. */
  litestl::util::function<Status(
      const PointerRef &self, Context &ctx, const PropValue &v)>
      set;
  /** Puts a stored value back, into the same member of the same instance. */
  using RestoreFn = litestl::util::function<Status(const PointerRef &self, Context &ctx)>;
  /** What `save` returns. */
  struct Stored {
    RestoreFn restore;
    /** About what it keeps, for the undo history's budget. */
    uint64_t bytes = 0;
  };
  /**
   * Optional, for a member that `set(get())` would change: one that can be unset, where
   * `get` gives a default, or that stores more than `get` gives. Returns what puts back
   * what is stored now, without checks. Undo then uses it; it must not keep pointers into
   * the instance.
   */
  litestl::util::function<Stored(const PointerRef &self, Context &ctx)> save = {};
  /**
   * The stored view of a value that keeps Pointers inside a List or StructValue: every
   * pointer the member keeps, also one to a block that isn't Live, which `get` leaves out
   * (as a Pointer member reads empty). A settable member whose def holds such pointers
   * must have it. Undo keeps this view and puts it back with setStoredValue, and a write
   * of one part starts from it, so the links `get` doesn't show aren't lost.
   *
   * A block's bag gives it with BagRefs::value, and `get` with BagRefs::liveValue.
   *
   * With `save` too, undo puts back what `save` kept (its restore, unchecked) and not this
   * view; this view still names the blocks undo pins, and a write of one part starts from
   * it. A member that can be unset needs that: this view of an unset member is its default,
   * which setStoredValue would make set (custom properties' lists of pointers).
   */
  litestl::util::function<PropValue(const PointerRef &self, Context &ctx)> getStored = {};
  /**
   * Optional, for a member whose `get` gives a default in place of a stored value that its
   * def doesn't accept (from a file, or an older version of a type): an error that says so,
   * or OK while `get` gives what is stored. An edit of a part of a list or struct starts
   * from the read value, so it would write the default over everything stored. It is refused
   * with this error instead (checkStoredFits). A write of the whole value isn't.
   */
  litestl::util::function<Status(const PointerRef &self, Context &ctx)> checkStored = {};
};

/** A Pointer member: a nested struct, static or resolved per instance. */
struct PointerAccessor {
  /** The target, with its owner set when it lives in another block. A null `data` is no
   * target, which reads as Undefined. The type may be left null: `target` or `refine`
   * supplies it. */
  litestl::util::function<PointerRef(const PointerRef &self, Context &ctx)> get;
  /** Optional: makes the pointer settable (a null target clears it). */
  litestl::util::function<Status(
      const PointerRef &self, Context &ctx, const PointerRef &target)>
      set;
  /** The target struct when it is static. */
  StructId target;
  /** Otherwise the struct of a given target, from `candidates` (declared so paths
   * through it can be checked statically). Subtypes of either are accepted. */
  litestl::util::function<StructId(const PointerRef &target)> refine;
  litestl::util::Vector<StructId, 1> candidates;
  /**
   * The target's own address, for a settable pointer whose targets live inside the same
   * owner (`activeBrush` into `brushes`). Without it, a Pointer value or a canonical
   * path through the pointer could only say "whatever this points at now", which undo
   * can't use, so reading or walking such a pointer is Unsupported. Pointers into
   * another owner don't need it: they must return that owner's root struct.
   */
  litestl::util::function<StableRef(
      const PointerRef &self, Context &ctx, const PointerRef &target)>
      address;
  /**
   * Optional, for a settable pointer to a block: the RefCell it is stored in (null for
   * none). Undo then restores a link to a block that isn't Live (a placeholder, a deleted
   * block): such a link reads as null, so setting the read value back would lose it.
   */
  litestl::util::function<RefCell *(const PointerRef &self, Context &ctx)> cell;
  /**
   * A pointer to any block's root struct (`coredcc.CustomPointer.value`): it has no static
   * `target`, `candidates` or `refine`, and no `address`. The target it may hold is the one
   * its effective def names (TargetMeta, which the member's dynamic hook gives per
   * instance), checked at run time:
   * - `get` returns a block's root, with its type and the block as its owner (a null type
   *   is TypeMismatch); a path through it restarts
   *   at that block, also when it is the holder's own (a pointer to the block itself);
   * - resolving through it, reading it and writing it are TypeMismatch when the target
   *   isn't of that struct; a write also refuses a target that isn't a block's root;
   * - a static check of a path through it answers "can't tell" (StaticResolution::unknown);
   *   the catalog gives it no targets, so its TS type's target is `unknown`; a command
   *   input can't take it as `fromContext` (bind/input_spec.cc).
   */
  bool anyBlock = false;
};

/** A Collection member. `keyOf` is mandatory: undo stores items by key. */
struct CollectionAccessor {
  litestl::util::function<int64_t(const PointerRef &self, Context &ctx)> length;
  litestl::util::function<PointerRef(const PointerRef &self, Context &ctx, int64_t index)>
      at;
  /** By a string key or a handle; a null result means no such item. Optional when
   * `find` is set. */
  litestl::util::function<PointerRef(
      const PointerRef &self, Context &ctx, const KeySegment &key)>
      lookup;
  /**
   * Optional, used in place of `lookup` when set: the same, but it may say why there is
   * no item. Resolving returns its error as given, with the path segment's position: a
   * key spelled wrong (InvalidArgument), or one that names two items. An ok null result
   * is NotFound, as from `lookup`.
   */
  litestl::util::function<Result<PointerRef>(
      const PointerRef &self, Context &ctx, const KeySegment &key)>
      find;
  /** A stable key for `item`: a StringKey or a Handle segment. */
  litestl::util::function<KeySegment(
      const PointerRef &self, Context &ctx, const PointerRef &item)>
      keyOf;
  /** Optional: `list.active`. */
  litestl::util::function<PointerRef(const PointerRef &self, Context &ctx)> active;
  /**
   * Optional: the settable Pointer member, of the struct the collection is in, that holds
   * the active item. Writing `list.active` then writes that member. Watch or read the
   * member itself where there may be no active item: `list.active` is NotFound then.
   */
  litestl::util::string activeMember;
  /** The items' struct (an item's own `type`, when set, wins). */
  StructId itemStruct;
  /** Optional, for static checks of paths: the struct of the item with this key, or why
   * there is none. Without it, an item is an `itemStruct` or inherits from it. */
  litestl::util::function<Result<StructId>(const KeySegment &key)> staticItem;
};

using MemberUpdateFn =
    litestl::util::function<void(const PointerRef &self, Context &ctx)>;
/** Patches a copy of the member's def for one instance, with the Context (the props
 * hook can't see one). */
using MemberDynamicFn =
    litestl::util::function<void(PropertyDef &def, const PointerRef &self, Context &ctx)>;

enum class MemberKind : uint8_t { Value, Pointer, Collection };

class ApiMember {
public:
  ApiMember(PropertyDef def) : def_(std::move(def))
  {
  }

  /** Called after every successful set through setValue (step 5). */
  ApiMember &update(MemberUpdateFn fn)
  {
    update_ = std::move(fn);
    return *this;
  }
  ApiMember &dynamic(MemberDynamicFn fn)
  {
    dynamic_ = std::move(fn);
    return *this;
  }
  /** How setValueUndo makes a write to this member undoable, in place of a
   * `core.property.set` command. It wins over the owner block type's
   * `BlockTypeInfo::setUndo`; so does the member's NoUndo flag. */
  ApiMember &undoHandler(SetUndoFn fn)
  {
    undoHandler_ = std::move(fn);
    return *this;
  }
  /**
   * The aspects of its owner that a write to this member changes (api/aspects.h): what
   * the two datapath write paths post to change listeners, `setValue` (with
   * setStoredValue) and the `core.property.set` command (its exec, undo and redo).
   * kAllAspects, the default, is every aspect, as for a member that doesn't say.
   *
   * - A write below the member (a vector's component, a field of a struct value, an item
   *   of a list) posts the member's aspects. A member of a struct reached through a
   *   pointer or a collection says for itself; the owner posted is still its block.
   * - A dynamic hook (`dynamic`) doesn't change them.
   * - Zero is allowed, but prefer kOtherAspect: a graph kernel that follows the block with
   *   every aspect doesn't run again after a write of zero aspects, since graphs move a
   *   version only when the change shares a bit with what the kernel follows.
   * - Only the write posts these. An `update` hook that calls `notify` itself adds a post
   *   of every aspect; a block type's `setUndo` handler and a snapshot undo post their own.
   * - Watchers go by owner and member, not by aspects: they hear every write.
   * - **kOtherAspect only for what no capability reads:** tag a member with it only if no
   *   capability of its owner's type (Spatial, RenderGeometry, Transformable, anything
   *   the scene evaluator reads) is computed from it. A wrong tag gives stale results
   *   with no error. A finer bit is later added beside kOtherAspect, never in place of it.
   */
  ApiMember &posts(ChangeAspects aspects)
  {
    posts_ = aspects;
    return *this;
  }

  const PropertyDef &def() const
  {
    return def_;
  }
  const char *name() const
  {
    return def_.apiName().c_str();
  }
  MemberKind kind() const
  {
    return def_.kind() == PropKind::Pointer      ? MemberKind::Pointer
           : def_.kind() == PropKind::Collection ? MemberKind::Collection
                                                 : MemberKind::Value;
  }
  /** Read-only by flag, or for lack of a setter. */
  bool readOnly() const;

  const ValueAccessor &value() const
  {
    return value_;
  }
  const PointerAccessor &pointer() const
  {
    return pointer_;
  }
  const CollectionAccessor &collection() const
  {
    return collection_;
  }
  const MemberUpdateFn &updateFn() const
  {
    return update_;
  }
  const SetUndoFn &undoHandlerFn() const
  {
    return undoHandler_;
  }
  /** Whether a hook patches its def: items, range and access then depend on the instance.
   */
  bool isDynamic() const
  {
    return def_.isDynamic() || bool(dynamic_);
  }
  const MemberDynamicFn &dynamicFn() const
  {
    return dynamic_;
  }
  /** What a write to it posts: see `posts`. */
  ChangeAspects postedAspects() const
  {
    return posts_;
  }

private:
  friend class ApiStruct;
  PropertyDef def_;
  ValueAccessor value_;
  PointerAccessor pointer_;
  CollectionAccessor collection_;
  MemberUpdateFn update_;
  MemberDynamicFn dynamic_;
  SetUndoFn undoHandler_;
  ChangeAspects posts_ = kAllAspects;
};

namespace detail {
template <class M> constexpr int arrayLength()
{
  if constexpr (std::is_array_v<M>) {
    return int(std::extent_v<M>);
  } else {
    return 0;
  }
}
} // namespace detail

/**
 * A struct of the data model: an id, UI text, an optional parent whose members it
 * inherits, and ordered members. Build it, then register it with ApiRegistry, which
 * makes it immutable. A returned ApiMember& is valid until the next add.
 */
class ApiStruct {
public:
  explicit ApiStruct(std::string_view name);

  ApiStruct &uiName(std::string_view s);
  ApiStruct &description(std::string_view s);
  ApiStruct &parent(StructId parent);

  ApiMember &add(PropertyDef def, ValueAccessor accessor);
  /** A value member stored in a field of T: bool, an integer, an enum, float, double,
   * litestl string, or a float/double array of the def's component count.
   *
   * For a List, StructValue or Bytes def: a PropValue field, which keeps the value as it
   * is set (the def has coerced it); a litestl Vector of doubles, floats, integers,
   * bools or strings for a list of those, which is made into a value at each read; and a
   * Vector<uint8_t> for bytes. A field type that the def's kind doesn't go with fails a
   * check here. A vector field past a value's limits (2^24 items, 64 MiB) reads as an
   * error. */
  template <class T, class M> ApiMember &addField(PropertyDef def, M T::*field);
  ApiMember &addPointer(PropertyDef def, PointerAccessor accessor);
  ApiMember &addCollection(PropertyDef def, CollectionAccessor accessor);

  StructId id() const
  {
    return id_;
  }
  const litestl::util::string &name() const
  {
    return name_;
  }
  const litestl::util::string &uiNameText() const
  {
    return uiName_;
  }
  const litestl::util::string &descriptionText() const
  {
    return description_;
  }
  StructId parentId() const
  {
    return parent_;
  }
  int memberCount() const
  {
    return int(members_.size());
  }
  const ApiMember &member(int i) const
  {
    return members_[i];
  }
  /** This struct's own member (not its parent's), or null. */
  const ApiMember *findOwn(std::string_view name) const;

private:
  StructId id_;
  litestl::util::string name_;
  litestl::util::string uiName_;
  litestl::util::string description_;
  StructId parent_;
  litestl::util::Vector<ApiMember, 1> members_;
};

/** Runtime owners' names are Type names that start with this. */
inline constexpr const char *kOwnerNamePrefix = "owner:";

/**
 * Registered structs and runtime owners. A Runtime extension.
 *
 * A **runtime owner** is non-block data addressable by StableRef: tool settings,
 * preferences, the LastUsedStore, the context root. It registers under a stable name;
 * its OwnerKey holds the name's id, and collisions are rejected.
 */
class ApiRegistry {
public:
  static constexpr const char *kExtName = "coredcc.ApiRegistry";

  /** Fills the Runtime's StructHierarchy with isA, for coerce with a Runtime. */
  explicit ApiRegistry(Runtime *rt);
  ~ApiRegistry();
  ApiRegistry(const ApiRegistry &) = delete;
  ApiRegistry &operator=(const ApiRegistry &) = delete;

  /**
   * Registers a struct after checking it: valid, uniquely named member defs; value
   * members with a getter; pointers with a getter and a static target or a refine with
   * candidates, and Optional if they have a cell; collections with length, at, lookup
   * and keyOf. A member that overrides one of a parent's keeps its kind, its target (or a
   * subtype of it) and Optional; this is checked whichever of the two registers first.
   */
  Result<const ApiStruct *> add(ApiStruct st);
  /**
   * Puts `st` in the place of the registered struct of the same name, after the checks of
   * `add`. What inherits from it is checked against the new members too. Paths find the
   * new members from then on, and watchers read theirs again (ChangeBus::bumpEpoch).
   *
   * The old struct is retired: `find` and the listing no longer have it, but pointers to
   * it and its members stay valid until the Runtime ends.
   *
   * - NotFound if no struct has the name; InvalidArgument if `st` has another parent.
   * - Only the kit that owns the struct may do it, with its scope open; with no scope
   *   open, only a struct that nobody owns can be replaced. FailedPrecondition otherwise.
   * - Busy while a graph evaluates or a command runs.
   *
   * A replacement that fails changes nothing.
   */
  Result<const ApiStruct *> replace(ApiStruct st);
  /** What `replace` would say of `st`. */
  Status checkReplace(const ApiStruct &st) const;
  /**
   * Retires a struct. Its name can be registered again, by any kit. The conditions are
   * those of `replace`; also FailedPrecondition if a registered struct names it as its
   * parent, or a runtime owner is one.
   */
  Status remove(StructId id);
  /** What `remove` would say. */
  Status checkRemove(StructId id) const;
  /** Goes up with each struct that is added, replaced or removed: for what is computed
   * from the listing and kept. */
  uint64_t changes() const
  {
    return changes_;
  }
  const ApiStruct *find(StructId id) const;
  /** Registered structs, in registration order (for listings and static checks). A
   * replaced one keeps its place. */
  int structCount() const
  {
    return int(structs_.size());
  }
  const ApiStruct &structAt(int i) const
  {
    return *structs_[i];
  }
  /** `type` is `base` or has it among its parents. */
  bool isA(StructId type, StructId base) const;
  /** A member of `type` or of its parents. */
  const ApiMember *findMember(StructId type, std::string_view name) const;
  /** A NotFound Status for `name` in `type`, with suggestions from every member. */
  Status unknownMember(StructId type, std::string_view name) const;

  /** Registers a runtime owner; `data` returns its current instance. */
  Result<OwnerKey> addRuntimeOwner(std::string_view name,
                                   StructId type,
                                   litestl::util::function<void *()> data);
  /** The owner's instance, or a null PointerRef. */
  PointerRef runtimeOwner(const OwnerKey &owner) const;
  /** The PointerRef for a runtime owner by name (for a Context root). */
  PointerRef runtimeOwner(std::string_view name) const;

  Status validate() const;

private:
  struct Owner {
    StructId type;
    litestl::util::function<void *()> data;
  };
  /* The member of the same name in a struct `st` inherits from, if one is registered. */
  const ApiMember *inherited(const ApiStruct &st, std::string_view name) const;
  /* What add and replace check of the struct alone. */
  static Status checkMembers(const ApiStruct &st);
  /* The check of overrides: against the structs `st` inherits from and, with `below`,
   * those that inherit from it. */
  Status checkOverrides(const ApiStruct &st, bool below) const;
  /* What replace and remove check of the registered struct; `what` names the call. */
  Status checkChange(StructId id, std::string_view name, const char *what) const;
  void retire(ApiStruct *old);

  Runtime &rt_;
  litestl::util::Vector<ApiStruct *> structs_;
  /* Replaced and removed ones: something may still have a pointer to a member. */
  litestl::util::Vector<ApiStruct *> retired_;
  litestl::util::Map<uint64_t, ApiStruct *> byId_;
  uint64_t changes_ = 0;
  litestl::util::Map<uint64_t, Owner> owners_;
  /* Parents that a registered struct names and that weren't registered then. */
  litestl::util::Map<uint64_t, bool> awaited_;
};

/* ---- field accessors ---- */

namespace detail {

/* The item type of a litestl Vector field, or void. */
template <class M> struct VectorItem {
  using type = void;
};
template <class E, int N> struct VectorItem<litestl::util::Vector<E, N>> {
  using type = E;
};


template <class M> PropValue fieldToValue(const M &field, PropKind kind)
{
  if constexpr (std::is_array_v<M>) {
    double c[16] = {};
    for (int i = 0; i < arrayLength<M>(); i++) {
      c[i] = double(field[i]);
    }
    return PropValue::ofComponents(valueTypeFor(kind), c);
  } else if constexpr (std::is_same_v<M, PropValue>) {
    /* A member that keeps its value: a read is a copy, which for a list, a struct value
     * and bytes is a count. */
    return field;
  } else if constexpr (std::is_same_v<M, litestl::util::Vector<uint8_t>>) {
    /* Past a value's limit there is no value: None, which the read reports. */
    Result<PropValue> v = PropValue::makeBytes({field.data(), size_t(field.size())});
    return v.ok() ? std::move(*v) : PropValue();
  } else if constexpr (!std::is_void_v<typename VectorItem<M>::type>) {
    /* A list made at each read: for a member read often, keep a PropValue instead. */
    using E = typename VectorItem<M>::type;
    litestl::util::Vector<PropValue> items;
    for (const E &item : field) {
      if constexpr (std::is_same_v<E, litestl::util::string>) {
        items.append(PropValue::ofString(item.c_str()));
      } else if constexpr (std::is_same_v<E, bool>) {
        items.append(PropValue::ofBool(item));
      } else if constexpr (std::is_floating_point_v<E>) {
        items.append(PropValue::ofFloat(double(item)));
      } else if constexpr (std::is_integral_v<E>) {
        items.append(PropValue::ofInt(int64_t(item)));
      } else {
        static_assert(sizeof(E) == 0, "unsupported item type for a Vector field");
      }
    }
    Result<PropValue> v = PropValue::makeList(std::move(items));
    return v.ok() ? std::move(*v) : PropValue();
  } else if constexpr (std::is_same_v<M, litestl::util::string>) {
    return PropValue::ofString(field.c_str());
  } else if constexpr (std::is_same_v<M, bool>) {
    return PropValue::ofBool(field);
  } else if constexpr (std::is_floating_point_v<M>) {
    return PropValue::ofFloat(double(field));
  } else if constexpr (std::is_integral_v<M> || std::is_enum_v<M>) {
    using U = std::
        conditional_t<std::is_enum_v<M>, std::underlying_type<M>, std::type_identity<M>>;
    const auto raw = static_cast<typename U::type>(field);
    if (kind == PropKind::Enum) {
      return PropValue::ofEnum(int64_t(raw));
    }
    if (kind == PropKind::Flags) {
      return PropValue::ofFlags(uint64_t(raw));
    }
    return PropValue::ofInt(int64_t(raw));
  } else {
    static_assert(sizeof(M) == 0, "unsupported field type for addField");
  }
}

template <class M> Status valueToField(const PropValue &v, M &field)
{
  if constexpr (std::is_array_v<M>) {
    for (int i = 0; i < arrayLength<M>(); i++) {
      field[i] = std::remove_extent_t<M>(v.component(i));
    }
  } else if constexpr (std::is_same_v<M, PropValue>) {
    field = v;
  } else if constexpr (std::is_same_v<M, litestl::util::Vector<uint8_t>>) {
    const std::span<const uint8_t> bytes = v.asBytes();
    field.resize(bytes.size());
    if (!bytes.empty()) {
      memcpy(field.data(), bytes.data(), bytes.size());
    }
  } else if constexpr (!std::is_void_v<typename VectorItem<M>::type>) {
    using E = typename VectorItem<M>::type;
    M items;
    for (size_t i = 0; i < v.listSize(); i++) {
      E item{};
      CDCC_TRY(valueToField(v.listItem(i), item)); /* an Int too large for E is refused */
      items.append(std::move(item));
    }
    field = std::move(items);
  } else if constexpr (std::is_same_v<M, litestl::util::string>) {
    field = v.asString();
  } else if constexpr (std::is_same_v<M, bool>) {
    field = v.asBool();
  } else if constexpr (std::is_floating_point_v<M>) {
    field = M(v.asFloat());
  } else if constexpr (std::is_integral_v<M> || std::is_enum_v<M>) {
    using U = typename std::conditional_t<std::is_enum_v<M>,
                                          std::underlying_type<M>,
                                          std::type_identity<M>>::type;
    const int64_t raw = v.type() == PropValue::Type::Enum    ? v.asEnum()
                        : v.type() == PropValue::Type::Flags ? int64_t(v.asFlags())
                                                             : v.asInt();
    if (raw < int64_t((std::numeric_limits<U>::min)()) ||
        (raw > 0 && uint64_t(raw) > uint64_t((std::numeric_limits<U>::max)())))
    {
      return Status::error(StatusCode::OutOfRange, "value out of the field's range");
    }
    field = static_cast<M>(static_cast<U>(raw));
  }
  return Status();
}

} // namespace detail

template <class T, class M> ApiMember &ApiStruct::addField(PropertyDef def, M T::*field)
{
  if constexpr (std::is_array_v<M>) {
    CDCC_CHECK(detail::arrayLength<M>() == componentCount(def.kind()),
               "addField: the array length is not the def's component count");
  }
  const PropKind kind = def.kind();
  /* A field type that the def's kind doesn't go with would fail a check at the first
   * read or write, so it fails here, where the member is declared. */
  if constexpr (std::is_same_v<M, litestl::util::Vector<uint8_t>>) {
    CDCC_CHECK(kind == PropKind::Bytes, "addField: a Vector<uint8_t> field is for Bytes");
  } else if constexpr (!std::is_void_v<typename detail::VectorItem<M>::type>) {
    using E = typename detail::VectorItem<M>::type;
    const PropKind item = kind == PropKind::List && def.listMeta()->item
                              ? def.listMeta()->item->kind()
                              : PropKind::Collection;
    const bool isString = std::is_same_v<E, litestl::util::string>;
    const bool isBool = std::is_same_v<E, bool>;
    const PropKind want = isString                        ? PropKind::String
                          : isBool                        ? PropKind::Bool
                          : std::is_floating_point_v<E>   ? PropKind::Float
                                                          : PropKind::Int;
    CDCC_CHECK(item == want, "addField: a Vector field is for a List of its item type");
  } else if constexpr (std::is_same_v<M, PropValue>) {
    CDCC_CHECK(kind == PropKind::List || kind == PropKind::StructValue ||
                   kind == PropKind::Bytes,
               "addField: a PropValue field is for a List, a StructValue or Bytes");
  } else {
    CDCC_CHECK(kind != PropKind::List && kind != PropKind::StructValue &&
                   kind != PropKind::Bytes,
               "addField: a List, StructValue or Bytes needs a PropValue or Vector field");
  }
  ValueAccessor a;
  a.get = [field, kind](const PointerRef &self, Context &) {
    return detail::fieldToValue(static_cast<const T *>(self.data)->*field, kind);
  };
  a.set = [field](const PointerRef &self, Context &, const PropValue &v) {
    return detail::valueToField(v, static_cast<T *>(self.data)->*field);
  };
  return add(std::move(def), std::move(a));
}

} // namespace coredcc
