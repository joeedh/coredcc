#include "coredcc/bind/foreign_object.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/bytes.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/base/kit.h"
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

const litestl::binding::types::Struct<coredcc::ObjectBytesSink> *
coredcc::ObjectBytesSink::defineBindings()
{
  namespace lbt = litestl::binding::types;
  static lbt::Struct<ObjectBytesSink> *st = nullptr;
  if (!st) {
    litestl::alloc::PermanentGuard guard;
    st = new lbt::Struct<ObjectBytesSink>("coredcc::ObjectBytesSink", sizeof(ObjectBytesSink));
  }
  return st;
}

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
  uint32_t version = 1; /* what `save` writes */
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
  /* RenderGeometry: the script's. One struct serves every script type, so `changes` and
   * `materialNames` are always there. Where the script doesn't have them, `changes` says
   * all, and `materialNames` gives no names, which is the same as no slot. */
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
  void materialNames(MaterialNames &out) const
  {
    if (type->model.hasGeometryMaterialNames()) {
      type->model.geometryMaterialNames(key, out);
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
      BIND_STRUCT_METHOD(st, materialNames, MARGS("out"));
    }
    return st;
  }
};

/* The layout of coredcc's part of a saved object's payload, before the script's bytes. */
constexpr uint32_t kSavedLayout = 1;

/* The type's BlockProvider. Releases each key once, when its block is destroyed. With
 * `Saves`, the model has `save` and `load`, and the type is saved with the library. */
template <bool Saves> struct ObjectProviderOf {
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
    release(o->key);
    litestl::alloc::Delete(o);
  }
  /* Parent, flags, locks and channels, then the script's bytes (the header's "Files"). */
  Status serialize(const Datablock &b, BlockWriter &out) const
  {
    const auto *o = static_cast<const ForeignObject *>(b.clientData());
    if (!o) {
      return refusal("an object without data");
    }
    ObjectBytesSink sink;
    ChannelBlock channels;
    CDCC_TRY(saved(o->key, sink, channels));
    BytesWriter &w = out.bytes();
    w.u32(kSavedLayout);
    out.ref(o->parent.cell());
    w.u32(o->flags);
    w.u64(o->locks);
    w.u32(uint32_t(channels.size()));
    for (int i = 0; i < channels.size(); i++) {
      w.f64(channels.get(i));
    }
    w.blob(std::span<const uint8_t>(sink.bytes.data(), sink.bytes.size()));
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    BytesReader &r = in.bytes();
    if (r.u32() != kSavedLayout) {
      return refusal("a payload of another layout");
    }
    auto *o = litestl::alloc::New<ForeignObject>("coredcc::script::ForeignObject");
    o->type = &info;
    o->lib = &in.library();
    in.ref(o->parent.cell());
    o->flags = r.u32();
    o->locks = r.u64();
    ChannelBlock channels = info.defaults;
    const uint32_t n = r.u32();
    for (uint32_t i = 0; i < n; i++) {
      const double v = r.f64();
      if (int(i) < channels.size()) {
        channels.set(int(i), v);
      }
    }
    const std::span<const uint8_t> blob = r.blob();
    Status s = in.finished();
    if (s.ok() && int(n) != channels.size()) {
      s = refusal("its transform type has " + std::to_string(channels.size()) +
                  " channels, and the file " + std::to_string(n));
    }
    if (s.ok()) {
      s = made(blob, in.version(), channels, *o);
    }
    if (!s.ok()) {
      litestl::alloc::Delete(o);
      return s;
    }
    in.setData(o);
    return Status();
  }
  /* load(save(key)): a new object of the host's, with a key of its own. */
  Status duplicate(const Datablock &src, BlockCopy &out)
  {
    const auto *from = static_cast<const ForeignObject *>(src.clientData());
    if (!from) {
      return refusal("an object without data");
    }
    ObjectBytesSink sink;
    ChannelBlock channels;
    CDCC_TRY(saved(from->key, sink, channels));
    auto *o = litestl::alloc::New<ForeignObject>("coredcc::script::ForeignObject", *from);
    const Status s = made(std::span<const uint8_t>(sink.bytes.data(), sink.bytes.size()),
                          info.version,
                          channels,
                          *o);
    if (!s.ok()) {
      litestl::alloc::Delete(o);
      return s;
    }
    out.setData(o);
    return Status();
  }

  static lbt::Struct<ObjectProviderOf> *defineBindings()
  {
    static lbt::Struct<ObjectProviderOf> *st = nullptr;
    if (!st) {
      litestl::alloc::PermanentGuard guard;
      st = new lbt::Struct<ObjectProviderOf>(Saves ? "coredcc::script::SavedObjectProvider"
                                                   : "coredcc::script::ForeignObjectProvider",
                                             sizeof(ObjectProviderOf));
      BIND_STRUCT_METHOD(st, data, MARGS("block"));
      BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
      BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
      if constexpr (Saves) {
        BIND_STRUCT_METHOD(st, serialize, MARGS("block", "out"));
        BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
        BIND_STRUCT_METHOD(st, duplicate, MARGS("src", "out"));
      }
    }
    return st;
  }

