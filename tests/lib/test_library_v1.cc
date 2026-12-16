/* The version 1 fixture (tests/fixtures/library_v1.cdcclib): a library file of the format
 * before schemas, checked in because builds since stage F1 write version 2 and can't make
 * it again (docs/plans/2026-12-11-a5-schemas-and-custom-props.md, stages F0 and F1).
 *
 * The test loads it, checks every block, saves it again and checks that the result is
 * the fixture but for its version number (2), its checksum and one scene setting that
 * builds since U1 write (withIlluminanceUnit), and that loading it gives the same blocks. The fixture is compiled in (tests/CMakeLists.txt), so the WASM presets read
 * it too.
 *
 * The generator that made it (makeFixture) still runs, as a test: what it makes now is
 * version 2, with the same blocks. See tests/fixtures/README.md. */
#include "io_fixture.h"

#include "coredcc/api/library_io.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/payload_access.h"
#include "coredcc/scene/builtins.h"
#include "coredcc/scene/object.h"
#include "coredcc/scene/payload_fields.h"
#include "coredcc/scene/scene.h"

#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

test_init;

using namespace coredcc;
using namespace coredcc_test;

namespace {

const uint8_t kFixture[] = {
#include "library_v1.inc"
};

constexpr const char *kProps = "fixture.Props";
constexpr const char *kTag = "fixture.Tag";
/* Registered only by the generator: they load as a placeholder and an opaque attachment.
 */
constexpr const char *kLost = "fixture.Lost";
constexpr const char *kLostTag = "fixture.LostTag";

/* ---- fixture.Props: a bag of every kind a bag can hold ---- */

PropertyBag propsBag()
{
  Vector<PropertyDef> stop;
  stop.append(PropertyDef::floatProp("position").range(0, 1));
  stop.append(PropertyDef::enumProp("mode").item("KEEP", 0).item("NEGATE", 1));
  const PropertyDef stopDef = PropertyDef::structProp("stop", stop);
  const PropertyDef ptr =
      PropertyDef::pointerProp("p", StructId::of(kProps)).access(PropAccess::Optional);
  PropertyBag bag;
  const PropertyDef defs[] = {
      PropertyDef::boolProp("on"),
      PropertyDef::intProp("count").range(-1000, 1000),
      PropertyDef::floatProp("scale"),
      PropertyDef::stringProp("label"),
      PropertyDef::enumProp("interp").item("LINEAR", 0).item("SMOOTH", 1).item("STEP", 7),
      PropertyDef::flagsProp("bits").item("X", 1).item("Y", 2).item("Z", 4),
      PropertyDef::vecProp("uv", 2),
      PropertyDef::vecProp("offset", 3),
      PropertyDef::vecProp("tint", 4).subtype(PropSubtype::Color),
      PropertyDef::mat4Prop("matrix"),
      PropertyDef::quatProp("turn"),
      PropertyDef::pointerProp("next", StructId::of(kProps)).access(PropAccess::Optional),
      PropertyDef::listProp("weights", PropertyDef::floatProp("w")),
      PropertyDef::listProp("others", ptr),
      stopDef,
      PropertyDef::listProp("stops", stopDef),
      PropertyDef::bytesProp("blob"),
  };
  for (const PropertyDef &d : defs) {
    test_assert(bag.add(d).ok());
  }
  return bag;
}

PropValue ptrTo(const BlockId &id)
{
  StableRef r;
  r.owner = OwnerKey::ofBlock(id);
  r.type = StructId::of(kProps);
  return PropValue::ofPointer(r);
}

PropValue stopOf(double position, int64_t mode)
{
  Vector<PropValue::Field> f;
  f.append({litestl::util::string("position"), PropValue::ofFloat(position)});
  f.append({litestl::util::string("mode"), PropValue::ofEnum(mode)});
  return PropValue::ofStruct(std::move(f));
}

template <size_t N>
PropValue pick(const std::pair<const char *, PropValue> (&values)[N],
               const std::string &field)
{
  for (const auto &[name, value] : values) {
    if (field == name) {
      return value;
    }
  }
  return PropValue();
}

/* What a block named `block` holds in `field`; Undefined for a field it leaves unset.
 * `a` and `b` are the ids of PropsA and PropsB. */
PropValue
expected(const std::string &block, const std::string &field, BlockId a, BlockId b)
{
  if (block == "PropsA") {
    double m[16];
    for (int i = 0; i < 16; i++) {
      m[i] = i % 5 == 0 ? 1.0 : 0.125 * i;
    }
    const uint8_t blob[] = {0, 1, 2, 0xfe, 0xff};
    const double weights[] = {0.25, 0.5, -1.5};
    Vector<PropValue> others;
    others.append(ptrTo(b));
    others.append(PropValue());
    others.append(ptrTo(a));
    Vector<PropValue> stops;
    stops.append(stopOf(0.0, 0));
    stops.append(stopOf(0.75, 1));
    const std::pair<const char *, PropValue> all[] = {
        {"on", PropValue::ofBool(true)},
        {"count", PropValue::ofInt(-42)},
        {"scale", PropValue::ofFloat(2.5)},
        {"label", PropValue::ofString("A \xc3\xa9t\xc3\xa9")},
        {"interp", PropValue::ofEnum(7)},
        {"bits", PropValue::ofFlags(5)},
        {"uv", PropValue::ofVec2(0.5, -0.5)},
        {"offset", PropValue::ofVec3(1, 2, 3)},
        {"tint", PropValue::ofVec4(0.25, 0.5, 0.75, 1)},
        {"matrix", PropValue::ofComponents(PropValue::Type::Mat4, m)},
        {"turn", PropValue::ofQuat(0, 0, 0.6, 0.8)},
        {"next", ptrTo(b)},
        {"weights", PropValue::ofNumbers(weights)},
        {"others", PropValue::ofList(std::move(others))},
        {"stop", stopOf(0.5, 1)},
        {"stops", PropValue::ofList(std::move(stops))},
        {"blob", PropValue::ofBytes(blob)},
    };
    return pick(all, field);
  }
  if (block == "PropsB") {
    /* Six of them, four set to their defaults; the others are unset. */
    const std::pair<const char *, PropValue> some[] = {
        {"count", PropValue::ofInt(0)},
        {"label", PropValue::ofString("")},
        {"bits", PropValue::ofFlags(0)},
        {"offset", PropValue::ofVec3(-1, 0, 1e-300)},
        {"next", ptrTo(a)},
        {"weights", PropValue::ofList({})},
    };
    return pick(some, field);
  }
  if (block == "Extended") {
    const std::pair<const char *, PropValue> two[] = {
        {"label", PropValue::ofString("extended")},
        {"on", PropValue::ofBool(false)},
    };
    return pick(two, field);
  }
  return PropValue();
}

const char *const kPropsBlocks[] = {"PropsA", "PropsB", "PropsEmpty", "Extended"};

struct Props {
  PropertyBag bag = propsBag();
  BagRefs refs;
  Vector<BlockEntry> unread;
};

struct PropsProvider {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    Props *p = static_cast<Props *>(b.clientData());
    p->refs.forEachRef(v);
    for (BlockEntry &e : p->unread) {
      for (RefCell &c : e.refs) {
        v.visit(c);
      }
    }
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<Props *>(b.clientData()));
  }
  Status serialize(const Datablock &b, BlockWriter &out) const
  {
    const Props *p = static_cast<const Props *>(b.clientData());
    out.bag(p->bag, p->refs, {p->unread.data(), size_t(p->unread.size())});
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Props *p = litestl::alloc::New<Props>("fixture Props");
    in.setData(p);
    in.bag(p->bag, p->refs, p->unread);
    return Status();
  }
  static lbt::Struct<PropsProvider> *defineBindings()
  {
    auto *st =
        new lbt::Struct<PropsProvider>("fixture::PropsProvider", sizeof(PropsProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    return st;
  }
};

/* ---- fixture.Lost: a block of bytes and a reference ---- */

struct Lost {
  RefCell about{RefKind::Strong};
};
constexpr uint8_t kLostBytes[] = {'l', 'o', 's', 't', 0, 9};

struct LostProvider {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    v.visit(static_cast<Lost *>(b.clientData())->about);
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<Lost *>(b.clientData()));
  }
  Status serialize(const Datablock &b, BlockWriter &out) const
  {
    out.bytes().raw(kLostBytes);
    out.ref(static_cast<const Lost *>(b.clientData())->about);
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &)
  {
    return Status::error(StatusCode::Unsupported, "the generator doesn't load");
  }
  static lbt::Struct<LostProvider> *defineBindings()
  {
    auto *st =
        new lbt::Struct<LostProvider>("fixture::LostProvider", sizeof(LostProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    return st;
  }
};

/* ---- attachments: fixture.Tag (a number and a reference), and fixture.LostTag ---- */

struct Tag {
  int32_t value = 0;
  RefCell about{RefKind::OptStrong};
};

/* `Known` is fixture.Tag, which loads; the other is fixture.LostTag, which only saves. */
template <bool Known> struct TagProvider {
  void destroy(void *data)
  {
    litestl::alloc::Delete(static_cast<Tag *>(data));
  }
  Status serialize(const Datablock &, const void *data, BlockWriter &out) const
  {
    const Tag *t = static_cast<const Tag *>(data);
    out.bytes().i32(t->value);
    out.bytes().str(Known ? "tag" : "lost tag");
    out.ref(t->about);
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    if (!Known) {
      return Status::error(StatusCode::Unsupported, "the generator doesn't load");
    }
    Tag *t = litestl::alloc::New<Tag>("fixture Tag");
    in.setData(t);
    t->value = in.bytes().i32();
    test_assert(in.bytes().str() == "tag");
    in.ref(t->about);
    return Status();
  }
  void forEachRef(const Datablock &, const void *data, RefVisitor &v) const
  {
    v.visit(const_cast<Tag *>(static_cast<const Tag *>(data))->about);
  }
  static lbt::Struct<TagProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<TagProvider>(
        Known ? "fixture::TagProvider" : "fixture::LostTagProvider", sizeof(TagProvider));
    BIND_STRUCT_METHOD(st, destroy, MARGS("data"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "data", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "data", "visitor"));
    return st;
  }
};

