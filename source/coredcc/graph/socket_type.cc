#include "coredcc/graph/socket_type.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/base/assert.h"
#include "coredcc/base/kit.h"
#include "coredcc/base/text.h"
#include "coredcc/graph/api.h"
#include "coredcc/graph/node_type.h"

#include <cmath>
#include <string>

namespace coredcc {

using Type = GraphValue::Type;

bool detail::isDottedName(std::string_view s)
{
  while (true) {
    const size_t dot = s.find('.');
    if (!isIdentifier(s.substr(0, dot))) {
      return false;
    }
    if (dot == std::string_view::npos) {
      return true;
    }
    s.remove_prefix(dot + 1);
  }
}

bool SocketType::holds(const GraphValue &v) const
{
  if (v.type() != valueType) {
    return false;
  }
  if (const EnumMeta *m = enumMeta()) {
    return m->findKey(v.asString().c_str()) != nullptr;
  }
  return valueType != Type::Payload || !v.asPayload() || v.asPayload().type() == payload;
}

Status SocketType::checkValue(const GraphValue &v) const
{
  if (holds(v)) {
    return Status();
  }
  const std::string where = std::string("a socket of type '") + name.c_str() + "' ";
  if (v.type() != valueType) {
    return Status::error(
        StatusCode::TypeMismatch,
        (where + "can't hold a value of type " + graphValueTypeName(v.type())).c_str());
  }
  if (!enumMeta()) {
    return Status::error(StatusCode::TypeMismatch,
                         (where + "can't hold a payload of another type").c_str());
  }
  const std::string key = v.asString().c_str();
  std::string keys;
  Suggester sg(key);
  for (const EnumItem &it : enumItems.items) {
    keys += (keys.empty() ? "" : ", ") + std::string(it.key.c_str());
    sg.consider(it.key.c_str());
  }
  Status s = Status::error(
      StatusCode::TypeMismatch,
      (where + "can't be '" + key + "', which isn't one of its items: " + keys).c_str());
  sg.addTo(s);
  return s;
}

Result<GraphValue> SocketType::fromProp(const PropValue &v) const
{
  const EnumMeta *m = enumMeta();
  if (!m || v.type() != PropValue::Type::Enum) {
    return GraphValue::fromProp(v);
  }
  if (const EnumItem *it = m->findValue(v.asEnum())) {
    return GraphValue::ofString(it->key.c_str());
  }
  return Status::error(StatusCode::OutOfRange,
                       (std::string("no item of the socket type '") + name.c_str() +
                        "' has the number " + std::to_string(v.asEnum()))
                           .c_str());
}

PropValue SocketType::toProp(const GraphValue &v) const
{
  const EnumMeta *m = enumMeta();
  if (!m) {
    return v.toProp();
  }
  const bool key = v.type() == Type::String;
  const EnumItem *it = key ? m->findKey(v.asString().c_str()) : nullptr;
  return it ? PropValue::ofEnum(it->value) : PropValue();
}

PropertyDef SocketType::literalDef(std::string_view apiName) const
{
  CDCC_CHECK(hasLiteral(), "literalDef: a payload socket has no literal");
  if (const EnumMeta *m = enumMeta()) {
    PropertyDef def = PropertyDef::enumProp(apiName);
    for (const EnumItem &it : m->items) {
      def.item(it.key.c_str(),
               it.value,
               it.uiName.c_str(),
               it.description.c_str(),
               it.icon.c_str());
    }
    def.defaultValue(toProp(defaultValue));
    return def;
  }
  switch (valueType) {
  case Type::Bool:
    return PropertyDef::boolProp(apiName);
  case Type::Int:
    return PropertyDef::intProp(apiName);
  case Type::String:
    return PropertyDef::stringProp(apiName);
  case Type::Vec2:
    return PropertyDef::vecProp(apiName, 2);
  case Type::Vec3:
    return PropertyDef::vecProp(apiName, 3).subtype(subtype);
  case Type::Vec4:
    return PropertyDef::vecProp(apiName, 4);
  case Type::Mat4:
    return PropertyDef::mat4Prop(apiName);
  case Type::Quat:
    return PropertyDef::quatProp(apiName);
  default:
    return PropertyDef::floatProp(apiName);
  }
}

/* ---- built-in conversions ---- */

namespace {

bool isNumber(Type t)
{
  return t == Type::Bool || t == Type::Int || t == Type::Float;
}

double asNumber(const GraphValue &v)
{
  if (v.type() == Type::Bool) {
    return v.asBool() ? 1.0 : 0.0;
  }
  return v.type() == Type::Int ? double(v.asInt()) : v.asFloat();
}

/* A number as it is; a vector by the mean of its components. */
double asFloat(const GraphValue &v)
{
  if (isNumber(v.type())) {
    return asNumber(v);
  }
  const int n = v.componentCount();
  double sum = 0;
  for (int i = 0; i < n; i++) {
    sum += v.components()[i];
  }
  return sum / double(n);
}

int64_t toInt64(double x)
{
  constexpr double k63 = 9223372036854775808.0;
  if (x >= k63) {
    return INT64_MAX;
  }
  if (x < -k63) {
    return INT64_MIN;
  }
  return std::isnan(x) ? 0 : int64_t(x);
}

/* `in` is a bool, int, float, vec2, vec3 (or color) or vec4. A color to a number is the
 * registry's: it gives this the luminance, as a float. */
template <Type To> Status convertTo(const GraphValue &in, GraphValue &out)
{
  if constexpr (To == Type::Bool) {
    bool any = false;
    if (isNumber(in.type())) {
      any = asNumber(in) != 0.0;
    }
    for (int i = 0; !isNumber(in.type()) && i < in.componentCount(); i++) {
      any = any || in.components()[i] != 0.0;
    }
    out = GraphValue::ofBool(any);
  } else if constexpr (To == Type::Int) {
    out = GraphValue::ofInt(toInt64(asFloat(in)));
  } else if constexpr (To == Type::Float) {
    out = GraphValue::ofFloat(asFloat(in));
  } else {
    double c[4] = {0, 0, 0, 0};
    const int n = graphComponentCount(To);
    if (isNumber(in.type())) {
      c[0] = c[1] = c[2] = c[3] = asNumber(in);
    }
    for (int i = 0; !isNumber(in.type()) && i < n && i < in.componentCount(); i++) {
      c[i] = in.components()[i];
    }
    out = GraphValue::ofComponents(To, c);
  }
  return Status();
}

/* The table's types, with the value type each converts as. */
struct TableType {
  const char *name;
  Type type;
};
constexpr TableType kTable[] = {{"bool", Type::Bool},
                                {"int", Type::Int},
                                {"float", Type::Float},
                                {"vec2", Type::Vec2},
                                {"vec3", Type::Vec3},
                                {"vec4", Type::Vec4},
                                {"color", Type::Vec3}};

SocketConvertFn converterTo(Type t)
{
  switch (t) {
  case Type::Bool:
    return convertTo<Type::Bool>;
  case Type::Int:
    return convertTo<Type::Int>;
  case Type::Float:
    return convertTo<Type::Float>;
  case Type::Vec2:
    return convertTo<Type::Vec2>;
  case Type::Vec3:
    return convertTo<Type::Vec3>;
  default:
    return convertTo<Type::Vec4>;
  }
}

bool isColor(const SocketType &t)
{
  return t.valueType == Type::Vec3 && t.subtype == PropSubtype::Color;
}

/* Whether the conversion is one the luminance weights take part in. */
bool usesWeights(const SocketType &from, const SocketType &to)
{
  return isColor(from) && (to.valueType == Type::Float || to.valueType == Type::Int);
}

} // namespace

/* ---- registry ---- */

SocketTypeRegistry::SocketTypeRegistry(Runtime *rt) : rt_(*rt)
{
  struct Builtin {
    const char *name;
    GraphValue value;
  };
  const Builtin builtins[] = {
      {"bool", GraphValue::ofBool(false)},
      {"int", GraphValue::ofInt(0)},
      {"float", GraphValue::ofFloat(0)},
      {"vec2", GraphValue::ofVec2(0, 0)},
      {"vec3", GraphValue::ofVec3(0, 0, 0)},
      {"vec4", GraphValue::ofVec4(0, 0, 0, 0)},
      {"mat4", GraphValue::identityMat4()},
      {"quat", GraphValue::ofQuat(0, 0, 0, 1)},
      {"string", GraphValue::ofString("")},
  };
  for (const Builtin &b : builtins) {
    SocketType t;
    t.name = b.name;
    t.valueType = b.value.type();
    t.defaultValue = b.value;
    const bool ok = addEntry(std::move(t)).ok();
    CDCC_CHECK(ok, "registering a built-in socket type");
  }
  SocketType color;
  color.name = "color";
  color.valueType = Type::Vec3;
  color.subtype = PropSubtype::Color;
  color.defaultValue = GraphValue::ofVec3(0, 0, 0);
  const bool ok = addEntry(std::move(color)).ok();
  CDCC_CHECK(ok, "registering the socket type color");
  addBuiltinConversions();
  const double sum = weights_.r + weights_.g + weights_.b;
  relG_ = weights_.g / sum;
  relB_ = weights_.b / sum;
}

void SocketTypeRegistry::addBuiltinConversions()
{
  for (const TableType &from : kTable) {
    for (const TableType &to : kTable) {
      if (from.name == to.name) {
        continue;
      }
      const Entry *a = entry(from.name), *b = entry(to.name);
      Conversion c;
      c.fn = converterTo(to.type);
      c.luminance = usesWeights(a->type, b->type);
      conversions_.add(PairKey{a->type.id.value, b->type.id.value}, c);
    }
  }
}

SocketTypeRegistry::~SocketTypeRegistry()
{
  for (Entry *e : types_) {
    litestl::alloc::Delete(e);
  }
}

static std::string idName(std::string_view name)
{
  return "socket:" + std::string(name);
}

Result<SocketTypeRegistry::Entry *> SocketTypeRegistry::addEntry(SocketType type)
{
  CDCC_TRY(rt_.kits().checkOwner(kExtName, type.name.c_str()));
  Result<TypeId> id = rt_.registerId<IdDomain::Type>(idName(type.name.c_str()));
  if (!id.ok()) {
    return id.status();
  }
  type.id = *id;
  Entry *e = litestl::alloc::New<Entry>("coredcc::SocketType");
  e->type = std::move(type);
  types_.append(e);
  byId_.add(e->type.id.value, e);
  rt_.kits().recordOwner(kExtName, e->type.name.c_str());
  stamp_ = rt_.touch();
  return e;
}

SocketTypeRegistry::Entry *SocketTypeRegistry::entry(std::string_view name) const
{
  Entry *const *e = byId_.lookup_ptr(TypeId::of(idName(name)).value);
  return e && name == (*e)->type.name.c_str() ? *e
                                              : nullptr; /* a file's can have its id */
}

static Status taken(std::string_view name, const char *how)
{
  return Status::error(
      StatusCode::AlreadyExists,
      ("socket type '" + std::string(name) + "' is registered " + how).c_str());
}

Result<const SocketType *> SocketTypeRegistry::addPayload(std::string_view name,
                                                          const void *typeKey)
{
  CDCC_TRY(rt_.busyIfEvaluating("addPayloadType"));
  if (Entry *found = entry(name)) {
    if (found->type.valueType != Type::Payload) {
      return taken(name, "already, and isn't a payload type");
    }
    if (typeKey && found->typeKey && found->typeKey != typeKey) {
      return taken(name, "for another type");
    }
    if (typeKey) {
      found->typeKey = typeKey; /* the C++ type of one registered by name */
    }
    return static_cast<const SocketType *>(&found->type);
  }
  SocketType t;
  t.name = lsString(name);
  t.valueType = Type::Payload;
  t.payload = TypeId::of(name);
  t.defaultValue = GraphValue::ofPayload(PayloadRef());
  Result<Entry *> e = addEntry(std::move(t));
  if (!e.ok()) {
    return e.status();
  }
  (*e)->typeKey = typeKey;
  return static_cast<const SocketType *>(&(*e)->type);
}

static Status notDotted(const char *what)
{
  return Status::error(
      StatusCode::InvalidArgument,
      (std::string(what) + ": the name must be dotted identifiers").c_str());
}

Result<const SocketType *> SocketTypeRegistry::addNamedPayloadType(std::string_view name)
{
  CDCC_TRY(rt_.busyIfEvaluating("addNamedPayloadType"));
  if (!detail::isDottedName(name)) {
    return notDotted("addNamedPayloadType");
  }
  return addPayload(name, nullptr);
}

/* Whether an enum type has these items, with the same numbers and in this order, and this
 * default. What a UI shows of them doesn't count. */
static bool sameEnum(const SocketType &type, const EnumMeta &items, const GraphValue &def)
{
  const EnumMeta *m = type.enumMeta();
  bool same = m && m->items.size() == items.items.size() && type.defaultValue == def;
  for (int i = 0; same && i < int(items.items.size()); i++) {
    const EnumItem &a = m->items[i], &b = items.items[i];
    same = a.value == b.value && a.key == b.key;
  }
  return same;
}

Result<const SocketType *> SocketTypeRegistry::addEnumType(std::string_view name,
                                                           const PropertyDef &items)
{
  CDCC_TRY(rt_.busyIfEvaluating("addEnumType"));
  if (!detail::isDottedName(name)) {
    return notDotted("addEnumType");
  }
  const std::string where = "socket type '" + std::string(name) + "': ";
  if (items.kind() != PropKind::Enum) {
    return Status::error(StatusCode::InvalidArgument,
                         (where + "its items must be given as an Enum").c_str());
  }
  if (items.isDynamic() || items.isOptional() || items.isFromContext() ||
      items.hasItemsAtRunTime())
  {
    return Status::error(StatusCode::InvalidArgument,
                         (where + "its Enum can't be dynamic, Optional, from the context "
                                  "or with items at run time")
                             .c_str());
  }
  CDCC_TRY(items.validate());

  /* Making the registry adds a payload type, and the structs of every socket type there
   * is. So it is made before the name is looked up, and never sees an enum type: the
   * structs of those are made below, in the scope of the kit that registers them. */
  rt_.ext<NodeTypeRegistry>();

  SocketType t;
  t.name = lsString(name);
  t.valueType = Type::String;
  t.enumItems = *items.enumMeta();
  t.defaultValue = GraphValue::ofString(
      t.enumItems.findValue(items.defaultValue().asEnum())->key.c_str());
  if (const Entry *found = entry(name)) {
    if (!found->type.enumMeta()) {
      return taken(name, "already, and isn't an enum type");
    }
    if (!sameEnum(found->type, t.enumItems, t.defaultValue)) {
      return taken(name, "with other items or another default");
    }
    return &found->type;
  }
  CDCC_TRY(rt_.kits().checkOwner(kExtName, name));
  CDCC_TRY(detail::checkSocketStructs(rt_, name));
  CDCC_TRY(detail::addSocketStructs(rt_, t));
  Result<Entry *> e = addEntry(std::move(t));
  if (!e.ok()) {
    return e.status();
  }
  rt_.ext<ChangeBus>().bumpEpoch(); /* its sockets show as another struct now */
  return static_cast<const SocketType *>(&(*e)->type);
}

Status SocketTypeRegistry::addConversion(std::string_view from,
                                         std::string_view to,
                                         SocketConvertFn fn)
{
  CDCC_TRY(rt_.busyIfEvaluating("addConversion"));
  const Entry *a = entry(from);
  const Entry *b = entry(to);
  if (!a || !b) {
    return unknown(a ? to : from);
  }
  if (a == b || !fn) {
    return Status::error(StatusCode::InvalidArgument,
                         "addConversion: it needs two types and a function");
  }
  if (!conversions_.add(PairKey{a->type.id.value, b->type.id.value}, Conversion{fn})) {
    return Status::error(StatusCode::AlreadyExists,
                         ("there is a conversion from " + std::string(from) + " to " +
                          std::string(to) + " already")
                             .c_str());
  }
  stamp_ = rt_.touch();
  return Status();
}

const SocketType *SocketTypeRegistry::find(std::string_view name) const
{
  const Entry *e = entry(name);
  return e ? &e->type : nullptr;
}

Status SocketTypeRegistry::unknown(std::string_view name) const
{
  Status s = Status::error(StatusCode::NotFound,
                           ("no socket type '" + std::string(name) + "'").c_str());
  Suggester sg(name);
  for (const Entry *e : types_) {
    sg.consider(e->type.name.c_str());
  }
  sg.addTo(s);
  return s;
}

const SocketType *SocketTypeRegistry::builtin(Type type) const
{
  for (const Entry *e : types_) {
    if (e->type.valueType == type && type != Type::Payload &&
        e->type.subtype == PropSubtype::None && !e->type.enumMeta())
    {
      return &e->type;
    }
  }
  return nullptr;
}

const SocketType *SocketTypeRegistry::typeOf(const GraphValue &v) const
{
  if (v.type() != Type::Payload) {
    return builtin(v.type());
  }
  for (const Entry *e : types_) {
    if (v.asPayload() && e->type.payload == v.asPayload().type()) {
      return &e->type;
    }
  }
  return nullptr;
}

const SocketType *SocketTypeRegistry::literalType(const PropertyDef &def) const
{
  if (def.kind() == PropKind::Vec3 && def.subtype() == PropSubtype::Color) {
    return find("color");
  }
  return builtin(graphTypeFor(def.kind()));
}

Status SocketTypeRegistry::setLuminanceWeights(double r, double g, double b)
{
  CDCC_TRY(rt_.busyIfEvaluating("setLuminanceWeights"));
  if (!std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b)) {
    return Status::error(StatusCode::InvalidArgument,
                         "setLuminanceWeights: a weight isn't finite");
  }
  const double sum = r + g + b;
  if (!std::isfinite(sum) || !(sum > 0)) {
    return Status::error(StatusCode::InvalidArgument,
                         "setLuminanceWeights: the weights' sum isn't greater than zero");
  }
  const LuminanceWeights w{r, g, b};
  if (w == weights_) {
    return Status();
  }
  weights_ = w;
  relG_ = g / sum;
  relB_ = b / sum;
  stamp_ = weightsStamp_ = rt_.touch();
  return Status();
}

