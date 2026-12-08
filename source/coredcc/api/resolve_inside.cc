#include "coredcc/api/resolve_inside.h"

#include "coredcc/base/text.h"

#include <cstring>
#include <optional>

namespace coredcc::detail {

using litestl::util::Vector;
using StepKind = ResolvedPath::Step::Kind;

namespace {

Status err(StatusCode code, const std::string &msg)
{
  return Status::error(code, msg.c_str());
}

/* The def one step further in, or null where a step ends the path. */
const PropertyDef *stepInto(const PropertyDef &def, const InsideStep &s)
{
  if (s.kind == StepKind::Index) {
    return def.listMeta() ? def.listMeta()->item.get() : nullptr;
  }
  if (s.kind == StepKind::Field) {
    return def.structMeta() ? def.structMeta()->find(s.name.c_str()) : nullptr;
  }
  return nullptr;
}

/* A Float for one component of a vector def. */
PropertyDef componentDef(const PropertyDef &def)
{
  PropertyDef out = PropertyDef::floatProp(def.apiName().c_str());
  const NumericMeta &n = *def.numeric();
  out.subtype(def.subtype()).precision(n.precision).unit(n.unit, n.displayUnit.c_str());
  out.range(n.hardMin, n.hardMax).softRange(n.softMin, n.softMax).step(n.step);
  return out;
}

Result<PropValue> setAt(const Runtime &rt,
                        const PropertyDef &def,
                        const PropValue &cur,
                        std::string_view member,
                        std::span<const InsideStep> steps,
                        size_t k,
                        const PropValue &value)
{
  const std::string place = insidePlace(member, steps.first(k));
  if (k == steps.size()) {
    /* A pointer is narrowed to its place's target, as the whole value is by setValue. */
    Result<PropValue> v = def.holdsPointer() ? coerce(rt, def, value) : coerce(def, value);
    return v.ok() ? std::move(v) : placedError(v.status(), place, def.apiName().c_str());
  }
  const InsideStep &s = steps[k];
  if (cur.isUndefined() && s.kind != StepKind::Length) {
    return err(StatusCode::FailedPrecondition,
               "'" + place + "' has no value to change a part of");
  }
  switch (s.kind) {
  case StepKind::Length:
    return err(StatusCode::FailedPrecondition, place + ".length is read-only");
  case StepKind::Index: {
    const PropertyDef *item = stepInto(def, s);
    if (cur.type() != PropValue::Type::List || !item) {
      return err(StatusCode::Internal, place + " isn't a list");
    }
    if (s.index >= cur.listSize()) {
      return err(StatusCode::OutOfRange,
                 place + ": no item " + std::to_string(s.index) + ", the list has " +
                     std::to_string(cur.listSize()));
    }
    Result<PropValue> changed =
        setAt(rt, *item, cur.listItem(size_t(s.index)), member, steps, k + 1, value);
    if (!changed.ok()) {
      return changed;
    }
    Vector<PropValue> items;
    for (size_t i = 0; i < cur.listSize(); i++) {
      items.append(i == size_t(s.index) ? std::move(*changed) : cur.listItem(i));
    }
    return PropValue::makeList(std::move(items));
  }
  case StepKind::Field: {
    const PropertyDef *field = stepInto(def, s);
    const bool isStruct = cur.type() == PropValue::Type::Struct;
    const int at = isStruct ? cur.fieldIndex(s.name.c_str()) : -1;
    /* An absent Optional field is added, in the def's order. */
    const bool add = at < 0 && isStruct && field && field->isOptional();
    if ((at < 0 && !add) || !field) {
      return err(StatusCode::NotFound,
                 place + ": the value has no field '" + s.name.c_str() + "'");
    }
    Result<PropValue> changed = setAt(rt,
                                      *field,
                                      add ? PropValue() : cur.structValue(size_t(at)),
                                      member,
                                      steps,
                                      k + 1,
                                      value);
    if (!changed.ok()) {
      return changed;
    }
    /* makeStruct leaves the field out if it is now Undefined. */
    Vector<PropValue::Field> fields;
    for (size_t i = 0; !add && i < cur.structSize(); i++) {
      fields.append(
          {cur.structName(i), int(i) == at ? std::move(*changed) : cur.structValue(i)});
    }
    for (int f = 0; add && f < def.structMeta()->count(); f++) {
      const litestl::util::string &name = def.structMeta()->at(f).apiName();
      if (name == s.name) {
        fields.append({name, std::move(*changed)});
      } else if (const int i = cur.fieldIndex(name.c_str()); i >= 0) {
        fields.append({name, cur.structValue(size_t(i))});
      }
    }
    return PropValue::makeStruct(std::move(fields));
  }
  case StepKind::Component: {
    std::optional<double> x = value.tryFloat();
    if (!x && value.tryInt()) {
      x = double(*value.tryInt());
    }
    const std::string here = insidePlace(member, steps.first(k + 1));
    if (!x) {
      return err(StatusCode::TypeMismatch, here + ": expected a number");
    }
    if (valueComponentCount(cur.type()) < 2 || int(s.index) >= cur.componentCount()) {
      return err(StatusCode::Internal, here + ": the value has no such component");
    }
    double c[16];
    for (int i = 0; i < cur.componentCount(); i++) {
      c[i] = cur.component(i);
    }
    c[s.index] = *x;
    /* The member's def clamps it and refuses a NaN, when the whole value is coerced. */
    return PropValue::ofComponents(cur.type(), c);
  }
  case StepKind::EnumKey: {
    const std::string here = insidePlace(member, steps.first(k + 1));
    Result<PropValue> on = coerce(PropertyDef::boolProp("key"), value);
    if (!on.ok()) {
      return placedError(on.status(), here, "key");
    }
    if (cur.type() == PropValue::Type::Flags) {
      const uint64_t bit = uint64_t(s.enumValue);
      return PropValue::ofFlags(on->asBool() ? (cur.asFlags() | bit)
                                             : (cur.asFlags() & ~bit));
    }
    if (!on->asBool()) {
      return err(StatusCode::InvalidArgument,
                 here + ": an enum key can only be set, not cleared");
    }
    if (cur.type() != PropValue::Type::Enum) {
      return err(StatusCode::Internal, here + ": the value isn't an enum");
    }
    return PropValue::ofEnum(s.enumValue);
  }
  }
  return err(StatusCode::Internal, place + ": an unknown step");
}

} // namespace

Status insideSteps(const PropertyDef &def,
                   const Path &path,
                   int from,
                   Vector<InsideStep, 2> &out,
                   int &failedAt)
{
  const PropertyDef *cur = &def;
  std::string place = def.apiName().c_str();
  for (int i = from; i < path.size(); i++) {
    const PathSegment &seg = path[i];
    const bool last = i + 1 == path.size();
    const auto fail = [&](StatusCode code, const std::string &why) {
      failedAt = i;
      return err(code, "'" + place + "' " + why);
    };
    const auto failNext = [&](const char *why) {
      failedAt = i + 1;
      return err(StatusCode::InvalidArgument, why);
    };
    InsideStep s;
    const PropKind kind = cur->kind();
    if (kind == PropKind::List) {
      if (seg.kind == SegmentKind::Index) {
        s.kind = StepKind::Index;
        s.index = uint32_t(seg.index);
        if (seg.index < 0 || uint64_t(seg.index) >= kListMaxItems) {
          return fail(StatusCode::OutOfRange, "can't have that many items");
        }
        place += "[" + std::to_string(seg.index) + "]";
      } else if (seg.kind == SegmentKind::Member && strcmp(seg.text.c_str(), "length") == 0) {
        if (!last) {
          return failNext("nothing can follow '.length'");
        }
        s.kind = StepKind::Length;
      } else {
        return fail(StatusCode::InvalidArgument, "is a list: it takes [index] or .length");
      }
    } else if (kind == PropKind::StructValue) {
      if (seg.kind != SegmentKind::Member) {
        return fail(StatusCode::InvalidArgument, "is a struct value: it takes .field");
      }
      if (!cur->structMeta()->find(seg.text.c_str())) {
        Status e = fail(StatusCode::NotFound,
                        std::string("has no field '") + seg.text.c_str() + "'");
        Suggester sg(seg.text.c_str());
        for (int f = 0; f < cur->structMeta()->count(); f++) {
          sg.consider(cur->structMeta()->at(f).apiName().c_str());
        }
        sg.addTo(e);
        return e;
      }
      s.kind = StepKind::Field;
      s.name = seg.text;
      place += std::string(".") + seg.text.c_str();
    } else if (seg.kind == SegmentKind::Index && componentCount(kind) > 1) {
      if (seg.index < 0 || seg.index >= int64_t(componentCount(kind))) {
        return fail(StatusCode::OutOfRange,
                    "has " + std::to_string(componentCount(kind)) + " components");
      }
      if (!last) {
        return failNext("nothing can follow a vector's component");
      }
      s.kind = StepKind::Component;
      s.index = uint32_t(seg.index);
    } else if (seg.kind == SegmentKind::EnumKey &&
               (kind == PropKind::Enum || kind == PropKind::Flags))
    {
      const EnumItem *item = cur->enumMeta()->findKey(seg.text.c_str());
      if (!item) {
        return fail(StatusCode::NotFound,
                    std::string("has no key '") + seg.text.c_str() + "'");
      }
      if (!last) {
        return failNext("nothing can follow an enum's key");
      }
      s.kind = StepKind::EnumKey;
      s.name = seg.text;
      s.enumValue = item->value;
    } else {
      return fail(StatusCode::InvalidArgument,
                  std::string("(") + propKindName(kind) + ") has no members or components");
    }
    const PropertyDef *next = stepInto(*cur, s);
    out.append(std::move(s));
    if (next) {
      cur = next;
    }
  }
  return Status();
}

PropertyDef insideDef(const PropertyDef &def, std::span<const InsideStep> steps)
{
  const PropertyDef *cur = &def;
  for (const InsideStep &s : steps) {
    switch (s.kind) {
    case StepKind::Length:
      return PropertyDef::intProp("length").access(PropAccess::ReadOnly);
    case StepKind::Component:
      return componentDef(*cur);
    case StepKind::EnumKey:
      return PropertyDef::boolProp(s.name.c_str());
    case StepKind::Index:
    case StepKind::Field:
      if (const PropertyDef *next = stepInto(*cur, s)) {
        cur = next;
      }
      break;
    }
  }
  return *cur;
}

std::string insidePlace(std::string_view member, std::span<const InsideStep> steps)
{
  std::string out(member);
  for (const InsideStep &s : steps) {
    switch (s.kind) {
    case StepKind::Index:
    case StepKind::Component:
      out += "[" + std::to_string(s.index) + "]";
      break;
    case StepKind::Field:
      out += std::string(".") + s.name.c_str();
      break;
    case StepKind::Length:
      out += ".length";
      break;
    case StepKind::EnumKey:
      out += std::string("[") + s.name.c_str() + "]";
      break;
    }
  }
  return out;
}

Result<PropValue> insideGet(const PropValue &whole,
                            std::string_view member,
                            std::span<const InsideStep> steps)
{
  PropValue cur = whole;
  for (size_t k = 0; k < steps.size(); k++) {
    const InsideStep &s = steps[k];
    const std::string place = insidePlace(member, steps.first(k));
    if (cur.isUndefined()) {
      return err(StatusCode::NotFound, "'" + place + "' has no value");
    }
    switch (s.kind) {
    case StepKind::Index:
      if (cur.type() != PropValue::Type::List) {
        return err(StatusCode::Internal, place + " isn't a list");
      }
      if (s.index >= cur.listSize()) {
        /* Without the length: a watcher is told again only when the message changes. */
        return err(StatusCode::OutOfRange,
                   place + ": the list has no item " + std::to_string(s.index));
      }
      cur = cur.listItem(size_t(s.index));
      break;
    case StepKind::Field: {
      std::optional<PropValue> f = cur.type() == PropValue::Type::Struct
                                       ? cur.field(s.name.c_str())
                                       : std::nullopt;
      if (!f) {
        return err(StatusCode::NotFound,
                   place + ": the value has no field '" + s.name.c_str() + "'");
      }
      cur = std::move(*f);
      break;
    }
    case StepKind::Length:
      if (cur.type() != PropValue::Type::List) {
        return err(StatusCode::Internal, place + " isn't a list");
      }
      return PropValue::ofInt(int64_t(cur.listSize()));
    case StepKind::Component:
      if (int(s.index) >= cur.componentCount()) {
        return err(StatusCode::Internal, place + ": the value has no such component");
      }
      return PropValue::ofFloat(cur.component(int(s.index)));
    case StepKind::EnumKey:
      if (cur.type() == PropValue::Type::Flags) {
        return PropValue::ofBool((cur.asFlags() & uint64_t(s.enumValue)) != 0);
      }
      if (cur.type() != PropValue::Type::Enum) {
        return err(StatusCode::Internal, place + " isn't an enum");
      }
      return PropValue::ofBool(cur.asEnum() == s.enumValue);
    }
  }
  return cur;
}

Result<PropValue> insideSet(const Runtime &rt,
                            const PropertyDef &def,
                            const PropValue &whole,
                            std::string_view member,
                            std::span<const InsideStep> steps,
                            const PropValue &value)
{
  return setAt(rt, def, whole, member, steps, 0, value);
}

} // namespace coredcc::detail
