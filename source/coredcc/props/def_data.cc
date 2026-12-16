/* A PropertyDef as data, and back (props/def_data.h). */
#include "coredcc/props/def_data.h"

#include "coredcc/base/name_table.h"
#include "coredcc/base/runtime.h"
#include "coredcc/base/text.h"
#include "coredcc/props/value_io.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#if defined(_MSC_VER)
#  define CDCC_DEF_NOINLINE __declspec(noinline)
#else
#  define CDCC_DEF_NOINLINE __attribute__((noinline))
#endif

namespace coredcc {

using litestl::util::string;
using litestl::util::Vector;

namespace {

/* The parts' names: the format. */
namespace part {
constexpr const char *kKind = "kind", *kName = "name", *kUiName = "uiName",
                     *kDescription = "description", *kIcon = "icon", *kSubtype = "subtype",
                     *kAccess = "access", *kUi = "ui", *kDefault = "default",
                     *kContext = "context", *kItemsAtRunTime = "itemsAtRunTime",
                     *kDynamic = "dynamic", *kHardMin = "hardMin", *kHardMax = "hardMax",
                     *kSoftMin = "softMin", *kSoftMax = "softMax", *kStep = "step",
                     *kPrecision = "precision", *kUnit = "unit", *kDisplayUnit = "displayUnit",
                     *kItems = "items", *kMaxLength = "maxLength", *kTarget = "target",
                     *kItem = "item", *kMinCount = "minCount", *kMaxCount = "maxCount",
                     *kFields = "fields", *kMaxSize = "maxSize", *kFormat = "format";
constexpr const char *kKey = "key", *kValue = "value";
constexpr const char *kIconsOnly = "iconsOnly", *kExpand = "expand",
                     *kMultiline = "multiline", *kSlider = "slider";
} // namespace part

int64_t formatPrecision(PropKind kind)
{
  return kind == PropKind::Int ? defdata::kIntPrecision : defdata::kPrecision;
}

uint64_t accessBits(PropAccess a)
{
  uint64_t bits = 0;
  for (const defdata::AccessBit &b : defdata::kAccessBits) {
    bits |= hasFlag(a, b.flag) ? b.bit : 0;
  }
  return bits;
}

/* Bitwise, so that -0.0 and 0.0 differ, as PropValue compares them. */
bool sameBits(double a, double b)
{
  return memcmp(&a, &b, sizeof(double)) == 0;
}

/* ---- to a value ---- */

class Out {
public:
  void add(const char *name, PropValue v)
  {
    fields_.append(PropValue::Field{lsString(name), std::move(v)});
  }
  void text(const char *name, const string &s)
  {
    if (s.size() > 0) {
      add(name, PropValue::ofString(s.c_str()));
    }
  }
  void number(const char *name, double v, double implicit)
  {
    if (!sameBits(v, implicit)) {
      add(name, PropValue::ofFloat(v));
    }
  }
  void integer(const char *name, int64_t v, int64_t implicit)
  {
    if (v != implicit) {
      add(name, PropValue::ofInt(v));
    }
  }
  Result<PropValue> take()
  {
    return PropValue::makeStruct(std::move(fields_));
  }

private:
  Vector<PropValue::Field> fields_;
};

Result<PropValue> toValue(const PropertyDef &def, const Runtime &rt, const NameTable *names);

PropValue targetValue(StructId target, const Runtime &rt, const NameTable *names)
{
  const char *name = rt.nameOf(IdDomain::Struct, target.value);
  if (!name && names) {
    name = names->nameOf(IdDomain::Struct, target.value);
  }
  if (name && hashId(IdDomain::Struct, name) == target.value) {
    return PropValue::ofString(name);
  }
  return PropValue::ofInt(int64_t(target.value));
}

Result<PropValue> itemsValue(const EnumMeta &m)
{
  Vector<PropValue> items;
  items.ensure_capacity(size_t(m.items.size()));
  for (const EnumItem &it : m.items) {
    Out o;
    o.add(part::kKey, PropValue::ofString(it.key.c_str()));
    o.add(part::kValue, PropValue::ofInt(it.value));
    if (!(it.uiName == it.key)) {
      o.add(part::kUiName, PropValue::ofString(it.uiName.c_str()));
    }
    o.text(part::kDescription, it.description);
    o.text(part::kIcon, it.icon);
    Result<PropValue> v = o.take();
    CDCC_TRY(v.status());
    items.append(std::move(*v));
  }
  return PropValue::makeList(std::move(items));
}

Result<PropValue> toValue(const PropertyDef &def, const Runtime &rt, const NameTable *names)
{
  Out o;
  o.add(part::kKind, PropValue::ofString(defdata::kindKey(def.kind())));
  o.add(part::kName, PropValue::ofString(def.apiName().c_str()));
  if (!(def.uiName() == def.apiName())) {
    o.add(part::kUiName, PropValue::ofString(def.uiName().c_str()));
  }
  o.text(part::kDescription, def.description());
  o.text(part::kIcon, def.icon());
  if (def.subtype() != PropSubtype::None) {
    o.add(part::kSubtype, PropValue::ofString(defdata::subtypeKey(def.subtype())));
  }
  o.integer(part::kAccess, int64_t(accessBits(def.access())), 0);
  const PropUi &ui = def.ui();
  if (ui.iconsOnly || ui.expand || ui.multiline || ui.slider != SliderStyle::Default) {
    Out u;
    if (ui.iconsOnly) {
      u.add(part::kIconsOnly, PropValue::ofBool(true));
    }
    if (ui.expand) {
      u.add(part::kExpand, PropValue::ofBool(true));
    }
    if (ui.multiline) {
      u.add(part::kMultiline, PropValue::ofBool(true));
    }
    if (ui.slider != SliderStyle::Default) {
      u.add(part::kSlider, PropValue::ofString(defdata::sliderKey(ui.slider)));
    }
    Result<PropValue> v = u.take();
    CDCC_TRY(v.status());
    o.add(part::kUi, std::move(*v));
  }
  if (def.hasExplicitDefault() || !(def.defaultValue() == defdata::formatDefault(def))) {
    o.add(part::kDefault, def.defaultValue());
  }
  o.text(part::kContext, def.contextPath());
  if (def.hasItemsAtRunTime()) {
    o.add(part::kItemsAtRunTime, PropValue::ofBool(true));
  }
  if (def.isDynamic()) {
    o.add(part::kDynamic, PropValue::ofBool(true));
  }
  if (const NumericMeta *m = def.numeric()) {
    o.number(part::kHardMin, m->hardMin, defdata::kHardMin);
    o.number(part::kHardMax, m->hardMax, defdata::kHardMax);
    o.number(part::kSoftMin, m->softMin, defdata::kSoftMin);
    o.number(part::kSoftMax, m->softMax, defdata::kSoftMax);
    o.number(part::kStep, m->step, defdata::kStep);
    o.integer(part::kPrecision, m->precision, formatPrecision(def.kind()));
    if (m->unit != UnitFamily::None) {
      o.add(part::kUnit, PropValue::ofString(defdata::unitKey(m->unit)));
    }
    o.text(part::kDisplayUnit, m->displayUnit);
  }
  if (const EnumMeta *m = def.enumMeta()) {
    Result<PropValue> items = itemsValue(*m);
    CDCC_TRY(items.status());
    o.add(part::kItems, std::move(*items));
  }
  if (const StringMeta *m = def.stringMeta()) {
    o.integer(part::kMaxLength, m->maxLength, defdata::kMaxLength);
  }
  if (const TargetMeta *m = def.target(); m && m->target) {
    o.add(part::kTarget, targetValue(m->target, rt, names));
  }
  if (const ListMeta *m = def.listMeta()) {
    if (m->item) {
      Result<PropValue> item = toValue(*m->item, rt, names);
      CDCC_TRY(item.status());
      o.add(part::kItem, std::move(*item));
    }
    o.integer(part::kMinCount, m->minCount, defdata::kMinCount);
    o.integer(part::kMaxCount, m->maxCount, defdata::kMaxCount);
  }
  if (const StructMeta *m = def.structMeta()) {
    Vector<PropValue> fields;
    for (int i = 0; i < m->count(); i++) {
      Result<PropValue> f = toValue(m->at(i), rt, names);
      CDCC_TRY(f.status());
      fields.append(std::move(*f));
    }
    Result<PropValue> list = PropValue::makeList(std::move(fields));
    CDCC_TRY(list.status());
    o.add(part::kFields, std::move(*list));
  }
  if (const BytesMeta *m = def.bytesMeta()) {
    o.integer(part::kMaxSize, m->maxSize, defdata::kMaxSize);
    o.text(part::kFormat, m->format);
  }
  return o.take();
}

/* ---- from a value ---- */

struct In {
  const Runtime &rt;
  NameTable *names;
  bool ignored = false;
  Status status;