private:
  Status refusal(const std::string &what) const
  {
    return Status::error(StatusCode::FailedPrecondition, (info.name + ": " + what).c_str());
  }
  /* The model's slot left a sticky error (a throw), which is this call's. */
  Status slotError(bool stray, const char *slot) const
  {
    Runtime &rt = *info.rt;
    if (stray || !rt.hasStickyError()) {
      return Status();
    }
    const Status s = rt.takeStickyError();
    return Status::error(s.code(), (info.name + ": " + slot + ": " + s.message()).c_str());
  }
  /* The object's bytes and channels. */
  Status saved(double key, ObjectBytesSink &sink, ChannelBlock &channels) const
  {
    if (Status s = info.model.save(key, sink); !s.ok()) {
      return Status::error(s.code(), (info.name + ": save: " + s.message()).c_str());
    }
    const bool stray = info.rt->hasStickyError();
    channels = info.defaults;
    info.model.read(key, channels);
    return slotError(stray, "read");
  }
  /* `load`, then its key checked and kept and the channels written: `o`'s key on success.
   * A new key whose channels are refused is released, so the host drops what it made; a
   * key another object has is not, since that would drop the other object. */
  Status made(std::span<const uint8_t> bytes, uint32_t version, const ChannelBlock &channels,
              ForeignObject &o)
  {
    const bool stray = info.rt->hasStickyError();
    litestl::util::Vector<uint8_t> copy;
    copy.resize(int(bytes.size()));
    std::copy(bytes.begin(), bytes.end(), copy.data());
    const double key = info.model.load(script::ScriptBytes(std::move(copy)), version);
    CDCC_TRY(slotError(stray, "load"));
    if (!(std::fabs(key) <= 9007199254740992.0) || std::floor(key) != key) {
      return refusal("load returned a key that isn't a whole number within +-2^53");
    }
    if (info.keys.contains(int64_t(key))) {
      return refusal("load returned the key " + std::to_string(int64_t(key)) +
                     ", which an object has");
    }
    if (Status s = info.model.writeChannels(key, channels); !s.ok()) {
      release(key);
      return Status::error(s.code(), (info.name + ": writeChannels: " + s.message()).c_str());
    }
    info.keys.add(int64_t(key), 1);
    o.key = key;
    return Status();
  }
  void release(double key)
  {
    if (!info.model.hasRelease()) {
      return;
    }
    /* A failed release (the foreign host is gone at exit) is no one's error. */
    Runtime &rt = *info.rt;
    const bool stray = rt.hasStickyError();
    info.model.release(key);
    if (!stray && rt.hasStickyError()) {
      const Status s = rt.takeStickyError();
      if (!std::exchange(info.releaseFailed, true)) {
        fprintf(stderr, "coredcc: release of a %s failed (later ones aren't reported): %s\n",
                info.name.c_str(), s.message());
      }
    }
  }
};

using ForeignObjectProvider = ObjectProviderOf<false>;
using SavedObjectProvider = ObjectProviderOf<true>;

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
template <class Provider>
Status registerProvider(Runtime &rt,
                        const std::string &providerImpl,
                        ObjectTypeInfo info,
                        Owned<BlockProvider> &out)
{
  CDCC_TRY((registerImpl<BlockProvider, Provider>(rt, providerImpl)));
  auto *provider = litestl::alloc::New<Provider>("coredcc::script::ObjectProvider");
  provider->info = std::move(info);
  Result<Owned<BlockProvider>> owned = own<BlockProvider>(rt, providerImpl, provider);
  if (!owned.ok()) {
    litestl::alloc::Delete(provider);
    return owned.status();
  }
  out = std::move(owned).value();
  return Status();
}

