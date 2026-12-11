#include "coredcc/bind/input_spec.h"

#include "coredcc/api/static_resolve.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/text.h"
#include "coredcc/bind/detail.h"

#include <optional>
#include <string>
#include <utility>

namespace coredcc::script {

using detail::error;
using detail::failed;
using detail::ok;
using detail::view;
namespace lbt = litestl::binding::types;

struct InputSpec::Core {
  std::optional<PropertyDef> def;
  /* A struct value's fields so far: the def is made again from them at each one. */
  litestl::util::Vector<PropertyDef> fields;
  bool isStruct = false;
};

InputSpec::InputSpec() : core_(std::make_shared<Core>())
{
}

const lbt::Struct<InputSpec> *InputSpec::defineBindings()
{
  static lbt::Struct<InputSpec> *st = nullptr;
  if (!st) {
    litestl::alloc::PermanentGuard guard;
    st = new lbt::Struct<InputSpec>("coredcc::InputSpec", sizeof(InputSpec));
    BIND_STRUCT_COPY_CONSTRUCTOR(st);
  }
  return st;
}

CDCC_RESULT_BINDINGS(SpecResult)

namespace {

std::string place(const char *what, std::string_view name)
{
  return std::string(what) + " '" + std::string(name) + "'";
}

Status badName(const char *what, std::string_view name)
{
  return error(StatusCode::InvalidArgument, place(what, name) + ": not an identifier");
}

SpecResult specOf(PropertyDef def)
{
  InputSpec spec;
  spec.core().def = std::move(def);
  return ok<SpecResult>(std::move(spec));
}

/* The def of a value as it is, for the kinds a script writes alone. */
std::optional<PropertyDef> scalarDef(std::string_view name, PropValue::Type t)
{
  switch (t) {
  case PropValue::Type::Bool:
    return PropertyDef::boolProp(name);
  case PropValue::Type::Int:
    return PropertyDef::intProp(name);
  case PropValue::Type::Float:
    return PropertyDef::floatProp(name);
  case PropValue::Type::String:
    return PropertyDef::stringProp(name);
  case PropValue::Type::Vec2:
    return PropertyDef::vecProp(name, 2);
  case PropValue::Type::Vec3:
    return PropertyDef::vecProp(name, 3);
  case PropValue::Type::Vec4:
    return PropertyDef::vecProp(name, 4);
  case PropValue::Type::Quat:
    return PropertyDef::quatProp(name);
  case PropValue::Type::Mat4:
    return PropertyDef::mat4Prop(name);
  default:
    return std::nullopt;
  }
}

/* The item def a list default's items say: Floats for numbers, or Strings or Bools. */
Result<PropertyDef> itemOf(const std::string &at, const PropValue &list)
{
  if (list.listSize() == 0) {
    return error(StatusCode::InvalidArgument,
                 at + ": an empty list says nothing of its items: use "
                      "listOf(kind, {default: []})");
  }
  bool numbers = true, strings = true, bools = true;
  list.listEach([&](size_t, const PropValue &item) {
    const PropValue::Type t = item.type();
    numbers = numbers && (t == PropValue::Type::Int || t == PropValue::Type::Float);
    strings = strings && t == PropValue::Type::String;
    bools = bools && t == PropValue::Type::Bool;
    return numbers || strings || bools;
  });
  if (numbers) {
    return PropertyDef::floatProp("item");
  }
  if (strings) {
    return PropertyDef::stringProp("item");
  }
  if (bools) {
    return PropertyDef::boolProp("item");
  }
  return error(StatusCode::InvalidArgument,
               at +
                   ": a list default of other items than all numbers, all strings or all "
                   "booleans: use listOf(item, {default})");
}

/* The def `value` makes, with it as the explicit default. `what` and `path` name it in
 * errors. */
Result<PropertyDef> inferDef(const char *what,
                             const std::string &path,
                             std::string_view name,
                             const PropValue &value)
{
  const std::string at = place(what, path);
  std::optional<PropertyDef> def = scalarDef(name, value.type());
  if (def) {
    /* as it is */
  } else if (value.type() == PropValue::Type::List) {
    Result<PropertyDef> item = itemOf(at, value);
    if (!item.ok()) {
      return item.status();
    }
    def = PropertyDef::listProp(name, std::move(*item));
  } else if (value.type() == PropValue::Type::Struct) {
    if (value.structSize() == 0) {
      return error(StatusCode::InvalidArgument,
                   at + ": an empty struct says nothing of its fields: use structOf");
    }
    litestl::util::Vector<PropertyDef> fields;
    for (size_t i = 0; i < value.structSize(); i++) {
      const std::string field = value.structName(i).c_str();
      Result<PropertyDef> f =
          inferDef(what, path + "." + field, field, value.structValue(i));
      if (!f.ok()) {
        return f.status();
      }
      fields.append(std::move(*f));
    }
    def = PropertyDef::structProp(name, std::move(fields));
  } else if (value.type() == PropValue::Type::Bytes) {
    def = PropertyDef::bytesProp(name);
  } else {
    const char *use = value.type() == PropValue::Type::Pointer
                          ? "pointer(target)"
                          : "required(kind), optional(kind), listOf or structOf";
    return error(StatusCode::InvalidArgument,
                 at + ": a default can't be " + propValueTypeName(value.type()) +
                     ": use " + use);
  }
  Result<PropValue> v = coerce(*def, value);
  if (!v.ok()) {
    return error(v.status().code(), at + ": " + v.status().message());
  }
  def->defaultValue(std::move(*v));
  return std::move(*def);
}

/* `spec`'s def, if it is one that can be used: a struct value needs a field. */
Result<PropertyDef> finished(const char *what, const InputSpec &spec)
{
  const InputSpec::Core &c = spec.core();
  if (!c.def) {
    return error(StatusCode::InvalidArgument, std::string(what) + ": an empty spec");
  }
  if (c.isStruct && c.fields.size() == 0) {
    return error(StatusCode::InvalidArgument,
                 place(what, view(c.def->apiName())) + ": a struct value needs a field");
  }
  return *c.def;
}

Status checked(const char *what, const PropertyDef &def, DefUse use = DefUse::CommandIo)
{
  if (Status s = def.validate(use); !s.ok()) {
    return error(s.code(), place(what, view(def.apiName())) + ": " + s.message());
  }
  return Status();
}

/* As an item or a field: a Pointer can't be required there, since its target can go. */
PropertyDef asPart(PropertyDef def)
{
  if (def.kind() == PropKind::Pointer) {
    def.access(PropAccess::Optional);
  }
  return def;
}

bool outputTaken(const CommandDef &def, std::string_view name)
{
  for (int i = 0; i < def.outputCount(); i++) {
    if (view(def.outputDef(i).apiName()) == name) {
      return true;
    }
  }
  return false;
}

Status addTo(CommandDef &def, const char *what, PropertyDef pd, bool output)
{
  const std::string_view name = view(pd.apiName());
  if (!isIdentifier(name)) {
    return badName(what, name);
  }
  if (output ? outputTaken(def, name) : def.findInput(name) != nullptr) {
    return error(StatusCode::AlreadyExists,
                 place(what, name) + ": the def already has one");
  }
  CDCC_TRY(checked(what, pd, output ? DefUse::CommandIo : DefUse::CommandInput));
  if (output) {
    def.output(std::move(pd));
  } else {
    def.input(std::move(pd));
  }
  return Status();
}

} // namespace

SpecResult inputSpecOfValue(const string &name, const PropValue &defaultValue)
{
  const std::string_view n = view(name);
  if (!isIdentifier(n)) {
    return failed<SpecResult>(badName("inputSpecOfValue", n));
  }
  Result<PropertyDef> def = inferDef("inputSpecOfValue", std::string(n), n, defaultValue);
  if (!def.ok()) {
    return failed<SpecResult>(def.status());
  }
  return specOf(std::move(*def));
}

SpecResult inputSpecOfKind(const string &name, const string &kind)
{
  const std::string_view n = view(name);
  if (!isIdentifier(n)) {
    return failed<SpecResult>(badName("inputSpecOfKind", n));
  }
  static constexpr PropValue::Type kinds[] = {
      PropValue::Type::Bool,
      PropValue::Type::Int,
      PropValue::Type::Float,
      PropValue::Type::String,
      PropValue::Type::Vec2,
      PropValue::Type::Vec3,
      PropValue::Type::Vec4,
      PropValue::Type::Quat,
      PropValue::Type::Mat4,
  };
  for (PropValue::Type t : kinds) {
    if (view(kind) == propValueTypeName(t)) {
      return specOf(*scalarDef(n, t));
    }
  }
  return failed<SpecResult>(
      error(StatusCode::InvalidArgument,
            place("inputSpecOfKind", n) + ": no kind '" + kind.c_str() +
                "' (Bool, Int, Float, String, Vec2-4, Quat and Mat4 are)"));
}

SpecResult inputSpecPointer(Context &ctx, const string &name, const string &target)
{
  const std::string_view n = view(name);
  if (!isIdentifier(n)) {
    return failed<SpecResult>(badName("inputSpecPointer", n));
  }
  const ApiRegistry &reg = ctx.runtime().ext<ApiRegistry>();
  const std::string_view t = view(target);
  if (t.empty() || !reg.find(StructId::of(t))) {
    Status s = error(StatusCode::NotFound,
                     place("inputSpecPointer", n) + ": there is no struct '" +
                         std::string(t) + "'");
    Suggester sg(t);
    for (int i = 0; i < reg.structCount(); i++) {
      sg.consider(reg.structAt(i).name().c_str());
    }
    sg.addTo(s);
    return failed<SpecResult>(std::move(s));
  }
  return specOf(PropertyDef::pointerProp(n, StructId::of(t)));
}

SpecResult inputSpecList(const string &name,
                         const InputSpec &item,
                         int64_t minCount,
                         int64_t maxCount)
{
  const std::string_view n = view(name);
  if (!isIdentifier(n)) {
    return failed<SpecResult>(badName("inputSpecList", n));
  }
  Result<PropertyDef> it = finished("inputSpecList", item);
  if (!it.ok()) {
    return failed<SpecResult>(it.status());
  }
  if (it->kind() != PropKind::Pointer && it->isOptional()) {
    return failed<SpecResult>(
        error(StatusCode::InvalidArgument,
              place("inputSpecList", n) +
                  ": its item can't be Optional: only a Pointer item can be absent"));
  }
  PropertyDef def = PropertyDef::listProp(n, asPart(std::move(*it)));
  if (minCount >= 0 || maxCount >= 0) {
    def.countRange(minCount >= 0 ? minCount : 0,
                   maxCount >= 0 ? maxCount : int64_t(kListMaxItems));
  }
  if (Status s = checked("inputSpecList", def); !s.ok()) {
    return failed<SpecResult>(std::move(s));
  }
  return specOf(std::move(def));
}

SpecResult inputSpecStruct(const string &name)
{
  const std::string_view n = view(name);
  if (!isIdentifier(n)) {
    return failed<SpecResult>(badName("inputSpecStruct", n));
  }
  SpecResult r = specOf(PropertyDef::structProp(n, {}));
  r.value.core().isStruct = true;
  return r;
}

Status inputSpecAddField(const InputSpec &spec, const InputSpec &field)
{
  InputSpec::Core &c = spec.core();
  if (!c.isStruct || !c.def) {
    return error(StatusCode::InvalidArgument, "inputSpecAddField: not a struct value");
  }
  const std::string_view name = view(c.def->apiName());
  if (c.def->hasExplicitDefault() || c.def->isOptional()) {
    return error(StatusCode::FailedPrecondition,
                 place("inputSpecAddField", name) +
                     ": add the fields before a default or Optional");
  }
  Result<PropertyDef> f = finished("inputSpecAddField", field);
  if (!f.ok()) {
    return f.status();
  }
  for (const PropertyDef &have : c.fields) {
    if (have.apiName() == f->apiName()) {
      return error(StatusCode::AlreadyExists,
                   place("inputSpecAddField", name) + ": two fields are called '" +
                       f->apiName().c_str() + "'");
    }
  }
  c.fields.append(asPart(std::move(*f)));
  PropertyDef def = PropertyDef::structProp(name, c.fields);
  CDCC_TRY(checked("inputSpecAddField", def));
  c.def = std::move(def);
  return Status();
}

SpecResult inputSpecBytes(const string &name, int64_t maxSize, const string &format)
{
  const std::string_view n = view(name);
  if (!isIdentifier(n)) {
    return failed<SpecResult>(badName("inputSpecBytes", n));
  }
  PropertyDef def = PropertyDef::bytesProp(n);
  if (maxSize >= 0) {
    def.maxSize(maxSize);
  }
  if (format.size() > 0) {
    def.format(view(format));
  }
  if (Status s = checked("inputSpecBytes", def); !s.ok()) {
    return failed<SpecResult>(std::move(s));
  }
  return specOf(std::move(def));
}

/* ---- fromContext ---- */

namespace {

/* Whether `a` and `b` take the same values: kind, numeric metadata and units, items, and
 * the same of a List's item and a struct value's fields. A Pointer's target isn't
 * compared: an override may narrow it, and the capture checks the real one. */
bool sameShape(const PropertyDef &a, const PropertyDef &b)
{
  if (a.kind() != b.kind()) {
    return false;
  }
  if (const NumericMeta *x = a.numeric(); x) {
    const NumericMeta *y = b.numeric();
    if (x->unit != y->unit || x->hardMin != y->hardMin || x->hardMax != y->hardMax ||
        x->softMin != y->softMin || x->softMax != y->softMax || x->step != y->step ||
        x->precision != y->precision)
    {
      return false;
    }
  }
  if (const EnumMeta *x = a.enumMeta(); x) {
    const EnumMeta *y = b.enumMeta();
    if (x->items.size() != y->items.size()) {
      return false;
    }
    for (int i = 0; i < int(x->items.size()); i++) {
      if (x->items[i].key != y->items[i].key || x->items[i].value != y->items[i].value) {
        return false;
      }
    }
  }
  if (const StringMeta *x = a.stringMeta();
      x && x->maxLength != b.stringMeta()->maxLength)
  {
    return false;
  }
  if (const ListMeta *x = a.listMeta(); x) {
    const ListMeta *y = b.listMeta();
    if (x->minCount != y->minCount || x->maxCount != y->maxCount ||
        !sameShape(*x->item, *y->item))
    {
      return false;
    }
  }
  if (const StructMeta *x = a.structMeta(); x) {
    const StructMeta *y = b.structMeta();
    if (x->count() != y->count()) {
      return false;
    }
    for (int i = 0; i < x->count(); i++) {
      if (x->at(i).apiName() != y->at(i).apiName() || !sameShape(x->at(i), y->at(i))) {
        return false;
      }
    }
  }
  return true;
}

struct ContextSpec {
  Context &ctx;
  std::string at; /* "inputSpecContext 'x': fromContext('p')" */
  std::string_view name;