uint64_t SocketTypeRegistry::conversionStamp(const SocketType &from,
                                             const SocketType &to) const
{
  return usesWeights(from, to) && canConvert(from, to) ? weightsStamp_ : 0;
}

bool SocketTypeRegistry::canConvert(const SocketType &from, const SocketType &to) const
{
  return &from == &to || conversions_.lookup_ptr(PairKey{from.id.value, to.id.value});
}

Status SocketTypeRegistry::convert(const SocketType &from,
                                   const SocketType &to,
                                   const GraphValue &in,
                                   GraphValue &out) const
{
  if (&from == &to) {
    out = in;
    return Status();
  }
  const Conversion *c = conversions_.lookup_ptr(PairKey{from.id.value, to.id.value});
  if (!c) {
    return Status::error(StatusCode::TypeMismatch,
                         (std::string("there is no conversion from ") +
                          from.name.c_str() + " to " + to.name.c_str())
                             .c_str());
  }
  GraphValue v;
  if (c->luminance) {
    /* The weighted mean, from R, so that a gray gives R exactly. An infinite component
     * makes it NaN (inf - inf), where the plain weighted mean has a limit. */
    const double *rgb = in.components();
    double y = rgb[0] + relG_ * (rgb[1] - rgb[0]) + relB_ * (rgb[2] - rgb[0]);
    if (std::isnan(y)) {
      y = (weights_.r * rgb[0] + weights_.g * rgb[1] + weights_.b * rgb[2]) /
          (weights_.r + weights_.g + weights_.b);
    }
    CDCC_TRY(c->fn(GraphValue::ofFloat(y), v));
  } else {
    CDCC_TRY(c->fn(in, v));
  }
  if (Status s = to.checkValue(v); !s.ok()) {
    return Status::error(StatusCode::Internal,
                         (std::string("the conversion from ") + from.name.c_str() +
                          " to " + to.name.c_str() +
                          " gave a wrong value: " + s.message())
                             .c_str());
  }
  out = std::move(v);
  return Status();
}

