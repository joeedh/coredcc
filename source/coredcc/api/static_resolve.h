#pragma once

/** \file
 * What a datapath can name, without an instance: for checking layouts and the like.
 */

#include "coredcc/api/resolve.h"

#include "litestl/util/vector.h"

#include <map>
#include <string_view>

namespace coredcc {

/** The structs something may be. */
struct StaticStructs {
  /** Registered ones, distinct. */
  litestl::util::Vector<StructId> structs;
  /** It may also be one that isn't registered, whose members aren't known. */
  bool unknown = false;
};

/** One thing that a path can name. */
struct StaticTarget {
  ResolvedPath::Kind kind = ResolvedPath::Kind::Struct;
  /** The struct itself (Struct), or the one that has the member. */
  StructId type;
  /** As in ResolvedPath. */
  const ApiMember *member = nullptr;
  /** Inside only: the steps from the member, as in ResolvedPath. */
  litestl::util::Vector<ResolvedPath::Step, 2> inside;
  /** All but Struct: `member` is what a declared struct of its step has (one that a
   * pointer or collection names, or a struct the walk started from), rather than an
   * override, or a member only some of its subtypes have. */
  bool declared = false;
};

/** How a path that ends at a struct got there, in its last step. */
struct StaticArrival {
  /** The Pointer member, or the Collection member whose item or `.active` it is. */
  const ApiMember *via = nullptr;
  /** The struct that has `via`. */
  StructId holder;
  /** What `via` declares: a Pointer's target (each of its candidates, when it refines),
   * the collection's item struct, or the struct a collection's `staticItem` gives for
   * the key. The structs the path ends at are these and those that inherit from them. */
  StructId declared;
  /** Through the collection's `.active`. */
  bool active = false;
  /** `via` is what a declared struct of its step has, as StaticTarget::declared: not an
   * override, which may narrow the target to a subtype. */
  bool fromDeclared = false;
};

struct StaticResolution {
  litestl::util::Vector<StaticTarget> targets;
  /** For a path that ends at a struct through a pointer or a collection: each way it
   * did. Empty for other paths. */
  litestl::util::Vector<StaticArrival> arrivals;
  /** It may also go through a struct that isn't registered. There may be no targets then.
   */
  bool unknown = false;
};

/**
 * Walks paths over every struct that a pointer or a collection's item may be: the
 * declared ones and those that inherit from them. A path is accepted if it fits one of
 * them, so it can still fail to resolve in a given document. Errors come from resolve().
 * An error about a member that none of several structs has names all of those structs,
 * and suggests members from each of them.
 *
 * Only static defs count: an enum key that a member's dynamic hook adds isn't found.
 * Structs that are registered later are found by later calls. A result keeps its members
 * when their struct is replaced or removed (ApiRegistry::replace), but they are the old
 * ones: resolve again after such a change.
 */
class StaticResolver {
public:
  explicit StaticResolver(Runtime &rt) : reg_(rt.ext<ApiRegistry>())
  {
  }

  /** What `path` can name, from any of `from`. An empty path names `from`. */
  Result<StaticResolution> resolve(const StaticStructs &from, const Path &path);
  Result<StaticResolution> resolve(StructId from, std::string_view path);
  /** The structs that `path` can name, as a Context's prefix does: of a Pointer member,
   * those of its targets. InvalidArgument if it can't name one. */
  Result<StaticStructs> resolveStructs(const StaticStructs &from, const Path &path);
  /** `type` alone. Unknown if it isn't registered. */
  StaticStructs only(StructId type) const;
  /** `type` and the structs that inherit from it. Unknown if it isn't registered. */
  const StaticStructs &withSubtypes(StructId type);

private:
  struct Walk;

  ApiRegistry &reg_;
  /** Of a registry whose changes() are `known_`. */
  std::map<uint64_t, StaticStructs> subtypes_;
  uint64_t known_ = 0;
};

} // namespace coredcc