template <class P> void addBlockType(Runtime &rt, const char *name)
{
  const std::string impl = std::string(name) + "#provider";
  test_assert((registerImpl<BlockProvider, P>(rt, impl).ok()));
  Result<Owned<BlockProvider>> owned =
      own<BlockProvider>(rt, impl, litestl::alloc::New<P>("fixture provider"));
  BlockTypeInfo info;
  info.name = name;
  info.client = ClientId::of(kCoredccClient);
  info.dataStruct = StructId::of(name);
  test_assert(owned.ok() &&
              rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).ok());
}

template <class P> void addAttachmentType(Runtime &rt, const char *name)
{
  const std::string impl = std::string(name) + "#provider";
  test_assert((registerImpl<AttachmentProvider, P>(rt, impl).ok()));
  Result<Owned<AttachmentProvider>> owned =
      own<AttachmentProvider>(rt, impl, litestl::alloc::New<P>("fixture provider"));
  AttachmentTypeInfo info;
  info.name = name;
  info.payloadVersion = 3;
  test_assert(owned.ok() &&
              rt.ext<AttachmentTypeRegistry>().add(info, std::move(owned).value()).ok());
}

/* What the loading test knows: coredcc's scene types, fixture.Props and fixture.Tag. */
struct World {
  Runtime rt;
  Library lib{&rt};
  Context ctx{&rt, &lib, PointerRef()};

