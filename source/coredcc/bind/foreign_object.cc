#include "coredcc/bind/foreign_object.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/bind/detail.h"
#include "coredcc/bind/foreign_command.h"
#include "coredcc/lib/registry.h"
#include "coredcc/scene/capabilities.h"
#include "coredcc/scene/commands.h"
#include "coredcc/scene/object.h"
#include "coredcc/scene/transform_registry.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <algorithm>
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
  /* The keys that have a block, so that each names one. */
  mutable litestl::util::Map<int64_t, int> keys;
  /* At exit every release fails the same way: only the first is reported. */
  mutable bool releaseFailed = false;
};

const ObjectTypeInfo *foreignType(Runtime &rt, TypeId type);

/* The data of a foreign object, and the Transformable, Spatial and Invalidation of it. */
struct ForeignObject {
  const ObjectTypeInfo *type = nullptr;
  /* The Library the block is in, to describe a parent to the host. */
  const Library *lib = nullptr;
  double key = 0;
  OptRef<void> parent;
  uint32_t flags = 0;
  uint64_t locks = 0;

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
  /* The host hears each change before it is kept, and may refuse it. */
  Status setParentId(const BlockId &id)
  {
    if (type->model.hasSetParent()) {
      std::string text;
      double parentKey = std::nan("");
      const BlockHandle h = id.isNull() ? BlockHandle() : lib->find(id);
      if (const Datablock *b = lib->get(h)) {
        text = formatRef(*type->rt, *coredcc::detail::pointerTo(*lib, h).tryPointer());
        if (foreignType(*type->rt, b->type()) && b->clientData()) {
          parentKey = static_cast<const ForeignObject *>(b->clientData())->key;
        }
      }
      CDCC_TRY(type->model.setParent(key, litestl::util::string(text.c_str()), parentKey));
    }
    parent.cell().target = id;
    return Status();
  }
  Status setFlags(uint32_t f)
  {
    if (type->model.hasSetFlags()) {
      CDCC_TRY(type->model.setFlags(key, f));
    }
    flags = f;
    return Status();
  }
  Status setLocks(uint64_t l)
  {
    if (type->model.hasSetLocks()) {
      CDCC_TRY(type->model.setLocks(key, double(l)));
    }
    locks = l;
    return Status();
  }
  /* Spatial: the script's box. The scene evaluator keeps it, because of Invalidation. */
  Box3d localBounds() const
  {
    return type->model.localBounds(key);
  }
  uint32_t domains() const
  {
    return 0;
  }
  void closestElements(const NearQuery &, NearSink &) const
  {
  }
  /* Invalidation: nothing is kept here. Implementing it tells the evaluator to keep the
   * box until a notify of the block's positions or topology. */
  void invalidate(uint32_t)
  {
  }
  /* RenderGeometry: the script's. One struct serves every script type, so `changes` is
   * always there, and says all for a type whose script has none. */
  double version() const
  {
    return type->model.geometryVersion(key);
  }
  Status fill(GeometrySink &sink) const
  {
    return type->model.geometryFill(key, sink);
  }
  void changes(double since, GeometryChangeSink &sink) const
  {
    if (type->model.hasGeometryChanges()) {
      type->model.geometryChanges(key, since, sink);
    } else {
      sink.all();
    }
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
      BIND_STRUCT_METHOD(st, version, MARGS());
      BIND_STRUCT_METHOD(st, fill, MARGS("sink"));
      BIND_STRUCT_METHOD(st, changes, MARGS("since", "sink"));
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
    info.keys.remove(int64_t(o->key));
    if (info.model.hasRelease()) {
      /* A failed release (the foreign host is gone at exit) is no one's error. */
      Runtime &rt = *info.rt;
      const bool stray = rt.hasStickyError();
      info.model.release(o->key);
      if (!stray && rt.hasStickyError()) {
        const Status s = rt.takeStickyError();
        if (!std::exchange(info.releaseFailed, true)) {
          fprintf(stderr, "coredcc: release of a %s failed (later ones aren't reported): %s\n",
                  info.name.c_str(), s.message());
        }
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

constexpr const char *kModelSuffix = "#model";
constexpr const char *kProviderSuffix = "#provider";

/* Everything that can refuse is checked or done before anything of the type's is
 * registered; what can fail after that is an internal error. */
Status registerWith(Runtime &rt,
                    const std::string &name,
                    const std::string &transformType,
                    lf::Handle handle,
                    const string &slots)
{
  const std::string where = "registerForeignObjectType: object type '" + name + "': ";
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
  const std::string modelImpl = name + kModelSuffix;
  const std::string providerImpl = name + kProviderSuffix;
  for (const std::string &impl : {name, modelImpl, providerImpl}) {
    if (rt.ifaces().cachedImplDesc(TypeId::of(impl)) ||
        rt.ifaces().find(TypeId::of(impl), InterfaceId::of(ObjectModel::ifaceName)))
    {
      return error(StatusCode::AlreadyExists,
                   where + "interfaces are registered for '" + impl + "' already");
    }
  }
  const TransformType *tt = rt.ext<TransformRegistry>().find(transformType);
  if (!tt) {
    return error(StatusCode::NotFound,
                 where + "there is no transform type '" + transformType + "'");
  }
  if (Status s = foreignImplementable(coredcc::detail::ifaceDesc<ObjectModel>()); !s.ok()) {
    return error(s.code(), where + s.message());
  }
  const std::vector<std::string> names = detail::splitSlots(slots);
  const auto has = [&names](const char *slot) {
    return std::find(names.begin(), names.end(), slot) != names.end();
  };
  if (has("geometryVersion") != has("geometryFill") ||
      (has("geometryChanges") && !has("geometryFill")))
  {
    return error(StatusCode::InvalidArgument,
                 where + "geometryVersion and geometryFill come together, and "
                         "geometryChanges only with them");
  }
  /* The client is the name's first part. Registering it again is harmless, so it is the
   * one thing a later refusal (the slots) leaves. */
  const std::string client = name.substr(0, name.find('.'));
  Result<ClientId> cid = rt.ext<ClientRegistry>().add(client);
  if (!cid.ok()) {
    return error(cid.status().code(), where + cid.status().message());
  }
  std::vector<const char *> present;
  for (const std::string &n : names) {
    present.push_back(n.c_str());
  }
  if (Status s = registerForeign<ObjectModel>(
          rt,
          modelImpl,
          rt.ext<ForeignBindings>().dispatcher(),
          nullptr,
          std::span<const char *const>(present.data(), present.size()));
      !s.ok())
  {
    return error(s.code(), where + s.message());
  }
  const ObjectModel model = query<ObjectModel>(
      rt, TypeId::of(modelImpl), reinterpret_cast<void *>(uintptr_t(handle)));
  if (!model) {
    return error(StatusCode::Internal, where + "its model's table is gone");
  }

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
  declareParentReported(rt, TypeId::of(name)); /* `parent`, in forEachRef */
  CDCC_TRY((registerImpl<Invalidation, ForeignObject>(rt, name)));
  if (model.hasLocalBounds()) {
    CDCC_TRY((registerImpl<Spatial, ForeignObject>(rt, name)));
  }
  if (model.hasGeometry()) {
    CDCC_TRY((registerImpl<RenderGeometry, ForeignObject>(rt, name)));
  }
  ApiStruct st(name);
  st.parent(StructId::of(kSceneObjectStruct));
  CDCC_TRY(api.add(std::move(st)).status());

  BlockTypeInfo info;
  info.name = name.c_str();
  info.client = *cid;
  info.dataStruct = StructId::of(name);
  info.storage = BlockStorage::Unspecified; /* the host saves them */
  info.askOnEpoch = true; /* script-hosts.md promises bounds are asked again then */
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

ValueResult
newForeignObject(Context &ctx, const string &type, double key, const string &name)
{
  if (Status s = detail::slotGate(ctx, "newForeignObject", {}); !s.ok()) {
    return failed<ValueResult>(std::move(s));
  }
  Runtime &rt = ctx.runtime();
  if (Status s = rt.busyIfEvaluating("newForeignObject"); !s.ok()) {
    return failed<ValueResult>(std::move(s));
  }
  Library *lib = ctx.library();
  if (!lib) {
    return failed<ValueResult>(error(StatusCode::FailedPrecondition,
                                     "newForeignObject: the context has no library"));
  }
  const ObjectTypeInfo *info = foreignType(rt, TypeId::of(view(type)));
  if (!info) {
    return failed<ValueResult>(error(StatusCode::NotFound,
                                     std::string("newForeignObject: '") + type.c_str() +
                                         "' isn't a script's object type"));
  }
  if (!(std::fabs(key) <= 9007199254740992.0) || std::floor(key) != key) {
    return failed<ValueResult>(
        error(StatusCode::InvalidArgument,
              "newForeignObject: a key is a whole number within +-2^53"));
  }
  if (info->keys.contains(int64_t(key))) {
    return failed<ValueResult>(error(StatusCode::AlreadyExists,
                                     "newForeignObject: a " + info->name +
                                         " with the key " + std::to_string(int64_t(key)) +
                                         " exists (keys are unique per type and Runtime)"));
  }
  auto *o = litestl::alloc::New<ForeignObject>("coredcc::script::ForeignObject");
  o->type = info;
  o->lib = lib;
  o->key = key;
  Result<BlockHandle> h = lib->create(TypeId::of(view(type)), view(name), o);
  if (!h.ok()) {
    litestl::alloc::Delete(o); /* not a block: no release */
    return failed<ValueResult>(h.status());
  }
  info->keys.add(int64_t(key), 1);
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