Status SocketTypeRegistry::validate() const
{
  auto broken = [](const char *what) {
    return Status::error(StatusCode::Internal,
                         (std::string("socket types: ") + what).c_str());
  };
  for (const Entry *e : types_) {
    if (entry(e->type.name.c_str()) != e || !e->type.holds(e->type.defaultValue)) {
      return Status::error(StatusCode::Internal,
                           (std::string("socket type '") + e->type.name.c_str() +
                            "' isn't registered consistently")
                               .c_str());
    }
    if (e->type.subtype != PropSubtype::None && !isColor(e->type)) {
      return broken("a subtype on a type that isn't color");
    }
    if (e->type.enumMeta() && e->type.valueType != Type::String) {
      return broken("items on a type whose values aren't Strings");
    }
  }
  const SocketType *color = find("color");
  if (!color || !isColor(*color) || builtin(Type::Vec3) != find("vec3")) {
    return broken("color isn't a Vec3 of subtype Color, after vec3");
  }
  for (const TableType &from : kTable) {
    for (const TableType &to : kTable) {
      const Conversion *c = conversions_.lookup_ptr(
          PairKey{find(from.name)->id.value, find(to.name)->id.value});
      if (from.name != to.name &&
          (!c || c->fn != converterTo(to.type) ||
           c->luminance != usesWeights(*find(from.name), *find(to.name))))
      {
        return broken("a conversion of the built-in table is missing or replaced");
      }
    }
  }
  const double sum = weights_.r + weights_.g + weights_.b;
  if (!std::isfinite(weights_.r) || !std::isfinite(weights_.g) ||
      !std::isfinite(weights_.b) || !std::isfinite(sum) || !(sum > 0) ||
      relG_ != weights_.g / sum || relB_ != weights_.b / sum)
  {
    return broken("a luminance weight isn't finite, or their sum isn't above zero");
  }
  return Status();
}

} // namespace coredcc