  explicit World(bool generator = false)
  {
    test_assert(registerSceneTypes(rt).ok());
    test_assert(rt.ext<ApiRegistry>().add(ApiStruct(kProps)).ok());
    addBlockType<PropsProvider>(rt, kProps);
    addAttachmentType<TagProvider<true>>(rt, kTag);
    if (generator) {
      addBlockType<LostProvider>(rt, kLost);
      addAttachmentType<TagProvider<false>>(rt, kLostTag);
    }
    lib.setAuditRelations(true);
  }
  ~World()
  {
    test_assert(lib.validate().ok() && !rt.hasStickyError());
  }
  BlockHandle named(const char *name) const
  {
    BlockHandle found;
    int n = 0;
    lib.forEach([&](BlockHandle h, const Datablock &b) {
      if (strcmp(b.name().c_str(), name) == 0) {
        found = h;
        n++;
      }
    });
    test_assert(n == 1);
    return found;
  }
  BlockId id(const char *name) const
  {
    const BlockHandle h = named(name);
    return h ? lib.get(h)->id() : BlockId();
  }
  Object &object(const char *name) const
  {
    return *static_cast<Object *>(lib.get(named(name))->clientData());
  }
  Props &props(const char *name) const
  {
    return *static_cast<Props *>(lib.get(named(name))->clientData());
  }
  Bytes save() const
  {
    SaveReport report;
    Result<Bytes> b = saveLibrary(lib, &report);
    test_assert(b.ok() && report.issues.total == 0);
    return b.ok() ? std::move(b).value() : Bytes();
  }
  LoadReport load(std::span<const uint8_t> bytes)
  {
    Result<LoadReport> r = loadLibrary(ctx, bytes);
    if (!r.ok()) {
      fprintf(stderr, "load: %s\n", r.status().message());
    }
    test_assert(r.ok());
    return r.ok() ? std::move(r).value() : LoadReport();
  }
};

