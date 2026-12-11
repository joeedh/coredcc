#include "coredcc/bind/meta.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/api/resolve_inside.h"
#include "coredcc/base/name_table.h"
#include "coredcc/base/text.h"
#include "coredcc/props/units.h"

#include <cmath>

namespace coredcc {

namespace {

/* litestl strings in, a field out; nothing for an empty one. */
void text(JsonWriter &out, const char *key, const litestl::util::string &s)
{
  if (s.size() > 0) {
    out.key(key).string(s.c_str());
  }
}

void bound(JsonWriter &out, const char *key, double v)
{
  if (std::isfinite(v)) {
    out.key(key).number(v);
  }
}

void writeAccess(JsonWriter &out, PropAccess access)
{
  static constexpr struct {
    PropAccess flag;
    const char *name;
  } kNames[] = {
      {PropAccess::ReadOnly, "ReadOnly"},
      {PropAccess::Private, "Private"},
      {PropAccess::NoUndo, "NoUndo"},
      {PropAccess::Optional, "Optional"},
      {PropAccess::SaveLastValue, "SaveLastValue"},
      {PropAccess::Animatable, "Animatable"},
      {PropAccess::NotRemembered, "NotRemembered"},
  };
  out.key("access").beginArray();
  for (const auto &n : kNames) {
    if (hasFlag(access, n.flag)) {
      out.string(n.name);
    }
  }
  out.endArray();
}

void writeUi(JsonWriter &out, const PropUi &ui)
{
  out.key("ui").beginObject();
  if (ui.iconsOnly) {
    out.key("iconsOnly").boolean(true);
  }
  if (ui.expand) {
    out.key("expand").boolean(true);
  }
  if (ui.slider != SliderStyle::Default) {
    out.key("slider").string(ui.slider == SliderStyle::Slider ? "Slider" : "Number");
  }
  if (ui.multiline) {
    out.key("multiline").boolean(true);
  }
  out.endObject();
}

/* The keys of the items whose bits are all set; bits without an item as a number. */
void writeFlags(JsonWriter &out, const EnumMeta &meta, uint64_t bits)
{
  out.beginArray();
  for (const EnumItem &item : meta.items) {
    const uint64_t bit = uint64_t(item.value);
    if (bit != 0 && (bits & bit) == bit) {
      out.string(item.key.c_str());
      bits &= ~bit;
    }
  }
  if (bits != 0) {
    out.unsignedInteger(bits);
  }
  out.endArray();
}

void writeValue(JsonWriter &out,
                const Runtime &rt,
                const PropertyDef &def,
                const PropValue &v)
{
  switch (v.type()) {
  case PropValue::Type::Undefined:
    out.null();
    return;
  case PropValue::Type::Bool:
    out.boolean(v.asBool());
    return;
  case PropValue::Type::Int:
    out.integer(v.asInt());
    return;
  case PropValue::Type::Float:
    out.number(v.asFloat());
    return;
  case PropValue::Type::String:
    out.string(v.asString().c_str());
    return;
  case PropValue::Type::Enum: {
    const EnumItem *item =
        def.enumMeta() ? def.enumMeta()->findValue(v.asEnum()) : nullptr;
    if (item) {
      out.string(item->key.c_str());
    } else {
      out.integer(v.asEnum());
    }
    return;
  }
  case PropValue::Type::Flags:
    writeFlags(out, def.enumMeta() ? *def.enumMeta() : EnumMeta(), v.asFlags());
    return;
  case PropValue::Type::Pointer:
    out.string(formatRef(rt, v.asPointer()));
    return;
  case PropValue::Type::List: {
    /* An array, each item as the item def writes it. */
    const ListMeta *m = def.listMeta();
    out.beginArray();
    for (size_t i = 0; i < v.listSize(); i++) {
      writeValue(out, rt, m && m->item ? *m->item : def, v.listItem(i));
    }
    out.endArray();
    return;
  }
  case PropValue::Type::Struct: {
    const StructMeta *m = def.structMeta();
    out.beginObject();
    for (size_t i = 0; i < v.structSize(); i++) {
      const char *name = v.structName(i).c_str();
      const PropertyDef *field = m ? m->find(name) : nullptr;
      out.key(name);
      writeValue(out, rt, field ? *field : def, v.structValue(i));
    }
    out.endObject();
    return;
  }
  case PropValue::Type::Bytes: {
    /* Hex, as in the text form. */
    std::string hex;
    appendHex(hex, v.asBytes().data(), v.asBytes().size());
    out.string(hex);
    return;
  }
  case PropValue::Type::Vec2:
  case PropValue::Type::Vec3:
  case PropValue::Type::Vec4:
  case PropValue::Type::Mat4:
  case PropValue::Type::Quat:
    out.beginArray();
    for (int i = 0; i < v.componentCount(); i++) {
      out.number(v.component(i));
    }
    out.endArray();
    return;
  }
}

void writeNumeric(JsonWriter &out, const NumericMeta &n)
{
  bound(out, "hardMin", n.hardMin);
  bound(out, "hardMax", n.hardMax);
  bound(out, "softMin", std::isfinite(n.softMin) ? n.softMin : n.hardMin);
  bound(out, "softMax", std::isfinite(n.softMax) ? n.softMax : n.hardMax);
  if (n.step != 0) {
    out.key("step").number(n.step);
  }
  out.key("precision").integer(n.precision);
  if (n.unit != UnitFamily::None) {
    out.key("unit").string(unitFamilyName(n.unit));
    out.key("displayUnit").string(n.displaySymbol());
  }
}

void writeItems(JsonWriter &out, const EnumMeta &meta)
{
  out.key("items").beginArray();
  for (const EnumItem &item : meta.items) {
    out.beginObject();
    out.key("key").string(item.key.c_str());
    out.key("value").integer(item.value);
    out.key("uiName").string(item.uiName.c_str());
    text(out, "description", item.description);
    text(out, "icon", item.icon);
    out.endObject();
  }
  out.endArray();
}

void writeStructName(JsonWriter &out, const Runtime &rt, const char *key, StructId id)
{
  if (const char *name = id ? rt.nameOf(id) : nullptr) {
    out.key(key).string(name);
  }
}

void writeStruct(JsonWriter &out, const ApiRegistry &reg, StructId id)
{
  const ApiStruct *st = reg.find(id);
  if (st) {
    out.key("uiName").string(st->uiNameText().c_str());
    text(out, "description", st->descriptionText());
  }
  out.key("members").beginArray();
  /* Bounded, in case of a parent cycle. */
  for (int depth = 0; depth < 64 && st; depth++, st = reg.find(st->parentId())) {
    for (int i = 0; i < st->memberCount(); i++) {
      const ApiMember &m = st->member(i);
      const bool own = reg.findMember(id, m.name()) == &m; /* not hidden by a child's */
      if (own && !m.def().hasAccess(PropAccess::Private)) {
        out.string(m.name());
      }
    }
  }
  out.endArray();
}

} // namespace

static void writeProperty(JsonWriter &out,
                          const Runtime &rt,
                          const PropertyDef &def,
                          const PropValue &fallback,
                          const NameTable *names = nullptr);

const char *pathKindName(const ResolvedPath &rp)
{
  switch (rp.kind) {
  case ResolvedPath::Kind::Struct:
    return "Struct";
  case ResolvedPath::Kind::Member:
    return propKindName(rp.member->def().kind());
  case ResolvedPath::Kind::Component:
    return "Component";
  case ResolvedPath::Kind::EnumKey:
    return "EnumKey";
  case ResolvedPath::Kind::Length:
    return "Length";
  case ResolvedPath::Kind::Inside: {
    /* By where it ends: a length, a component and a key as those of a member are; an
     * item or a field by its def's kind. */
    const std::span<const ResolvedPath::Step> steps(rp.inside.data(),
                                                    size_t(rp.inside.size()));
    const ResolvedPath::Step::Kind last =
        steps.empty() ? ResolvedPath::Step::Kind::Index : steps.back().kind;
    if (last == ResolvedPath::Step::Kind::Length) {
      return "Length";
    }
    if (last == ResolvedPath::Step::Kind::Component) {
      return "Component";
    }
    if (last == ResolvedPath::Step::Kind::EnumKey) {
      return "EnumKey";
    }
    return propKindName(detail::insideDef(rp.member->def(), steps).kind());
  }
  }
  return "";
}

void writePropertyMeta(JsonWriter &out,
                       const Runtime &rt,
                       const PropertyDef &def,
                       const NameTable *names)
{
  writeProperty(out, rt, def, def.defaultValue(), names);
}

void writeInputMeta(JsonWriter &out, const Runtime &rt, const PropertyDef &def)
{
  if (def.isRequired()) {
    out.key("required").boolean(true);
  }
  if (def.isFromContext()) {
    out.key("fromContext").string(def.contextPath().c_str());
  }
  /* An implicit default isn't one a UI may fill a required input with. */
  writeProperty(
      out, rt, def, def.hasExplicitDefault() ? def.defaultValue() : PropValue());
}

static void writeProperty(JsonWriter &out,
                          const Runtime &rt,
                          const PropertyDef &def,
                          const PropValue &fallback,
                          const NameTable *names)
{
  out.key("name").string(def.apiName().c_str());
  out.key("uiName").string(def.uiName().c_str());
  text(out, "description", def.description());
  text(out, "icon", def.icon());
  if (def.subtype() != PropSubtype::None) {
    out.key("subtype").string(propSubtypeName(def.subtype()));
  }
  writeAccess(out, def.access());
  writeUi(out, def.ui());
  if (const NumericMeta *n = def.numeric()) {
    writeNumeric(out, *n);
  }
  if (const EnumMeta *e = def.enumMeta()) {
    writeItems(out, *e);
  }
  if (const StringMeta *s = def.stringMeta(); s && s->maxLength > 0) {
    out.key("maxLength").integer(s->maxLength);
  }
  if (const TargetMeta *t = def.target()) {
    const char *known = t->target && names && !rt.nameOf(t->target)
                            ? names->nameOf(IdDomain::Struct, t->target.value)
                            : nullptr;
    known ? (void)out.key("target").string(known) : writeStructName(out, rt, "target", t->target);
  }
  if (const ListMeta *m = def.listMeta(); m && m->item) {
    out.key("item").beginObject();
    writePropertyMeta(out, rt, *m->item, names);
    out.endObject();
    out.key("minCount").integer(m->minCount);
    out.key("maxCount").integer(m->maxCount);
  }
  if (const StructMeta *m = def.structMeta()) {
    out.key("fields").beginArray();
    for (int i = 0; i < m->count(); i++) {
      out.beginObject();
      writePropertyMeta(out, rt, m->at(i), names);
      out.endObject();
    }
    out.endArray();
  }
  if (const BytesMeta *m = def.bytesMeta()) {
    out.key("maxSize").integer(m->maxSize);
    if (m->format.size() > 0) {
      out.key("format").string(m->format.c_str());
    }
  }
  if (!fallback.isUndefined()) {
    out.key("default");
    writeValue(out, rt, def, fallback);
  }
}

Result<std::string> pathMeta(Context &ctx, std::string_view path)
{
  const Runtime &rt = ctx.runtime();
  const ApiRegistry &reg = ctx.runtime().ext<ApiRegistry>();
  Result<ResolvedPath> rp = resolve(ctx, path);
  if (!rp.ok()) {
    return rp.status();
  }
  JsonWriter out;
  out.beginObject();
  out.key("kind").string(pathKindName(*rp));
  out.key("canonical").string(formatRef(rt, rp->canonical));
  writeStructName(out, rt, "struct", rp->ptr.type);
  if (rp->kind == ResolvedPath::Kind::Struct) {
    writeStruct(out, reg, rp->ptr.type);
    out.endObject();
    return out.take();
  }
  Result<PropertyDef> def = getMeta(ctx, *rp);
  if (!def.ok()) {
    return def.status();
  }
  PropValue fallback = def->defaultValue();
  if (rp->kind == ResolvedPath::Kind::Component) {
    out.key("component").integer(rp->component);
    out.key("of").string(propKindName(def->kind()));
    if (const char *name = componentName(def->kind(), def->subtype(), rp->component)) {
      def->uiName(name);
    }
    if (rp->component < def->defaultValue().componentCount()) {
      fallback = PropValue::ofFloat(def->defaultValue().component(rp->component));
    }
  } else if (rp->kind == ResolvedPath::Kind::EnumKey) {
    out.key("key").string(rp->enumKey.c_str());
    out.key("of").string(propKindName(rp->member->def().kind()));
    Result<PropertyDef> whole = getMemberMeta(ctx, *rp);
    const EnumMeta *items = whole.ok() ? whole->enumMeta() : nullptr;
    if (const EnumItem *item = items ? items->findKey(rp->enumKey.c_str()) : nullptr) {
      def->uiName(item->uiName.c_str()).description(item->description.c_str());
      def->icon(item->icon.c_str());
    }
  } else if (rp->kind == ResolvedPath::Kind::Length) {
    writeStructName(out, rt, "target", rp->member->collection().itemStruct);
  } else if (rp->kind == ResolvedPath::Kind::Inside && rp->inside.size() > 0) {
    /* A component and a key inside a value say what a member's do: which, and of what
     * kind. `of` is the def they are a part of. */
    const std::span<const ResolvedPath::Step> steps(rp->inside.data(),
                                                    size_t(rp->inside.size()));
    const ResolvedPath::Step &last = steps.back();
    const PropertyDef of =
        detail::insideDef(rp->member->def(), steps.first(steps.size() - 1));
    if (last.kind == ResolvedPath::Step::Kind::Component) {
      out.key("component").integer(int64_t(last.index));
      out.key("of").string(propKindName(of.kind()));
      if (const char *name = componentName(of.kind(), of.subtype(), int(last.index))) {
        def->uiName(name);
      }
      if (int(last.index) < of.defaultValue().componentCount()) {
        fallback = PropValue::ofFloat(of.defaultValue().component(int(last.index)));
      }
    } else if (last.kind == ResolvedPath::Step::Kind::EnumKey) {
      out.key("key").string(last.name.c_str());
      out.key("of").string(propKindName(of.kind()));
      const EnumMeta *items = of.enumMeta();
      if (const EnumItem *item = items ? items->findKey(last.name.c_str()) : nullptr) {
        def->uiName(item->uiName.c_str()).description(item->description.c_str());
        def->icon(item->icon.c_str());
        const PropValue &whole = of.defaultValue();
        fallback = PropValue::ofBool(
            whole.tryEnum()
                ? whole.asEnum() == item->value
                : (whole.tryFlags() && (whole.asFlags() & uint64_t(item->value)) != 0));
      }
    }
  }
  out.key("readOnly").boolean(def->hasAccess(PropAccess::ReadOnly));
  if (rp->member->isDynamic()) {
    out.key("dynamic").boolean(true);
  }
  const bool whole =
      rp->kind == ResolvedPath::Kind::Member ||
      (rp->kind == ResolvedPath::Kind::Inside && rp->inside.size() > 0 &&
       (rp->inside[int(rp->inside.size()) - 1].kind == ResolvedPath::Step::Kind::Index ||
        rp->inside[int(rp->inside.size()) - 1].kind == ResolvedPath::Step::Kind::Field));
  if (const char *first = componentName(def->kind(), def->subtype(), 0); first && whole) {
    out.key("components").beginArray();
    for (int i = 0; i < componentCount(def->kind()); i++) {
      out.string(componentName(def->kind(), def->subtype(), i));
    }
    out.endArray();
  }
  writeProperty(out, rt, *def, fallback);
  out.endObject();
  return out.take();
}

} // namespace coredcc
