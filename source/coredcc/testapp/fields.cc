#include "coredcc/testapp/fields.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/lib/bag_refs.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/field_layout.h"
#include "coredcc/lib/registry.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

namespace testapp {

using namespace coredcc;
namespace lbt = litestl::binding::types;
using litestl::util::Vector;

namespace {

const ClientId kClient = ClientId::of("testapp");
const TypeId kFieldsType = TypeId::of("testapp.Fields");

struct FieldsData {
  PropertyBag bag;
  BagRefs refs{RefKind::OptStrong};
  Vector<BlockEntry> unread;
};

Vector<PropertyDef> fieldDefs()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::stringProp("label").description("What it is called").maxLength(64));
  d.append(PropertyDef::floatProp("size").range(0, 100).unit(UnitFamily::Length));
  d.append(PropertyDef::enumProp("mode").item("LOW", 0).item("HIGH", 1, "High", "The high one"));
  d.append(PropertyDef::listProp("tags", PropertyDef::stringProp("tag")));
  d.append(PropertyDef::pointerProp("box", StructId::of("TestBox")).access(PropAccess::Optional));
  return d;
}

struct FieldsProvider {
  FieldLayout layout;

  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    FieldsData *f = static_cast<FieldsData *>(b.clientData());
    if (!f) {
      return;
    }
    f->refs.forEachRef(v);
    for (BlockEntry &e : f->unread) {
      for (RefCell &c : e.refs) {
        v.visit(c);
      }
    }
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<FieldsData *>(b.clientData()));
  }
  Status serialize(const Datablock &b, BlockWriter &out) const
  {
    const FieldsData *f = static_cast<const FieldsData *>(b.clientData());
    out.fields(layout, f->bag, f->refs, {f->unread.data(), size_t(f->unread.size())});
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    FieldsData *f = litestl::alloc::New<FieldsData>("testapp::FieldsData");
    for (int i = 0; i < layout.size(); i++) {
      if (Status s = f->bag.add(layout.def(i)); !s.ok()) {
        litestl::alloc::Delete(f);
        return s;
      }
    }
    in.setData(f);
    in.fields(layout, f->bag, f->refs, f->unread);
    return Status();
  }
  static lbt::Struct<FieldsProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<FieldsProvider>("testapp::FieldsProvider", sizeof(FieldsProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    return st;
  }
};

} // namespace

void registerFieldsBlocks(Runtime &rt)
{
  const char *impl = "testapp.Fields#provider";
  CDCC_CHECK((registerImpl<BlockProvider, FieldsProvider>(rt, impl).ok()),
             "testapp: FieldsProvider");
  Result<FieldLayout> layout = FieldLayout::make(rt, "testapp.Fields", fieldDefs());
  CDCC_CHECK(layout.ok(), "testapp: the Fields layout");
  FieldsProvider *provider = litestl::alloc::New<FieldsProvider>("testapp::FieldsProvider");
  provider->layout = std::move(layout).value();
  Result<Owned<BlockProvider>> p = own<BlockProvider>(rt, impl, provider); /* frees it on failure */
  BlockTypeInfo info;
  info.name = "testapp.Fields";
  info.client = kClient;
  info.payloadVersion = 1;
  CDCC_CHECK(p.ok() && rt.ext<BlockTypeRegistry>().add(info, std::move(p).value()).ok(),
             "testapp: registering the Fields type");
}

std::string createFieldsBlock(Context &ctx, const std::string &label, double size)
{
  Library *lib = ctx.library();
  if (!lib || !ctx.runtime().ext<BlockTypeRegistry>().find(kFieldsType)) {
    return "";
  }
  FieldsData *f = litestl::alloc::New<FieldsData>("testapp::FieldsData");
  for (const PropertyDef &def : fieldDefs()) {
    if (!f->bag.add(def).ok()) {
      litestl::alloc::Delete(f);
      return "";
    }
  }
  Vector<PropValue> tags;
  tags.append(PropValue::ofString("a"));
  tags.append(PropValue::ofString("b"));
  if (!f->bag.set("label", PropValue::ofString(label)).ok() ||
      !f->bag.set("size", PropValue::ofFloat(size)).ok() ||
      !f->bag.set("mode", PropValue::ofEnum(1)).ok() ||
      !f->bag.set("tags", PropValue::ofList(std::move(tags))).ok())
  {
    litestl::alloc::Delete(f);
    return "";
  }
  Result<BlockHandle> h = lib->create(kFieldsType, "Fields", f);
  if (!h.ok()) {
    litestl::alloc::Delete(f);
    return "";
  }
  lib->setFlag(*h, BlockFlags::Root, true);
  return formatBlockId(ctx.runtime(), lib->get(*h)->id());
}

} // namespace testapp