Status registerWith(Runtime &rt,
                    const std::string &name,
                    const std::string &transformType,
                    lf::Handle handle,
                    const string &slots,
                    uint32_t version)
{
  const std::string where = "registerForeignObjectType: object type '" + name + "': ";
  if (!detail::reservedNamespace(name, {"core"}).empty()) {
    return error(StatusCode::InvalidArgument,
                 where + "the 'core.' namespace is reserved for coredcc");
  }
  if (!isDotted(name)) {
    return error(StatusCode::InvalidArgument, where + "the name must be dotted identifiers");
  }
  /* Strict kits: refused here, before the client, the model and the struct, so a refusal
   * outside a kit leaves nothing that the same registration in a kit would trip on (G30). */
  for (std::string_view registry : {ApiRegistry::kExtName, BlockTypeRegistry::kExtName}) {
    if (Status s = rt.kits().checkOwner(registry, name); !s.ok()) {
      return error(s.code(), where + s.message());
    }
  }
  if (version == 0) {
    return error(StatusCode::InvalidArgument, where + "a version is 1 or more");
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
  const bool extra = has("geometryChanges") || has("geometryMaterialNames");
  if (has("geometryVersion") != has("geometryFill") || (extra && !has("geometryFill"))) {
    return error(StatusCode::InvalidArgument,
                 where + "geometryVersion and geometryFill come together, and "
                         "geometryChanges and geometryMaterialNames only with them");
  }
  if (has("save") != has("load")) {
    return error(StatusCode::InvalidArgument, where + "save and load come together");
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

  ObjectTypeInfo typeInfo;
  typeInfo.rt = &rt;
  typeInfo.name = name;
  typeInfo.transformType = TypeId::of(transformType);
  typeInfo.defaults = tt->defaults();
  typeInfo.model = model;
  typeInfo.version = version;
  const bool saves = model.hasSave();
  Owned<BlockProvider> owned;
  CDCC_TRY(saves ? registerProvider<SavedObjectProvider>(rt, providerImpl, std::move(typeInfo),
                                                         owned)
                 : registerProvider<ForeignObjectProvider>(rt, providerImpl, std::move(typeInfo),
                                                           owned));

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
  info.askOnEpoch = true; /* script-hosts.md promises bounds are asked again then */
  if (saves) {
    info.storage = BlockStorage::Payload;
    info.payloadVersion = version;
  } else {
    info.storage = BlockStorage::Unspecified; /* the host saves them */
    info.saveHint = "its spec has no save and load";
  }
  return blocks.add(info, std::move(owned)).status();
}

const ObjectTypeInfo *foreignType(Runtime &rt, TypeId type)
{
  const BlockProvider p = rt.ext<BlockTypeRegistry>().provider(type);
  if (const ForeignObjectProvider *fp = p.as<ForeignObjectProvider>()) {
    return &fp->info;
  }
  const SavedObjectProvider *sp = p.as<SavedObjectProvider>();
  return sp ? &sp->info : nullptr;
}

} // namespace

Status objectBytesWrite(ObjectBytesSink &sink, std::span<const uint8_t> bytes)
{
  constexpr size_t kMax = size_t(1) << 30;
  if (bytes.size() > kMax - size_t(sink.bytes.size())) {
    return error(StatusCode::OutOfRange, "objectBytesWrite: an object's bytes are at most 1 GiB");
  }
  const int at = int(sink.bytes.size());
  sink.bytes.resize(at + int(bytes.size()));
  std::copy(bytes.begin(), bytes.end(), sink.bytes.data() + at);
  return Status();
}

Status registerForeignObjectType(Context &ctx,
                                 const string &name,
                                 const string &transformType,
                                 uint32_t model,
                                 const string &slots,
                                 uint32_t version)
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
    s = registerWith(rt, name.c_str(), transformType.c_str(), model, slots, version);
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