  std::nullptr_t fail(const std::string &why)
  {
    if (status.ok()) {
      status = Status::error(StatusCode::InvalidArgument,
                             ("a definition as data: " + why).c_str());
    }
    return nullptr;
  }
};

using DefPtr = std::unique_ptr<PropertyDef>;

std::optional<PropKind> kindOfName(std::string_view s)
{
  for (int k = 0; k <= int(PropKind::Bytes); k++) {
    if (s == defdata::kindKey(PropKind(k))) {
      return PropKind(k);
    }
  }
  return std::nullopt;
}

std::optional<PropSubtype> subtypeOfName(std::string_view s)
{
  for (int k = 0; k <= int(PropSubtype::Password); k++) {
    if (s == defdata::subtypeKey(PropSubtype(k))) {
      return PropSubtype(k);
    }
  }
  return std::nullopt;
}

std::optional<UnitFamily> unitOfName(std::string_view s)
{
  for (int i = 0; i < kUnitFamilyCount; i++) {
    if (s == defdata::unitKey(UnitFamily(i))) {
      return UnitFamily(i);
    }
  }
  return std::nullopt;
}

/* A part's value, read as the type it must have. */
struct Part {
  In &c;
  const std::string &def; /* its def's name, for messages */
  const char *name;
  const PropValue &v;

