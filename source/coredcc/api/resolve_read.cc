#include "coredcc/api/resolve.h"

#include "coredcc/api/resolve_inside.h"
#include "coredcc/api/resolve_parts.h"

#include "coredcc/base/text.h"

#include <string>

namespace coredcc {

using litestl::util::Vector;
using namespace detail::resolver;

/* ---- reading ---- */

namespace {

/* addressOf for an any-block pointer: its target's struct checked; a block's root, also the
 * holder's own. Not inlined, so that valueAt's frame doesn't grow. */
CDCC_RESOLVE_NOINLINE Result<StableRef>
addressOfBlock(Context &ctx, const ResolvedPath &rp, const PointerRef &target)
{
  const ApiMember &m = *rp.member;
  CDCC_TRY(checkAnyBlock(ctx, m, rp.ptr, target.type));
  const PointerRef root = ownerRoot(ctx, ctx.runtime().ext<ApiRegistry>(), target.owner);
  if (target.owner.kind != OwnerKey::Kind::Block || root.isNull() || root.data != target.data) {
    return err(StatusCode::Unsupported,
               std::string("pointer '") + m.name() + "' targets a struct that isn't a block's root");
  }
  StableRef r;
  r.owner = target.owner;
  r.type = target.type ? target.type : root.type;
  return r;
}

/* The address a Pointer value stores for `target`: never a hop that can be reassigned
 * (see Walk::enter). */
Result<StableRef>
addressOf(Context &ctx, const ResolvedPath &rp, const PointerRef &target)
{
  const ApiMember &m = *rp.member;
  if (m.pointer().anyBlock) {
    return addressOfBlock(ctx, rp, target);
  }
  const ApiRegistry &reg = ctx.runtime().ext<ApiRegistry>();
  StableRef r;
  if (!target.owner.isNull() && !(target.owner == rp.canonical.owner)) {
    const PointerRef root = ownerRoot(ctx, reg, target.owner);
    if (root.isNull() || root.data != target.data) {
      return err(StatusCode::Unsupported,
                 std::string("pointer '") + m.name() +
                     "' targets a struct of another owner that isn't the owner's root");
    }
    r.owner = target.owner;
    r.type = target.type ? target.type : root.type;
    return r;
  }
  if (m.pointer().address) {
    r = m.pointer().address(rp.ptr, ctx, target);
    if (r.owner.isNull()) {
      return err(StatusCode::Internal,
                 std::string("pointer '") + m.name() +
                     "': its address callback gave no owner");
    }
  } else if (m.pointer().set) {
    return err(StatusCode::Unsupported,
               std::string("pointer '") + m.name() +
                   "' is settable and points inside its own owner: it needs an address "
                   "callback to give its target a stable address");
  } else {
    r.owner = rp.canonical.owner; /* a fixed sub-struct: the hop is stable */
    r.key = rp.canonical.key;
  }
  r.type = pointerTargetType(m, target);
  return r;
}

} // namespace

namespace detail::resolver {

/* A value member's whole value, checked against its def: a getter returning another
 * type (or a failed foreign call's default) is an error, not an abort later. An Optional
 * member may be Undefined. */
Result<PropValue> readMember(Context &ctx, const ResolvedPath &rp, bool stored)
{
  const ApiMember &m = *rp.member;
  const ValueAccessor &va = m.value();
  PropValue v = stored && va.getStored ? va.getStored(rp.ptr, ctx) : va.get(rp.ptr, ctx);
  const PropValue::Type want = valueTypeFor(m.def().kind());
  if (v.type() != want && !(v.isUndefined() && m.def().isOptional())) {
    return err(StatusCode::Internal,
               std::string("the getter of '") + m.name() + "' returned a " +
                   propValueTypeName(v.type()) + ", not a " + propValueTypeName(want));
  }
  return v;
}

} // namespace detail::resolver

namespace {

/* getValue, or with `stored` getStoredValue. */
Result<PropValue> valueAt(Context &ctx, const ResolvedPath &rp, bool stored)
{
  switch (rp.kind) {
  case ResolvedPath::Kind::Struct:
    return PropValue::ofPointer(rp.canonical);
  case ResolvedPath::Kind::Length:
    return PropValue::ofInt(rp.member->collection().length(rp.ptr, ctx));
  default:
    break;
  }
  const ApiMember &m = *rp.member;
  if (m.kind() == MemberKind::Collection) {
    return err(StatusCode::Unsupported,
               std::string("'") + m.name() +
                   "' is a collection: read .length or an item");
  }
  if (m.kind() == MemberKind::Pointer) {
    PointerRef target = m.pointer().get(rp.ptr, ctx);
    if (target.isNull()) {
      if (!m.def().isOptional()) { /* as readMember says of a value member */
        return err(StatusCode::Internal,
                   std::string("the getter of '") + m.name() +
                       "' returned no target, and it isn't Optional");
      }
      return PropValue();
    }
    Result<StableRef> addr = addressOf(ctx, rp, target);
    if (!addr.ok()) {
      return addr.status();
    }
    return PropValue::ofPointer(*addr);
  }
  Result<PropValue> read = readMember(ctx, rp, stored);
  if (!read.ok()) {
    return read.status();
  }
  const PropValue &v = *read;
  if (rp.kind == ResolvedPath::Kind::Inside) {
    return detail::insideGet(v, m.name(), {rp.inside.data(), size_t(rp.inside.size())});
  }
  if (v.isUndefined() && rp.kind != ResolvedPath::Kind::Member) {
    return err(StatusCode::NotFound, std::string("'") + m.name() + "' has no value");
  }
  if (rp.kind == ResolvedPath::Kind::Component) {
    return PropValue::ofFloat(v.component(rp.component));
  }
  if (rp.kind == ResolvedPath::Kind::EnumKey) {
    if (v.type() == PropValue::Type::Flags) {
      return PropValue::ofBool((v.asFlags() & uint64_t(rp.enumValue)) != 0);
    }
    return PropValue::ofBool(v.asEnum() == rp.enumValue);
  }
  return v;
}

} // namespace

namespace {

/* A runtime owner's member holds host or UI state that undo doesn't put back, so a
 * running exec's drift hash takes what it read (rerun-determinism plan §4.3). */
Result<PropValue> noted(Context &ctx, const ResolvedPath &rp, Result<PropValue> v)
{
  Runtime &rt = ctx.runtime();
  if (!rt.readsNoted() || rp.canonical.owner.kind != OwnerKey::Kind::Runtime) {
    return v;
  }
  uint64_t h = foldHash(targetHash(rp.canonical), uint64_t(rp.kind));
  h = foldHash(h, rp.member ? detail::fnv1a64(rp.member->name()) : 0);
  h = foldHash(h, uint64_t(int64_t(rp.component)));
  h = foldHash(h, uint64_t(rp.enumValue));
  h = foldHash(h, v.ok() ? v->computeHash() : uint64_t(v.status().code()) + 1);
  rt.noteRead(ReadKind::RuntimeMember, h);
  return v;
}

} // namespace

Result<PropValue> getValue(Context &ctx, const ResolvedPath &rp)
{
  return noted(ctx, rp, valueAt(ctx, rp, false));
}

Result<PropValue> getStoredValue(Context &ctx, const ResolvedPath &rp)
{
  return noted(ctx, rp, valueAt(ctx, rp, true));
}

Status checkStoredFits(Context &ctx, const ResolvedPath &rp)
{
  if (!rp.member || rp.member->kind() != MemberKind::Value ||
      !rp.member->value().checkStored)
  {
    return Status();
  }
  const Status s = rp.member->value().checkStored(rp.ptr, ctx);
  if (s.ok()) {
    return s;
  }
  return err(StatusCode::FailedPrecondition,
             std::string("the stored value of '") + rp.member->name() +
                 "' doesn't fit its definition, so a part of it can't be changed; set "
                 "the whole value to replace it (" +
                 s.message() + ")");
}

bool keepsPointers(const ResolvedPath &rp)
{
  return rp.member && rp.member->kind() == MemberKind::Value &&
         bool(rp.member->value().getStored);
}

Result<PropValue> getValue(Context &ctx, std::string_view path)
{
  Result<ResolvedPath> rp = resolve(ctx, path);
  if (!rp.ok()) {
    return rp.status();
  }
  return getValue(ctx, *rp);
}

Result<PropertyDef> getMeta(Context &ctx, const ResolvedPath &rp)
{
  switch (rp.kind) {
  case ResolvedPath::Kind::Struct:
    return err(StatusCode::InvalidArgument, "getMeta: the path names a struct");
  case ResolvedPath::Kind::Length:
    return PropertyDef::intProp("length").access(PropAccess::ReadOnly);
  case ResolvedPath::Kind::EnumKey: {
    PropertyDef d = PropertyDef::boolProp(rp.enumKey.c_str());
    if (rp.member->readOnly() || effectiveDef(ctx, rp).hasAccess(PropAccess::ReadOnly)) {
      d.access(PropAccess::ReadOnly);
    }
    const PropertyDef whole = effectiveDef(ctx, rp);
    const EnumItem *item =
        whole.enumMeta() ? whole.enumMeta()->findKey(rp.enumKey.c_str()) : nullptr;
    const PropValue &v = whole.defaultValue();
    if (item && v.tryEnum()) {
      d.defaultValue(PropValue::ofBool(v.asEnum() == item->value));
    } else if (item && v.tryFlags()) {
      const uint64_t bit = uint64_t(item->value);
      d.defaultValue(PropValue::ofBool((v.asFlags() & bit) == bit));
    }
    return d;
  }
  case ResolvedPath::Kind::Inside: {
    /* The def of the place. It can be written where the member can. */
    PropertyDef d = detail::insideDef(effectiveDef(ctx, rp),
                                      {rp.inside.data(), size_t(rp.inside.size())});
    if (rp.member->readOnly() || effectiveDef(ctx, rp).hasAccess(PropAccess::ReadOnly)) {
      d.access(PropAccess::ReadOnly);
    }
    return d;
  }
  default:
    break;
  }
  return getMemberMeta(ctx, rp);
}

Result<PropertyDef> getMemberMeta(Context &ctx, const ResolvedPath &rp)
{
  if (rp.kind == ResolvedPath::Kind::Struct || rp.kind == ResolvedPath::Kind::Length) {
    return err(StatusCode::InvalidArgument, "getMemberMeta: the path names no member");
  }
  PropertyDef def = effectiveDef(ctx, rp);
  if (rp.member->readOnly()) {
    def.access(PropAccess::ReadOnly);
  }
  return def;
}

Result<PropertyDef> getMeta(Context &ctx, std::string_view path)
{
  Result<ResolvedPath> rp = resolve(ctx, path);
  if (!rp.ok()) {
    return rp.status();
  }
  return getMeta(ctx, *rp);
}

void getValues(Context &ctx,
               std::span<const std::string_view> paths,
               Vector<PropValue> &values,
               Vector<Status> &errors)
{
  values.clear();
  errors.clear();
  for (std::string_view p : paths) {
    Result<PropValue> v = getValue(ctx, p);
    values.append(v.ok() ? *v : PropValue());
    errors.append(v.ok() ? Status() : v.status());
  }
}

void getValues(Context &ctx,
               std::span<const Path *const> paths,
               Vector<PropValue> &values,
               Vector<Status> &errors)
{
  values.clear();
  errors.clear();
  for (const Path *p : paths) {
    Result<ResolvedPath> rp = resolve(ctx, *p);
    Result<PropValue> v = rp.ok() ? getValue(ctx, *rp) : rp.status();
    values.append(v.ok() ? *v : PropValue());
    errors.append(v.status());
  }
}

} // namespace coredcc
