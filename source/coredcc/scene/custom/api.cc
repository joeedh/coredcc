/* Custom properties on the datapath: the collection `custom`, its items' structs, and
 * `value`, whose def is the definition's (plan §4.8). */
#include "coredcc/scene/custom/internal.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/api/struct.h"
#include "coredcc/command/set_property.h"
#include "coredcc/lib/registry.h"
#include "coredcc/props/pointer_walk.h"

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
  d.item("POINTER", kPointerKindKey);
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
    return PropValue::ofEnum(k ? kindKey(*k) : 0);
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
  /* A pointer item names no target: the definition's comes through the hook. */
  const PropertyDef item = info.item == PropKind::Pointer
                               ? PropertyDef::pointerProp("item", StructId())
                                     .access(PropAccess::Optional)
                               : PropertyDef(info.item, "item");
  PropertyDef d = info.prop == PropKind::List ? PropertyDef::listProp("value", item)
                                              : PropertyDef(info.prop, "value");
  if (info.prop == PropKind::Enum) {
    d.itemsAtRunTime();
  }
  return d.description("The property's value").access(PropAccess::Optional);
}

void decorate(ApiMember &value);
ApiStruct pointerStruct();

/* The block `id` names, as its root struct with the block as owner; null unless Live. */
PointerRef blockRootOf(Context &ctx, const BlockId &id)
{
  Library *lib = ctx.library();
  const BlockHandle h = lib ? lib->find(id) : BlockHandle();
  const Datablock *b = lib ? lib->get(h) : nullptr;
  const BlockTypeRegistry::Entry *e =
      b ? ctx.runtime().ext<BlockTypeRegistry>().find(b->type()) : nullptr;
  void *data = e ? lib->data(h) : nullptr; /* null unless Live */
  return data ? PointerRef{data, e->info.dataStruct, OwnerKey::ofBlock(id)} : PointerRef();
}

ApiStruct kindStruct(Kind k)
{
  if (k == Kind::Pointer) {
    return pointerStruct();
  }
  ApiStruct st(kindInfo(k).structName);
  st.parent(StructId::of(kCustomPropertyStruct));
  ValueAccessor value;
  if (holdsPointers(k)) {
    /* Pointers kept in a list, with their cells (Data::cells): `get` the live view,
     * `getStored` every link, also to a block that isn't Live (bag_refs.h). Undo uses `save`,
     * which keeps the stored view or "unset". */
    value.get = [](const PointerRef &self, Context &ctx) {
      const Slot &s = slotOf(self);
      const Data *d = dataAt(self, ctx);
      if (s.value.isUndefined() && !s.def->isOptional()) {
        return s.def->defaultValue();
      }
      return d ? d->live(*ctx.library(), s) : s.value;
    };
    value.getStored = [](const PointerRef &self, Context &ctx) {
      const Slot &s = slotOf(self);
      const Data *d = dataAt(self, ctx);
      if (s.value.isUndefined() && !s.def->isOptional()) {
        return s.def->defaultValue();
      }
      return d ? d->stored(s) : s.value;
    };
    value.set = [](const PointerRef &self, Context &ctx, const PropValue &v) {
      Data *d = dataAt(self, ctx);
      if (!d) {
        return Status::error(StatusCode::Internal, "custom property: its block isn't found");
      }
      /* Each item a block's root, as a single pointer's write asks (checkKeptTargets
       * checks only the struct). */
      Status s;
      visitPointers(v, [&](const StableRef &r) {
        if (r.owner.kind != OwnerKey::Kind::Block || r.key.size() > 0) {
          s = Status::error(StatusCode::TypeMismatch,
                            "custom property: an item isn't a block's root struct");
        }
        return s.ok();
      });
      CDCC_TRY(s);
      d->put(*static_cast<Slot *>(self.data), v); /* coerced by the definition */
      return Status();
    };
    value.save = [](const PointerRef &self, Context &ctx) {
      const Slot &s = slotOf(self);
      const Data *d = dataAt(self, ctx);
      const std::optional<Kind> kind = kindOf(*s.def);
      const PropValue was = d && !s.value.isUndefined() ? d->stored(s) : PropValue();
      ValueAccessor::Stored out;
      out.bytes = sizeof(PropValue) + uint64_t(was.deepBytes());
      out.restore = [kind, was](const PointerRef &at, Context &c) {
        Data *now = dataAt(at, c);
        Slot &slot = *static_cast<Slot *>(at.data);
        if (!now || kindOf(*slot.def) != kind) {
          return Status::error(StatusCode::FailedPrecondition,
                               "custom property: it is of another kind than the value kept");
        }
        now->put(slot, was); /* the stored view, or unset */
        c.library()->noteRefsChanged(c.library()->find(at.owner.block));
        return Status();
      };
      return out;
    };
    decorate(st.add(staticValueDef(k), std::move(value)));
    return st;
  }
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
  decorate(st.add(staticValueDef(k), std::move(value)));
  return st;
}

/*
 * `coredcc.CustomPointer`: `value` is a Pointer member that takes any block's struct
 * (PointerAccessor::anyBlock), checked against the definition's target, which its hook
 * gives. The slot's one cell is the truth (Data::put): `cell` gives it to core.property.set,
 * whose undo then puts back a link to a block that isn't Live.
 */
ApiStruct pointerStruct()
{
  ApiStruct st(kindInfo(Kind::Pointer).structName);
  st.parent(StructId::of(kCustomPropertyStruct));
  PointerAccessor p;
  p.anyBlock = true;
  /* A target that isn't Live, or of another struct than the definition's, reads as null. */
  p.get = [](const PointerRef &self, Context &ctx) {
    const Data *d = dataAt(self, ctx);
    const PropValue v = d ? d->live(*ctx.library(), slotOf(self)) : PropValue();
    const StableRef *r = v.tryPointer();
    return r ? blockRootOf(ctx, r->owner.block) : PointerRef();
  };
  p.set = [](const PointerRef &self, Context &ctx, const PointerRef &target) {
    Data *d = dataAt(self, ctx);
    RefCells *c = d ? d->cellsOf(slotOf(self)) : nullptr;
    if (!c || c->size() != 1) {
      return Status::error(StatusCode::Internal, "custom property: its pointer has no cell");
    }
    Library &lib = *ctx.library();
    return lib.writeRef(
        lib.find(self.owner.block), c->cells()[0], target.isNull() ? BlockId() : target.owner.block);
  };
  p.cell = [](const PointerRef &self, Context &ctx) -> RefCell * {
    Data *d = dataAt(self, ctx);
    RefCells *c = d ? d->cellsOf(slotOf(self)) : nullptr;
    return c && c->size() == 1 ? &c->cells()[0] : nullptr;
  };
  decorate(st.addPointer(PropertyDef::pointerProp("value", StructId())
                             .description("The property's value: a block of the definition's "
                                          "target struct")
                             .access(PropAccess::Optional),
                         std::move(p)));
  return st;
}

/* `value`: the definition's def through the hook, its own undo handler, and a post of
 * `custom` after each write. */
void decorate(ApiMember &value)
{
  value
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
