#include "coredcc/props/def.h"

#include "coredcc/base/runtime.h"
#include "coredcc/base/text.h"

#include <cmath>
#include <cstring>
#include <string>

namespace coredcc {

using litestl::util::string;

namespace {

bool isUpper(char c)
{
  return c >= 'A' && c <= 'Z';
}

bool isLower(char c)
{
  return c >= 'a' && c <= 'z';
}

bool isDigit(char c)
{
  return c >= '0' && c <= '9';
}

char toUpper(char c)
{
  return isLower(c) ? char(c - 'a' + 'A') : c;
}

/* Whether a value with this meaning can be in this unit. */
bool unitAgrees(PropSubtype subtype, UnitFamily unit)
{
  switch (subtype) {
  case PropSubtype::None:
  case PropSubtype::Xyz:
    return true;
  case PropSubtype::Distance:
    return unit == UnitFamily::Length;
  case PropSubtype::Angle:
  case PropSubtype::Euler:
    return unit == UnitFamily::Angle;
  case PropSubtype::Time:
    return unit == UnitFamily::Time;
  case PropSubtype::Factor:
  case PropSubtype::Percentage:
    return unit == UnitFamily::Factor;
  case PropSubtype::Color:
  case PropSubtype::ColorGamma:
  case PropSubtype::Direction:
  case PropSubtype::FilePath:
  case PropSubtype::Password:
    return false;
  }
  return false;
}

/* Flag values are bit masks: compare as uint64 so bit 63 works. */
bool isSingleBit(int64_t v)
{
  const uint64_t u = uint64_t(v);
  return u != 0 && (u & (u - 1)) == 0;
}

} // namespace

std::string uiNameFromApiName(std::string_view s)
{
  std::string out;
  bool wordStart = true;
  for (size_t i = 0; i < s.size(); i++) {
    const char c = s[i];
    if (c == '_') {
      wordStart = true;
      continue;
    }
    if (i > 0 && !wordStart) {
      const char prev = s[i - 1];
      /* "edgeCrease" and "HTTPServer" (the S starts a word: it's followed by lowercase).
       */
      const bool lowerToUpper = (isLower(prev) || isDigit(prev)) && isUpper(c);
      const bool acronymEnd =
          isUpper(prev) && isUpper(c) && i + 1 < s.size() && isLower(s[i + 1]);
      wordStart = lowerToUpper || acronymEnd;
    }
    if (wordStart && !out.empty()) {
      out += ' ';
    }
    out += wordStart ? toUpper(c) : c;
    wordStart = false;
  }
  return out;
}

const EnumItem *EnumMeta::findKey(std::string_view key) const
{
  for (const EnumItem &it : items) {
    if (key == it.key.c_str()) {
      return &it;
    }
  }
  return nullptr;
}

const EnumItem *EnumMeta::findValue(int64_t value) const
{
  for (const EnumItem &it : items) {
    if (it.value == value) {
      return &it;
    }
  }
  return nullptr;
}

PropertyDef::PropertyDef(PropKind kind, std::string_view apiName)
    : kind_(kind), apiName_(lsString(apiName)),
      uiName_(lsString(uiNameFromApiName(apiName)))
{
  switch (kind) {
  case PropKind::Bool:
    default_ = PropValue::ofBool(false);
    break;
  case PropKind::Int:
    meta_ = NumericMeta{};
    std::get<NumericMeta>(meta_).precision = 0;
    default_ = PropValue::ofInt(0);
    break;
  case PropKind::Float:
    meta_ = NumericMeta{};
    default_ = PropValue::ofFloat(0.0);
    break;
  case PropKind::Vec2:
  case PropKind::Vec3:
  case PropKind::Vec4: {
    meta_ = NumericMeta{};
    const double zero[4] = {};
    default_ = PropValue::ofComponents(valueTypeFor(kind), zero);
    break;
  }
  case PropKind::Quat:
    meta_ = NumericMeta{};
    default_ = PropValue::ofQuat(0, 0, 0, 1);
    break;
  case PropKind::Mat4:
    meta_ = NumericMeta{};
    default_ = PropValue::identityMat4();
    break;
  case PropKind::String:
    meta_ = StringMeta{};
    default_ = PropValue::ofString("");
    break;
  case PropKind::Enum:
    meta_ = EnumMeta{};
    default_ = PropValue::ofEnum(0);
    break;
  case PropKind::Flags:
    meta_ = EnumMeta{};
    default_ = PropValue::ofFlags(0);
    break;
  case PropKind::Pointer:
    meta_ = TargetMeta{}; /* no default: Undefined */
    break;
  case PropKind::Collection:
    meta_ = TargetMeta{};
    break;
  case PropKind::List:
    meta_ = ListMeta{};
    default_ = PropValue::ofList({});
    break;
  case PropKind::StructValue:
    meta_ = StructMeta{};
    default_ = PropValue::ofStruct({});
    break;
  case PropKind::Bytes:
    meta_ = BytesMeta{};
    default_ = PropValue::ofBytes({});
    break;
  }
}

PropertyDef PropertyDef::vecProp(std::string_view name, int components)
{
  CDCC_CHECK(components >= 2 && components <= 4, "vecProp takes 2, 3 or 4 components");
  const PropKind k = components == 2   ? PropKind::Vec2
                     : components == 3 ? PropKind::Vec3
                                       : PropKind::Vec4;
  return {k, name};
}

PropertyDef PropertyDef::pointerProp(std::string_view name, StructId target)
{
  PropertyDef d(PropKind::Pointer, name);
  std::get<TargetMeta>(d.meta_).target = target;
  return d;
}

PropertyDef PropertyDef::collectionProp(std::string_view name, StructId element)
{
  PropertyDef d(PropKind::Collection, name);
  std::get<TargetMeta>(d.meta_).target = element;
  return d;
}

NumericMeta &PropertyDef::numericMut()
{
  NumericMeta *m = std::get_if<NumericMeta>(&meta_);
  CDCC_CHECK(m != nullptr, "numeric metadata on a non-numeric property");
  return *m;
}

EnumMeta &PropertyDef::enumMut()
{
  EnumMeta *m = std::get_if<EnumMeta>(&meta_);
  CDCC_CHECK(m != nullptr, "enum items on a property that isn't Enum or Flags");
  return *m;
}

PropertyDef &PropertyDef::uiName(std::string_view s)
{
  uiName_ = s.empty() ? lsString(uiNameFromApiName(apiName_.c_str())) : lsString(s);
  return *this;
}

PropertyDef &PropertyDef::description(std::string_view s)
{
  description_ = lsString(s);
  return *this;
}

PropertyDef &PropertyDef::icon(std::string_view s)
{
  icon_ = lsString(s);
  return *this;
}

PropertyDef &PropertyDef::subtype(PropSubtype s)
{
  subtype_ = s;
  return *this;
}

PropertyDef &PropertyDef::access(PropAccess a)
{
  access_ = access_ | a;
  return *this;
}

PropertyDef &PropertyDef::ui(PropUi u)
{
  ui_ = u;
  return *this;
}

PropertyDef &PropertyDef::defaultValue(PropValue v)
{
  default_ = std::move(v);
  defaultSet_ = true;
  return *this;
}

PropertyDef &PropertyDef::dynamic(PropDynamicFn fn)
{
  dynamic_ = std::move(fn);
  return *this;
}

PropertyDef &PropertyDef::fromContext(std::string_view path)
{
  contextPath_ = lsString(path);
  return *this;
}

PropertyDef PropertyDef::derivedInput(std::string_view name, bool dynamic) const
{
  PropertyDef out = *this;
  out.apiName_ = lsString(name);
  out.access_ = PropAccess::None;
  out.defaultSet_ = false;
  out.contextPath_ = litestl::util::string();
  out.dynamic_ = nullptr;
  if (dynamic || dynamic_) {
    if (NumericMeta *m = std::get_if<NumericMeta>(&out.meta_)) {
      m->hardMin = -std::numeric_limits<double>::infinity();
      m->hardMax = std::numeric_limits<double>::infinity();
    }
  }
  return out;
}

PropertyDef &PropertyDef::range(double hardMin, double hardMax)
{
  NumericMeta &m = numericMut();
  m.hardMin = hardMin;
  m.hardMax = hardMax;
  return *this;
}

PropertyDef &PropertyDef::softRange(double softMin, double softMax)
{
  NumericMeta &m = numericMut();
  m.softMin = softMin;
  m.softMax = softMax;
  return *this;
}

PropertyDef &PropertyDef::step(double s)
{
  numericMut().step = s;
  return *this;
}

PropertyDef &PropertyDef::precision(int p)
{
  numericMut().precision = p;
  return *this;
}

const char *NumericMeta::displaySymbol() const
{
  if (const units::Unit *u = units::findUnit(unit, displayUnit.c_str())) {
    return u->symbol;
  }
  return units::unitsOf(unit).empty() ? "" : units::unitsOf(unit)[0].symbol;
}

const char *componentName(PropKind kind, PropSubtype subtype, int i)
{
  static constexpr const char *kAxes[] = {"X", "Y", "Z", "W"};
  static constexpr const char *kColors[] = {"R", "G", "B", "A"};
  if (kind == PropKind::Mat4 || i < 0 || i >= componentCount(kind) ||
      componentCount(kind) < 2)
  {
    return nullptr;
  }
  const bool color = subtype == PropSubtype::Color || subtype == PropSubtype::ColorGamma;
  return color ? kColors[i] : kAxes[i];
}

PropertyDef &PropertyDef::unit(UnitFamily u, std::string_view display)
{
  numericMut().unit = u;
  numericMut().displayUnit = lsString(display);
  return *this;
}

PropertyDef &PropertyDef::item(std::string_view key,
                               int64_t value,
                               std::string_view uiName,
                               std::string_view description,
                               std::string_view icon)
{
  EnumMeta &m = enumMut();
  EnumItem it;
  it.key = lsString(key);
  it.value = value;
  it.uiName = lsString(uiName.empty() ? uiNameFromApiName(key) : std::string(uiName));
  it.description = lsString(description);
  it.icon = lsString(icon);
  m.items.append(std::move(it));
  if (m.items.size() == 1 && kind_ == PropKind::Enum && !defaultSet_) {
    default_ = PropValue::ofEnum(value);
  }
  return *this;
}

PropertyDef &PropertyDef::itemsAtRunTime()
{
  enumMut().atRunTime = true;
  return *this;
}

PropertyDef &PropertyDef::apiName(std::string_view s)
{
  apiName_ = lsString(s);
  return *this;
}

PropertyDef &PropertyDef::maxLength(int64_t n)
{
  StringMeta *m = std::get_if<StringMeta>(&meta_);
  CDCC_CHECK(m != nullptr, "maxLength on a non-String property");
  m->maxLength = n;
  return *this;
}

namespace {

bool same(const NumericMeta &a, const NumericMeta &b)
{
  return a.hardMin == b.hardMin && a.hardMax == b.hardMax && a.softMin == b.softMin &&
         a.softMax == b.softMax && a.step == b.step && a.precision == b.precision &&
         a.unit == b.unit && a.displayUnit == b.displayUnit;
}

bool same(const EnumMeta &a, const EnumMeta &b)
{
  bool out = a.items.size() == b.items.size() && a.atRunTime == b.atRunTime;
  for (int i = 0; out && i < int(a.items.size()); i++) {
    const EnumItem &x = a.items[i], &y = b.items[i];
    out = x.key == y.key && x.value == y.value && x.uiName == y.uiName &&
          x.description == y.description && x.icon == y.icon;
  }
  return out;
}

bool same(const StringMeta &a, const StringMeta &b)
{
  return a.maxLength == b.maxLength;
}

bool same(const TargetMeta &a, const TargetMeta &b)
{
  return a.target == b.target;
}

bool same(const ListMeta &a, const ListMeta &b)
{
  return a.minCount == b.minCount && a.maxCount == b.maxCount &&
         (a.item && b.item ? a.item->sameAs(*b.item) : a.item == b.item);
}

bool same(const StructMeta &a, const StructMeta &b)
{
  bool out = a.count() == b.count();
  for (int i = 0; out && i < a.count(); i++) {
    out = a.at(i).sameAs(b.at(i));
  }
  return out;
}

bool same(const BytesMeta &a, const BytesMeta &b)
{
  return a.maxSize == b.maxSize && a.format == b.format;
}

/* Both or neither, and the same. */
template <class T> bool sameOrNone(const T *a, const T *b)
{
  return a && b ? same(*a, *b) : a == b;
}

} // namespace

bool PropertyDef::sameAs(const PropertyDef &b) const
{
  return kind_ == b.kind_ && apiName_ == b.apiName_ && uiName_ == b.uiName_ &&
         description_ == b.description_ && icon_ == b.icon_ && subtype_ == b.subtype_ &&
         access_ == b.access_ && contextPath_ == b.contextPath_ &&
         ui_.iconsOnly == b.ui_.iconsOnly && ui_.expand == b.ui_.expand &&
         ui_.slider == b.ui_.slider && ui_.multiline == b.ui_.multiline &&
         default_ == b.default_ && sameOrNone(numeric(), b.numeric()) &&
         sameOrNone(enumMeta(), b.enumMeta()) &&
         sameOrNone(stringMeta(), b.stringMeta()) && sameOrNone(target(), b.target()) &&
         sameOrNone(listMeta(), b.listMeta()) &&
         sameOrNone(structMeta(), b.structMeta()) &&
         sameOrNone(bytesMeta(), b.bytesMeta());
}

PropertyDef PropertyDef::resolved(const void *owner) const
{
  PropertyDef copy = *this;
  if (dynamic_) {
    copy.dynamic_ = nullptr;
    dynamic_(copy, owner);
  }
  return copy;
}

Status PropertyDef::validate(DefUse use) const
{
  const std::string name = apiName_.c_str();
  auto fail = [&name](const std::string &why) {
    return Status::error(StatusCode::InvalidArgument,
                         ("property '" + name + "': " + why).c_str());
  };
  if (!isIdentifier(name)) {
    return fail("the API name must be an identifier");
  }
  if (const NumericMeta *m = numeric()) {
    if (std::isnan(m->hardMin) || std::isnan(m->hardMax) || m->hardMin > m->hardMax) {
      return fail("the hard range is empty");
    }
    if (std::isnan(m->softMin) || std::isnan(m->softMax) || m->softMin > m->softMax) {
      return fail("the soft range is empty");
    }
    if ((std::isfinite(m->softMin) && m->softMin < m->hardMin) ||
        (std::isfinite(m->softMax) && m->softMax > m->hardMax))
    {
      return fail("the soft range must lie inside the hard range");
    }
    if (m->unit != UnitFamily::None && !unitAgrees(subtype_, m->unit)) {
      return fail(std::string("the subtype ") + propSubtypeName(subtype_) +
                  " and the unit " + unitFamilyName(m->unit) + " don't agree");
    }
    if (m->precision < 0 || m->precision > 15) {
      return fail("precision must be 0 to 15");
    }
    if (!(m->step >= 0)) {
      return fail("step must be >= 0");
    }
    if (m->displayUnit.size() > 0 && !units::findUnit(m->unit, m->displayUnit.c_str())) {
      return fail(std::string("'") + m->displayUnit.c_str() + "' is no unit of " +
                  unitFamilyName(m->unit));
    }
    if (kind_ == PropKind::Int && !(std::ceil(m->hardMin) <= std::floor(m->hardMax))) {
      return fail("the hard range holds no integer");
    }
  }
  if (const StringMeta *m = stringMeta(); m && m->maxLength < 0) {
    return fail("maxLength must be >= 0");
  }
  if (const EnumMeta *m = enumMeta()) {
    if (kind_ == PropKind::Enum && m->items.size() == 0 && !m->atRunTime) {
      return fail("an Enum needs at least one item");
    }
    for (int i = 0; i < int(m->items.size()); i++) {
      const EnumItem &it = m->items[i];
      if (!isIdentifier(it.key.c_str())) {
        return fail(std::string("item key '") + it.key.c_str() +
                    "' is not an identifier");
      }
      if (kind_ == PropKind::Flags && !isSingleBit(it.value)) {
        return fail(std::string("flag '") + it.key.c_str() + "' must be a single bit");
      }
      for (int j = 0; j < i; j++) {
        if (strcmp(m->items[j].key.c_str(), it.key.c_str()) == 0) {
          return fail(std::string("item key '") + it.key.c_str() + "' is used twice");
        }
        if (m->items[j].value == it.value) {
          return fail(std::string("items '") + m->items[j].key.c_str() + "' and '" +
                      it.key.c_str() + "' share a value");
        }
      }
    }
  }
  if (isFromContext()) {
    if (use != DefUse::CommandInput) {
      return fail("only a command input takes fromContext");
    }
    if (kind_ == PropKind::Collection) {
      return fail("a Collection can't be fromContext");
    }
    if (defaultSet_) {
      /* It would stand in whenever nothing can be captured. */
      return fail("a fromContext input has no default value");
    }
  }
  if (kind_ == PropKind::Collection) {
    if (isOptional()) {
      return fail("a Collection can't be Optional");
    }
    return default_.isUndefined() ? Status() : fail("a Collection has no default value");
  }
  if (isOptional() && defaultSet_) {
    return fail("an Optional property has no default value");
  }
  if (defaultSet_ && default_.isUndefined()) {
    /* Not required, yet holding Undefined: an Optional under another name. */
    return fail("the default value is Undefined: make it Optional instead");
  }
  if (std::string why; !detail::validateCompound(*this, why, use).ok()) {
    return fail(why);
  }
  /* A Pointer's default is a Pointer, or Undefined: none, with nothing to coerce. */
  if (kind_ == PropKind::Pointer && default_.isUndefined()) {
    return Status();
  }
  /* A command input or output without an explicit default must be given or set, so its
   * implicit default is never used: a count range may refuse it (script-inputs O5). */
  if ((use == DefUse::CommandIo || use == DefUse::CommandInput) && !defaultSet_) {
    return Status();
  }
  if (default_.type() != valueTypeFor(kind_)) {
    return fail(std::string("the default value is a ") +
                propValueTypeName(default_.type()) + ", not a " + propKindName(kind_));
  }
  if (kind_ != PropKind::Pointer && default_.holdsPointer()) {
    /* What keeps such a value has a cell for each pointer, and an unset one has none. */
    return fail("the default value holds a pointer, which a List or StructValue can't");
  }
  if (const EnumMeta *m = enumMeta(); m && m->atRunTime) {
    return Status(); /* the items to check it against come with the instance */
  }
  /* The static def: a dynamic hook needs a real owner, which validation doesn't have. */
  PropertyDef plain = *this;
  plain.dynamic_ = nullptr;
  Result<PropValue> d = coerce(plain, default_);
  if (!d.ok()) {
    return fail(std::string("bad default value: ") + d.status().message());
  }
  if (*d != default_) {
    return fail("the default value " + default_.toString() + " is out of range");
  }
  return Status();
}

/* ---- coerce ---- */

namespace {

Status mismatch(const PropertyDef &def, const PropValue &v)
{
  return Status::error(StatusCode::TypeMismatch,
                       (std::string(def.apiName().c_str()) + ": expected " +
                        propKindName(def.kind()) + ", got " + propValueTypeName(v.type()))
                           .c_str());
}

/* 2^63 as a double; every double below it in magnitude converts to int64 exactly. */
constexpr double kTwo63 = 9223372036854775808.0;

bool integralInt64(double d, int64_t &out)
{
  if (!(d >= -kTwo63 && d < kTwo63) || std::trunc(d) != d) {
    return false;
  }
  out = int64_t(d);
  return true;
}

double clampD(double v, const NumericMeta &m)
{
  return v < m.hardMin ? m.hardMin : (v > m.hardMax ? m.hardMax : v);
}

/* The hard range as integers, compared in int64 (comparing in double rounds above
 * 2^53). Bounds outside int64 don't clamp. */
int64_t clampI(int64_t v, const NumericMeta &m)
{
  const double lo = std::ceil(m.hardMin);
  const double hi = std::floor(m.hardMax);
  if (lo > -kTwo63 && lo < kTwo63 && v < int64_t(lo)) {
    return int64_t(lo);
  }
  if (hi > -kTwo63 && hi < kTwo63 && v > int64_t(hi)) {
    return int64_t(hi);
  }
  return v;
}

Status nanError(const PropertyDef &def)
{
  return Status::error(
      StatusCode::OutOfRange,
      (std::string(def.apiName().c_str()) + ": NaN is not a value").c_str());
}

/* An Int, or a Float holding an integer in int64 (JS numbers arrive as Float). */
std::optional<int64_t> integral(const PropValue &v)
{
  if (std::optional<int64_t> i = v.tryInt()) {
    return i;
  }
  int64_t out = 0;
  if (std::optional<double> f = v.tryFloat(); f && integralInt64(*f, out)) {
    return out;
  }
  return std::nullopt;
}

Result<PropValue> coerceEnum(const PropertyDef &def, const PropValue &v)
{
  const EnumMeta &m = *def.enumMeta();
  std::optional<int64_t> value = v.tryEnum();
  if (!value) {
    value = integral(v);
  }
  if (value) {
    if (!m.findValue(*value)) {
      return Status::error(StatusCode::OutOfRange,
                           (std::string(def.apiName().c_str()) + ": " +
                            std::to_string(*value) + " is not one of its values")
                               .c_str());
    }
    return PropValue::ofEnum(*value);
  }
  if (const string *key = v.tryString()) {
    if (const EnumItem *it = m.findKey(key->c_str())) {
      return PropValue::ofEnum(it->value);
    }
    Status err = Status::error(
        StatusCode::NotFound,
        (std::string(def.apiName().c_str()) + ": no item '" + key->c_str() + "'")
            .c_str());
    Suggester sg(key->c_str());
    for (const EnumItem &it : m.items) {
      sg.consider(it.key.c_str());
    }
    sg.addTo(err);
    return err;
  }
  if (v.type() == PropValue::Type::List && v.listSize() == 1) {
    /* One key, as a script's array of one string arrives. */
    if (const PropValue item = v.listItem(0); item.tryString()) {
      return coerceEnum(def, item);
    }
  }
  return mismatch(def, v);
}

Result<PropValue> coerceFlags(const PropertyDef &def, const PropValue &v)
{
  const EnumMeta &m = *def.enumMeta();
  uint64_t known = 0;
  for (const EnumItem &it : m.items) {
    known |= uint64_t(it.value);
  }
  std::optional<uint64_t> bits = v.tryFlags();
  if (!bits) {
    if (std::optional<int64_t> i = integral(v); i && *i >= 0) {
      bits = uint64_t(*i);
    }
  }
  if (bits) {
    if (*bits & ~known) {
      return Status::error(StatusCode::OutOfRange,
                           (std::string(def.apiName().c_str()) + ": " + v.toString() +
                            " sets bits that are not flags")
                               .c_str());
    }
    return PropValue::ofFlags(*bits);
  }
  if (v.type() == PropValue::Type::List) {
    /* Its keys, as a script's array of strings arrives. The empty list is no flags. */
    std::string joined;
    for (size_t i = 0; i < v.listSize(); i++) {
      const PropValue item = v.listItem(i);
      const string *key = item.tryString();
      if (!key || strchr(key->c_str(), '|') || key->size() == 0) {
        return key ? Status::error(StatusCode::NotFound,
                                   (std::string(def.apiName().c_str()) + ": no flag '" +
                                    key->c_str() + "'")
                                       .c_str())
                   : mismatch(def, v);
      }
      joined += i ? "|" : "";
      joined += key->c_str();
    }
    return coerceFlags(def, PropValue::ofString(joined));
  }
  if (const string *keys = v.tryString()) {
    uint64_t out = 0;
    std::string_view rest = keys->c_str();
    /* "" is no flags; otherwise every '|'-separated piece, including an empty one, must
     * be a key. */
    for (bool more = !rest.empty(); more;) {
      const size_t bar = rest.find('|');
      more = bar != std::string_view::npos;
      const std::string_view key = rest.substr(0, bar);
      const EnumItem *it = m.findKey(key);
      if (!it) {
        Status err = Status::error(
            StatusCode::NotFound,
            (std::string(def.apiName().c_str()) + ": no flag '" + std::string(key) + "'")
                .c_str());
        Suggester sg(key);
        for (const EnumItem &c : m.items) {
          sg.consider(c.key.c_str());
        }
        sg.addTo(err);
        return err;
      }
      out |= uint64_t(it->value);
      rest = more ? rest.substr(bar + 1) : std::string_view();
    }
    return PropValue::ofFlags(out);
  }
  return mismatch(def, v);
}

} // namespace

Result<PropValue> coerce(const PropertyDef &def, const PropValue &v)
{
  if (def.isDynamic()) {
    return Status::error(StatusCode::FailedPrecondition,
                         (std::string(def.apiName().c_str()) +
                          ": a dynamic def must be resolved for its owner first")
                             .c_str());
  }
  if (v.isUndefined() && def.isOptional()) {
    return v;
  }
  if (v.isUndefined() && def.kind() != PropKind::Collection) {
    return Status::error(
        StatusCode::InvalidArgument,
        (std::string(def.apiName().c_str()) + ": needs a value (it isn't Optional)")
            .c_str());
  }
  const NumericMeta *num = def.numeric();
  switch (def.kind()) {
  case PropKind::Bool:
    if (v.type() == PropValue::Type::Bool) {
      return v;
    }
    if (std::optional<int64_t> i = integral(v); i && (*i == 0 || *i == 1)) {
      return PropValue::ofBool(*i == 1);
    }
    return mismatch(def, v);
  case PropKind::Int: {
    int64_t i = 0;
    if (std::optional<int64_t> vi = v.tryInt()) {
      i = *vi;
    } else if (std::optional<double> vf = v.tryFloat()) {
      if (std::isnan(*vf)) {
        return nanError(def);
      }
      if (!integralInt64(*vf, i)) {
        return Status::error(StatusCode::OutOfRange,
                             (std::string(def.apiName().c_str()) + ": " + v.toString() +
                              " is not an integer in the int64 range")
                                 .c_str());
      }
    } else {
      return mismatch(def, v);
    }
    return PropValue::ofInt(clampI(i, *num));
  }
  case PropKind::Float: {
    double d = 0.0;
    if (std::optional<double> vf = v.tryFloat()) {
      d = *vf;
    } else if (std::optional<int64_t> vi = v.tryInt()) {
      d = double(*vi);
    } else {
      return mismatch(def, v);
    }
    if (std::isnan(d)) {
      return nanError(def);
    }
    return PropValue::ofFloat(clampD(d, *num));
  }
  case PropKind::Vec2:
  case PropKind::Vec3:
  case PropKind::Vec4:
  case PropKind::Quat:
  case PropKind::Mat4: {
    const PropValue::Type want = valueTypeFor(def.kind());
    const int n = valueComponentCount(want);
    double c[16];
    if (v.type() == want ||
        (want == PropValue::Type::Quat && v.type() == PropValue::Type::Vec4))
    {
      for (int i = 0; i < n; i++) {
        c[i] = v.component(i);
      }
    } else if (isVector(def.kind()) &&
               (v.type() == PropValue::Type::Float || v.type() == PropValue::Type::Int))
    {
      const double s =
          v.type() == PropValue::Type::Float ? v.asFloat() : double(v.asInt());
      for (int i = 0; i < n; i++) {
        c[i] = s;
      }
    } else {
      return mismatch(def, v);
    }
    for (int i = 0; i < n; i++) {
      if (std::isnan(c[i])) {
        return nanError(def);
      }
      c[i] = clampD(c[i], *num);
    }
    return PropValue::ofComponents(want, c);
  }
  case PropKind::String: {
    const string *s = v.tryString();
    if (!s) {
      return mismatch(def, v);
    }
    const int64_t max = def.stringMeta()->maxLength;
    if (max > 0 && int64_t(strlen(s->c_str())) > max) {
      return Status::error(StatusCode::OutOfRange,
                           (std::string(def.apiName().c_str()) + ": longer than " +
                            std::to_string(max) + " bytes")
                               .c_str());
    }
    return v;
  }
  case PropKind::Enum:
    return coerceEnum(def, v);
  case PropKind::Flags:
    return coerceFlags(def, v);
  case PropKind::Pointer:
    if (const StableRef *ref = v.tryPointer()) {
      const StructId want = def.target()->target;
      if (want && ref->type && ref->type != want) {
        return Status::error(StatusCode::TypeMismatch,
                             (std::string(def.apiName().c_str()) +
                              ": the pointer's target is of another struct type")
                                 .c_str());
      }
      return v;
    }
    return mismatch(def, v);
  case PropKind::Collection:
    return Status::error(
        StatusCode::Unsupported,
        (std::string(def.apiName().c_str()) + ": a Collection can't be set as a value")
            .c_str());
  case PropKind::List:
  case PropKind::StructValue:
  case PropKind::Bytes:
    return detail::coerceCompound(def, v);
  }
  return mismatch(def, v);
}

namespace {

/* Whether narrowed() would retype a pointer in `v`. A list is visited, not copied. */
bool retypes(const StructHierarchy &h, const PropertyDef &def, const PropValue &v)
{
  if (!def.holdsPointer()) {
    return false;
  }
  if (const StableRef *ref = v.tryPointer()) {
    const StructId want = def.target() ? def.target()->target : StructId();
    return want && ref->type && ref->type != want && h.isA(ref->type, want);
  }
  if (const ListMeta *m = def.listMeta();
      m && m->item && v.type() == PropValue::Type::List)
  {
    const PropertyDef &item = *m->item;
    if (item.kind() == PropKind::Pointer && !item.target()->target) {
      return false; /* it takes any */
    }
    return !v.listEach([&](size_t, const PropValue &x) { return !retypes(h, item, x); });
  }
  if (const StructMeta *m = def.structMeta(); m && v.type() == PropValue::Type::Struct) {
    for (size_t i = 0; i < v.structSize(); i++) {
      const PropertyDef *f = m->find(v.structName(i).c_str());
      if (f && f->holdsPointer() && retypes(h, *f, v.structValue(i))) {
        return true;
      }
    }
  }
  return false;
}

/* `v` with each pointer whose struct inherits from its def's target typed as that target,
 * as far as `v` fits `def`; what doesn't fit is coerce's to refuse. */
PropValue narrowed(const StructHierarchy &h, const PropertyDef &def, const PropValue &v)
{
  if (!def.holdsPointer()) {
    return v;
  }
  if (const StableRef *ref = v.tryPointer()) {
    const StructId want = def.target() ? def.target()->target : StructId();
    if (!want || !ref->type || ref->type == want || !h.isA(ref->type, want)) {
      return v;
    }
    StableRef out = *ref;
    out.type = want;
    return PropValue::ofPointer(std::move(out));
  }
  if (const ListMeta *m = def.listMeta();
      m && m->item && v.type() == PropValue::Type::List)
  {
    litestl::util::Vector<PropValue> items;
    for (size_t i = 0; i < v.listSize(); i++) {
      items.append(narrowed(h, *m->item, v.listItem(i)));
    }
    return PropValue::ofList(std::move(items));
  }
  if (const StructMeta *m = def.structMeta(); m && v.type() == PropValue::Type::Struct) {
    litestl::util::Vector<PropValue::Field> fields;
    for (size_t i = 0; i < v.structSize(); i++) {
      const PropertyDef *f = m->find(v.structName(i).c_str());
      const PropValue value = v.structValue(i);
      fields.append({v.structName(i), f ? narrowed(h, *f, value) : value});
    }
    return PropValue::ofStruct(std::move(fields));
  }
  return v;
}

} // namespace

Result<PropValue>
coerce(const Runtime &rt, const PropertyDef &def, const PropValue &value)
{
  const StructHierarchy *h = rt.findExt<StructHierarchy>();
  if (!h || !h->isA || def.isDynamic()) {
    return coerce(def, value);
  }
  /* Most values need none, and narrowed() makes every list and struct again. */
  return retypes(*h, def, value) ? coerce(def, narrowed(*h, def, value))
                                 : coerce(def, value);
}

} // namespace coredcc