bool sameSpan(std::span<const uint8_t> a, std::span<const uint8_t> b)
{
  return a.size() == b.size() && (a.empty() || memcmp(a.data(), b.data(), a.size()) == 0);
}
bool sameSpan(std::span<const uint8_t> a, const Bytes &b)
{
  return sameSpan(a, view(b));
}

/* The unknown extension field of `Extended`'s record: tag 7, not critical. */
Bytes extensionField()
{
  BytesWriter w;
  w.u32(7);
  w.u32(4);
  w.raw(std::span<const uint8_t>(reinterpret_cast<const uint8_t *>("F0ex"), 4));
  return w.take();
}

/* ---- the generator ---- */

void setProps(World &w, const char *name)
{
  Props &p = w.props(name);
  const BlockId a = w.id("PropsA"), b = w.id("PropsB");
  for (int i = 0; i < p.bag.size(); i++) {
    const PropValue v = expected(name, p.bag.def(i).apiName().c_str(), a, b);
    if (v.type() != PropValue::Type::Undefined) {
      test_assert(p.refs.setAt(w.rt, p.bag, i, v).ok());
    }
  }
}

Bytes makeFixture()
{
  World w(true);
  /* coredcc's own: a scene with three objects in a chain of parents, and one in no
   * scene. */
  Result<BlockHandle> scene = newScene(w.lib, "Scene");
  test_assert(scene.ok());
  BlockHandle prev;
  for (const char *name : {"Root", "Child", "Grandchild", "Loose"}) {
    Result<BlockHandle> o = newObject(w.lib, name, kTrsTransform);
    test_assert(o.ok());
    Object &obj = w.object(name);
    for (int c = 0; c < obj.channels.size(); c++) {
      obj.channels.set(c, obj.channels.get(c) + 0.5 * c + (prev ? 1 : 0));
    }
    if (strcmp(name, "Loose") == 0) {
      w.lib.setFlag(*o, BlockFlags::FakeUser, true);
      break;
    }
    if (prev) {
      test_assert(w.lib.writeRef(obj.parent.cell(), w.lib.get(prev)->id()).ok());
    }
    test_assert(Scene::of(w.lib, *scene)->add(w.lib, *scene, *o).ok());
    prev = *o;
  }
  /* fixture.Props, pointing at each other. */
  for (const char *name : {"PropsA", "PropsB", "PropsEmpty"}) {
    Result<BlockHandle> h = w.lib.create(
        TypeId::of(kProps), name, litestl::alloc::New<Props>("fixture Props"));
    test_assert(h.ok());
    w.lib.setFlag(*h, BlockFlags::Root, true);
  }
  setProps(w, "PropsA");
  setProps(w, "PropsB");
  w.lib.noteRefsChanged();
  /* Attachments: one of each kind. */
  Tag *tag = litestl::alloc::New<Tag>("fixture Tag");
  tag->value = 42;
  tag->about.target = w.id("PropsA");
  test_assert(w.lib.attach(w.named("Child"), TypeId::of(kTag), tag).ok());
  Tag *lostTag = litestl::alloc::New<Tag>("fixture Tag");
  lostTag->value = -7;
  lostTag->about.target = w.id("Loose");
  test_assert(w.lib.attach(w.named("PropsA"), TypeId::of(kLostTag), lostTag).ok());
  /* A block whose type the loading test doesn't register. */
  Lost *lost = litestl::alloc::New<Lost>("fixture Lost");
  lost->about.target = w.id("Root");
  Result<BlockHandle> lh = w.lib.create(TypeId::of(kLost), "Lost", lost);
  test_assert(lh.ok());
  w.lib.setFlag(*lh, BlockFlags::Root, true);
  w.lib.noteRefsChanged();

  /* A record with an extension field this build doesn't know, as a later build would
   * write it: appended from a file made by hand, with a payload this build wrote. */
  Library scratch(&w.rt);
  Props *ext = litestl::alloc::New<Props>("fixture Props");
  Result<BlockHandle> eh = scratch.create(TypeId::of(kProps), "x", ext);
  test_assert(eh.ok());
  test_assert(ext->bag.set("label", expected("Extended", "label", {}, {})).ok());
  test_assert(ext->bag.set("on", expected("Extended", "on", {}, {})).ok());
  Result<BlockPayload> payload = writePayload(scratch, *eh);
  test_assert(payload.ok() && payload->refs.size() == 0);
  RawFile raw;
  raw.names = {"coredcc", kProps};
  RawRecord rec;
  rec.name = "Extended";
  rec.blob = 1;
  const Bytes field = extensionField();
  rec.extension.assign(reinterpret_cast<const char *>(field.data()),
                       size_t(field.size()));
  raw.records.push_back(rec);
  raw.blobs.push_back(payload->bytes);
  Result<AppendResult> appended = detail::appendLibrary(w.lib, view(raw.file()), {});
  test_assert(appended.ok() && appended->report.issues.total == 0);
  return w.save();
}

