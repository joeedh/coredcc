#include "coredcc/bind/foreign_object.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/bind/detail.h"
#include "coredcc/bind/foreign_command.h"
#include "coredcc/lib/registry.h"
#include "coredcc/scene/capabilities.h"
#include "coredcc/scene/object.h"
#include "coredcc/scene/transform_registry.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace coredcc::script {

using detail::error;
using detail::failed;
using detail::view;
namespace lf = litestl::binding::foreign;
namespace lbt = litestl::binding::types;

namespace {

/* What every object of one type shares. The provider owns it. */
struct ObjectTypeInfo {
  Runtime *rt = nullptr;
  std::string name;
  TypeId transformType;
  ChannelBlock defaults;
  ObjectModel model;
};

/* The data of a foreign object, and the Transformable, Spatial and Invalidation of it. */
struct ForeignObject {
  const ObjectTypeInfo *type = nullptr;
  double key = 0;
  OptRef<void> parent;
  uint32_t flags = 0;
  uint64_t locks = 0;
  mutable bool boundsKnown = false;
  mutable Box3d bounds;

  void read(ObjectInfo &info, ChannelBlock &channels) const
  {
    info.transformType = type->transformType;
    info.parent = parent.target();
    info.data = BlockId();
    info.flags = flags;
    info.locks = locks;
    channels = type->defaults; /* what the script leaves */
    type->model.read(key, channels);
  }
  Status writeChannels(const ChannelBlock &channels)
  {
    return type->model.writeChannels(key, channels);
  }
  Status setParentId(const BlockId &id)
  {
    parent.cell().target = id;
    return Status();
  }
  Status setFlags(uint32_t f)
  {
    flags = f;
    return Status();
  }
  Status setLocks(uint64_t l)
  {
    locks = l;
    return Status();
  }
  /* Spatial: the script's box, kept until invalidate. */
  Box3d localBounds() const
  {
    if (!boundsKnown) {
      Runtime &rt = *type->rt;
      const bool stray = rt.hasStickyError();
      bounds = type->model.localBounds(key);
      boundsKnown = stray || !rt.hasStickyError(); /* a failed call is asked again */
    }
    return bounds;
  }
  uint32_t domains() const
  {
    return 0;
  }
  void closestElements(const NearQuery &, NearSink &) const
  {
  }
  /* Invalidation. */
  void invalidate(uint32_t)
  {
    boundsKnown = false;
  }

  static lbt::Struct<ForeignObject> *defineBindings()
  {
    static lbt::Struct<ForeignObject> *st = nullptr;
    if (!st) {
      litestl::alloc::PermanentGuard guard;
      st = new lbt::Struct<ForeignObject>("coredcc::script::ForeignObject",
                                          sizeof(ForeignObject));
      BIND_STRUCT_METHOD(st, read, MARGS("info", "channels"));
      BIND_STRUCT_METHOD(st, writeChannels, MARGS("channels"));
      BIND_STRUCT_METHOD(st, setParentId, MARGS("parent"));
      BIND_STRUCT_METHOD(st, setFlags, MARGS("flags"));
      BIND_STRUCT_METHOD(st, setLocks, MARGS("locks"));
      BIND_STRUCT_METHOD(st, localBounds, MARGS());
      BIND_STRUCT_METHOD(st, domains, MARGS());
      BIND_STRUCT_METHOD(st, closestElements, MARGS("query", "sink"));
      BIND_STRUCT_METHOD(st, invalidate, MARGS("kinds"));
    }
    return st;
  }
};

/* The type's BlockProvider. Releases each key once, when its block is destroyed. */
struct ForeignObjectProvider {
  ObjectTypeInfo info;

  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    if (auto *o = static_cast<ForeignObject *>(b.clientData())) {
      v.visit(o->parent.cell());
    }
  }
  void destroy(const Datablock &b)
  {
    auto *o = static_cast<ForeignObject *>(b.clientData());
    if (!o) {
      return;
    }
    if (info.model.hasRelease()) {
      /* A failed release (the foreign host is gone at exit) is no one's error. */
      Runtime &rt = *info.rt;
      const bool stray = rt.hasStickyError();
      info.model.release(o->key);
      if (!stray && rt.hasStickyError()) {
        const Status s = rt.takeStickyError();
        fprintf(stderr, "coredcc: release of a %s failed: %s\n", info.name.c_str(),
                s.message());
      }
    }
    litestl::alloc::Delete(o);
  }
  static lbt::Struct<ForeignObjectProvider> *defineBindings()
  {
    static lbt::Struct<ForeignObjectProvider> *st = nullptr;
    if (!st) {
      litestl::alloc::PermanentGuard guard;
      st = new lbt::Struct<ForeignObjectProvider>(
          "coredcc::script::ForeignObjectProvider", sizeof(ForeignObjectProvider));
      BIND_STRUCT_METHOD(st, data, MARGS("block"));
      BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
      BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    }
    return st;
  }
};

