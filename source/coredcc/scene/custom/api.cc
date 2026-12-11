/* Custom properties on the datapath: the collection `custom`, its items' structs, and
 * `value`, whose def is the definition's (plan §4.8). */
#include "coredcc/scene/custom/internal.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/api/struct.h"
#include "coredcc/command/set_property.h"

#include <string>

namespace coredcc::custom {

namespace {

const Slot &slotOf(const PointerRef &self)
{
  return *static_cast<const Slot *>(self.data);
}

/* The block's data, from an instance of the block's struct. */
Data *dataAt(const PointerRef &self, Context &ctx)
{
  const Library *lib = ctx.library();
  if (!lib || self.owner.kind != OwnerKey::Kind::Block) {
    return nullptr;
  }
  return dataOf(*lib, lib->find(self.owner.block));
}

PointerRef itemRef(Slot &slot)
{
  const std::optional<Kind> kind = kindOf(*slot.def);
  return PointerRef{&slot, StructId::of(kindInfo(kind ? *kind : Kind::Bool).structName), OwnerKey()};
}

PropValue text(const litestl::util::string &s)
{
  return PropValue::ofString(s.c_str());
}

/* The `kind` member's items: the kinds that aren't lists, then LIST. */
PropertyDef kindDef()
{
  PropertyDef d = PropertyDef::enumProp("kind");
  for (int i = 0; i < int(kListKindKey); i++) {
    d.item(kindInfo(Kind(i)).key, i);
  }
  d.item("LIST", kListKindKey);
  return d.description("What the property holds. LIST for a list of any kind: its "
                       "struct says of what");
}

ApiStruct baseStruct()
{
  ApiStruct st(kCustomPropertyStruct);
  st.uiName("Custom Property")
      .description("A property a user defined on a block: its definition, read-only. A "
                   "struct per kind adds `value`");
  ValueAccessor name;
  name.get = [](const PointerRef &self, Context &) { return text(slotOf(self).def->apiName()); };
  st.add(PropertyDef::stringProp("name").description("The key in `custom`"), std::move(name));
  ValueAccessor kind;
  kind.get = [](const PointerRef &self, Context &) {
    const std::optional<Kind> k = kindOf(*slotOf(self).def);
    const int64_t i = !k ? 0 : kindInfo(*k).prop == PropKind::List ? kListKindKey : int64_t(*k);
    return PropValue::ofEnum(i);
  };
  st.add(kindDef(), std::move(kind));
  ValueAccessor uiName;
  uiName.get = [](const PointerRef &self, Context &) { return text(slotOf(self).def->uiName()); };
  st.add(PropertyDef::stringProp("uiName").uiName("UI Name"), std::move(uiName));
  ValueAccessor description;
  description.get = [](const PointerRef &self, Context &) {
    return text(slotOf(self).def->description());
  };
  st.add(PropertyDef::stringProp("description"), std::move(description));
  return st;
}

/* `value`'s static def: the kind, Optional so that an unset slot can be read (a read tests
 * Optional on this def), and for an Enum no items. The hook gives the rest. */
PropertyDef staticValueDef(Kind k)
{
  const KindInfo &info = kindInfo(k);
  PropertyDef d = info.prop == PropKind::List
                      ? PropertyDef::listProp("value", PropertyDef(info.item, "item"))
                      : PropertyDef(info.prop, "value");
  if (info.prop == PropKind::Enum) {
    d.itemsAtRunTime();
  }
  return d.description("The property's value").access(PropAccess::Optional);
}

ApiStruct kindStruct(Kind k)
{
  ApiStruct st(kindInfo(k).structName);
  st.parent(StructId::of(kCustomPropertyStruct));
  ValueAccessor value;
  value.get = [](const PointerRef &self, Context &) {
    const Slot &s = slotOf(self);
    if (!s.value.isUndefined() || s.def->isOptional()) {
      return s.value;
    }
    return s.def->defaultValue(); /* unset */
  };
  value.set = [](const PointerRef &self, Context &, const PropValue &v) {
    static_cast<Slot *>(self.data)->value = v; /* coerced by the definition */
    return Status();
  };
  /* set(get()) would set a property that reads its default: undo puts back "unset". */
  value.save = [](const PointerRef &self, Context &) {
    const Slot &s = slotOf(self);
    const std::optional<Kind> kind = kindOf(*s.def);
    const PropValue was = s.value;
    ValueAccessor::Stored out;
    out.bytes = sizeof(PropValue) + uint64_t(was.deepBytes());
    out.restore = [kind, was](const PointerRef &at, Context &) {
      Slot &now = *static_cast<Slot *>(at.data);
      if (kindOf(*now.def) != kind) {
        return Status::error(StatusCode::FailedPrecondition,
                             "custom property: it is of another kind than the value kept");
      }
      now.value = was;
      return Status();
    };
    return out;
  };
  st.add(staticValueDef(k), std::move(value))
      .dynamic([](PropertyDef &def, const PointerRef &self, Context &) {
        def = *slotOf(self).def; /* the definition, whole: Optional, range, items, default */
        def.apiName("value");
      })
      .undoHandler([](Context &ctx,
                      const ResolvedPath &,
                      const Path &path,
                      const PropValue &v,
                      uint64_t gestureId) {
        /* Not the block type's setUndo; and a group may add, rename or remove it too. */
        return runSetProperty(
            ctx, path, v, gestureId, SetPropertyFlags::MemberMayBeMissing);
      })
      .update([](const PointerRef &self, Context &ctx) {
        ctx.runtime().ext<ChangeBus>().notify(self.owner, kCustomMember);
      });
  return st;
}

} // namespace

Status registerStructs(Runtime &rt)
{
  ApiRegistry &api = rt.ext<ApiRegistry>();
  if (api.find(StructId::of(kCustomPropertyStruct))) {
    return Status();
  }
  CDCC_TRY(api.add(baseStruct()).status());
  for (int i = 0; i < kKindCount; i++) {
    CDCC_TRY(api.add(kindStruct(Kind(i))).status());
  }
  return Status();
}

} // namespace coredcc::custom

namespace coredcc {

using namespace custom;

void addCustomProperties(ApiStruct &st)
{
  CollectionAccessor c;
  c.length = [](const PointerRef &self, Context &ctx) {
    const Data *d = dataAt(self, ctx);
    return int64_t(d ? d->slots.size() : 0);
  };
  c.at = [](const PointerRef &self, Context &ctx, int64_t i) {
    Data *d = dataAt(self, ctx);
    return d && i >= 0 && i < int64_t(d->slots.size()) ? itemRef(d->slots[int(i)])
                                                         : PointerRef();
  };
  c.lookup = [](const PointerRef &self, Context &ctx, const KeySegment &key) {
    Data *d = key.kind == KeySegment::Kind::StringKey ? dataAt(self, ctx) : nullptr;
    Slot *s = d ? d->find(key.text.c_str()) : nullptr;
    return s ? itemRef(*s) : PointerRef();
  };
  c.keyOf = [](const PointerRef &, Context &, const PointerRef &item) {
    return KeySegment::stringKey(slotOf(item).def->apiName().c_str());
  };
  c.itemStruct = StructId::of(kCustomPropertyStruct);
  st.addCollection(PropertyDef::collectionProp(kCustomMember, c.itemStruct)
                       .uiName("Custom Properties")
                       .description("Properties a user defined on the block, by name"),
                   std::move(c));
}

} // namespace coredcc