/* ---- checking ---- */

bool sameValue(const PropValue &got,
               const PropValue &want,
               const char *block,
               const char *field)
{
  if (got == want) {
    return true;
  }
  fprintf(stderr, "%s.%s isn't what the fixture holds\n", block, field);
  return false;
}

/* The words of the issue of an object in the form before objects had a schema. */
constexpr const char *kOldObject =
    "this object was saved before objects had a schema, and only a build from before that "
    "change can read it: this build keeps it and saves it unchanged, so open the file in "
    "such a build to work with it";

/* Every block of the fixture, as `w` loaded it. `objectsLive`: the objects are of the form
 * this build reads (the generator's), not the fixture's own, which are placeholders. */
void checkFixture(World &w, const LoadReport &report, bool objectsLive)
{
  const char *const objects[] = {"Root", "Child", "Grandchild", "Loose"};
  test_assert(report.records == 10 && w.lib.size() == 10);
  test_assert(report.missingType == (objectsLive ? 1 : 5) && report.missingBlock == 0);
  /* The two types the test doesn't register, the objects of the old form, and nothing
   * else. */
  const std::string issues = issueText(report.issues);
  test_assert(report.issues.total == (objectsLive ? 2 : 6) &&
              has(issues, "Lost: no block type 'fixture.Lost'") &&
              has(issues, "PropsA: attachment 'fixture.LostTag'"));
  for (const char *name : objects) {
    test_assert(has(issues, (std::string(name) + ": " + kOldObject).c_str()) == !objectsLive);
  }
  const std::pair<const char *, const char *> blocks[] = {
      {"Scene", kSceneType},
      {"Root", kObjectType},
      {"Child", kObjectType},
      {"Grandchild", kObjectType},
      {"Loose", kObjectType},
      {"PropsA", kProps},
      {"PropsB", kProps},
      {"PropsEmpty", kProps},
      {"Extended", kProps},
  };
  test_assert(std::size(blocks) + 1 == size_t(w.lib.size())); /* and the placeholder */
  for (const auto &[name, type] : blocks) {
    const Datablock *b = w.lib.get(w.named(name));
    const bool live = objectsLive || type != std::string_view(kObjectType);
    test_assert(b && b->type() == TypeId::of(type));
    test_assert(b && b->state() == (live ? BlockState::Live : BlockState::Placeholder));
    test_assert(b && (live || (b->placeholderReason() == PlaceholderReason::MissingType &&
                               b->placeholderData().version == 1)));
  }

  /* The scene and its objects. */
  const Scene *scene = Scene::of(w.lib, w.named("Scene"));
  test_assert(scene && w.lib.get(w.named("Scene"))->hasFlag(BlockFlags::Root));
  const char *const inScene[] = {"Root", "Child", "Grandchild"};
  test_assert(scene->cells().size() == 3);
  for (int i = 0; i < 3 && i < int(scene->cells().size()); i++) {
    test_assert(scene->cells()[i].target == w.id(inScene[i]));
  }
  test_assert(w.lib.get(w.named("Loose"))->hasFlag(BlockFlags::FakeUser));
  if (objectsLive) {
    test_assert(w.object("Root").parent.target().isNull());
    test_assert(w.object("Child").parent.target() == w.id("Root"));
    test_assert(w.object("Grandchild").parent.target() == w.id("Child"));
    test_assert(w.object("Loose").parent.target().isNull());
    for (const char *name : objects) {
      const Object &o = w.object(name);
      test_assert(strcmp(o.transformType().c_str(), kTrsTransform) == 0);
      test_assert(o.channels.size() > 0 && o.unreadFields().empty() && o.unread().empty());
    }
    /* Channel 1 is a location's y, made 0.5 + 1 for all but the first object. */
    test_assert(w.object("Root").channels.get(1) == 0.5);
    test_assert(w.object("Child").channels.get(1) == 1.5);
  }

  /* The bags: every value, and which are unset. */
  const BlockId a = w.id("PropsA"), b = w.id("PropsB");
  for (const char *name : kPropsBlocks) {
    const Props &p = w.props(name);
    test_assert(p.bag.size() == 17 && p.unread.size() == 0);
    for (int i = 0; i < p.bag.size(); i++) {
      const char *field = p.bag.def(i).apiName().c_str();
      const PropValue want = expected(name, field, a, b);
      const bool set = want.type() != PropValue::Type::Undefined;
      test_assert(p.refs.isSet(p.bag, i) == set);
      test_assert(!set || sameValue(p.refs.value(p.bag, i), want, name, field));
    }
  }
  test_assert(w.props("PropsA").refs.find("next")->target == b);
  test_assert(w.props("PropsB").refs.find("next")->target == a);
  test_assert(w.props("PropsA").refs.cellCount("others") == 2);

  /* The attachment that loads, and the one that stays opaque. */
  const Tag *tag =
      static_cast<const Tag *>(w.lib.attachment(w.named("Child"), TypeId::of(kTag)));
  test_assert(tag && tag->value == 42 && tag->about.target == a);
  int opaque = 0;
  w.lib.forEachOpaqueAttachment(w.named("PropsA"), [&](const OpaqueAttachment &o) {
    opaque++;
    test_assert(strcmp(o.typeName.c_str(), kLostTag) == 0 && o.payload.version == 3);
    BytesReader in({o.payload.bytes.data(), size_t(o.payload.bytes.size())});
    test_assert(in.i32() == -7 && in.str() == "lost tag" && in.u32() == 0 && in.atEnd());
    test_assert(o.payload.refs.size() == 1 && o.payload.refs[0].target == w.id("Loose"));
  });
  test_assert(opaque == 1);

  /* The placeholder. */
  const Datablock *lost = w.lib.get(w.named("Lost"));
  test_assert(lost->state() == BlockState::Placeholder &&
              lost->placeholderReason() == PlaceholderReason::MissingType);
  test_assert(strcmp(lost->placeholderType().c_str(), kLost) == 0);
  const BlockPayload &lp = lost->placeholderData();
  test_assert(lp.version == 1 && lp.bytes.size() == sizeof(kLostBytes) + 4);
  test_assert(memcmp(lp.bytes.data(), kLostBytes, sizeof(kLostBytes)) == 0);
  test_assert(lp.refs.size() == 1 && lp.refs[0].target == w.id("Root") &&
              lp.refs[0].kind == RefKind::Strong);

  /* The extension field, kept. */
  test_assert(
      sameSpan(w.lib.get(w.named("Extended"))->fileExtension(), extensionField()));
}