  bool bad(const char *what)
  {
    c.fail("'" + def + "': '" + name + "' isn't " + what);
    return false;
  }
  bool text(std::string &out)
  {
    const string *s = v.tryString();
    if (!s) {
      return bad("a String");
    }
    out = s->c_str();
    return true;
  }
  bool flag(bool &out)
  {
    std::optional<bool> b = v.tryBool();
    return b ? (out = *b, true) : bad("a Bool");
  }
  bool integer(int64_t &out)
  {
    std::optional<int64_t> i = v.tryInt();
    return i ? (out = *i, true) : bad("an Int");
  }
  bool number(double &out)
  {
    if (std::optional<double> d = v.tryFloat()) {
      out = *d;
      return true;
    }
    if (std::optional<int64_t> i = v.tryInt()) {
      out = double(*i);
      return true;
    }
    return bad("a Float");
  }
};

/* The def's kind and name: what it is built from. */
struct Head {
  PropKind kind = PropKind::Bool;
  std::string name;
};

bool readHead(In &c, const PropValue &v, Head &out)
{
  if (v.type() != PropValue::Type::Struct) {
    c.fail("not a struct value");
    return false;
  }
  const std::optional<PropValue> kind = v.field(part::kKind);
  const std::optional<PropValue> name = v.field(part::kName);
  const string *k = kind ? kind->tryString() : nullptr;
  const string *n = name ? name->tryString() : nullptr;
  if (!k || !n) {
    c.fail("without a String 'kind' and 'name'");
    return false;
  }
  out.name = n->c_str();
  const std::optional<PropKind> parsed = kindOfName(k->c_str());
  if (!parsed) {
    c.fail("'" + out.name + "' is of a kind this build doesn't know: '" + k->c_str() + "'");
    return false;
  }
  out.kind = *parsed;
  return true;
}

/* The makers that hold a def by value are out of line: the recursion's own frames then
 * hold only pointers, however deep the defs nest (a def is 680 bytes). */
CDCC_DEF_NOINLINE DefPtr makePlain(PropKind kind, const std::string &name)
{
  return std::make_unique<PropertyDef>(kind, name);
}

CDCC_DEF_NOINLINE DefPtr makeTarget(PropKind kind, const std::string &name, StructId target)
{
  return std::make_unique<PropertyDef>(kind == PropKind::Pointer
                                           ? PropertyDef::pointerProp(name, target)
                                           : PropertyDef::collectionProp(name, target));
}

CDCC_DEF_NOINLINE DefPtr makeList(const std::string &name, DefPtr item)
{
  return std::make_unique<PropertyDef>(PropertyDef::listProp(name, std::move(*item)));
}

CDCC_DEF_NOINLINE DefPtr makeStruct(const std::string &name, Vector<PropertyDef> *fields)
{
  return std::make_unique<PropertyDef>(PropertyDef::structProp(name, std::move(*fields)));
}

bool readTarget(In &c, const Head &h, const PropValue &v, StructId &out)
{
  if (const string *s = v.tryString()) {
    const std::string_view name = s->c_str();
    if (name.empty() || name.size() != s->size()) {
      c.fail("'" + h.name + "': an empty target name");
      return false;
    }
    out = StructId{hashId(IdDomain::Struct, name)};
    const char *known = c.rt.nameOf(IdDomain::Struct, out.value);
    if (!known && c.names && !c.names->add(IdDomain::Struct, name)) {
      known = c.names->nameOf(IdDomain::Struct, out.value);
    }
    if (known && name != known) {
      c.fail("'" + h.name + "': a target name with the id of another");
      return false;
    }
    return true;
  }
  if (std::optional<int64_t> id = v.tryInt(); id && *id != 0) {
    out = StructId{uint64_t(*id)};
    return true;
  }
  c.fail("'" + h.name + "': a target that is neither a name nor an id");
  return false;
}

DefPtr build(In &c, const PropValue &v, int depth);

/* The def of the kind, from the parts that make it: the target, the item, the fields. */
DefPtr makeDef(In &c, const PropValue &v, const Head &h, int depth)
{
  switch (h.kind) {
  case PropKind::Pointer:
  case PropKind::Collection: {
    StructId target;
    const std::optional<PropValue> t = v.field(part::kTarget);
    if (t && !readTarget(c, h, *t, target)) {
      return nullptr;
    }
    return makeTarget(h.kind, h.name, target);
  }
  case PropKind::List: {
    const std::optional<PropValue> item = v.field(part::kItem);
    if (!item) {
      return c.fail("'" + h.name + "': a List without its item def");
    }
    if (depth >= kDefMaxNesting) {
      return c.fail("'" + h.name + "' nests deeper than " + std::to_string(kDefMaxNesting));
    }
    DefPtr d = build(c, *item, depth + 1);
    return d ? makeList(h.name, std::move(d)) : nullptr;
  }
  case PropKind::StructValue: {
    const std::optional<PropValue> fields = v.field(part::kFields);
    if (!fields || fields->type() != PropValue::Type::List) {
      return c.fail("'" + h.name + "': a StructValue without a List of fields");
    }
    if (depth >= kDefMaxNesting) {
      return c.fail("'" + h.name + "' nests deeper than " + std::to_string(kDefMaxNesting));
    }
    auto all = std::make_unique<Vector<PropertyDef>>(); /* off the stack: 4 defs inline */
    bool ok = fields->listEach([&](size_t, const PropValue &f) {
      DefPtr d = build(c, f, depth + 1);
      if (d) {
        all->append(std::move(*d));
      }
      return bool(d);
    });
    return ok ? makeStruct(h.name, all.get()) : nullptr;
  }
  default:
    return makePlain(h.kind, h.name);
  }
}

bool readItems(In &c, PropertyDef &d, const std::string &name, const PropValue &v)
{
  if (v.type() != PropValue::Type::List) {
    c.fail("'" + name + "': 'items' isn't a List");
    return false;
  }
  return v.listEach([&](size_t, const PropValue &item) {
    if (item.type() != PropValue::Type::Struct) {
      c.fail("'" + name + "': an item that isn't a struct value");
      return false;
    }
    std::string key, uiName, description, icon;
    int64_t value = 0;
    bool hasKey = false, hasValue = false;
    for (size_t i = 0; i < item.structSize(); i++) {
      const std::string field = item.structName(i).c_str();
      const PropValue f = item.structValue(i);
      Part p{c, name, field.c_str(), f};
      bool ok = true;
      if (field == part::kKey) {
        ok = hasKey = p.text(key);
      } else if (field == part::kValue) {
        ok = hasValue = p.integer(value);
      } else if (field == part::kUiName) {
        ok = p.text(uiName);
      } else if (field == part::kDescription) {
        ok = p.text(description);
      } else if (field == part::kIcon) {
        ok = p.text(icon);
      } else {
        c.ignored = true;
      }
      if (!ok) {
        return false;
      }
    }
    if (!hasKey || !hasValue) {
      c.fail("'" + name + "': an item without a key or a value");
      return false;
    }
    d.item(key, value, uiName.empty() ? key : uiName, description, icon); /* left out: the key */
    return true;
  });
}

/* The `ui` part's format constants: every flag false, the slider DEFAULT. */
constexpr PropUi kFormatUi{false, false, SliderStyle::Default, false};

bool readUi(In &c, PropertyDef &d, const std::string &name, const PropValue &v)
{
  if (v.type() != PropValue::Type::Struct) {
    c.fail("'" + name + "': 'ui' isn't a struct value");
    return false;
  }
  PropUi ui = kFormatUi;
  for (size_t i = 0; i < v.structSize(); i++) {
    const std::string field = v.structName(i).c_str();
    const PropValue f = v.structValue(i);
    Part p{c, name, field.c_str(), f};
    std::string slider;
    bool ok = true;
    if (field == part::kIconsOnly) {
      ok = p.flag(ui.iconsOnly);
    } else if (field == part::kExpand) {
      ok = p.flag(ui.expand);
    } else if (field == part::kMultiline) {
      ok = p.flag(ui.multiline);
    } else if (field == part::kSlider) {
      ok = p.text(slider);
    } else {
      c.ignored = true;
    }
    if (!ok) {
      return false;
    }
    if (field == part::kSlider) {
      bool known = false;
      for (SliderStyle s : {SliderStyle::Default, SliderStyle::Slider, SliderStyle::Number}) {
        if (slider == defdata::sliderKey(s)) {
          ui.slider = s;
          known = true;
        }
      }
      c.ignored = c.ignored || !known;
    }
  }
  d.ui(ui);
  return true;
}

/* The parts every kind may have, and those of `d`'s kind. A part of another kind's is
 * InvalidArgument: the builder would abort on it. */
bool readParts(In &c, PropertyDef &d, const std::string &name, const PropValue &v)
{
  const PropValue *dflt = nullptr;
  PropValue dfltValue;
  /* Every part starts at its format constant, never at what the builder holds. */
  NumericMeta num;
  num.hardMin = defdata::kHardMin;
  num.hardMax = defdata::kHardMax;
  num.softMin = defdata::kSoftMin;
  num.softMax = defdata::kSoftMax;
  num.step = defdata::kStep;
  num.precision = int(formatPrecision(d.kind()));
  std::string unitName, displayUnit;
  int64_t minCount = defdata::kMinCount, maxCount = defdata::kMaxCount;
  d.uiName(name).subtype(PropSubtype::None).ui(kFormatUi);
  if (d.stringMeta()) {
    d.maxLength(defdata::kMaxLength);
  }
  if (d.bytesMeta()) {
    d.maxSize(defdata::kMaxSize).format("");
  }
  for (size_t i = 0; i < v.structSize() && c.status.ok(); i++) {
    const std::string field = v.structName(i).c_str();
    const PropValue f = v.structValue(i);
    Part p{c, name, field.c_str(), f};
    std::string s;
    int64_t n = 0;
    bool b = false;
    const auto onlyFor = [&](bool has, const char *kinds) {
      if (!has) {
        c.fail("'" + name + "': '" + field + "' on a " + defdata::kindKey(d.kind()) +
               ", which only " + kinds + " have");
      }
      return has;
    };
    if (field == part::kKind || field == part::kName || field == part::kTarget ||
        field == part::kItem || field == part::kFields)
    {
      continue; /* makeDef's */
    }
    if (field == part::kUiName) {
      if (p.text(s)) {
        d.uiName(s.empty() ? name : s);
      }
    } else if (field == part::kDescription) {
      if (p.text(s)) {
        d.description(s);
      }
    } else if (field == part::kIcon) {
      if (p.text(s)) {
        d.icon(s);
      }
    } else if (field == part::kSubtype) {
      if (p.text(s)) {
        const std::optional<PropSubtype> st = subtypeOfName(s);
        st ? (void)d.subtype(*st) : (void)(c.ignored = true);
      }
    } else if (field == part::kAccess) {
      if (p.integer(n)) {
        uint64_t known = 0;
        for (const defdata::AccessBit &a : defdata::kAccessBits) {
          known |= a.bit;
          if (uint64_t(n) & a.bit) {
            d.access(a.flag);
          }
        }
        c.ignored = c.ignored || (uint64_t(n) & ~known) != 0;
      }
    } else if (field == part::kUi) {
      readUi(c, d, name, f);
    } else if (field == part::kDefault) {
      dfltValue = f;
      dflt = &dfltValue;
    } else if (field == part::kContext) {
      if (p.text(s)) {
        d.fromContext(s);
      }
    } else if (field == part::kItemsAtRunTime || field == part::kDynamic) {
      if (p.flag(b) && b && onlyFor(field == part::kDynamic || d.enumMeta(), "Enum and Flags") &&
          d.enumMeta())
      {
        d.itemsAtRunTime();
      }
    } else if (field == part::kHardMin || field == part::kHardMax || field == part::kSoftMin ||
               field == part::kSoftMax || field == part::kStep)
    {
      double x = 0;
      if (onlyFor(d.numeric(), "numeric kinds") && p.number(x)) {
        (field == part::kHardMin   ? num.hardMin
         : field == part::kHardMax ? num.hardMax
         : field == part::kSoftMin ? num.softMin
         : field == part::kSoftMax ? num.softMax
                                   : num.step) = x;
      }
    } else if (field == part::kPrecision) {
      if (onlyFor(d.numeric(), "numeric kinds") && p.integer(n)) {
        num.precision = n < -1 || n > 99 ? -1 : int(n); /* validate refuses -1 */
      }
    } else if (field == part::kUnit) {
      if (onlyFor(d.numeric(), "numeric kinds")) {
        p.text(unitName);
      }
    } else if (field == part::kDisplayUnit) {
      if (onlyFor(d.numeric(), "numeric kinds")) {
        p.text(displayUnit);
      }
    } else if (field == part::kItems) {
      if (onlyFor(d.enumMeta(), "Enum and Flags")) {
        readItems(c, d, name, f);
      }
    } else if (field == part::kMaxLength) {
      if (onlyFor(d.stringMeta(), "Strings") && p.integer(n)) {
        d.maxLength(n);
      }
    } else if (field == part::kMinCount || field == part::kMaxCount) {
      if (onlyFor(d.listMeta(), "Lists") && p.integer(n)) {
        (field == part::kMinCount ? minCount : maxCount) = n;
      }
    } else if (field == part::kMaxSize) {
      if (onlyFor(d.bytesMeta(), "Bytes") && p.integer(n)) {
        d.maxSize(n);
      }
    } else if (field == part::kFormat) {
      if (onlyFor(d.bytesMeta(), "Bytes") && p.text(s)) {
        d.format(s);
      }
    } else {
      c.ignored = true; /* a part of a newer build's */
    }
  }
  if (!c.status.ok()) {
    return false;
  }
  if (d.numeric()) {
    d.range(num.hardMin, num.hardMax).softRange(num.softMin, num.softMax).step(num.step);
    d.precision(num.precision);
    const std::optional<UnitFamily> u =
        unitName.empty() ? std::optional<UnitFamily>(UnitFamily::None) : unitOfName(unitName);
    c.ignored = c.ignored || !u;
    d.unit(u ? *u : UnitFamily::None, u ? std::string_view(displayUnit) : std::string_view());
  }
  if (d.listMeta()) {
    d.countRange(minCount, maxCount);
  }
  if (dflt) {
    d.defaultValue(*dflt); /* after the items, which set an Enum's implicit one */
  } else if (const PropValue f = defdata::formatDefault(d); !(d.defaultValue() == f)) {
    d.defaultValue(f); /* the format's, where the code's default has moved from it */
  }
  return true;
}

DefPtr build(In &c, const PropValue &v, int depth)
{
  Head h;
  if (!readHead(c, v, h)) {
    return nullptr;
  }
  DefPtr d = makeDef(c, v, h, depth);
  if (!d || !readParts(c, *d, h.name, v)) {
    return nullptr;
  }
  return d;
}

int nesting(const PropertyDef &def, int above)
{
  if (above > kDefMaxNesting) {
    return above;
  }
  int deepest = above;
  const ListMeta *list = def.listMeta();
  const StructMeta *fields = def.structMeta();
  if (list && list->item) {
    deepest = nesting(*list->item, above + 1);
  } else if (fields) {
    for (int i = 0; i < fields->count(); i++) {
      deepest = std::max(deepest, nesting(fields->at(i), above + 1));
    }
  }
  return deepest;
}

/* Charges what reading a def's bytes allocates to a budget. */
class BudgetCodec final : public ValueCodec {
public:
  BudgetCodec(const Runtime &rt, NameTable *names, uint64_t budget)
      : ValueCodec(rt, names), left_(budget)
  {
  }
  void chargeKey(BytesReader &in, uint32_t n) override
  {
    charge(in, uint64_t(n) * sizeof(KeySegment) * 3);
  }
  void charge(BytesReader &in, uint64_t bytes) override
  {
    if (bytes > left_) {
      in.fail(StatusCode::OutOfRange, "a definition as data needs more memory than allowed");
      left_ = 0;
      return;
    }
    left_ -= bytes;
  }

private:
  uint64_t left_;
};

} // namespace

namespace defdata {

const char *kindKey(PropKind kind)
{
  switch (kind) {
  case PropKind::Bool:
    return "BOOL";
  case PropKind::Int:
    return "INT";
  case PropKind::Float:
    return "FLOAT";
  case PropKind::String:
    return "STRING";
  case PropKind::Enum:
    return "ENUM";
  case PropKind::Flags:
    return "FLAGS";
  case PropKind::Vec2:
    return "VEC2";
  case PropKind::Vec3:
    return "VEC3";
  case PropKind::Vec4:
    return "VEC4";
  case PropKind::Mat4:
    return "MAT4";
  case PropKind::Quat:
    return "QUAT";
  case PropKind::Pointer:
    return "POINTER";
  case PropKind::Collection:
    return "COLLECTION";
  case PropKind::List:
    return "LIST";
  case PropKind::StructValue:
    return "STRUCT_VALUE";
  case PropKind::Bytes:
    return "BYTES";
  }
  return "?";
}

const char *subtypeKey(PropSubtype subtype)
{
  switch (subtype) {
  case PropSubtype::None:
    return "NONE";
  case PropSubtype::Color:
    return "COLOR";
  case PropSubtype::ColorGamma:
    return "COLOR_GAMMA";
  case PropSubtype::Angle:
    return "ANGLE";
  case PropSubtype::Distance:
    return "DISTANCE";
  case PropSubtype::Factor:
    return "FACTOR";
  case PropSubtype::Percentage:
    return "PERCENTAGE";
  case PropSubtype::Time:
    return "TIME";
  case PropSubtype::Direction:
    return "DIRECTION";
  case PropSubtype::Euler:
    return "EULER";
  case PropSubtype::Xyz:
    return "XYZ";
  case PropSubtype::FilePath:
    return "FILE_PATH";
  case PropSubtype::Password:
    return "PASSWORD";
  }
  return "?";
}

const char *unitKey(UnitFamily unit)
{
  switch (unit) {
  case UnitFamily::None:
    return "NONE";
  case UnitFamily::Length:
    return "LENGTH";
  case UnitFamily::Angle:
    return "ANGLE";
  case UnitFamily::Time:
    return "TIME";
  case UnitFamily::Mass:
    return "MASS";
  case UnitFamily::Factor:
    return "FACTOR";
  case UnitFamily::Illuminance:
    return "ILLUMINANCE";
  case UnitFamily::LuminousIntensity:
    return "LUMINOUS_INTENSITY";
  case UnitFamily::Luminance:
    return "LUMINANCE";
  case UnitFamily::Exposure:
    return "EXPOSURE";
  }
  return "?";
}

const char *sliderKey(SliderStyle slider)
{
  switch (slider) {
  case SliderStyle::Default:
    return "DEFAULT";
  case SliderStyle::Slider:
    return "SLIDER";
  case SliderStyle::Number:
    return "NUMBER";
  }
  return "?";
}

/* Literal values, not PropertyDef's constructor: these are the format's. */
PropValue formatDefault(const PropertyDef &def)
{
  switch (def.kind()) {
  case PropKind::Bool:
    return PropValue::ofBool(false);
  case PropKind::Int:
    return PropValue::ofInt(0);
  case PropKind::Float:
    return PropValue::ofFloat(0.0);
  case PropKind::String:
    return PropValue::ofString("");
  case PropKind::Vec2:
    return PropValue::ofVec2(0, 0);
  case PropKind::Vec3:
    return PropValue::ofVec3(0, 0, 0);
  case PropKind::Vec4:
    return PropValue::ofVec4(0, 0, 0, 0);
  case PropKind::Quat:
    return PropValue::ofQuat(0, 0, 0, 1);
  case PropKind::Mat4:
    return PropValue::identityMat4();
  case PropKind::Enum: {
    const EnumMeta *m = def.enumMeta();
    return PropValue::ofEnum(m && m->items.size() > 0 ? m->items[0].value : 0);
  }
  case PropKind::Flags:
    return PropValue::ofFlags(0);
  case PropKind::Pointer:
  case PropKind::Collection:
    return PropValue();
  case PropKind::List:
    return PropValue::ofList({});
  case PropKind::StructValue: {
    Vector<PropValue::Field> fields;
    if (const StructMeta *m = def.structMeta(); m && m->fields) {
      for (int i = 0; i < m->count(); i++) {
        if (!m->at(i).isOptional()) {
          fields.append({m->at(i).apiName(), m->at(i).defaultValue()});
        }
      }
    }
    Result<PropValue> v = PropValue::makeStruct(std::move(fields));
    return v.ok() ? std::move(v).value() : PropValue::ofStruct({});
  }
  case PropKind::Bytes:
    return PropValue::ofBytes({});
  }
  return PropValue();
}

} // namespace defdata

int defNesting(const PropertyDef &def)
{
  return nesting(def, 0);
}

Result<PropValue> defToValue(const PropertyDef &def, const Runtime &rt, const NameTable *names)
{
  if (defNesting(def) > kDefMaxNesting) {
    return Status::error(StatusCode::InvalidArgument,
                         ("'" + std::string(def.apiName().c_str()) + "' nests deeper than " +
                          std::to_string(kDefMaxNesting) + " levels, which a definition as "
                          "data can't")
                             .c_str());
  }
  return toValue(def, rt, names);
}

Result<PropertyDef> defFromValue(
    const PropValue &value, const Runtime &rt, NameTable *names, bool *ignored, DefUse use)
{
  In c{rt, names, false, Status()};
  DefPtr d = build(c, value, 0);
  if (ignored) {
    *ignored = c.ignored;
  }
  if (!d) {
    return c.status.ok() ? Status::error(StatusCode::InvalidArgument, "a definition as data")
                         : c.status;
  }
  if (Status s = d->validate(use); !s.ok()) {
    return Status::error(StatusCode::InvalidArgument,
                         (std::string("a definition as data: ") + s.message()).c_str());
  }
  return std::move(*d);
}

Status defToBytes(const PropertyDef &def,
                  const Runtime &rt,
                  const NameTable *names,
                  Vector<uint8_t> &out)
{
  Result<PropValue> v = defToValue(def, rt, names);
  CDCC_TRY(v.status());
  BytesWriter w;
  ValueCodec codec(rt, const_cast<NameTable *>(names)); /* writing only looks names up */
  writeValue(w, *v, codec);
  CDCC_TRY(w.status());
  out = w.take();
  return Status();
}

Result<PropValue> defValueFromBytes(std::span<const uint8_t> bytes,
                                    const Runtime &rt,
                                    NameTable *names,
                                    uint64_t budget)
{
  BytesReader in(bytes);
  BudgetCodec codec(rt, names, budget);
  PropValue v = readValue(in, codec);
  if (!in.ok()) {
    const Status &s = in.status();
    return Status::error(s.code() == StatusCode::OutOfRange ? StatusCode::OutOfRange
                                                            : StatusCode::InvalidArgument,
                         (std::string("a definition as data: ") + s.message()).c_str());
  }
  if (!in.atEnd()) {
    return Status::error(StatusCode::InvalidArgument,
                         "a definition as data: bytes after its value");
  }
  if (v.type() != PropValue::Type::Struct) {
    return Status::error(StatusCode::InvalidArgument,
                         "a definition as data: not a struct value");
  }
  return v;
}

} // namespace coredcc
