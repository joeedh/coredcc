#pragma once

/* A block type that keeps pointers inside a list and a struct, in a bag with its BagRefs
 * (A2 stage P1b), and a Context rooted at one such block. */

#include "command_fixture.h"

#include "coredcc/command/list_commands.h"
#include "coredcc/lib/bag_refs.h"
#include "coredcc/props/pointer_walk.h"

#include <string>
#include <vector>

/* A block whose properties are a bag, with the cells of its pointers beside it. */
struct Palette {
  PropertyBag bag;
  BagRefs refs;
};

struct PaletteProvider {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    static_cast<Palette *>(b.clientData())->refs.forEachRef(v);
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<Palette *>(b.clientData()));
  }
  static lbt::Struct<PaletteProvider> *defineBindings()
  {
    auto *st =
        new lbt::Struct<PaletteProvider>("test::PaletteProvider", sizeof(PaletteProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    return st;
  }
};

inline const TypeId kPaletteType = TypeId::of("test.Palette");
inline const StructId kPalette = StructId::of("Palette");

inline PropertyDef keptPtr(const char *name)
{
  return PropertyDef::pointerProp(name, kIdBase).access(PropAccess::Optional);
}

inline PropertyDef materialsDef()
{
  return PropertyDef::listProp("materials", keptPtr("material"));
}

inline PropertyDef linkDef()
{
  litestl::util::Vector<PropertyDef> fields;
  fields.append(keptPtr("target"));
  fields.append(PropertyDef::intProp("weight"));
  return PropertyDef::structProp("link", std::move(fields));
}

inline PropertyDef rowsDef()
{
  litestl::util::Vector<PropertyDef> fields;
  fields.append(keptPtr("to"));
  fields.append(PropertyDef::floatProp("w"));
  return PropertyDef::listProp("rows", PropertyDef::structProp("row", std::move(fields)));
}

/* A member kept in the block's bag: `get` is the live view, `getStored` the stored one. */
inline ValueAccessor kept(const char *name, bool withStored = true)
{
  const std::string n = name;
  ValueAccessor a;
  a.get = [n](const PointerRef &self, Context &ctx) {
    const Palette *p = static_cast<const Palette *>(self.data);
    return p->refs.liveValue(*ctx.library(), p->bag, p->bag.indexOf(n));
  };
  a.set = [n](const PointerRef &self, Context &ctx, const PropValue &v) {
    Palette *p = static_cast<Palette *>(self.data);
    return p->refs.setAt(ctx.runtime(), p->bag, p->bag.indexOf(n), v);
  };
  if (withStored) {
    a.getStored = [n](const PointerRef &self, Context &) {
      const Palette *p = static_cast<const Palette *>(self.data);
      return p->refs.value(p->bag, p->bag.indexOf(n));
    };
  }
  return a;
}

inline PropValue listOf(std::initializer_list<PropValue> items)
{
  litestl::util::Vector<PropValue> all;
  for (const PropValue &v : items) {
    all.append(v);
  }
  return PropValue::ofList(std::move(all));
}

struct PaletteWorld {
  Setup s;
  Library &lib = s.w.lib;
  BlockHandle a = mesh("a"), b = mesh("b"), c = mesh("c");
  Palette *data = litestl::alloc::New<Palette>("Palette");
  BlockHandle pal = makePalette();
  Context ctx{&s.w.rt, &s.w.lib, blockRef(s.w.lib, pal, kPalette)};

  PaletteWorld()
  {
    ctx.setExecutor(&s.ex);
    test_assert(registerListCommands(s.w.rt).ok());
  }
  BlockHandle mesh(const char *name)
  {
    return *lib.create(kMeshType, name, litestl::alloc::New<Mesh>("Mesh"));
  }
  BlockHandle makePalette()
  {
    Runtime &rt = s.w.rt;
    test_assert(
        (registerImpl<BlockProvider, PaletteProvider>(rt, "test.Palette#provider").ok()));
    Result<Owned<BlockProvider>> p = own<BlockProvider>(
        rt, "test.Palette#provider", litestl::alloc::New<PaletteProvider>("provider"));
    BlockTypeInfo info;
    info.name = "test.Palette";
    info.client = ClientId::of(kCoredccClient);
    info.dataStruct = kPalette;
    test_assert(p.ok() && rt.ext<BlockTypeRegistry>().add(info, std::move(p).value()).ok());
    ApiStruct st("Palette");
    for (const PropertyDef &def : {materialsDef(), linkDef(), rowsDef()}) {
      test_assert(data->bag.add(def).ok());
      st.add(def, kept(def.apiName().c_str()));
    }
    test_assert(rt.ext<ApiRegistry>().add(std::move(st)).ok());
    const BlockHandle h = *lib.create(kPaletteType, "palette", data);
    lib.setFlag(h, BlockFlags::Root, true);
    return h;
  }
  BlockId id(BlockHandle h) const
  {
    return lib.get(h)->id();
  }
  PropValue to(BlockHandle h, StructId type = kMesh) const
  {
    StableRef r;
    r.owner = OwnerKey::ofBlock(id(h));
    r.type = type;
    return PropValue::ofPointer(r);
  }
  PropValue live(const char *path)
  {
    Result<PropValue> v = getValue(ctx, path);
    test_assert(v.ok());
    return v.ok() ? *v : PropValue();
  }
  PropValue stored(const char *path)
  {
    Result<ResolvedPath> rp = resolve(ctx, path);
    Result<PropValue> v = rp.ok() ? getStoredValue(ctx, *rp) : rp.status();
    test_assert(v.ok());
    return v.ok() ? *v : PropValue();
  }
  /* Whether the pointers of `v` are to these blocks, in order; a null handle is an absent
   * item of a list. */
  bool is(const PropValue &v, std::initializer_list<BlockHandle> want) const
  {
    std::vector<BlockId> got, ids;
    const auto each = [&](const StableRef &r) {
      got.push_back(r.owner.block);
      return true;
    };
    if (v.type() == PropValue::Type::List) {
      v.listEach([&](size_t, const PropValue &item) {
        if (item.isUndefined()) {
          got.push_back(BlockId());
        }
        return visitPointers(item, each);
      });
    } else {
      visitPointers(v, each);
    }
    for (const BlockHandle h : want) {
      ids.push_back(h ? id(h) : BlockId());
    }
    return got == ids;
  }
  int pins(BlockHandle h) const
  {
    return lib.get(h)->pins(PinKind::History);
  }
};