  Status refuse(StatusCode code, const std::string &why) const
  {
    return error(code, at + ": " + why);
  }

  const char *structName(StructId id) const
  {
    const char *n = id ? ctx.runtime().nameOf(id) : nullptr;
    return n ? n : "?";
  }

  /* The def a member target makes, and whether it is Optional. */
  Result<PropertyDef> ofMember(const StaticTarget &t, bool &optional) const
  {
    const ApiMember &m = *t.member;
    const PropertyDef &d = m.def();
    switch (t.kind) {
    case ResolvedPath::Kind::Component: {
      PropertyDef out = PropertyDef::floatProp(name);
      const NumericMeta &n = *d.numeric();
      if (!m.isDynamic()) {
        out.range(n.hardMin, n.hardMax);
      }
      out.softRange(n.softMin, n.softMax).step(n.step).precision(n.precision);
      out.unit(n.unit, n.displayUnit.c_str());
      optional = d.isOptional();
      return out;
    }
    case ResolvedPath::Kind::EnumKey:
      optional = d.isOptional();
      return PropertyDef::boolProp(name);
    case ResolvedPath::Kind::Length:
      return PropertyDef::intProp(name);
    default:
      break;
    }
    if (m.kind() == MemberKind::Collection) {
      return refuse(StatusCode::InvalidArgument,
                    "'" + std::string(m.name()) +
                        "' is a collection, which isn't captured: name an item, .active "
                        "or .length");
    }
    optional = d.isOptional();
    if (m.kind() == MemberKind::Pointer) {
      const PointerAccessor &p = m.pointer();
      if (p.anyBlock) {
        return refuse(StatusCode::InvalidArgument,
                      "'" + std::string(m.name()) +
                          "' points to any block, whose struct is known only at run time, "
                          "so it has no one target");
      }
      if (p.target) {
        return PropertyDef::pointerProp(name, p.target);
      }
      if (p.candidates.size() == 1) {
        return PropertyDef::pointerProp(name, p.candidates[0]);
      }
      return refuse(StatusCode::InvalidArgument,
                    "'" + std::string(m.name()) +
                        "' points to one of several structs, so it has no one target");
    }
    if (m.isDynamic() && (d.kind() == PropKind::Enum || d.kind() == PropKind::Flags)) {
      return refuse(StatusCode::InvalidArgument,
                    "'" + std::string(m.name()) + "' is a dynamic " +
                        propKindName(d.kind()) +
                        ": its items depend on the instance, which a command's input "
                        "can't see");
    }
    return d.derivedInput(name, m.isDynamic());
  }