/* At least two identifiers, with dots between them. */
bool isDotted(std::string_view s)
{
  int dots = 0;
  bool start = true;
  for (char c : s) {
    const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    const bool digit = c >= '0' && c <= '9';
    if (c == '.' ? start : !(letter || (digit && !start))) {
      return false;
    }
    start = c == '.';
    dots += start;
  }
  return dots > 0 && !start;
}

const char *kModelSuffix = "#model";
const char *kProviderSuffix = "#provider";

Status registerWith(Runtime &rt,
                    const std::string &name,
                    const std::string &transformType,
                    lf::Handle handle,
                    const string &slots)
{
  const std::string where = "object type '" + name + "': ";
  if (!detail::reservedNamespace(name, {"core"}).empty()) {
    return error(StatusCode::InvalidArgument,
                 where + "the 'core.' namespace is reserved for coredcc");
  }
  if (!isDotted(name)) {
    return error(StatusCode::InvalidArgument, where + "the name must be dotted identifiers");
  }
  const TypeId typeId = TypeId::of(name);
  BlockTypeRegistry &blocks = rt.ext<BlockTypeRegistry>();
  ApiRegistry &api = rt.ext<ApiRegistry>();
  if (blocks.find(typeId) || api.find(StructId::of(name))) {
    return error(StatusCode::AlreadyExists, where + "a block type or a struct has the name");
  }
  const TransformType *tt = rt.ext<TransformRegistry>().find(transformType);
  if (!tt) {
    return error(StatusCode::NotFound,
                 where + "there is no transform type '" + transformType + "'");
  }
  CDCC_TRY(foreignImplementable(coredcc::detail::ifaceDesc<ObjectModel>()));
  const std::vector<std::string> names = detail::splitSlots(slots);
  std::vector<const char *> present;
  for (const std::string &n : names) {
    present.push_back(n.c_str());
  }
  const std::string modelImpl = name + kModelSuffix;
  CDCC_TRY(registerForeign<ObjectModel>(
      rt,
      modelImpl,
      rt.ext<ForeignBindings>().dispatcher(),
      nullptr,
      std::span<const char *const>(present.data(), present.size())));
  const ObjectModel model = query<ObjectModel>(
      rt, TypeId::of(modelImpl), reinterpret_cast<void *>(uintptr_t(handle)));
  if (!model) {
    return error(StatusCode::Internal, where + "its model's table is gone");
  }

  /* The client is the name's first part. */
  const std::string client = name.substr(0, name.find('.'));
  Result<ClientId> cid = rt.ext<ClientRegistry>().add(client);
  if (!cid.ok()) {
    return cid.status();
  }
  const std::string providerImpl = name + kProviderSuffix;
  CDCC_TRY((registerImpl<BlockProvider, ForeignObjectProvider>(rt, providerImpl)));
  auto *provider =
      litestl::alloc::New<ForeignObjectProvider>("coredcc::script::ForeignObjectProvider");
  provider->info.rt = &rt;
  provider->info.name = name;
  provider->info.transformType = TypeId::of(transformType);
  provider->info.defaults = tt->defaults();
  provider->info.model = model;
  Result<Owned<BlockProvider>> owned = own<BlockProvider>(rt, providerImpl, provider);
  if (!owned.ok()) {
    litestl::alloc::Delete(provider);
    return owned.status();
  }

  CDCC_TRY((registerImpl<Transformable, ForeignObject>(rt, name)));
  CDCC_TRY((registerImpl<Invalidation, ForeignObject>(rt, name)));
  if (model.hasLocalBounds()) {
    CDCC_TRY((registerImpl<Spatial, ForeignObject>(rt, name)));
  }
  ApiStruct st(name);
  st.parent(StructId::of(kSceneObjectStruct));
  CDCC_TRY(api.add(std::move(st)).status());

  BlockTypeInfo info;
  info.name = name.c_str();
  info.client = *cid;
  info.dataStruct = StructId::of(name);
  info.storage = BlockStorage::Unspecified; /* the host saves them */
  return blocks.add(info, std::move(owned).value()).status();
}

