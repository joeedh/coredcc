/* coredcc.Object's payload, fields of a schema with a layout per transform type
 * (docs/plans/2026-12-12-object-schema.md), against the stand-in that A5's F5 measured
 * before the move. Not a test: run it on an idle machine, with the tool, which builds it
 * first.
 *
 *   node tools/bench.mjs objects [-- [--count N] [--reps R] [--seed S]]
 *
 * Two libraries of N objects with the same ids, names, channels and parents: one of real
 * coredcc.Object blocks (scene/object_io.cc), and one of a stand-in type whose provider
 * writes the same fields through a FieldView and one layout (plan A5's "F5 results").
 *
 * For each: the file's bytes as stored and raw, a payload's mean, the save and the load
 * (median and best of R), the litestl heap a loaded block holds, and one block's snapshot. */

#include "coredcc/api/context.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/base/runtime.h"
#include "coredcc/command/block_snapshot.h"
#include "coredcc/command/snapshot_store.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/field_layout.h"
#include "coredcc/lib/io/format.h"
#include "coredcc/lib/io/library_io.h"
#include "coredcc/lib/io/load.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/payload_access.h"
#include "coredcc/lib/registry.h"
#include "coredcc/scene/builtins.h"
#include "coredcc/scene/channel_io.h"
#include "coredcc/scene/object.h"
#include "coredcc/scene/object_layouts.h"
#include "coredcc/scene/transform_registry.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace coredcc;
using litestl::util::Vector;
namespace lbt = litestl::binding::types;

namespace {

void must(const Status &s, const char *what)
{
  if (!s.ok()) {
    fprintf(stderr, "%s failed: %s\n", what, s.message());
    exit(1);
  }
}

template <class Fn> double timeOf(Fn &&fn)
{
  const auto from = std::chrono::steady_clock::now();
  fn();
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from)
      .count();
}

struct SplitMix64 {
  uint64_t state;
  uint64_t next()
  {
    state += 0x9E3779B97F4A7C15ull;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  double uniform(double lo, double hi)
  {
    return lo + (hi - lo) * double(next() >> 11) * (1.0 / 9007199254740992.0);
  }
};

constexpr const char *kStandIn = "bench.ObjectFields";
/** The object's own fields, before the channels: Object::write's names. */
constexpr int kOwn = 6;
enum : int { kTypeField, kVersionField, kFlagsField, kLocksField, kParentField, kDataField };

/** The defs a layout for transform type `type` has. */
Vector<PropertyDef> standInDefs(const TransformType &type)
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::stringProp("transformType"));
  d.append(PropertyDef::intProp("transformVersion"));
  d.append(PropertyDef::intProp("flags"));
  d.append(PropertyDef::stringProp("locks"));
  d.append(PropertyDef::pointerProp("parent", StructId::of(kSceneObjectStruct))
               .access(PropAccess::Optional));
  d.append(PropertyDef::pointerProp("data", StructId::of(kObjectDataStruct))
               .access(PropAccess::Optional));
  for (const PropertyDef &def : type.channelDefs()) {
    d.append(def);
  }
  return d;
}

/** The stand-in's data: an Object's members that a file holds, as C++ members. */
struct PlainObject {
  litestl::util::string type;
  int64_t version = 0;
  int64_t flags = 0;
  litestl::util::string locks;
  RefCell parent{RefKind::OptStrong};
  RefCell data{RefKind::OptStrong};
  ChannelBlock channels;
  uint32_t set = 0;
  UnreadFields unread;
};

