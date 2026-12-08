/* bench_values' cases for a list of pointers that a block keeps (docs/values.md,
 * "Pointers a block keeps"): the cells of a bag, its two views, a duplicate, writes
 * through the API, one list command and the block's bytes. */

#include "bench_values.h"

#include "coredcc/api/resolve.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/command/executor.h"
#include "coredcc/command/list_commands.h"
#include "coredcc/command/set_property.h"
#include "coredcc/command/undo_strategies.h"
#include "coredcc/lib/bag_refs.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/duplicate.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/registry.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <string>
#include <vector>

using namespace coredcc;
using litestl::util::Vector;
namespace lbt = litestl::binding::types;

namespace {

struct Node {
  int unused = 0;
};

struct Palette {
  PropertyBag bag;
  BagRefs refs;
};

/* The provider of both block types: a Palette reports its cells and can be copied. */
template <class T> struct Provider {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    if constexpr (std::is_same_v<T, Palette>) {
      static_cast<Palette *>(b.clientData())->refs.forEachRef(v);
    }
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<T *>(b.clientData()));
  }
  Status duplicate(const Datablock &src, BlockCopy &out)
  {
    T *copy = litestl::alloc::New<T>("bench copy");
    *copy = *static_cast<const T *>(src.clientData());
    out.setData(copy);
    return Status();
  }
  static lbt::Struct<Provider> *defineBindings()
  {
    auto *st = new lbt::Struct<Provider>(std::is_same_v<T, Palette>
                                             ? "bench::PaletteProvider"
                                             : "bench::NodeProvider",
                                         sizeof(Provider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    BIND_STRUCT_METHOD(st, duplicate, MARGS("src", "out"));
    return st;
  }
};

template <class T> TypeId addType(Runtime &rt, const char *name, StructId data)
{
  const std::string impl = std::string(name) + "#provider";
  must((registerImpl<BlockProvider, Provider<T>>(rt, impl)));
  Result<Owned<BlockProvider>> p =
      own<BlockProvider>(rt, impl, litestl::alloc::New<Provider<T>>("provider"));
  must(p.status());
  BlockTypeInfo info;
  info.name = name;
  info.client = ClientId::of(kCoredccClient);
  info.dataStruct = data;
  must(rt.ext<BlockTypeRegistry>().add(info, std::move(p).value()).status());
  return TypeId::of(name);
}

PropValue pointerTo(const BlockId &id, StructId type)
{
  StableRef r;
  r.owner = OwnerKey::ofBlock(id);
  r.type = type;
  return PropValue::ofPointer(std::move(r));
}

} // namespace