/* The same blocks in both, compared field by field, without the writer. */
void checkSame(const World &x, const World &y)
{
  test_assert(x.lib.size() == y.lib.size());
  x.lib.forEach([&](BlockHandle hx, const Datablock &a) {
    const BlockHandle hy = y.lib.find(a.id());
    test_assert(hy);
    if (!hy) {
      return;
    }
    const Datablock &b = *y.lib.get(hy);
    test_assert(strcmp(a.name().c_str(), b.name().c_str()) == 0 && a.type() == b.type() &&
                a.flags() == b.flags() && a.state() == b.state());
    test_assert(sameSpan(a.fileExtension(), b.fileExtension()) &&
                sameSpan(a.fileExtension(), extensionField()) ==
                    (strcmp(a.name().c_str(), "Extended") == 0));
    if (a.state() == BlockState::Placeholder) {
      test_assert(strcmp(a.placeholderType().c_str(), b.placeholderType().c_str()) == 0 &&
                  samePayload(a.placeholderData(), b.placeholderData()));
    } else if (a.type() == TypeId::of(kProps)) {
      const Props &p = *static_cast<const Props *>(a.clientData());
      const Props &q = *static_cast<const Props *>(b.clientData());
      for (int i = 0; i < p.bag.size(); i++) {
        test_assert(p.refs.isSet(p.bag, i) == q.refs.isSet(q.bag, i) &&
                    p.refs.value(p.bag, i) == q.refs.value(q.bag, i));
      }
    } else if (a.type() == TypeId::of(kObjectType)) {
      const Object &p = *static_cast<const Object *>(a.clientData());
      const Object &q = *static_cast<const Object *>(b.clientData());
      test_assert(p.parent.target() == q.parent.target() &&
                  p.channels.size() == q.channels.size());
      for (int c = 0; c < p.channels.size(); c++) {
        test_assert(p.channels.get(c) == q.channels.get(c));
      }
    } else if (a.type() == TypeId::of(kSceneType)) {
      const Scene &p = *Scene::of(x.lib, hx);
      const Scene &q = *Scene::of(y.lib, hy);
      test_assert(sameCells(p.cells(), q.cells()));
    }
    const Tag *t = static_cast<const Tag *>(x.lib.attachment(hx, TypeId::of(kTag)));
    const Tag *u = static_cast<const Tag *>(y.lib.attachment(hy, TypeId::of(kTag)));
    test_assert(!t == !u &&
                (!t || (t->value == u->value && sameCell(t->about, u->about))));
    int opaque = 0;
    x.lib.forEachOpaqueAttachment(hx, [&](const OpaqueAttachment &o) {
      y.lib.forEachOpaqueAttachment(hy, [&](const OpaqueAttachment &p) {
        opaque += strcmp(o.typeName.c_str(), p.typeName.c_str()) == 0 &&
                  samePayload(o.payload, p.payload);
      });
      opaque--;
    });
    test_assert(opaque == 0);
  });
}