const ObjectTypeInfo *foreignType(Runtime &rt, TypeId type)
{
  const BlockProvider p = rt.ext<BlockTypeRegistry>().provider(type);
  const ForeignObjectProvider *fp = p.as<ForeignObjectProvider>();
  return fp ? &fp->info : nullptr;
}

} // namespace

Status registerForeignObjectType(Context &ctx,
                                 const string &name,
                                 const string &transformType,
                                 uint32_t model,
                                 const string &slots)
{
  if (model == 0) {
    return error(StatusCode::InvalidArgument,
                 "registerForeignObjectType: no model handle");
  }
  Runtime &rt = ctx.runtime();
  Status s = rt.busyIfEvaluating("registerForeignObjectType");
  if (s.ok()) {
    s = detail::kernelGate(ctx, "registerForeignObjectType");
  }
  if (s.ok()) {
    s = registerWith(rt, name.c_str(), transformType.c_str(), model, slots);
  }
  if (s.ok()) {
    rt.ext<ForeignBindings>().keepHandle(model);
  } else {
    lf::release(model);
  }
  return s;
}

ValueResult newObject(Context &ctx, const string &type, double key, const string &name)
{
  if (Status s = detail::slotGate(ctx, "newObject", {}); !s.ok()) {
    return failed<ValueResult>(std::move(s));
  }
  Runtime &rt = ctx.runtime();
  if (Status s = rt.busyIfEvaluating("newObject"); !s.ok()) {
    return failed<ValueResult>(std::move(s));
  }
  Library *lib = ctx.library();
  if (!lib) {
    return failed<ValueResult>(
        error(StatusCode::FailedPrecondition, "newObject: the context has no library"));
  }
  const ObjectTypeInfo *info = foreignType(rt, TypeId::of(view(type)));
  if (!info) {
    return failed<ValueResult>(error(
        StatusCode::NotFound,
        std::string("newObject: '") + type.c_str() + "' isn't a script's object type"));
  }
  if (!(std::fabs(key) <= 9007199254740992.0) || std::floor(key) != key) {
    return failed<ValueResult>(
        error(StatusCode::InvalidArgument,
              "newObject: a key is a whole number within +-2^53"));
  }
  auto *o = litestl::alloc::New<ForeignObject>("coredcc::script::ForeignObject");
  o->type = info;
  o->key = key;
  Result<BlockHandle> h = lib->create(TypeId::of(view(type)), view(name), o);
  if (!h.ok()) {
    litestl::alloc::Delete(o); /* not a block: no release */
    return failed<ValueResult>(h.status());
  }
  lib->setFlag(*h, BlockFlags::Root, true);
  StableRef ref;
  ref.owner = OwnerKey::ofBlock(lib->get(*h)->id());
  ref.type = StructId::of(view(type));
  return detail::ok<ValueResult>(PropValue::ofPointer(ref));
}

FloatResult foreignObjectKey(Context &ctx, const string &object)
{
  if (Status s = detail::kernelGate(ctx, "foreignObjectKey"); !s.ok()) {
    return failed<FloatResult>(std::move(s));
  }
  Result<StableRef> ref = parseRef(ctx.runtime(), view(object));
  const Library *lib = ctx.library();
  const BlockHandle h =
      ref.ok() && lib && ref->owner.kind == OwnerKey::Kind::Block && ref->key.size() == 0
          ? lib->find(ref->owner.block)
          : BlockHandle();
  const Datablock *b = lib ? lib->get(h) : nullptr;
  if (!b || !foreignType(ctx.runtime(), b->type())) {
    return failed<FloatResult>(error(
        StatusCode::NotFound,
        std::string("foreignObjectKey: '") + object.c_str() + "' isn't a script's object"));
  }
  return detail::ok<FloatResult>(static_cast<const ForeignObject *>(b->clientData())->key);
}

} // namespace coredcc::script