  /* The def of a path that ends at a struct: a Pointer to what the ways there declare.
   * The declared structs' members count, where there are any: an override can only
   * narrow their target (ApiRegistry::add), so it names no other family. */
  Result<PropertyDef> ofStruct(const StaticResolution &res, bool &optional) const
  {
    bool anyDeclared = false;
    for (const StaticArrival &a : res.arrivals) {
      anyDeclared = anyDeclared || a.fromDeclared;
    }
    StructId declared;
    for (const StaticArrival &a : res.arrivals) {
      if (anyDeclared && !a.fromDeclared) {
        continue;
      }
      if (declared && a.declared != declared) {
        return refuse(StatusCode::InvalidArgument,
                      std::string("it names structs of more than one family: ") +
                          structName(declared) + " and " + structName(a.declared));
      }
      declared = a.declared;
      if (a.active) {
        const CollectionAccessor &c = a.via->collection();
        const ApiMember *am = c.activeMember.size() > 0
                                  ? ctx.runtime().ext<ApiRegistry>().findMember(
                                        a.holder, c.activeMember.c_str())
                                  : nullptr;
        optional = optional || !am || am->def().isOptional();
      }
    }
    if (!declared) {
      return refuse(StatusCode::InvalidArgument, "it names no member and no item");
    }
    return PropertyDef::pointerProp(name, declared);
  }

