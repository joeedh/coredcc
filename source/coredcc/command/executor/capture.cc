/* fromContext inputs: what `start` captures for an input a run doesn't give
 * (retired plan 2026-12-02-script-inputs §4.2).
 *
 * A capture resolves the input's path from the context root, after a static check of the
 * path against the root's struct type (kept per root type and path once it passes), so a
 * misspelled member fails the run rather than reading as "nothing there". An empty step
 * at run time (an empty pointer, `.active` with nothing active, a member the struct met
 * lacks) captures nothing: an Optional input runs unset, a required one is refused. What
 * is found is checked against the input's def: the kind and unit must be equal, enum and
 * flags values map by key, and coerce must keep the value as read (no clamp, broadcast or
 * conversion). Anything else fails the run, naming the input and the path. */
#include "coredcc/command/executor/internal.h"

#include "coredcc/api/resolve.h"
#include "coredcc/api/static_resolve.h"
#include "coredcc/parse/path_cache.h"

#include <optional>
#include <set>
#include <string>
#include <utility>

namespace coredcc::detail {

namespace {

/* The static checks that passed, by root struct and path. A path that fits a root keeps
 * fitting as more structs are registered, so only passes are kept. */
struct ContextPathChecks {
  static constexpr const char *kExtName = "coredcc.ContextPathChecks";
  explicit ContextPathChecks(Runtime *)
  {
  }
  std::set<std::pair<uint64_t, std::string>> passed;
};

struct Capture {
  Context &ctx;
  const CommandDef &def;
  const PropertyDef &in;

  std::string place() const
  {
    return "'" + std::string(def.name().c_str()) + "' input '" + in.apiName().c_str() +
           "': fromContext('" + in.contextPath().c_str() + "')";
  }
  Status fail(StatusCode code, const std::string &why) const
  {
    return Status::error(code, (place() + ": " + why).c_str());
  }
  Status fail(const Status &s) const
  {
    Status out = fail(s.code(), s.message());
    for (const litestl::util::string &sg : s.suggestions()) {
      out.suggest(sg.c_str());
    }
    return out;
  }

  /* A member that no struct of the path's family has, or a root without the first step,
   * is an error of the path. */
  Status staticCheck(const Path &path)
  {
    Runtime &rt = ctx.runtime();
    const StructId root = ctx.root().type;
    std::pair<uint64_t, std::string> key{root.value, in.contextPath().c_str()};
    ContextPathChecks &checks = rt.ext<ContextPathChecks>();
    if (checks.passed.count(key)) {
      return Status();
    }
    StaticResolver r(rt);
    Result<StaticResolution> res = r.resolve(r.only(root), path);
    if (!res.ok()) {
      const char *name = root ? rt.nameOf(root) : nullptr;
      Status s = res.status();
      return fail(Status::error(s.code(),
                                (std::string("the context root '") + (name ? name : "?") +
                                 "' has no such path: " + s.message())
                                    .c_str()));
    }
    checks.passed.insert(std::move(key));
    return Status();
  }

  /* The value at `rp` for a Pointer input; Undefined for nothing there. */
  Result<PropValue> readPointer(const ResolvedPath &rp)
  {
    if (rp.kind == ResolvedPath::Kind::Struct) {
      return PropValue::ofPointer(rp.canonical);
    }
    if (rp.kind != ResolvedPath::Kind::Member || rp.member->kind() != MemberKind::Pointer)
    {
      return fail(StatusCode::TypeMismatch,
                  "it names a " + std::string(whatIs(rp)) +
                      ", and the input is a Pointer");
    }
    Result<PropValue> v = getValue(ctx, rp);
    return v.ok() ? v : Result<PropValue>(fail(v.status()));
  }

  static const char *whatIs(const ResolvedPath &rp)
  {
    switch (rp.kind) {
    case ResolvedPath::Kind::Struct:
      return "struct";
    case ResolvedPath::Kind::Component:
      return "component (a Float)";
    case ResolvedPath::Kind::EnumKey:
      return "key (a Bool)";
    case ResolvedPath::Kind::Length:
      return "length (an Int)";
    default:
      return propKindName(rp.member->def().kind());
    }
  }

