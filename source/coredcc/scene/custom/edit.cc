/* An edit of one definition in place (docs/plans/2026-12-17-edit-custom-property.md): made on
 * its def data (props/def_data.h), so that what a newer build wrote there stays, and the
 * stored value carried over to the result. */
#include "coredcc/scene/custom/internal.h"

#include "coredcc/base/name_table.h"
#include "coredcc/base/runtime.h"
#include "coredcc/command/literal.h"
#include "coredcc/lib/payload_migrators.h"
#include "coredcc/props/def_data.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_set>
#include <utility>

namespace coredcc::custom {

using fieldedit::setField;

namespace {

Status refused(const char *input, const std::string &why)
{
  return Status::error(StatusCode::InvalidArgument, (std::string(input) + ": " + why).c_str());
}

PropValue text(std::string_view s)
{
  return s.empty() ? PropValue() : PropValue::ofString(s);
}

/* Whether the String part `name` of `data` says something else than `known`, the key this
 * build read of it: a key of a newer build. */
bool isUnknownKey(const PropValue &data, const char *name, const char *known)
{
  const std::optional<PropValue> v = data.field(name);
  const litestl::util::string *s = v ? v->tryString() : nullptr;
  return s && std::string_view(s->c_str()) != known;
}

struct Bounds {
  double hardMin, hardMax, softMin, softMax;
};

constexpr uint32_t kClearBounds = kClearHardMin | kClearHardMax | kClearSoftMin | kClearSoftMax;

/* The bounds after the edit. */
Result<Bounds> editBounds(const NumericMeta &m, const DefEdit &e)
{
  const auto pick = [&](const std::optional<double> &given, uint32_t clear, double was, double none) {
    return given ? *given : (e.clear & clear) ? none : was;
  };
  Bounds b;
  b.hardMin = pick(e.hardMin, kClearHardMin, m.hardMin, defdata::kHardMin);
  b.hardMax = pick(e.hardMax, kClearHardMax, m.hardMax, defdata::kHardMax);
  b.softMin = pick(e.softMin, kClearSoftMin, m.softMin, defdata::kSoftMin);
  b.softMax = pick(e.softMax, kClearSoftMax, m.softMax, defdata::kSoftMax);
  if (b.hardMin > b.hardMax) {
    return refused("hardMin", "the range is empty: hardMin is above hardMax");
  }
  const auto inside = [&](double x) { return x >= b.hardMin && x <= b.hardMax; };
  /* An infinite one is none, on its own side. */
  if (e.softMin && *e.softMin != defdata::kSoftMin && !inside(*e.softMin)) {
    return refused("softMin", "outside the hard range");
  }
  if (e.softMax && *e.softMax != defdata::kSoftMax && !inside(*e.softMax)) {
    return refused("softMax", "outside the hard range");
  }
  if (e.softMin && e.softMax && *e.softMin > *e.softMax) {
    return refused("softMin", "the soft range is empty: softMin is above softMax");
  }
  /* The soft ones it doesn't give are cut to the hard range, and go when nothing is left
   * between them. An edit of no bound leaves them as they are. */
  const bool changes = e.hardMin || e.hardMax || e.softMin || e.softMax || (e.clear & kClearBounds);
  if (changes) {
    const double lo = std::max(b.softMin, b.hardMin), hi = std::min(b.softMax, b.hardMax);
    /* A range of one point that the edit doesn't cut is one to keep. */
    const bool left = lo < hi || (lo == hi && b.softMin == b.softMax);
    if (!e.softMin && std::isfinite(b.softMin)) {
      b.softMin = left ? lo : defdata::kSoftMin;
    }
    if (!e.softMax && std::isfinite(b.softMax)) {
      b.softMax = left ? hi : defdata::kSoftMax;
    }
  }
  return b;
}

/* The numeric parts and the subtype, of the def that `data` describes. */
Status editNumbers(const PropertyDef &def, const DefEdit &e, PropValue &data)
{
  const NumericMeta *m = def.numeric();
  if (!m) {
    const std::pair<const char *, bool> given[] = {
        {"hardMin", e.hardMin.has_value()},     {"hardMax", e.hardMax.has_value()},
        {"softMin", e.softMin.has_value()},     {"softMax", e.softMax.has_value()},
        {"step", e.step.has_value()},           {"precision", e.precision.has_value()},
        {"unit", e.unit.has_value()},           {"displayUnit", e.displayUnit.has_value()},
        {"clear", (e.clear & kClearBounds) != 0},
    };
    for (const auto &[name, is] : given) {
      if (is) {
        return refused(name, kNumericOnly);
      }
    }
  } else {
    Result<Bounds> b = editBounds(*m, e);
    CDCC_TRY(b.status());
    const auto number = [&](const char *name, double was, double now, double none) {
      return was == now ? Status() : setField(data, name, now == none ? PropValue() : PropValue::ofFloat(now));
    };
    CDCC_TRY(number("hardMin", m->hardMin, b->hardMin, defdata::kHardMin));
    CDCC_TRY(number("hardMax", m->hardMax, b->hardMax, defdata::kHardMax));
    CDCC_TRY(number("softMin", m->softMin, b->softMin, defdata::kSoftMin));
    CDCC_TRY(number("softMax", m->softMax, b->softMax, defdata::kSoftMax));
    CDCC_TRY(number("step", m->step, e.step.value_or(m->step), defdata::kStep));
    if (e.precision) {
      const int64_t none = def.kind() == PropKind::Int ? defdata::kIntPrecision : defdata::kPrecision;
      CDCC_TRY(setField(data, "precision", *e.precision == none ? PropValue() : PropValue::ofInt(*e.precision)));
    }
    /* A newer build checks the parts it knows against each other, so one that depends on a
     * part unknown here isn't changed alone. */
    if (e.unit && !e.subtype && isUnknownKey(data, "subtype", defdata::subtypeKey(def.subtype()))) {
      return refused("unit", "the property has a subtype of a newer build: give a subtype too");
    }
    const bool unknownUnit = isUnknownKey(data, "unit", defdata::unitKey(m->unit));
    if (e.subtype && *e.subtype != PropSubtype::None && !e.unit && unknownUnit) {
      return refused("subtype", "the property has a unit of a newer build: give a unit too");
    }
    if (e.displayUnit && !e.unit && unknownUnit) {
      return refused("displayUnit", "the property has a unit of a newer build: give a unit too");
    }
    if (e.unit && (*e.unit != m->unit || unknownUnit)) {
      CDCC_TRY(setField(data, "unit", *e.unit == UnitFamily::None ? PropValue() : text(defdata::unitKey(*e.unit))));
      CDCC_TRY(setField(data, "displayUnit", PropValue()));
    }
    if (e.displayUnit) {
      CDCC_TRY(setField(data, "displayUnit", text(*e.displayUnit)));
    }
  }
  if (e.subtype) {
    CDCC_TRY(setField(data, "subtype", *e.subtype == PropSubtype::None ? PropValue() : text(defdata::subtypeKey(*e.subtype))));
  }
  return Status();
}

/* The items, as the keys `e.items` says: one whose key stays is kept whole, a new one gets
 * the lowest number that none has had, the items this edit removes included. */
Status editItems(const PropertyDef &def, const DefEdit &e, PropValue &data)
{
  const EnumMeta *m = def.enumMeta();
  if (!m) {
    return refused("items", "only an ENUM or FLAGS has items");
  }
  const bool flags = def.kind() == PropKind::Flags;
  const PropValue was = data.field("items").value_or(PropValue());
  std::unordered_set<int64_t> used;
  for (const EnumItem &it : m->items) {
    used.insert(it.value);
  }
  int64_t next = flags ? 1 : 0;
  int bit = 0;
  litestl::util::Vector<PropValue> items;
  for (const std::string &key : *e.items) {
    PropValue item;
    for (size_t i = 0; was.type() == PropValue::Type::List && i < was.listSize(); i++) {
      const PropValue old = was.listItem(i);
      const std::optional<PropValue> k = old.field("key");
      if (k && k->tryString() && key == k->asString().c_str()) {
        item = old;
        break;
      }
    }
    if (item.isUndefined()) {
      while (bit < kMaxFlagsItems && used.count(next)) {
        bit += flags ? 1 : 0;
        next = flags ? int64_t(uint64_t(1) << bit) : next + 1;
      }
      if (flags && bit >= kMaxFlagsItems) {
        return refused("items", "no flag is free: FLAGS have at most 63, the ones this edit "
                                "removes included");
      }
      used.insert(next);
      CDCC_TRY(setField(item, "key", PropValue::ofString(key)));
      CDCC_TRY(setField(item, "value", PropValue::ofInt(next)));
      if (const std::string ui = uiNameFromApiName(key); ui != key) {
        CDCC_TRY(setField(item, "uiName", PropValue::ofString(ui)));
      }
    }
    items.append(std::move(item));
  }
  Result<PropValue> list = PropValue::makeList(std::move(items));
  return list.ok() ? setField(data, "items", *list) : list.status();
}

/* Whether `key` is one of the edit's items. */
bool staysItem(const DefEdit &e, const EnumItem *item)
{
  return item && std::find(e.items->begin(), e.items->end(), item->key.c_str()) != e.items->end();
}

/* Whether every item `v` names stays. */
bool itemsStay(const PropertyDef &def, const DefEdit &e, const PropValue &v)
{
  const EnumMeta &m = *def.enumMeta();
  if (v.isUndefined()) {
    return true;
  }
  if (def.kind() == PropKind::Enum) {
    return staysItem(e, m.findValue(v.asEnum()));
  }
  for (const EnumItem &it : m.items) {
    if ((v.asFlags() & uint64_t(it.value)) && !staysItem(e, &it)) {
      return false;
    }
  }
  return true;
}

/* `def` with another hard range, of a list: of its items. */
PropertyDef withRange(const PropertyDef &def, double hardMin, double hardMax)
{
  const ListMeta *list = def.listMeta();
  PropertyDef holder = list ? *list->item : def;
  if (!holder.numeric()) {
    return def;
  }
  holder.range(hardMin, hardMax);
  return list ? PropertyDef::listProp(def.apiName().c_str(), holder) : holder;
}

/* The default after the edit, into `data`, which has the other parts already. */
Status editDefault(Runtime &rt, const PropertyDef &def, const DefEdit &e, const NameTable *names, PropValue &data)
{
  const ListMeta *list = def.listMeta();
  const PropertyDef &holder = list ? *list->item : def;
  const bool pointers = holder.kind() == PropKind::Pointer;
  if (pointers && (e.defaultText || (e.clear & kClearDefault))) {
    return refused(e.defaultText ? "default" : "clear", "a POINTER, or a LIST of them, has no default");
  }
  const bool optional = e.optional.value_or(def.isOptional());
  if (optional && e.defaultText) {
    return refused("default", "an Optional property has no default");
  }
  /* A default that is the kind's own isn't one a user gave, as far as anyone can tell: sets
   * are shared without regard to whether it was given. */
  const bool there = !(def.defaultValue() == defdata::formatDefault(def));
  if (e.clear & kClearDefault) {
    CDCC_TRY(setField(data, "default", PropValue()));
  } else if (optional && e.optional && !e.defaultText) {
    if (there) {
      return refused("optional", "the property has a default, and an Optional one can't: clear DEFAULT too");
    }
    CDCC_TRY(setField(data, "default", PropValue()));
  } else if (e.items && !e.defaultText) {
    const bool stays = itemsStay(def, e, def.defaultValue());
    if (there && !stays) {
      return refused("items", "the default uses an item that the new ones lack: give another default");
    }
    if (def.kind() == PropKind::Enum && !there && !optional) {
      /* The first item is the default without one: write it when another comes first. */
      const bool first =
          stays && e.items->front() == def.enumMeta()->findValue(def.defaultValue().asEnum())->key.c_str();
      CDCC_TRY(setField(data, "default", stays && !first ? def.defaultValue() : PropValue()));
    }
  }
  NumericMeta m;
  if (holder.numeric()) {
    Result<Bounds> b = editBounds(*holder.numeric(), e);
    CDCC_TRY(b.status());
    m.hardMin = b->hardMin;
    m.hardMax = b->hardMax;
  }
  const auto fits = [&](const PropertyDef &d, const PropValue &v) {
    Result<PropValue> c = coerce(withRange(d, m.hardMin, m.hardMax), v);
    return c.ok() && *c == v;
  };
  if (e.defaultText) {
    /* Read by a def without a range or a count of items, so that nothing is clamped, or refused for having no
     * default yet. */
    PropValue open = data;
    CDCC_TRY(setField(open, "default", PropValue()));
    PropValue item = open.field("item").value_or(PropValue());
    for (const char *part : {"hardMin", "hardMax", "softMin", "softMax"}) {
      CDCC_TRY(list ? setField(item, part, PropValue()) : setField(open, part, PropValue()));
    }
    if (list) {
      CDCC_TRY(setField(open, "item", item));
      CDCC_TRY(setField(open, "minCount", PropValue()));
      CDCC_TRY(setField(open, "maxCount", PropValue()));
    }
    NameTable table = names ? *names : NameTable();
    Result<PropertyDef> reader = defFromValue(open, rt, &table);
    CDCC_TRY(reader.status());
    Result<PropValue> v = parseLiteralText(rt, *reader, *e.defaultText);
    if (!v.ok()) {
      return Status::error(v.status().code(), (std::string("default: ") + v.status().message()).c_str());
    }
    if (!fits(*reader, *v)) {
      return refused("default", "outside the range (min, max)");
    }
    return setField(data, "default", *v);
  }
  const bool ranged = e.hardMin || e.hardMax || (e.clear & kClearDefault);
  const bool has = there && !(e.clear & kClearDefault);
  if (ranged && has && !fits(def, def.defaultValue())) {
    return refused("default", "the property's " + def.defaultValue().toString() +
                                  " is outside the new range: give another default");
  }
  /* PropertyDef::validate holds an implicit default to the range too, a list item's always. */
  const PropValue implied = list ? holder.defaultValue() : defdata::formatDefault(holder);
  if (ranged && holder.numeric() && (list || !has) && !fits(holder, implied)) {
    return refused(e.hardMin ? "hardMin" : e.hardMax ? "hardMax" : "clear",
                   "the range has to hold " + implied.toString() +
                       (list       ? ", which a new item has"
                        : optional ? ", also of an Optional property"
                                   : ", the value without a default: give a default"));
  }
  return Status();
}

} // namespace

Result<EditedDef> editDef(Runtime &rt, const SetParts &parts, int i, const DefEdit &e)
{
  const std::pair<const char *, std::pair<bool, uint32_t>> both[] = {
      {"hardMin", {e.hardMin.has_value(), kClearHardMin}},
      {"hardMax", {e.hardMax.has_value(), kClearHardMax}},
      {"softMin", {e.softMin.has_value(), kClearSoftMin}},
      {"softMax", {e.softMax.has_value(), kClearSoftMax}},
      {"default", {e.defaultText.has_value(), kClearDefault}},
  };
  for (const auto &[name, is] : both) {
    if (is.first && (e.clear & is.second)) {
      return refused(name, "both given and cleared");
    }
  }
  const PropertyDef &def = parts.defs[i];
  PropValue data = i < int(parts.data.size()) ? parts.data[i] : PropValue();
  if (data.isUndefined()) {
    Result<PropValue> v = defToValue(def, rt, parts.names.get());
    CDCC_TRY(v.status());
    data = std::move(v).value();
  }
  if (e.uiName) {
    const std::string name = e.uiName->empty() ? uiNameFromApiName(def.apiName().c_str()) : *e.uiName;
    CDCC_TRY(setField(data, "uiName", name == def.apiName().c_str() ? PropValue() : text(name)));
  }
  if (e.description) {
    CDCC_TRY(setField(data, "description", text(*e.description)));
  }
  if (e.optional) {
    constexpr int64_t kBit = 8; /* defdata::kAccessBits' Optional; the rest may be newer */
    const std::optional<PropValue> was = data.field("access");
    const int64_t bits = was ? was->tryInt().value_or(0) : 0;
    const int64_t now = *e.optional ? bits | kBit : bits & ~kBit;
    CDCC_TRY(setField(data, "access", now ? PropValue::ofInt(now) : PropValue()));
  }
  if (e.items) {
    CDCC_TRY(editItems(def, e, data));
  }
  if (const ListMeta *list = def.listMeta()) {
    PropValue item = data.field("item").value_or(PropValue());
    CDCC_TRY(editNumbers(*list->item, e, item));
    CDCC_TRY(setField(data, "item", item));
  } else {
    CDCC_TRY(editNumbers(def, e, data));
  }
  CDCC_TRY(editDefault(rt, def, e, parts.names.get(), data));

  auto names = std::make_shared<NameTable>(parts.names ? *parts.names : NameTable());
  bool newer = false;
  Result<PropertyDef> made = defFromValue(data, rt, names.get(), &newer);
  CDCC_TRY(made.status());
  CDCC_TRY(checkNewDef(nullptr, *made, kEditCustomPropertyCommand));
  EditedDef out{std::move(made).value(), PropValue(), nullptr};
  if (newer) {
    out.data = std::move(data);
    out.names = std::move(names);
  }
  return out;
}

void replaceAt(SetParts &parts, int i, EditedDef edited)
{
  parts.defs[i] = std::move(edited.def);
  if (i < int(parts.data.size())) {
    parts.data[i] = std::move(edited.data);
  }
  if (edited.names) {
    parts.names = std::move(edited.names);
  }
}

Result<PropValue> carriedValue(const PropertyDef &from, const PropertyDef &to, const PropValue &v)
{
  const std::optional<Kind> kind = kindOf(from);
  if (v.isUndefined() || !kind || holdsPointers(*kind)) {
    return v;
  }
  const auto numberOf = [&](const EnumItem *item) -> Result<int64_t> {
    const EnumItem *now = item ? to.enumMeta()->findKey(item->key.c_str()) : nullptr;
    if (now) {
      return now->value;
    }
    return refused("items", std::string("the property's value uses '") + (item ? item->key.c_str() : "?") +
                                "', which the new items lack: set another value first");
  };
  if (*kind == Kind::Enum) {
    Result<int64_t> n = numberOf(from.enumMeta()->findValue(v.asEnum()));
    return n.ok() ? Result<PropValue>(PropValue::ofEnum(*n)) : n.status();
  }
  if (*kind == Kind::Flags) {
    uint64_t out = 0;
    for (const EnumItem &item : from.enumMeta()->items) {
      if (v.asFlags() & uint64_t(item.value)) {
        Result<int64_t> n = numberOf(&item);
        CDCC_TRY(n.status());
        out |= uint64_t(*n);
      }
    }
    return PropValue::ofFlags(out);
  }
  return coerce(to, v); /* clamps */
}

} // namespace coredcc::custom
