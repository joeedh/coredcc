#pragma once

/** \file
 * Resolving datapaths and StableRefs, reading and writing through them, and
 * canonicalizing them for undo (architecture §5, "Paths").
 */

#include "coredcc/api/struct.h"
#include "coredcc/parse/path.h"
#include "coredcc/props/value.h"

#include "litestl/util/vector.h"

#include <span>
#include <string_view>

namespace coredcc {

/** One (owner, member) a resolution passed through: what the ChangeBus matches. */
struct PathTouch {
  OwnerKey owner;
  litestl::util::string member;
};

/** A resolved path. C++ only and transient: it holds raw pointers into live data. */
struct ResolvedPath {
  enum class Kind : uint8_t {
    /** The path names a struct instance (`objects["A"]`). */
    Struct,
    /** A member of `ptr`. */
    Member,
    /** One component of a vector member (`location[2]`). */
    Component,
    /** One key of an Enum or Flags member (`flags[X]`), read as a Bool. */
    EnumKey,
    /** A collection's `length` pseudo-member, a read-only Int. */
    Length,
    /** A place inside a List or StructValue member's value: `stops[2].position`,
     * `stops.length`, `stops[2].color[0]`. `inside` has the steps from the member. An
     * index is checked when the value is read or written, not when the path resolves. */
    Inside,
  };
  /** One step into a member's value. */
  struct Step {
    enum class Kind : uint8_t {
      /** A list's item. */
      Index,
      /** A struct value's field, `name`. */
      Field,
      /** A list's count; read-only, and last. */
      Length,
      /** A vector's component; last. */
      Component,
      /** An enum's or flags' key `name`, read as a Bool; last. */
      EnumKey,
    };
    Kind kind = Kind::Index;
    uint32_t index = 0;
    litestl::util::string name;
    int64_t enumValue = 0;
  };

  Kind kind = Kind::Struct;
  /** The struct itself (Struct), or the struct holding the member. */
  PointerRef ptr;
  /** The member (null for Struct). For Length, the collection. */
  const ApiMember *member = nullptr;
  int component = -1;
  /** Inside only. */
  litestl::util::Vector<Step, 2> inside;
  litestl::util::string enumKey;
  /** The key's value (EnumKey), as the member's def is now. */
  int64_t enumValue = 0;
  /**
   * The canonical address: rooted at the innermost owner, with positions and `active`
   * replaced by keys, and component, enum-key and inside accesses widened to the whole
   * member.
   * For Struct, the struct's own address and type.
   */
  StableRef canonical;
  litestl::util::Vector<PathTouch, 4> touched;
};

/** Why resolve failed where the path may be right but the data has nothing there:
 * what resolve(ctx, path, &miss) reports with its error. */
enum class ResolveMiss : uint8_t {
  /** Another failure, or none. */
  None,
  /** A step through a Pointer member that is empty. */
  NullPointer,
  /** `.active` of a collection that has no active item. */
  NoActive,
  /** A member that the struct met lacks, though another struct may have it (a subtype
   * of the one declared there): a static check of the path tells the two apart. */
  NoMember,
};

/** Resolves `path` from the context root, or from its prefix unless `path` starts with
 * `/`. Errors name the failing segment's offset and suggest members. */
Result<ResolvedPath> resolve(Context &ctx, const Path &path);
/** The same, with `*miss` set to why it failed, when it is one of ResolveMiss's. */
Result<ResolvedPath> resolve(Context &ctx, const Path &path, ResolveMiss *miss);
Result<ResolvedPath> resolve(Context &ctx, std::string_view path);
/** As resolve, for writing: a path that ends in `.active` of a collection with an
 * `activeMember` resolves to that member, also when there is no active item. */
Result<ResolvedPath> resolveForWrite(Context &ctx, const Path &path);
Result<ResolvedPath> resolveForWrite(Context &ctx, std::string_view path);
/** Resolves a StableRef from its owner. A target that is gone (a deleted block, a
 * missing key) fails with NotFound, never a crash. */
Result<ResolvedPath> resolve(Context &ctx, const StableRef &ref);

/** The canonical StableRef of `path` (see ResolvedPath::canonical). */
Result<StableRef> canonicalize(Context &ctx, const Path &path);

/** The value at a resolved Member, Component, EnumKey or Length; a Pointer member reads
 * as a Pointer value addressing its target. */
Result<PropValue> getValue(Context &ctx, const ResolvedPath &rp);
Result<PropValue> getValue(Context &ctx, std::string_view path);

/** The def a resolved path reads and writes with: dynamic hooks applied. Component and
 * enum-key paths give the whole member's def; Length gives a read-only Int. */
Result<PropertyDef> getMeta(Context &ctx, const ResolvedPath &rp);
Result<PropertyDef> getMeta(Context &ctx, std::string_view path);
/** As getMeta, but a component's or an enum key's is the whole member's, and a struct's
 * or a length's is an error. */
Result<PropertyDef> getMemberMeta(Context &ctx, const ResolvedPath &rp);

/**
 * The single write path:
 * 1. reject read-only members;
 * 2. coerce (and clamp) to the member's def;
 * 3. call the accessor;
 * 4. notify the ChangeBus, whose listeners run now;
 * 5. call the member's update hook (after 4, so a hook that evaluates a graph sees the
 *    new value).
 * Busy, with nothing written, while a graph evaluates (Runtime::evaluating).
 * A Pointer member takes a Pointer value (resolved to its target) and bumps the
 * library's reference epoch. Path strings are resolved with resolveForWrite.
 */
Status setValue(Context &ctx, const ResolvedPath &rp, const PropValue &value);
Status setValue(Context &ctx, std::string_view path, const PropValue &value);

/**
 * getValue, but a value member with a ValueAccessor::getStored gives its stored view: every
 * pointer it keeps inside a list or struct, also one to a block that isn't Live. What undo
 * keeps of such a member, and what an edit of a part of it starts from. For any other
 * member it is getValue.
 */
Result<PropValue> getStoredValue(Context &ctx, const ResolvedPath &rp);
/**
 * setValue for putting back what getStoredValue gave (an undo, a redo): the pointers in
 * the value aren't checked, where setValue refuses one that doesn't resolve to a struct of
 * its place's target unless the member's stored view already has it.
 */
Status setStoredValue(Context &ctx, const ResolvedPath &rp, const PropValue &value);
/**
 * FailedPrecondition if the member's stored value doesn't fit its def, so that a read gives
 * a default in its place (ValueAccessor::checkStored). What reads a list or struct, changes
 * a part and writes the whole back asks this first, or it would replace what is stored.
 * setValue does for a path inside a value, and so do the list commands.
 */
Status checkStoredFits(Context &ctx, const ResolvedPath &rp);
/** Whether the path is into a value member with a getStored. A write that no undo record
 * owns could lose its links, since the writer may have read only what `get` shows. */
bool keepsPointers(const ResolvedPath &rp);

namespace detail {
/** `s` with the segment's offset appended, keeping its suggestions. */
Status atSegment(const PathSegment &seg, const Status &s);
} // namespace detail

/** Many reads in one call, for UIs and bindings. `values[i]` is None where
 * `errors[i]` holds the failure. Paths go through the Runtime's PathCache. */
void getValues(Context &ctx,
               std::span<const std::string_view> paths,
               litestl::util::Vector<PropValue> &values,
               litestl::util::Vector<Status> &errors);
/** Of parsed paths, such as a Layout gives. None may be null. */
void getValues(Context &ctx,
               std::span<const Path *const> paths,
               litestl::util::Vector<PropValue> &values,
               litestl::util::Vector<Status> &errors);

} // namespace coredcc