  /* The value at `rp` for a value input, with the member's effective def in `whole`;
   * Undefined for nothing there. */
  Result<PropValue> readValue(const ResolvedPath &rp, std::optional<PropertyDef> &whole)
  {
    if (rp.kind == ResolvedPath::Kind::Struct ||
        (rp.kind == ResolvedPath::Kind::Member && rp.member->kind() != MemberKind::Value))
    {
      return fail(StatusCode::TypeMismatch,
                  "it names a " + std::string(whatIs(rp)) + ", and the input is " +
                      propKindName(in.kind()));
    }
    PropKind got = PropKind::Int; /* Length */
    if (rp.kind != ResolvedPath::Kind::Length) {
      Result<PropertyDef> meta = getMemberMeta(ctx, rp);
      if (!meta.ok()) {
        return fail(meta.status());
      }
      whole = std::move(meta).value();
      got = rp.kind == ResolvedPath::Kind::Component ? PropKind::Float
            : rp.kind == ResolvedPath::Kind::EnumKey ? PropKind::Bool
                                                     : whole->kind();
    }
    if (got != in.kind()) {
      return fail(StatusCode::TypeMismatch,
                  std::string("it holds ") + propKindName(got) + ", and the input is " +
                      propKindName(in.kind()));
    }
    const NumericMeta *a =
        whole && rp.kind != ResolvedPath::Kind::EnumKey ? whole->numeric() : nullptr;
    const NumericMeta *b = in.numeric();
    const UnitFamily ua = a ? a->unit : UnitFamily::None;
    const UnitFamily ub = b ? b->unit : UnitFamily::None;
    if (ua != ub) {
      return fail(StatusCode::TypeMismatch,
                  std::string("it is in ") + unitFamilyName(ua) + ", and the input in " +
                      unitFamilyName(ub));
    }
    Result<PropValue> v = getValue(ctx, rp);
    if (!v.ok() && v.status().code() == StatusCode::NotFound &&
        (rp.kind == ResolvedPath::Kind::Component ||
         rp.kind == ResolvedPath::Kind::EnumKey))
    {
      return PropValue(); /* the member is unset */
    }
    return v.ok() ? v : Result<PropValue>(fail(v.status()));
  }
};

/* `v` of `from`'s items as one of `to`'s, by key, at any depth. */
Result<PropValue> byKey(const PropertyDef &from,
                        const PropertyDef &to,
                        const PropValue &v,
                        const std::string &place)
{
  auto noKey = [&place](const char *key) {
    return Status::error(StatusCode::NotFound,
                         (place + ": the input has no item '" + key + "'").c_str());
  };
  auto noValue = [&place](int64_t value) {
    return Status::error(
        StatusCode::Internal,
        (place + ": the member holds " + std::to_string(value) + ", which no item has")
            .c_str());
  };
  if (from.kind() != to.kind() || !from.holdsEnum() || v.isUndefined()) {
    return v;
  }
  if (from.kind() == PropKind::Enum && v.tryEnum()) {
    const EnumItem *item = from.enumMeta()->findValue(v.asEnum());
    if (!item) {
      return noValue(v.asEnum());
    }
    const EnumItem *mine = to.enumMeta()->findKey(item->key.c_str());
    return mine ? Result<PropValue>(PropValue::ofEnum(mine->value))
                : noKey(item->key.c_str());
  }
  if (from.kind() == PropKind::Flags && v.tryFlags()) {
    uint64_t out = 0;
    for (int bit = 0; bit < 64; bit++) {
      const uint64_t b = uint64_t(1) << bit;
      if (!(v.asFlags() & b)) {
        continue;
      }
      const EnumItem *item = from.enumMeta()->findValue(int64_t(b));
      if (!item) {
        return noValue(int64_t(b));
      }
      const EnumItem *mine = to.enumMeta()->findKey(item->key.c_str());
      if (!mine) {
        return noKey(item->key.c_str());
      }
      out |= uint64_t(mine->value);
    }
    return PropValue::ofFlags(out);
  }
  if (from.listMeta() && v.type() == PropValue::Type::List) {
    const PropertyDef &fi = *from.listMeta()->item;
    const PropertyDef &ti = *to.listMeta()->item;
    litestl::util::Vector<PropValue> items;
    for (size_t i = 0; i < v.listSize(); i++) {
      Result<PropValue> m =
          byKey(fi, ti, v.listItem(i), place + "[" + std::to_string(i) + "]");
      if (!m.ok()) {
        return m.status();
      }
      items.append(std::move(m).value());
    }
    return PropValue::makeList(std::move(items));
  }
  if (from.structMeta() && v.type() == PropValue::Type::Struct) {
    litestl::util::Vector<PropValue::Field> fields;
    for (size_t i = 0; i < v.structSize(); i++) {
      const char *name = v.structName(i).c_str();
      const PropertyDef *ff = from.structMeta()->find(name);
      const PropertyDef *tf = to.structMeta()->find(name);
      Result<PropValue> m = ff && tf
                                ? byKey(*ff, *tf, v.structValue(i), place + "." + name)
                                : Result<PropValue>(v.structValue(i));
      if (!m.ok()) {
        return m.status();
      }
      fields.append(PropValue::Field{v.structName(i), std::move(m).value()});
    }
    return PropValue::makeStruct(std::move(fields));
  }
  return v;
}

/* Equal, with refs compared by what they address: narrowing rewrites a ref's type. */
bool sameValue(const PropValue &a, const PropValue &b)
{
  if (a.type() != b.type()) {
    return false;
  }
  if (a.type() == PropValue::Type::Pointer) {
    return sameTarget(a.asPointer(), b.asPointer());
  }
  if (a.type() == PropValue::Type::List) {
    if (a.sharesPayload(b)) {
      return true;
    }
    if (a.listSize() != b.listSize()) {
      return false;
    }
    for (size_t i = 0; i < a.listSize(); i++) {
      if (!sameValue(a.listItem(i), b.listItem(i))) {
        return false;
      }
    }
    return true;
  }
  if (a.type() == PropValue::Type::Struct) {
    if (a.structSize() != b.structSize()) {
      return false;
    }
    for (size_t i = 0; i < a.structSize(); i++) {
      if (a.structName(i) != b.structName(i) ||
          !sameValue(a.structValue(i), b.structValue(i)))
      {
        return false;
      }
    }
    return true;
  }
  return a == b;
}

/* Captures entry `i` of `bag`. */
Status captureOne(Context &ctx, const CommandDef &def, PropertyBag &bag, int i)
{
  Runtime &rt = ctx.runtime();
  const PropertyDef in = bag.resolvedDef(i);
  Capture c{ctx, def, in};
  Result<PathPtr> parsed = rt.ext<PathCache>().get(in.contextPath().c_str());
  if (!parsed.ok()) {
    return c.fail(parsed.status());
  }
  /* From the root: the prefix isn't known where the command is defined. */
  Path path = **parsed;
  path.fromRoot = true;
  CDCC_TRY(c.staticCheck(path));

  ResolveMiss miss = ResolveMiss::None;
  Result<ResolvedPath> rp = resolve(ctx, path, &miss);
  if (rt.hasStickyError()) { /* a script getter failed */
    return c.fail(rt.takeStickyError());
  }
  Status nothing; /* why nothing was captured */
  PropValue value;
  std::optional<PropertyDef> whole;
  if (!rp.ok()) {
    if (miss == ResolveMiss::None) {
      return c.fail(rp.status());
    }
    nothing = rp.status();
  } else if (rp->kind == ResolvedPath::Kind::Inside) {
    return c.fail(StatusCode::InvalidArgument,
                  "a path into a value isn't captured: bind the whole member");
  } else {
    Result<PropValue> read =
        in.kind() == PropKind::Pointer ? c.readPointer(*rp) : c.readValue(*rp, whole);
    if (rt.hasStickyError()) {
      return c.fail(rt.takeStickyError());
    }
    if (!read.ok()) {
      return read.status();
    }
    value = std::move(read).value();
  }
  if (value.isUndefined()) {
    if (in.isOptional()) {
      return bag.captureAt(rt, i, PropValue());
    }
    return Status::error(
        StatusCode::FailedPrecondition,
        ("'" + std::string(def.name().c_str()) + "' needs input '" +
         in.apiName().c_str() + "': fromContext('" + in.contextPath().c_str() +
         "') found nothing" +
         (nothing.ok() ? std::string() : ": " + std::string(nothing.message())))
            .c_str());
  }
  if (whole && rp->kind == ResolvedPath::Kind::Member) {
    Result<PropValue> mapped = byKey(*whole, in, value, in.apiName().c_str());
    if (!mapped.ok()) {
      return c.fail(mapped.status());
    }
    value = std::move(mapped).value();
  }
  Result<PropValue> coerced = coerce(rt, in, value);
  if (!coerced.ok()) {
    return c.fail(coerced.status());
  }
  if (!sameValue(*coerced, value)) {
    return c.fail(StatusCode::InvalidArgument,
                  "the input would hold " + coerced->toString() + " for the " +
                      value.toString() + " there");
  }
  return bag.captureAt(rt, i, *coerced);
}

} // namespace

Status captureInputs(Context &ctx, const CommandDef &def, PropertyBag &bag)
{
  for (int i : bag.setOrder()) {
    if (!bag.def(i).isFromContext() || bag.wasSet(i) || bag.givenUnset(i) ||
        bag.captured(i))
    {
      continue;
    }
    const Status s = captureOne(ctx, def, bag, i);
    /* A sub-command's capture is charged to the exec that runs it: its parent's, whose
     * re-run captures again (rerun-determinism plan §4.3). */
    Runtime &rt = ctx.runtime();
    if (rt.readsNoted()) {
      const uint64_t name = detail::fnv1a64(bag.def(i).apiName().c_str());
      rt.noteRead(ReadKind::Capture,
                  foldHash(name, s.ok() ? bag.value(i).computeHash() : statusHash(s)));
    }
    CDCC_TRY(s);
  }
  return Status();
}

} // namespace coredcc::detail