void keptPointers(size_t count)
{
  Runtime rt;
  ApiRegistry &reg = rt.ext<ApiRegistry>();
  const StructId kNode = StructId::of("bench.Node"), kPalette = StructId::of("bench.Palette");
  must(reg.add(ApiStruct("bench.Node")).status());
  const PropertyDef def = PropertyDef::listProp(
      "materials", PropertyDef::pointerProp("material", kNode).access(PropAccess::Optional));
  ValueAccessor kept;
  kept.get = [](const PointerRef &self, Context &ctx) {
    const Palette *p = static_cast<const Palette *>(self.data);
    return p->refs.liveValue(*ctx.library(), p->bag, 0);
  };
  kept.getStored = [](const PointerRef &self, Context &) {
    const Palette *p = static_cast<const Palette *>(self.data);
    return p->refs.value(p->bag, 0);
  };
  kept.set = [](const PointerRef &self, Context &ctx, const PropValue &v) {
    Palette *p = static_cast<Palette *>(self.data);
    return p->refs.setAt(ctx.runtime(), p->bag, 0, v);
  };
  ApiStruct st("bench.Palette");
  st.add(def, std::move(kept));
  must(reg.add(std::move(st)).status());
  const TypeId nodeType = addType<Node>(rt, "bench.Node", kNode);
  const TypeId paletteType = addType<Palette>(rt, "bench.Palette", kPalette);

  Library lib(&rt);
  std::vector<BlockHandle> nodes(count);
  std::vector<BlockId> ids(count);
  line("make the blocks", timeOf([&] {
         for (size_t i = 0; i < count; i++) {
           Result<BlockHandle> h = lib.create(
               nodeType, "n" + std::to_string(i), litestl::alloc::New<Node>("Node"));
           must(h.status());
           nodes[i] = *h;
           ids[i] = lib.get(*h)->id();
         }
       }));
  Palette *p = litestl::alloc::New<Palette>("Palette");
  must(p->bag.add(def));
  Result<BlockHandle> palette = lib.create(paletteType, "palette", p);
  must(palette.status());
  lib.setFlag(*palette, BlockFlags::Root, true);
  const BlockId paletteId = lib.get(*palette)->id();
  LinearHistory history;
  CommandExecutor ex(&rt, &history);
  Context ctx(&rt, &lib, PointerRef{p, kPalette, OwnerKey::ofBlock(paletteId)});
  ctx.setExecutor(&ex);
  must(registerListCommands(rt));
  const auto listOf = [&](size_t from) {
    Vector<PropValue> items;
    for (size_t i = 0; i < count; i++) {
      items.append(pointerTo(ids[(i + from) % count], kNode));
    }
    return PropValue::ofList(std::move(items));
  };
  const PropValue list = listOf(0);
  volatile uint64_t sink = 0;

  printf(" the bag and its cells\n");
  line("BagRefs::setAt", timeOf([&] { must(p->refs.setAt(rt, p->bag, 0, list)); }));
  lib.noteRefsChanged();
  printf("  %-44s %9zu bytes\n", "the list", list.deepBytes());
  printf("  %-44s %9zu bytes\n", "its cells", count * sizeof(RefCell));
  line("stored view, nothing differs", timeOf([&] {
         sink = sink + p->refs.value(p->bag, 0).listSize();
       }));
  line("live view, nothing differs", timeOf([&] {
         sink = sink + p->refs.liveValue(lib, p->bag, 0).listSize();
       }));
  BlockWriter out(lib);
  line("BlockWriter::bag", timeOf([&] { out.bag(p->bag, p->refs); }));
  must(out.bytes().status());
  printf("  %-44s %9zu bytes\n", "of the file", size_t(out.bytes().take().size()));

  printf(" one target deleted\n");
  must(lib.markDeleted(nodes[count / 2]));
  line("live view", timeOf([&] {
         sink = sink + p->refs.liveValue(lib, p->bag, 0).listSize();
       }));
  line("getValue of one item by its path", timeOf([&] {
         Result<PropValue> v = getValue(ctx, "materials[7]");
         must(v.status());
       }));
  must(lib.restoreFromHistory(nodes[count / 2]));

  printf(" through the API\n");
  must(setValue(ctx, "materials", PropValue::ofList({})));
  line("setValue, the whole list, every target new",
       timeOf([&] { must(setValue(ctx, "materials", list)); }));
  line("setValue, the same list again",
       timeOf([&] { must(setValue(ctx, "materials", list)); }));
  line("setValue, the list turned by one",
       timeOf([&] { must(setValue(ctx, "materials", listOf(1))); }));
  line("setValue of one item", timeOf([&] {
         must(setValue(ctx, "materials[5]", pointerTo(ids[9], kNode)));
       }));
  line("core.list.insert at the front", timeOf([&] {
         must(invoke(ctx, "core.list.insert(path='materials' index=0)").status());
       }));
  printf("  %-44s %9zu bytes\n", "held by its record", size_t(history.memoryUsed()));
  line("its undo", timeOf([&] { must(ex.undo(ctx)); }));

  printf(" a copy of the block and its targets\n");
  std::vector<BlockHandle> all(nodes);
  all.push_back(*palette);
  Result<IdMap> copies = IdMap();
  line("duplicateBlocks", timeOf([&] { copies = duplicateBlocks(lib, all); }));
  must(copies.status());
  const Palette *copy = static_cast<const Palette *>(lib.data(lib.find(copies->find(paletteId))));
  line("the copy's stored view, first", timeOf([&] {
         sink = sink + copy->refs.value(copy->bag, 0).listSize();
       }));
  line("the copy's stored view, again", timeOf([&] {
         sink = sink + copy->refs.value(copy->bag, 0).listSize();
       }));
  (void)sink;
}
