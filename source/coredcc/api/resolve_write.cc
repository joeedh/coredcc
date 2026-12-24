#include "coredcc/api/resolve.h"

#include "coredcc/api/resolve_inside.h"
#include "coredcc/api/resolve_kept.h"
#include "coredcc/api/resolve_parts.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/lib/library.h"

#include <optional>
#include <string>

namespace coredcc {

using namespace detail::resolver;

/* ---- writing ---- */

namespace {

/* The owner's references may have changed: a runtime owner has none in the Library. */
void noteOwnerRefs(Context &ctx, const OwnerKey &owner)
{
  if (Library *lib = ctx.library(); lib && owner.kind == OwnerKey::Kind::Block) {
    lib->noteRefsChanged(lib->find(owner.block));
  }
}

/* setPointer's write of an any-block pointer: a block's root, of the struct the effective
 * def names. Not inlined, so that setPointer's frame doesn't grow. */
CDCC_RESOLVE_NOINLINE Status setBlockPointer(Context &ctx,
                                             const ResolvedPath &rp,
                                             const PointerRef &target)
{
  const ApiMember &m = *rp.member;
  if (target.owner.kind != OwnerKey::Kind::Block ||
      ownerRoot(ctx, ctx.runtime().ext<ApiRegistry>(), target.owner).data != target.data)
  {
    return err(StatusCode::TypeMismatch,
               std::string(m.name()) + ": the target isn't a block's root struct");
  }
  CDCC_TRY(checkAnyBlock(ctx, m, rp.ptr, target.type));
  CDCC_TRY(m.pointer().set(rp.ptr, ctx, target));
  noteOwnerRefs(ctx, rp.canonical.owner);
  return Status();
}

Status setPointer(Context &ctx, const ResolvedPath &rp, const PropValue &value)
{
  const ApiMember &m = *rp.member;
  if (value.isUndefined() && !m.def().isOptional()) {
    /* setPointer doesn't call coerce, which says this for every other write. */
    return err(StatusCode::InvalidArgument,
               std::string(m.name()) + ": needs a value (it isn't Optional)");
  }
  PointerRef target;
  if (!value.isUndefined()) {
    const StableRef *ref = value.tryPointer();
    if (!ref) {
      return err(StatusCode::TypeMismatch,
                 std::string(m.name()) + ": expected a Pointer, got " +
                     propValueTypeName(value.type()));
    }
    Result<ResolvedPath> t = resolve(ctx, *ref);
    if (!t.ok()) {
      return t.status();
    }
    if (t->kind != ResolvedPath::Kind::Struct) {
      return err(StatusCode::TypeMismatch,
                 std::string(m.name()) + ": the value isn't a struct");
    }
    target = t->ptr;
  }
  if (!target.isNull() && m.pointer().anyBlock) {
    return setBlockPointer(ctx, rp, target);
  }
  if (!target.isNull()) {
    const PointerAccessor &pa = m.pointer();
    const ApiRegistry &reg = ctx.runtime().ext<ApiRegistry>();
    bool ok = pa.target && reg.isA(target.type, pa.target);
    for (StructId c : pa.candidates) {
      ok = ok || reg.isA(target.type, c);
    }
    if (!ok) {
      return err(StatusCode::TypeMismatch,
                 std::string(m.name()) + ": the target is of the wrong struct type");
    }
  }
  CDCC_TRY(m.pointer().set(rp.ptr, ctx, target));
  /* A safety net: the setter may have written the cell without reporting it. */
  noteOwnerRefs(ctx, rp.canonical.owner);
  return Status();
}

/* The whole member's new value for a Component, EnumKey or Inside write. It starts from
 * the stored view, so the links a getter leaves out are kept. */
Result<PropValue> widen(Context &ctx, const ResolvedPath &rp, const PropValue &value)
{
  const ApiMember &m = *rp.member;
  if (rp.kind == ResolvedPath::Kind::Inside) {
    CDCC_TRY(checkStoredFits(ctx, rp));
  }
  Result<PropValue> read = readMember(ctx, rp, true);
  if (!read.ok()) {
    return read.status();
  }
  const PropValue &whole = *read;
  if (whole.isUndefined()) {
    return err(StatusCode::FailedPrecondition,
               std::string("'") + m.name() + "' has no value to change a part of");
  }
  if (rp.kind == ResolvedPath::Kind::Inside) {
    return detail::insideSet(ctx.runtime(),
                             effectiveDef(ctx, rp),
                             whole,
                             m.name(),
                             {rp.inside.data(), size_t(rp.inside.size())},
                             value);
  }
  if (rp.kind == ResolvedPath::Kind::Component) {
    std::optional<double> x = value.tryFloat();
    if (!x) {
      if (std::optional<int64_t> i = value.tryInt()) {
        x = double(*i);
      }
    }
    if (!x) {
      return err(StatusCode::TypeMismatch,
                 std::string(m.name()) + "[" + std::to_string(rp.component) +
                     "]: expected a number");
    }
    double c[16];
    for (int i = 0; i < whole.componentCount(); i++) {
      c[i] = whole.component(i);
    }
    c[rp.component] = *x;
    return PropValue::ofComponents(whole.type(), c);
  }
  Result<PropValue> on = coerce(PropertyDef::boolProp("key"), value);
  if (!on.ok()) {
    return on.status();
  }
  if (whole.type() == PropValue::Type::Flags) {
    const uint64_t bit = uint64_t(rp.enumValue);
    return PropValue::ofFlags(on->asBool() ? (whole.asFlags() | bit)
                                           : (whole.asFlags() & ~bit));
  }
  if (!on->asBool()) {
    return err(StatusCode::InvalidArgument,
               std::string(m.name()) + "[" + rp.enumKey.c_str() +
                   "]: an enum key can only be set, not cleared");
  }
  return PropValue::ofEnum(rp.enumValue);
}

/* setValue, or without `checkKept` setStoredValue. */
Status
writeAt(Context &ctx, const ResolvedPath &rp, const PropValue &value, bool checkKept)
{
  CDCC_TRY(ctx.runtime().busyIfEvaluating("setValue"));
  if (rp.kind == ResolvedPath::Kind::Struct || rp.kind == ResolvedPath::Kind::Length) {
    return err(StatusCode::FailedPrecondition, "setValue: the path is read-only");
  }
  const ApiMember &m = *rp.member;
  /* Read-only by flag, for lack of a setter, or per instance by a dynamic hook. */
  const PropertyDef def = effectiveDef(ctx, rp);
  if (m.readOnly() || def.hasAccess(PropAccess::ReadOnly)) {
    return err(StatusCode::FailedPrecondition,
               std::string("setValue: '") + m.name() + "' is read-only");
  }
  if (m.kind() == MemberKind::Pointer) {
    CDCC_TRY(setPointer(ctx, rp, value));
  } else {
    PropValue input = value;
    if (rp.kind != ResolvedPath::Kind::Member) {
      Result<PropValue> whole = widen(ctx, rp, value);
      if (!whole.ok()) {
        return whole.status();
      }
      input = std::move(whole).value();
    }
    /* With pointers inside, one typed as a struct that inherits from its place's target
     * is taken (a Pointer member takes such a target too). */
    const bool pointers = def.holdsPointer();
    Result<PropValue> v = pointers ? coerce(ctx.runtime(), def, input) : coerce(def, input);
    if (!v.ok()) {
      return v.status();
    }
    if (checkKept && m.value().getStored && v->holdsPointer()) {
      Result<PropValue> stored = readMember(ctx, rp, true);
      if (!stored.ok()) {
        return stored.status();
      }
      CDCC_TRY(detail::checkKeptTargets(ctx, def, m.name(), *v, *stored));
    }
    CDCC_TRY(m.value().set(rp.ptr, ctx, *v));
    if (pointers) {
      noteOwnerRefs(ctx, rp.canonical.owner);
    }
  }
  ctx.runtime().ext<ChangeBus>().notify(rp.canonical.owner, m.name(), m.postedAspects());
  if (m.updateFn()) {
    m.updateFn()(rp.ptr, ctx);
  }
  return Status();
}

} // namespace

Status setValue(Context &ctx, const ResolvedPath &rp, const PropValue &value)
{
  return writeAt(ctx, rp, value, true);
}

Status setStoredValue(Context &ctx, const ResolvedPath &rp, const PropValue &value)
{
  return writeAt(ctx, rp, value, false);
}

Status setValue(Context &ctx, std::string_view path, const PropValue &value)
{
  Result<ResolvedPath> rp = resolveForWrite(ctx, path);
  if (!rp.ok()) {
    return rp.status();
  }
  return setValue(ctx, *rp, value);
}

} // namespace coredcc