/** A PlainObject's fields, in standInDefs' order. */
class PlainView final : public FieldView {
public:
  PlainView(PlainObject &o, const TransformType &type) : o_(o), type_(type)
  {
    if (o_.channels.size() != type.channelCount()) {
      o_.channels = type.defaults();
    }
  }
  int count() const override
  {
    return kOwn + int(type_.channelDefs().size());
  }
  bool isSet(int i) const override
  {
    return i >= kOwn || (o_.set >> i & 1);
  }
  PropValue stored(int i) const override
  {
    switch (i) {
    case kTypeField:
      return PropValue::ofString(o_.type.c_str());
    case kVersionField:
      return PropValue::ofInt(o_.version);
    case kFlagsField:
      return PropValue::ofInt(o_.flags);
    case kLocksField:
      return PropValue::ofString(o_.locks.c_str());
    case kParentField:
    case kDataField: {
      const RefCell &c = i == kParentField ? o_.parent : o_.data;
      if (c.isNull()) {
        return PropValue();
      }
      StableRef ref;
      ref.owner = OwnerKey::ofBlock(c.target);
      ref.type = StructId::of(i == kParentField ? kSceneObjectStruct : kObjectDataStruct);
      return PropValue::ofPointer(std::move(ref));
    }
    default:
      return detail::decodeChannels(type_.channelDefs()[i - kOwn], first(i), o_.channels);
    }
  }
  std::span<const RefCell> cells(int i) const override
  {
    const RefCell *c = i == kParentField ? &o_.parent : i == kDataField ? &o_.data : nullptr;
    return c && !c->isNull() ? std::span<const RefCell>(c, 1) : std::span<const RefCell>();
  }
  bool set(int i, const PropValue &v) override
  {
    switch (i) {
    case kTypeField:
      o_.type = *v.tryString();
      break;
    case kVersionField:
      o_.version = *v.tryInt();
      break;
    case kFlagsField:
      o_.flags = *v.tryInt();
      break;
    case kLocksField:
      o_.locks = *v.tryString();
      break;
    case kParentField:
    case kDataField:
      (i == kParentField ? o_.parent : o_.data).target =
          v.tryPointer() ? v.tryPointer()->owner.block : BlockId();
      break;
    default:
      detail::encodeChannels(v, first(i), o_.channels);
      return true;
    }
    o_.set |= 1u << i;
    return true;
  }
  void unset(int i) override
  {
    if (i == kParentField || i == kDataField) {
      (i == kParentField ? o_.parent : o_.data).target = BlockId();
    }
    o_.set &= ~(1u << i);
  }

private:
  /* The first channel of channel field i. */
  int32_t first(int i) const
  {
    int32_t at = 0;
    for (int k = kOwn; k < i; k++) {
      at += detail::channelsOf(type_.channelDefs()[k - kOwn].kind());
    }
    return at;
  }
  PlainObject &o_;
  const TransformType &type_;
};

struct StandInProvider {
  FieldLayout layout; /* the TRS type's; one per transform type in a real move */
  const TransformType *type = nullptr;

  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    PlainObject *o = static_cast<PlainObject *>(b.clientData());
    v.visit(o->parent);
    v.visit(o->data);
    o->unread.forEachCell([&v](RefCell &c) { v.visit(c); });
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<PlainObject *>(b.clientData()));
  }
  Status serialize(const Datablock &b, BlockWriter &out) const
  {
    PlainObject *o = static_cast<PlainObject *>(b.clientData());
    out.fields(layout, PlainView(*o, *type), o->unread);
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    PlainObject *o = litestl::alloc::New<PlainObject>("bench PlainObject");
    in.setData(o);
    PlainView view(*o, *type);
    in.fields(layout, view, o->unread);
    return Status();
  }
  Status assign(const Datablock &b, BlockReader &in)
  {
    PlainObject fresh;
    PlainView view(fresh, *type);
    in.fields(layout, view, fresh.unread);
    CDCC_TRY(in.finished());
    *static_cast<PlainObject *>(b.clientData()) = std::move(fresh);
    return Status();
  }
  static lbt::Struct<StandInProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<StandInProvider>("bench::StandInProvider",
                                                sizeof(StandInProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, assign, MARGS("block", "in"));
    return st;
  }
};

TypeId addStandInType(Runtime &rt, const TransformType &trs)
{
  must(rt.ext<ApiRegistry>().add(ApiStruct(kStandIn)).status(), "ApiRegistry::add");
  const std::string impl = std::string(kStandIn) + "#provider";
  must((registerImpl<BlockProvider, StandInProvider>(rt, impl)), "registerImpl");
  StandInProvider *p = litestl::alloc::New<StandInProvider>("bench provider");
  Result<FieldLayout> layout = FieldLayout::make(rt, kObjectType, standInDefs(trs));
  must(layout.status(), "FieldLayout::make");
  p->layout = std::move(layout).value();
  p->type = &trs;
  Result<Owned<BlockProvider>> owned = own<BlockProvider>(rt, impl, p);
  must(owned.status(), "own");
  BlockTypeInfo info;
  info.name = kStandIn;
  info.client = ClientId::of(kCoredccClient);
  info.dataStruct = StructId::of(kStandIn);
  info.payloadVersion = 2;
  must(rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).status(),
       "BlockTypeRegistry::add");
  return TypeId::of(kStandIn);
}