void test_fixture_is_version_1()
{
  BytesReader in({kFixture, sizeof(kFixture)});
  for (uint8_t m : detail::libio::kMagic) {
    test_assert(in.u8() == m);
  }
  test_assert(in.u32() == 1 && in.u32() == 1);
}

void test_load_fixture()
{
  World w;
  checkFixture(w, w.load({kFixture, sizeof(kFixture)}), false);
}

/* The header's version and minReader. */
std::pair<uint32_t, uint32_t> versions(const Bytes &file)
{
  BytesReader in(view(file).subspan(8));
  const uint32_t version = in.u32();
  return {version, in.u32()};
}

/* `file` with another version number, as a hand-made file would have it. */
Bytes withVersion(const Bytes &file, uint32_t version)
{
  Bytes b = file;
  for (int i = 0; i < 4; i++) {
    b[8 + i] = uint8_t(version >> (8 * i));
  }
  fixUp(b);
  return b;
}

uint64_t readLe(const Bytes &b, size_t at, int n)
{
  uint64_t v = 0;
  for (int i = 0; i < n; i++) {
    v |= uint64_t(b[int(at) + i]) << (8 * i);
  }
  return v;
}
void appendLe(Bytes &b, uint64_t v, int n)
{
  for (int i = 0; i < n; i++) {
    b.append(uint8_t(v >> (8 * i)));
  }
}

/* `file` as a build with unit stage U1 saves it: the scene writes every unit setting,
 * defaults too, and since U1 that includes `illuminanceUnit`, which the fixture's scene
 * lacks. It is the payload's last entry, so the scene's blob (the one that holds
 * "factorUnit") gains one entry at its end, and the DATA chunk, the last, is rebuilt. */