  Result<PropertyDef> derive(const StaticResolution &res, bool &optional) const
  {
    if (res.unknown) {
      return refuse(
          StatusCode::InvalidArgument,
          "it can't be checked: it goes through a struct that isn't registered, "
          "or a key that a hook adds");
    }
    const StaticTarget *chosen = nullptr;
    bool structs = false;
    for (const StaticTarget &t : res.targets) {
      if (t.kind == ResolvedPath::Kind::Inside) {
        return refuse(StatusCode::InvalidArgument,
                      "a path into a value isn't captured: an index is a place, not an "
                      "identity. Bind the whole member");
      }
      structs = structs || t.kind == ResolvedPath::Kind::Struct;
      if (t.kind != ResolvedPath::Kind::Struct &&
          (!chosen || (t.declared && !chosen->declared)))
      {
        chosen = &t;
      }
    }
    if (structs) {
      if (chosen) {
        return refuse(StatusCode::InvalidArgument, "it names both structs and a member");
      }
      return ofStruct(res, optional);
    }
    Result<PropertyDef> def = ofMember(*chosen, optional);
    if (!def.ok()) {
      return def;
    }
    for (const StaticTarget &t : res.targets) {
      if (&t == chosen || t.member == chosen->member) {
        continue;
      }
      bool ignored = false;
      Result<PropertyDef> other = ofMember(t, ignored);
      if (!other.ok() || !sameShape(*def, *other)) {
        return refuse(StatusCode::InvalidArgument,
                      std::string("'") + chosen->member->name() + "' of " +
                          structName(chosen->type) + " and of " + structName(t.type) +
                          " differ in kind, unit, range or items, so it has no one def");
      }
    }
    return def;
  }
};

} // namespace

SpecResult inputSpecContext(
    Context &ctx, const string &name, const string &path, bool required, bool optional)
{
  const std::string_view n = view(name);
  if (!isIdentifier(n)) {
    return failed<SpecResult>(badName("inputSpecContext", n));
  }
  ContextSpec cs{
      ctx, place("inputSpecContext", n) + ": fromContext('" + path.c_str() + "')", n};
  if (required && optional) {
    return failed<SpecResult>(cs.refuse(StatusCode::InvalidArgument,
                                        "{required, optional} together: give one"));
  }
  Result<Path> p = parsePath(view(path));
  if (!p.ok()) {
    return failed<SpecResult>(cs.refuse(p.status().code(), p.status().message()));
  }
  StaticResolver r(ctx.runtime());
  Result<StaticResolution> res = r.resolve(r.only(ctx.root().type), *p);
  if (!res.ok()) {
    Status s =
        cs.refuse(res.status().code(),
                  std::string("the context root '") + cs.structName(ctx.root().type) +
                      "' has no such path: " + res.status().message());
    for (const string &sg : res.status().suggestions()) {
      s.suggest(sg.c_str());
    }
    return failed<SpecResult>(std::move(s));
  }
  bool derivedOptional = false;
  Result<PropertyDef> def = cs.derive(*res, derivedOptional);
  if (!def.ok()) {
    return failed<SpecResult>(def.status());
  }
  if (optional || (derivedOptional && !required)) {
    def->access(PropAccess::Optional);
  }
  def->fromContext(view(path));
  if (Status s = checked("inputSpecContext", *def, DefUse::CommandInput); !s.ok()) {
    return failed<SpecResult>(std::move(s));
  }
  return specOf(std::move(*def));
}

Status inputSpecOptional(const InputSpec &spec)
{
  InputSpec::Core &c = spec.core();
  if (!c.def) {
    return error(StatusCode::InvalidArgument, "inputSpecOptional: an empty spec");
  }
  if (c.def->hasExplicitDefault()) {
    return error(StatusCode::InvalidArgument,
                 place("inputSpecOptional", view(c.def->apiName())) +
                     ": an Optional input has no default");
  }
  c.def->access(PropAccess::Optional);
  return Status();
}

Status inputSpecDefault(const InputSpec &spec, const PropValue &value)
{
  InputSpec::Core &c = spec.core();
  Result<PropertyDef> def = finished("inputSpecDefault", spec);
  if (!def.ok()) {
    return def.status();
  }
  const std::string at = place("inputSpecDefault", view(def->apiName()));
  if (def->isOptional()) {
    return error(StatusCode::InvalidArgument, at + ": an Optional input has no default");
  }
  Result<PropValue> v = coerce(*def, value);
  if (!v.ok()) {
    return error(v.status().code(), at + ": " + v.status().message());
  }
  def->defaultValue(std::move(*v));
  CDCC_TRY(checked("inputSpecDefault", *def));
  c.def = std::move(*def);
  return Status();
}

static Status
valueIo(CommandDef &def, const string &name, const PropValue &defaultValue, bool output)
{
  const char *what = output ? "commandDefValueOutput" : "commandDefValueInput";
  const std::string_view n = view(name);
  if (!isIdentifier(n)) {
    return badName(what, n);
  }
  Result<PropertyDef> pd = inferDef(what, std::string(n), n, defaultValue);
  if (!pd.ok()) {
    return pd.status();
  }
  return addTo(def, what, std::move(*pd), output);
}

Status
commandDefValueInput(CommandDef &def, const string &name, const PropValue &defaultValue)
{
  return valueIo(def, name, defaultValue, false);
}

Status
commandDefValueOutput(CommandDef &def, const string &name, const PropValue &defaultValue)
{
  return valueIo(def, name, defaultValue, true);
}

Status commandDefSpecInput(CommandDef &def, const InputSpec &spec)
{
  Result<PropertyDef> pd = finished("commandDefSpecInput", spec);
  if (!pd.ok()) {
    return pd.status();
  }
  return addTo(def, "commandDefSpecInput", std::move(*pd), false);
}

Status commandDefSpecOutput(CommandDef &def, const InputSpec &spec)
{
  Result<PropertyDef> pd = finished("commandDefSpecOutput", spec);
  if (!pd.ok()) {
    return pd.status();
  }
  return addTo(def, "commandDefSpecOutput", std::move(*pd), true);
}

} // namespace coredcc::script