/* Real objects like those of `src`, each with one value no channel takes, as a file of
 * another build leaves it: `note`, or with `own`, a name of its own, which gives each
 * object a schema of its own. Read from payloads made with the stand-in's view. */
void addUnread(Runtime &rt,
               const TransformType &trs,
               Library &from,
               const std::vector<BlockHandle> &src,
               size_t n,
               bool own,
               Library &to,
               std::vector<BlockHandle> &out)
{
  Result<FieldLayout> layout =
      FieldLayout::make(rt, detail::objectRecordName(kTrsTransform, trs.version()), standInDefs(trs));
  must(layout.status(), "FieldLayout::make");
  for (size_t i = 0; i < n; i++) {
    const Datablock &b = *from.get(src[i]);
    const Object &o = *static_cast<const Object *>(b.clientData());
    PlainObject p;
    p.type = o.transformType();
    p.version = int64_t(trs.version());
    p.set = 1u << kTypeField | (p.version ? 1u << kVersionField : 0u);
    p.channels = o.channels;
    if (!o.parent.target().isNull()) {
      p.parent.target = o.parent.target();
      p.set |= 1u << kParentField;
    }
    BlockEntry e;
    e.name = own ? ("n" + std::to_string(i)).c_str() : "note";
    e.value = PropValue::ofFloat(double(i));
    Result<UnreadFields> unread = UnreadFields().withPlain(std::span<const BlockEntry>(&e, 1));
    must(unread.status(), "withPlain");
    BlockWriter w(from);
    w.fields(*layout, PlainView(p, trs), *unread);
    Result<BlockPayload> payload = detail::PayloadAccess::take(w, 2);
    must(payload.status(), "a payload");
    Result<BlockHandle> h = to.createWithId(TypeId::of(kObjectType), b.id(), b.name().c_str(), nullptr);
    must(h.status(), "createWithId");
    must(readPayload(to, *h, *payload), "readPayload");
    if (static_cast<const Object *>(to.get(*h)->clientData())->unread().size() != 1) {
      fprintf(stderr, "an object without its value\n");
      exit(1);
    }
    to.setFlag(*h, BlockFlags::Root, true);
    out.push_back(*h);
  }
  to.noteRefsChanged();
}

/* ---- the file, taken apart ---- */

uint64_t le(const uint8_t *p, int n)
{
  uint64_t v = 0;
  for (int i = n - 1; i >= 0; i--) {
    v = v << 8 | p[i];
  }
  return v;
}

struct FileParts {
  uint64_t stored = 0, raw = 0, schemaStored = 0, schemaRaw = 0;
  uint64_t blockStored = 0, blockRaw = 0, blobStored = 0, blobRaw = 0;
};

FileParts partsOf(const Vector<uint8_t> &file)
{
  using namespace detail::libio;
  FileParts f;
  const uint8_t *p = file.data();
  f.stored = uint64_t(file.size());
  const uint32_t chunks = uint32_t(le(p + 24, 4));
  size_t at = kHeaderBytes;
  f.raw = kHeaderBytes + 8;
  for (uint32_t c = 0; c < chunks; c++) {
    const uint32_t tag = uint32_t(le(p + at, 4));
    const uint64_t raw = le(p + at + 8, 8), stored = le(p + at + 16, 8);
    const uint8_t *body = p + at + 24;
    f.raw += 24 + (tag == kTagData ? 0 : raw);
    if (tag == kTagSchemas) {
      f.schemaStored = stored;
      f.schemaRaw = raw;
    } else if (tag == kTagBlocks) {
      f.blockStored = stored;
      f.blockRaw = raw;
    } else if (tag == kTagData) {
      const uint64_t blobs = le(body, 4);
      f.raw += 4;
      size_t b = 4;
      for (uint64_t i = 0; i < blobs; i++) {
        const uint64_t bRaw = le(body + b + 1, 8), bStored = le(body + b + 9, 8);
        f.blobRaw += bRaw;
        f.blobStored += bStored;
        f.raw += kBlobBytes + bRaw;
        b += kBlobBytes + size_t(bStored);
      }
    }
    at += 24 + size_t(stored);
  }
  return f;
}