Bytes withIlluminanceUnit(const Bytes &file, const Library &lib)
{
  BlockWriter w(lib);
  const BlockEntry e = detail::valueField("illuminanceUnit", PropValue::ofString("lx"));
  w.entries(std::span<const BlockEntry>(&e, 1));
  const Result<BlockPayload> one = detail::PayloadAccess::take(w, 1);
  test_assert(one.ok());
  const Bytes &entry = one->bytes; /* a count, then the entry */

  size_t at = 28; /* magic, version, minReader, totalBytes, chunk count */
  const uint64_t chunks = readLe(file, 24, 4);
  for (uint64_t c = 0; c + 1 < chunks; c++) {
    at += 24 + size_t(readLe(file, at + 16, 8));
  }
  test_assert(readLe(file, at, 4) == detail::libio::kTagData);
  Bytes out;
  for (size_t i = 0; i < at; i++) {
    out.append(file[int(i)]);
  }
  Bytes data;
  size_t in = at + 24;
  const uint64_t blobs = readLe(file, in, 4);
  appendLe(data, blobs, 4);
  in += 4;
  int found = 0;
  for (uint64_t k = 0; k < blobs; k++) {
    const bool lz4 = file[int(in)] != 0;
    const uint64_t raw = readLe(file, in + 1, 8);
    const size_t size = size_t(readLe(file, in + 9, 8));
    const std::string_view bytes(reinterpret_cast<const char *>(file.data()) + in + 17, size);
    in += 17;
    const bool scene = !lz4 && bytes.find("factorUnit") != std::string_view::npos;
    found += scene ? 1 : 0;
    const size_t grow = scene ? size_t(entry.size()) - 4 : 0;
    data.append(uint8_t(lz4 ? 1 : 0));
    appendLe(data, raw + grow, 8);
    appendLe(data, size + grow, 8);
    for (size_t i = 0; i < size; i++) {
      data.append(file[int(in + i)]);
    }
    if (scene) {
      const size_t count = size_t(data.size()) - size;
      const uint64_t n = readLe(data, count, 4) + 1;
      for (int i = 0; i < 4; i++) {
        data[int(count) + i] = uint8_t(n >> (8 * i));
      }
      for (int i = 4; i < int(entry.size()); i++) {
        data.append(entry[i]);
      }
    }
    in += size;
  }
  test_assert(found == 1);
  appendLe(out, detail::libio::kTagData, 4);
  appendLe(out, readLe(file, at + 4, 4), 4);
  appendLe(out, uint64_t(data.size()), 8);
  appendLe(out, uint64_t(data.size()), 8);
  for (const uint8_t b : data) {
    out.append(b);
  }
  appendLe(out, 0, 8); /* the checksum */
  fixUp(out);
  return out;
}

void test_save_and_load_again()
{
  World first;
  first.load({kFixture, sizeof(kFixture)});
  const Bytes saved = first.save();
  /* Version 2, which a version 1 reader opens. Nothing else changed but the scene's new
   * setting. The objects are placeholders here, written back as they were. */
  test_assert(versions(saved) == std::make_pair(uint32_t(2), uint32_t(1)));
  Bytes fixture;
  fixture.resize(sizeof(kFixture));
  memcpy(fixture.data(), kFixture, sizeof(kFixture));
  test_assert(sameBytes(saved, withIlluminanceUnit(withVersion(fixture, 2), first.lib)));
  World second;
  checkFixture(second, second.load(view(saved)), false);
  checkSame(first, second);
  test_assert(sameBytes(saved, second.save()));
  /* What this build reads as version 1, strictly, takes it whole. */
  World third;
  checkFixture(third, third.load(view(withVersion(saved, 1))), false);
  checkSame(first, third);
}

/* The generator that made the fixture: now it makes version 2, with the same blocks, and
 * objects with a schema, which a version 1 reader can't open. */
void test_generator()
{
  const Bytes bytes = makeFixture();
  test_assert(versions(bytes) == std::make_pair(uint32_t(2), uint32_t(2)));
  World check;
  checkFixture(check, check.load(view(bytes)), true);
}

} // namespace

int main()
{
  test_fixture_is_version_1();
  test_load_fixture();
  test_save_and_load_again();
  test_generator();
  return test_end();
}
