#pragma once

/** \file
 * Inside the datapath's resolver: what its three parts share. `resolve.cc` walks paths and
 * StableRefs, `resolve_read.cc` reads what they name (getValue, getMeta), and
 * `resolve_write.cc` writes it (setValue). Not a public header.
 */

#include "coredcc/api/resolve.h"
#include "coredcc/api/struct.h"

#include <string>

/* For a function that must not add to the frame of the walk that calls it. */
#if defined(_MSC_VER)
#  define CDCC_RESOLVE_NOINLINE __declspec(noinline)
#else
#  define CDCC_RESOLVE_NOINLINE __attribute__((noinline))
#endif

namespace coredcc::detail::resolver {

/** A Status of `code` with `msg`. */
Status err(StatusCode code, const std::string &msg);
/** The struct an owner's keys start from: a block's data, or a runtime owner. Null when
 * the owner is gone. */
PointerRef ownerRoot(Context &ctx, const ApiRegistry &reg, const OwnerKey &owner);
/** The struct a Pointer member's target is: its own type, the member's static target, or
 * what `refine` says. */
StructId pointerTargetType(const ApiMember &m, const PointerRef &target);
/** The member's def with both dynamic hooks applied, for the instance `self`. */
PropertyDef effectiveDef(Context &ctx, const ApiMember &m, const PointerRef &self);
PropertyDef effectiveDef(Context &ctx, const ResolvedPath &rp);
/** A value member's whole value (or with `stored` its stored view), checked against its
 * def. */
Result<PropValue> readMember(Context &ctx, const ResolvedPath &rp, bool stored = false);
/** For an any-block pointer `m` of `holder` (PointerAccessor::anyBlock): TypeMismatch
 * unless `type` is, or inherits from, the target its effective def names. Never inlined,
 * so that the def it makes isn't in a walk's frame. */
Status checkAnyBlock(Context &ctx, const ApiMember &m, const PointerRef &holder, StructId type);

} // namespace coredcc::detail::resolver