double median(std::vector<double> v)
{
  std::sort(v.begin(), v.end());
  const size_t n = v.size();
  return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

void timeLine(const char *what, const std::vector<double> &ms)
{
  printf("  %-46s median %9.2f ms  best %9.2f ms\n",
         what,
         median(ms),
         *std::min_element(ms.begin(), ms.end()));
}

void bytesLine(const char *what, double bytes)
{
  printf("  %-46s %12.0f bytes\n", what, bytes);
}

/* One library's measurements. `handles` are its blocks, in the same order in both. */
void measure(const char *title,
             Runtime &rt,
             Library &lib,
             const std::vector<BlockHandle> &handles,
             int reps)
{
  const size_t count = handles.size();
  printf("\n%s, %zu blocks\n", title, count);
  std::vector<double> saves;
  Vector<uint8_t> file;
  SaveReport report;
  for (int k = 0; k < reps; k++) {
    Result<Vector<uint8_t>> bytes = Vector<uint8_t>();
    saves.push_back(timeOf([&] { bytes = saveLibrary(lib, &report); }));
    must(bytes.status(), "saveLibrary");
    file = std::move(bytes).value();
  }
  if (report.issues.total != 0 || report.blocks != int64_t(count)) {
    fprintf(stderr, "the save had issues, or left blocks out\n");
    exit(1);
  }
  const FileParts f = partsOf(file);
  printf(" the file\n");
  bytesLine("as stored", double(f.stored));
  bytesLine("with nothing compressed", double(f.raw));
  bytesLine("  SCHM chunk, stored", double(f.schemaStored));
  bytesLine("  SCHM chunk, raw", double(f.schemaRaw));
  bytesLine("  BLCK chunk, stored", double(f.blockStored));
  bytesLine("  BLCK chunk, raw", double(f.blockRaw));
  bytesLine("  DATA blobs, stored", double(f.blobStored));
  bytesLine("  DATA blobs, raw", double(f.blobRaw));
  bytesLine("one payload, mean, raw", double(f.blobRaw) / double(count));

  std::vector<double> loads;
  LoadOptions options;
  options.limits.maxBytes = std::max<uint64_t>(options.limits.maxBytes, report.loadBytes * 2);
  size_t held = 0;
  for (int k = 0; k < reps; k++) {
    Library loaded(&rt);
    const size_t before = litestl::alloc::getMemorySize();
    Result<LoadReport> lr = LoadReport();
    loads.push_back(timeOf([&] {
      lr = detail::loadLibrary(loaded, {file.data(), size_t(file.size())}, options);
    }));
    must(lr.status(), "loadLibrary");
    held = litestl::alloc::getMemorySize() - before;
    if (lr->issues.total != 0 || loaded.size() != int(count) || lr->missingType != 0) {
      fprintf(stderr, "the load had issues, or lost blocks\n");
      exit(1);
    }
  }
  printf(" times (%d runs)\n", reps);
  timeLine("saveLibrary", saves);
  timeLine("loadLibrary, into a new library", loads);
  printf(" memory\n");
  bytesLine("litestl heap a loaded block holds", double(held) / double(count));

  Context ctx(&rt, &lib, PointerRef());
  BlockSnapshot one;
  must(one.willChange(ctx, handles[count / 2]), "willChange");
  SnapshotStore store(rt.secretKey());
  const size_t n = std::min<size_t>(count, 1000);
  uint64_t chunkBytes = 0;
  for (size_t i = 0; i < n; i++) {
    Result<BlockPayload> p = writePayload(lib, handles[i]);
    must(p.status(), "writePayload");
    Result<ChunkKey> key = store.put({p->bytes.data(), size_t(p->bytes.size())});
    must(key.status(), "SnapshotStore::put");
    chunkBytes += store.sizeOf(*key);
  }
  printf(" an undo snapshot of one block (command/block_snapshot.h)\n");
  bytesLine("BlockSnapshot::byteSize", double(one.byteSize()));
  bytesLine("  its chunk: SnapshotStore::sizeOf, mean", double(chunkBytes) / double(n));
  one.discard();
}

} // namespace

int main(int argc, char **argv)
{
  size_t count = 100000;
  int reps = 7;
  uint64_t seed = 20261211;
  for (int i = 1; i + 1 < argc; i++) {
    if (strcmp(argv[i], "--count") == 0) {
      count = size_t(atoll(argv[i + 1]));
    } else if (strcmp(argv[i], "--reps") == 0) {
      reps = atoi(argv[i + 1]);
    } else if (strcmp(argv[i], "--seed") == 0) {
      seed = uint64_t(atoll(argv[i + 1]));
    }
  }
  count = std::max<size_t>(count, 2);
  reps = std::max(reps, 1);
  printf("bench_objects: %zu objects, %d runs, seed %llu, %zu-bit\n",
         count,
         reps,
         (unsigned long long)seed,
         sizeof(void *) * 8);

  Runtime rt;
  must(registerSceneTypes(rt), "registerSceneTypes");
  const TransformType *trs = rt.ext<TransformRegistry>().find(std::string_view(kTrsTransform));
  if (!trs) {
    fprintf(stderr, "no TRS transform type\n");
    return 1;
  }
  const TypeId standIn = addStandInType(rt, *trs);

  /* Chains of four, as bench_scene makes them, with random channels; no data blocks. */
  Library objects(&rt), fields(&rt);
  std::vector<BlockHandle> a, b;
  SplitMix64 r{seed};
  for (size_t i = 0; i < count; i++) {
    const std::string name = "o" + std::to_string(i);
    Result<BlockHandle> h = newObject(objects, name, kTrsTransform);
    must(h.status(), "newObject");
    objects.setFlag(*h, BlockFlags::Root, true);
    Object &o = *static_cast<Object *>(objects.data(*h));
    for (int32_t c = 0; c < 3; c++) {
      o.channels.set(trs::kLocation + c, r.uniform(-100, 100));
      o.channels.set(trs::kRotationEuler + c, r.uniform(-3, 3));
      o.channels.set(trs::kScale + c, r.uniform(0.5, 2));
    }
    if (i % 4 != 0) {
      must(objects.writeRef(*h, o.parent.cell(), objects.get(a.back())->id()), "writeRef");
    }
    a.push_back(*h);

    PlainObject *p = litestl::alloc::New<PlainObject>("bench PlainObject");
    p->type = o.transformType();
    p->version = int64_t(trs->version());
    p->set = 1u << kTypeField | (p->version ? 1u << kVersionField : 0u);
    p->channels = o.channels;
    if (i % 4 != 0) {
      p->parent.target = o.parent.target();
      p->set |= 1u << kParentField;
    }
    Result<BlockHandle> f =
        fields.createWithId(standIn, objects.get(*h)->id(), name, p);
    must(f.status(), "createWithId");
    fields.setFlag(*f, BlockFlags::Root, true);
    b.push_back(*f);
  }
  objects.noteRefsChanged();
  fields.noteRefsChanged();

  printf("sizeof(Object) %zu\n", sizeof(Object));
  measure("coredcc.Object: fields of a schema, a layout per transform type", rt, objects, a, reps);
  measure("the same objects as fields of a schema (the stand-in)", rt, fields, b, reps);
  /* The stored-layout path: one value no channel takes, in one schema for all, and the
   * worst case, a schema per object (fewer of them: each is a stored layout while a load
   * lasts). */
  Library unread(&rt), ownSchemas(&rt);
  std::vector<BlockHandle> c, d;
  addUnread(rt, *trs, objects, a, count, false, unread, c);
  measure("coredcc.Object with one value no channel takes (`note`)", rt, unread, c, reps);
  const size_t few = std::min<size_t>(count, 20000);
  addUnread(rt, *trs, objects, a, few, true, ownSchemas, d);
  measure("coredcc.Object, each with a value of its own name: a schema per object", rt, ownSchemas, d, std::min(reps, 3));
  return 0;
}
