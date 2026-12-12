/* What another build may have put into the payloads of objects and scenes, and parents
 * that are in no scene. */
#include "io_doc.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/lib/duplicate.h"

#include "relations_watch.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <limits>
#include <thread>

test_init;

using namespace scene_test;
using coredcc_test::RelationsWatch;

namespace {

double xOf(Library &lib, BlockHandle h)
{
  Result<TransformState> s = computeState(lib, h, 0.0);
  must(s.status());
  return solve::translationOf(s->world)[0];
}

/* Whether `bytes` loads within `limit`, with no issue. */
bool loadsWithin(IoDoc &d, const Bytes &bytes, uint64_t limit)
{
  Library lib(&d.rt);
  Context ctx(&d.rt, &lib, d.ctx->root());
  LoadOptions options;
  options.limits.maxBytes = limit;
  Result<LoadReport> r = loadLibrary(ctx, view(bytes), options);
  return r.ok() && r->issues.total == 0;
}

/* The most litestl's heap held while `fn` ran, above what it held before: another thread
 * reads its count as often as it can, so this is at most the true peak. Where there are no
 * threads (WASM), what it holds after. */
template <class Fn> uint64_t peakOf(Fn &&fn)
{
  const size_t before = litestl::alloc::getMemorySize();
#if defined(__EMSCRIPTEN__)
  fn();
  const size_t most = litestl::alloc::getMemorySize();
#else
  std::atomic<bool> done{false};
  std::atomic<size_t> high{before};
  std::thread watch([&] {
    while (!done.load(std::memory_order_relaxed)) {
      const size_t now = litestl::alloc::getMemorySize();
      if (now > high.load(std::memory_order_relaxed)) {
        high.store(now, std::memory_order_relaxed);
      }
    }
  });
  fn();
  done = true;
  watch.join();
  const size_t most = std::max(high.load(), litestl::alloc::getMemorySize());
#endif
  return most > before ? uint64_t(most - before) : 0;
}

/* ---- parents that are in no scene ---- */

void testLooseParents()
{
  IoDoc d;
  const BlockHandle p = d.object("p", 10.0), c = d.object("c", 1.0),
                    g = d.loose("g", double3(100, 0, 0));
  d.setParent(c, p);
  d.setParent(p, g);
  d.select({p});
  d.ok(kUnlinkSceneCommand);
  d.evaluate();
  test_assert(d.isAt(c, 111.0));
  {
    Loaded l(d, save(*d.lib));
    test_assert(l.byName("p") && l.byName("g") && xOf(l.lib, l.byName("c")) == 111.0);
    must(evaluateScene(l.ctx));
    test_assert(l.sc().evaluatedObjects().size() == 3 &&
                l.sc().objects(l.lib).size() == 1);
    must(l.lib.collect().status());
    test_assert(xOf(l.lib, l.byName("c")) == 111.0);
    /* An append brings them along. */
    IoDoc other;
    Result<AppendResult> r = appendLibrary(*other.ctx, view(save(l.lib)));
    must(r.status());
    test_assert(xOf(*other.lib, other.byName("c")) == 111.0);
  }
  d.history->clear();
  must(d.lib->collect().status());
  test_assert(d.lib->get(p) && d.lib->get(g) && xOf(*d.lib, c) == 111.0);
  /* A copy of the child keeps its parent too, after the child is gone. */
  Result<IdMap> ids = duplicateBlocks(*d.lib, std::span<const BlockHandle>(&c, 1));
  must(ids.status());
  const BlockHandle copy = d.lib->find(ids->find(d.idOf(c)));
  must(d.sc().add(*d.lib, d.scene, copy));
  d.select({c});
  d.ok(kDeleteObjectCommand);
  d.history->clear();
  must(d.lib->collect().status());
  test_assert(!d.lib->get(c) && d.lib->get(p) && xOf(*d.lib, copy) == 111.0);
  /* Without children they go. */
  d.setParent(copy, BlockHandle());
  must(d.lib->collect().status());
  test_assert(!d.lib->get(p) && !d.lib->get(g) && d.lib->get(copy) &&
              d.lib->validate().ok());
}

/* A parent's deletion isn't its children's. A path may name an object outside the scene.
 */
void testDeletedParent()
{
  IoDoc d;
  const BlockHandle c = d.object("c", 1.0), g = d.loose("g", double3(100, 0, 0));
  must(setValue(*d.ctx, "scene.objects[\"c\"].parent", d.ptr(g)));
  must(d.lib->collect().status());
  test_assert(d.lib->get(g) && xOf(*d.lib, c) == 101.0 && d.lib->usersOf(g).size() == 1);
  test_assert(deletePreview(*d.lib, std::span<const BlockHandle>(&g, 1)).size() == 1);
  for (int i = 0; i < 2; i++) {
    d.ok(kDeleteBlockCommand, {{"block", d.ptr(g)}});
    test_assert(d.lib->get(c)->state() == BlockState::Live && xOf(*d.lib, c) == 1.0);
    test_assert(d.lib->validate().ok());
    d.undo();
    test_assert(xOf(*d.lib, c) == 101.0);
  }
  d.redo();
  d.history->clear();
  must(d.lib->collect().status());
  test_assert(!d.lib->get(g) && xOf(*d.lib, c) == 1.0 && d.lib->validate().ok());
  {
    Loaded l(d, save(*d.lib));
    test_assert(l.obj("c").parent.target().isNull() && xOf(l.lib, l.byName("c")) == 1.0);
  }
  /* A cycle that nothing else keeps. */
  const BlockHandle x = d.loose("x"), y = d.loose("y");
  d.setParent(x, y);
  d.setParent(y, x);
  must(d.lib->collect().status());
  test_assert(!d.lib->get(x) && !d.lib->get(y));
}

/* ---- fields that this build doesn't know ---- */

void addOdd(Fields &f, Vector<BlockEntry> &to, BlockHandle strong, BlockHandle weak)
{
  Vector<RefCell> cells;
  for (BlockHandle h : {strong, weak}) {
    RefCell cell(h == strong ? RefKind::OptStrong : RefKind::Weak);
    cell.target = f.d.idOf(h);
    cells.append(cell);
  }
  to.append(detail::refField("newer", std::span<const RefCell>(cells.data(), 2)));
  to.append(detail::valueField("dataMatrix", PropValue::ofString("later")));
  BlockEntry raw = detail::valueField("flags", PropValue());
  raw.unknownTag = 200;
  raw.raw.append(7);
  to.append(std::move(raw));
}

/* Fields of other builds, kept whole in unreadFields(), each as it came: pointers (one
 * strong, one weak), a value without a def, a name twice, own fields of the wrong kind
 * (`parent` twice, `flags` three times, one of them a pointer), a version past 32 bits, and
 * a pointer in a field of a later type (a named entry of tag 201). The own fields read are
 * the last of each name that its def takes. They are references like others, and are
 * written back as they came. */
void testObjectFields()
{
  IoDoc d;
  d.lib->setAuditRelations(false);
  const BlockHandle kept = d.loose("kept"), gone = d.loose("gone"),
                    p = d.loose("p", double3(5, 0, 0));
  ObjectFields newer(d);
  newer.pointer("newer", kept)
      .pointer("older", gone, kSceneObjectStruct, RefKind::Weak)
      .pointer("parent", kept)
      .value("flags", PropValue::ofInt(1))
      .value("transformVersion", PropValue::ofInt(-1));
  ObjectFields wrong(d);
  wrong.pointer("flags", kept) /* an own field of another kind, with a reference */
      .value("transformVersion", PropValue::ofInt(int64_t(1) << 40))
      .value("data", PropValue::ofInt(3));
  ObjectFields f(d);
  f.keep(newer).keep(wrong).plain("dataMatrix", PropValue::ofString("later"));
  BlockEntry later = detail::valueField("parent", PropValue());
  later.unknownTag = 201;
  later.raw.append(7);
  RefCell cell(RefKind::Strong);
  cell.target = d.idOf(kept);
  later.refs.append(cell);
  detail::UnreadAccess::entries(f.kept).append(later);
  f.value("transformType", PropValue::ofString(kTrsTransform))
      .value("flags", PropValue::ofInt(2))
      .pointer("parent", p, kSceneObjectStruct, RefKind::Strong); /* its kind doesn't matter */
  BlockHandle h;
  must(readInto(d, kObjectType, f.payload(), &h));
  Object &o = d.obj(h);
  const char *names[] = {
      "newer", "older", "transformVersion", "flags", "transformVersion", "data", "dataMatrix",
      "parent"};
  test_assert(o.unread().empty() && o.unreadFields().size() == int(std::size(names)));
  for (int i = 0; i < o.unreadFields().size() && i < int(std::size(names)); i++) {
    test_assert(strcmp(o.unreadFields()[i].name.c_str(), names[i]) == 0);
  }
  test_assert(o.unreadFields()[7].refs.size() == 1 && o.unreadFields()[3].refs.size() == 1);
  test_assert(o.flags == ObjectFlags::Unselectable && o.parent.target() == d.idOf(p));
  test_assert(o.data.target().isNull() && o.parent.cell().kind == RefKind::OptStrong);
  test_assert(sameChannels(o.channels, d.trs->defaults()));
  /* They are references like others. */
  d.lib->setFlag(h, BlockFlags::Root, true);
  must(d.lib->collect().status());
  test_assert(d.lib->get(kept) && !d.lib->get(gone) && d.lib->get(p));
  d.lib->setFlag(h, BlockFlags::FakeUser, true);
  Result<BlockPayload> again = writePayload(*d.lib, h);
  must(again.status());
  must(checkPayloadRefs(*d.lib, h, *again));
  BlockHandle h2;
  must(readInto(d, kObjectType, *again, &h2));
  test_assert(same(writePayload(*d.lib, h2)->bytes, again->bytes) &&
              d.obj(h2).unreadFields() == o.unreadFields());
  /* The later type's field is still a named entry, of its tag, with its byte. */
  const Result<Vector<FieldDefInfo>> defs = payloadFieldDefs(*d.lib, *again);
  must(defs.status());
  int entries = 0;
  for (const FieldDefInfo &x : defs.ok() ? *defs : Vector<FieldDefInfo>()) {
    entries += x.isNamedEntry && strcmp(x.name.c_str(), "parent") == 0;
  }
  test_assert(entries == 1);
  Result<IdMap> ids = duplicateBlocks(*d.lib, std::span<const BlockHandle>(&h, 1));
  must(ids.status());
  const BlockHandle copy = d.lib->find(ids->find(d.idOf(h)));
  test_assert(d.obj(copy).unreadFields() == o.unreadFields());
  test_assert(d.obj(copy).byteSize() >= sizeof(Object) + std::size(names) * sizeof(BlockEntry));
  d.lib->setFlag(h2, BlockFlags::Root, true);
  Loaded l(d, save(*d.lib)); /* with the copy, whose FakeUser flag is a copy too */
  int found = 0;
  l.lib.forEach([&](BlockHandle x, const Datablock &b) {
    if (b.type() == TypeId::of(kObjectType) && b.state() == BlockState::Live) {
      const Object &y = *static_cast<Object *>(l.lib.get(x)->clientData());
      found += y.unreadFields() == o.unreadFields();
    }
  });
  test_assert(found == 3);
}

/* A `parent` whose pointer names no block is not set, and nothing is kept of it. */
void testNullPointerField()
{
  IoDoc d;
  ObjectFields f(d);
  StableRef none;
  none.type = StructId::of(kSceneObjectStruct);
  f.value("transformType", PropValue::ofString(kTrsTransform))
      .field(PropertyDef::pointerProp("parent", StructId::of(kSceneObjectStruct))
                 .access(PropAccess::Optional),
             PropValue::ofPointer(none));
  BlockHandle h;
  must(readInto(d, kObjectType, f.payload(), &h));
  const Object &o = d.obj(h);
  test_assert(o.parent.target().isNull() && o.unreadFields().empty());
  test_assert(!hasField(*d.lib, h, "parent"));
}

void testSceneFields()
{
  IoDoc d;
  d.lib->setAuditRelations(false);
  const BlockHandle kept = d.object("kept", 1.0), weak = d.object("weak", 2.0);
  Fields f(d);
  Vector<BlockEntry> &e = f.fields;
  addOdd(f, e, kept, weak);
  const auto vec2 = [](double x, double y) {
    const double c[] = {x, y};
    return PropValue::ofComponents(PropValue::Type::Vec2, c);
  };
  const double nan = std::numeric_limits<double>::quiet_NaN();
  e.append(detail::valueField("frame", PropValue::ofFloat(7.0)));
  e.append(detail::valueField("frame", PropValue::ofFloat(nan)));
  e.append(detail::valueField("startFrame", PropValue::ofFloat(3.0)));
  e.append(detail::valueField("startFrame", PropValue::ofString("x"))); /* 1 */
  e.append(detail::valueField("lengthUnit", PropValue::ofString("cm")));
  e.append(detail::valueField("lengthUnit", PropValue::ofString("parsec"))); /* 2 */
  e.append(detail::valueField("angleUnit", PropValue::ofString("turns")));   /* 3 */
  e.append(detail::valueField("massUnit", PropValue::ofInt(1)));             /* 4 */
  e.append(detail::valueField("timeUnit", PropValue::ofString("f")));
  for (const PropValue &v : {vec2(24.5, 1),
                             vec2(0, 1),
                             vec2(1e9, 1),
                             vec2(nan, 1),
                             vec2(50, 2),
                             vec2(2997, 100),
                             vec2(1, 1000000)}) /* 5 to 11 */
  {
    e.append(detail::valueField("frameRate", v));
  }
  e.append(detail::valueField("objects", PropValue::ofInt(1))); /* 12 */
  f.out.entries(std::span<const BlockEntry>(e.data(), size_t(e.size())));
  BlockHandle h;
  must(readInto(d, kSceneType, *PayloadAccess::take(f.out, 1), &h));
  const Scene &s = *Scene::of(*d.lib, h);
  test_assert(s.unreadFields().size() == 15 && s.frame == 7.0 &&
              s.units.startFrame == 3.0);
  test_assert(s.units.rate == FrameRate() && s.cells().size() == 0);
  test_assert(strcmp(s.units.displayUnit(UnitFamily::Length).symbol, "cm") == 0);
  test_assert(strcmp(s.units.displayUnit(UnitFamily::Time).symbol, "f") == 0);
  test_assert(s.units.displayUnit(UnitFamily::Mass).scale == 1.0);

  Result<BlockPayload> again = writePayload(*d.lib, h);
  must(again.status());
  must(checkPayloadRefs(*d.lib, h, *again));
  BlockHandle h2;
  must(readInto(d, kSceneType, *again, &h2));
  Scene &s2 = *Scene::of(*d.lib, h2);
  test_assert(same(writePayload(*d.lib, h2)->bytes, again->bytes) && s2.units == s.units);
  test_assert(s2.unreadFields().size() == 15 && s2.frame == 7.0);
  /* A setting that this build couldn't read is still the last one, so a newer build has
   * it. Until it is set. */
  const auto last = [&](const char *name) {
    BlockPayload p = *writePayload(*d.lib, h2);
    BlockReader in(*d.lib, p);
    Vector<BlockEntry> all;
    in.entries(all);
    PropValue v;
    for (const BlockEntry &x : all) {
      v = strcmp(x.name.c_str(), name) == 0 ? x.value : v;
    }
    return v;
  };
  test_assert(last("angleUnit") == PropValue::ofString("turns"));
  test_assert(last("frameRate") == vec2(1, 1000000) &&
              last("startFrame") == PropValue::ofFloat(3.0));
  test_assert(last("lengthUnit") == PropValue::ofString("cm"));
  must(s2.units.setDisplayUnit(UnitFamily::Angle, "rad"));
  s2.units.rate = *FrameRate::of(2997, 100);
  test_assert(last("angleUnit") == PropValue::ofString("rad") &&
              last("frameRate") == vec2(30000, 1001));
  test_assert(last("massUnit") == PropValue::ofInt(1) && last("factorUnit").tryString());

  Scene *copy = s2.duplicate();
  test_assert(copy->unreadFields().size() == 15 && copy->byteSize() == s2.byteSize());
  test_assert(s2.byteSize() >= sizeof(Scene) + 15 * sizeof(BlockEntry));
  litestl::alloc::Delete(copy);
  d.lib->setFlag(h2, BlockFlags::Root, true);
  d.sc().remove(*d.lib, d.scene, d.idOf(kept)).status().ignore();
  d.sc().remove(*d.lib, d.scene, d.idOf(weak)).status().ignore();
  must(d.lib->collect().status());
  test_assert(d.lib->get(kept) && !d.lib->get(weak));
}

/* ---- versions of transform types ---- */

/* `size` of version 0 is `scale` in version 2, and twice as much; `mode` A is B since
 * version 1. */
struct Upgrader {
  std::function<Status(uint32_t, ChannelEntries &)> fn;
  mutable int calls = 0;

  TransformState evaluate(const EvalContext &c, const TransformState &p) const
  {
    TransformState s = p;
    double *m = s.world;
    m[12] += c.channel(0);
    return s;
  }
  Status setWorld(const EvalContext &,
                  const mat4d &,
                  const TransformState &,
                  SetWorldMode,
                  ChannelBlock &) const
  {
    return Status::error(StatusCode::Unsupported, "Upgrader");
  }
  Status upgrade(uint32_t version, ChannelEntries &channels) const
  {
    calls++;
    return fn(version, channels);
  }
  static lbt::Struct<Upgrader> *defineBindings()
  {
    auto *st = new lbt::Struct<Upgrader>("test::Upgrader", sizeof(Upgrader));
    BIND_STRUCT_METHOD(st, evaluate, MARGS("ctx", "parent"));
    BIND_STRUCT_METHOD(st, setWorld, MARGS("current", "target", "parent", "mode", "out"));
    BIND_STRUCT_METHOD(st, upgrade, MARGS("version", "channels"));
    return st;
  }
};

struct VersionDoc : IoDoc {
  Upgrader *upgrader = nullptr;

  Status addType(uint32_t version, const char *channel, bool withUpgrade)
  {
    TransformTypeInfo info;
    info.name = "io.versioned";
    info.version = version;
    info.channels.append(PropertyDef::floatProp(channel));
    info.channels.append(PropertyDef::floatProp("extra"));
    if (!withUpgrade) {
      const char *impl = "io.versioned#plain";
      must(registerImpl<TransformModel, FnModel>(rt, impl));
      FnModel *m = litestl::alloc::New<FnModel>("FnModel");
      m->fn = [](const EvalContext &c, const TransformState &p) {
        return Upgrader().evaluate(c, p);
      };
      return rt.ext<TransformRegistry>()
          .add(std::move(info), own<TransformModel>(rt, impl, m).value())
          .status();
    }
    const char *impl = "io.versioned#impl";
    must(registerImpl<TransformModel, Upgrader>(rt, impl));
    upgrader = litestl::alloc::New<Upgrader>("Upgrader");
    upgrader->fn = [](uint32_t from, ChannelEntries &c) {
      test_assert(from < 2);
      if (from == 0) {
        c.rename("size", "scale");
        c.set("scale", PropValue::ofFloat(c.get("scale").asFloat() * 2.0));
      }
      return Status();
    };
    return rt.ext<TransformRegistry>()
        .add(std::move(info), own<TransformModel>(rt, impl, upgrader).value())
        .status();
  }
  Bytes saved(uint32_t version, const char *channel)
  {
    must(addType(version, channel, version == 2));
    const BlockHandle h = *newObject(*lib, "v", "io.versioned");
    must(sc().add(*lib, scene, h));
    obj(h).channels.set(0, 3.0);
    obj(h).channels.set(1, 5.0);
    return save(*lib);
  }
};

/* What is kept although there are no unread entries. */
void testLittleOfAFile()
{
  VersionDoc d;
  must(d.addType(2, "scale", true));
  const auto read = [&](const char *type, int version, int numbers, const char *locks) {
    ObjectFields f(d, numbers ? std::string(detail::kObjectRecord) : typedRecord(type, version));
    f.value("transformType", PropValue::ofString(type));
    if (version) {
      f.value("transformVersion", PropValue::ofInt(version));
    }
    if (*locks) {
      f.value("locks", PropValue::ofString(locks));
    }
    Vector<PropValue> items;
    for (int i = 0; i < numbers; i++) {
      items.append(PropValue::ofFloat(1.5));
    }
    if (numbers) {
      f.value("channels", PropValue::ofList(std::move(items)));
    }
    BlockHandle h;
    must(readInto(d, kObjectType, f.payload(), &h));
    return h;
  };
  const BlockHandle locked = read(kTrsTransform, 0, 0, "ghost");
  test_assert(hasField(*d.lib, locked, "locks") &&
              !hasField(*d.lib, locked, "transformVersion"));
  test_assert(hasField(*d.lib, read("no.type", 3, 1, ""), "transformVersion"));
  test_assert(hasField(*d.lib, read("io.versioned", 2, 3, ""), "transformVersion"));
  /* No channels at all, until the type is there. */
  const BlockHandle late = read("io.late", 0, 0, "");
  TransformTypeInfo info;
  info.name = "io.late";
  info.channels.append(PropertyDef::floatProp("x").defaultValue(PropValue::ofFloat(7.0)));
  const char *impl = "io.late#impl";
  must(registerImpl<TransformModel, FnModel>(d.rt, impl));
  FnModel *m = litestl::alloc::New<FnModel>("FnModel");
  m->fn = [](const EvalContext &, const TransformState &p) { return p; };
  must(d.rt.ext<TransformRegistry>()
           .add(std::move(info), own<TransformModel>(d.rt, impl, m).value())
           .status());
  test_assert(computeState(*d.lib, late, 0.0).ok());
  test_assert(d.obj(late).channels.size() == 1 && d.obj(late).channels.get(0) == 7.0);
}

void testVersions()
{
  VersionDoc old, middle, now;
  const Bytes v0 = old.saved(0, "size"), v1 = middle.saved(1, "scale"),
              v2 = now.saved(2, "scale");
  test_assert(now.upgrader->calls == 0);
  const uint64_t small =
      sizeof(Object) + 2 * sizeof(double); /* nothing of a file is kept */
  {
    Loaded l(now, v0);
    test_assert(l.obj("v").byteSize() > small);
    test_assert(now.upgrader->calls == 0 &&
                l.obj("v").channels.size() == 0); /* when it's asked for */
    test_assert(same(save(l.lib), v0));
    test_assert(xOf(l.lib, l.byName("v")) == 6.0 && now.upgrader->calls == 1);
    test_assert(l.obj("v").channels.get(1) == 5.0 && l.obj("v").unread().empty());
    test_assert(l.obj("v").byteSize() == small);
    test_assert(xOf(l.lib, l.byName("v")) == 6.0 && now.upgrader->calls == 1);
    /* It is of the new version then. */
    Loaded again(now, save(l.lib));
    test_assert(xOf(again.lib, again.byName("v")) == 6.0 && now.upgrader->calls == 1);
  }
  {
    Loaded l(now, v1);
    test_assert(xOf(l.lib, l.byName("v")) == 3.0 && now.upgrader->calls == 2);
  }
  {
    Loaded l(now, v2);
    test_assert(l.obj("v").channels.size() == 2 && now.upgrader->calls == 2);
    test_assert(l.obj("v").byteSize() == small);
  }
  /* Without the slot, by name. */
  {
    Loaded l(middle, v0);
    /* No upgrade, so `size` is left as it was: it stays kept whole, its def and type
     * intact (master had it in unread(), a plain value). */
    test_assert(xOf(l.lib, l.byName("v")) == 0.0 && l.obj("v").unread().empty() &&
                l.obj("v").unreadFields().size() == 1);
    test_assert(l.obj("v").channels.get(1) == 5.0);
    /* The file is of this version then, `size` still kept. */
    Loaded again(middle, save(l.lib));
    test_assert(again.obj("v").unread().empty() && again.obj("v").unreadFields().size() == 1 &&
                again.obj("v").channels.get(1) == 5.0);
    test_assert(same(save(again.lib), save(l.lib)));
  }
  /* A newer file's are kept, unread. */
  Loaded l(old, v2);
  must(evaluateScene(l.ctx));
  ObjectEval e;
  test_assert(l.sc().evaluated(l.byName("v"), e) && e.status == EvalStatus::Invalid);
  test_assert(l.obj("v").channels.size() == 0 && l.obj("v").unreadFields().size() == 2);
  test_assert(same(save(l.lib), v2));
  {
    /* A copy has its own. */
    Loaded two(old, v2);
    const BlockHandle v = two.byName("v");
    Result<IdMap> ids = duplicateBlocks(two.lib, std::span<const BlockHandle>(&v, 1));
    must(ids.status());
    const BlockHandle copy = two.lib.find(ids->find(two.lib.get(v)->id()));
    Object &c = *static_cast<Object *>(two.lib.get(copy)->clientData());
    test_assert(c.unreadFields().size() == 2);
    must(c.writeChannels(ChannelBlock(2)));
    const Object &first = *static_cast<Object *>(two.lib.get(v)->clientData());
    /* Channels end the copy's wait; nothing is dropped (master dropped its entries). */
    test_assert(c.unreadFields().size() == 2 && first.unreadFields().size() == 2);
  }
  /* Also next to channels that are put there directly, which are no named ones then. */
  l.obj("v").channels = ChannelBlock(2);
  test_assert(hasField(l.lib, l.byName("v"), "channels"));
  l.obj("v").channels = ChannelBlock();
  {
    /* Another type, and back. */
    l.ctx.setExecutor(old.ex.get());
    const TypeId id = l.obj("v").transformTypeId();
    must(writeTransformType(
        l.ctx, l.byName("v"), TypeId::of(kTrsTransform), old.trs->defaults()));
    test_assert(hasField(l.lib, l.byName("v"), "location"));
    test_assert(!hasField(l.lib, l.byName("v"), "transformVersion"));
    Loaded trs(old, save(l.lib));
    test_assert(trs.obj("v").channels.size() == old.trs->channelCount());
    l.obj("v").setTransformType("io.nothing");
    test_assert(!hasField(l.lib, l.byName("v"), "transformVersion"));
    must(writeTransformType(l.ctx, l.byName("v"), id, ChannelBlock()));
    test_assert(same(save(l.lib), v2));
    /* Channels of this build's are written after them, and read: `extra` the last one
     * this build accepts, `scale` kept (master dropped it). */
    ChannelBlock two(2);
    two.set(0, 9.0);
    must(writeTransform(l.ctx, l.byName("v"), two));
    Loaded mine(old, save(l.lib));
    test_assert(xOf(mine.lib, mine.byName("v")) == 9.0 && mine.obj("v").unread().empty() &&
                mine.obj("v").unreadFields().size() == 1 &&
                strcmp(mine.obj("v").unreadFields()[0].name.c_str(), "scale") == 0);
  }
  /* A build without the type keeps the version. */
  IoDoc none;
  Loaded without(none, v2);
  test_assert(same(save(without.lib), v2));
  test_assert(hasField(without.lib, without.byName("v"), "transformVersion"));
  ChannelBlock two(2);
  two.set(0, 4.0);
  must(writeTransform(without.ctx, without.byName("v"), two));
  Loaded numbers(now, save(without.lib));
  test_assert(xOf(numbers.lib, numbers.byName("v")) == 4.0);
  /* A type that comes after the file. */
  VersionDoc late;
  Loaded waits(late, v2);
  must(late.addType(2, "scale", true));
  test_assert(xOf(waits.lib, waits.byName("v")) == 3.0 && late.upgrader->calls == 0);
  testLittleOfAFile();
  VersionDoc large;
  test_assert(large.addType(uint32_t(1) << 31, "scale", false).code() ==
              StatusCode::InvalidArgument);
}

/* A hook that can't: whoever asks first hears of it, and the file's channels stay. */
void testFailedUpgrade()
{
  VersionDoc old, now;
  const Bytes v0 = old.saved(0, "size");
  must(now.addType(2, "scale", true));
  const auto work = now.upgrader->fn;
  for (int thrown = 0; thrown < 2; thrown++) {
    now.upgrader->calls = 0;
    now.upgrader->fn = [&](uint32_t, ChannelEntries &c) {
      c.remove("size");
      if (thrown) {
        now.rt.setStickyError(Status::error(StatusCode::Internal, "no way"));
      }
      return thrown ? Status() : Status::error(StatusCode::OutOfRange, "no way");
    };
    Loaded l(now, v0);
    Result<TransformState> s = computeState(l.lib, l.byName("v"), 0.0);
    test_assert(s.status().code() ==
                (thrown ? StatusCode::Internal : StatusCode::OutOfRange));
    test_assert(strstr(s.status().message(), "io.versioned', version 0: no way"));
    test_assert(!now.rt.hasStickyError() && now.upgrader->calls == 1);
    must(evaluateScene(l.ctx));
    ObjectEval e;
    test_assert(l.sc().evaluated(l.byName("v"), e) && e.status == EvalStatus::Invalid);
    test_assert(now.upgrader->calls == 1 && same(save(l.lib), v0));
    /* An error that is there already is another one's, and it isn't tried then. */
    Loaded l2(now, v0);
    now.rt.setStickyError(Status::error(StatusCode::Internal, "before"));
    l2.obj("v").resolve();
    test_assert(now.upgrader->calls == 1);
    test_assert(strcmp(now.rt.takeStickyError().message(), "before") == 0);
    now.upgrader->fn = work;
    test_assert(xOf(l2.lib, l2.byName("v")) == 6.0);
  }
}

/* ---- references in what waits for its transform type (plan §3.5, the Object suspects)
 * ---- */

/* An object of a file whose type isn't there, with a pointer field of a name no own field
 * has: kept whole in unreadFields(), as the channel that waits is. */
BlockHandle waitingObject(IoDoc &d, BlockHandle target, const char *type)
{
  ObjectFields f(d, typedRecord(type));
  f.value("transformType", PropValue::ofString(type))
      .value("x", PropValue::ofFloat(1))
      .pointer("linked", target);
  BlockHandle h;
  must(readInto(d, kObjectType, f.payload(), &h));
  test_assert(d.objRaw(h).unread().empty() && d.objRaw(h).unreadFields().size() == 2);
  test_assert(d.lib->usersOf(target).size() == 1);
  return h;
}

/* Channels written to such an object end the wait; what waited stays kept, the pointer
 * field and its target too (master dropped both: nothing is dropped by an edit now, and
 * the channels written after the kept fields are the ones a reader takes). */
void testWriteKeepsWaitingRefs()
{
  IoDoc d;
  const BlockHandle target = d.loose("target");
  const BlockHandle h = waitingObject(d, target, "no.such.type");
  RelationsWatch watch(*d.lib);
  ChannelBlock two(2);
  two.set(0, 4.0);
  must(writeTransform(*d.ctx, h, two));
  test_assert(d.objRaw(h).unread().empty() && d.objRaw(h).unreadFields().size() == 2);
  test_assert(d.lib->usersOf(target).size() == 1);
  watch.check("writeTransform", 0, 0);
}

/* The type comes, and its upgrade drops the field with the reference (master's
 * testResolveRewritesRefs). A read through the Transformable, which is const, doesn't keep
 * that; readObject does, and reports it. */
void testResolveRewritesRefs()
{
  VersionDoc d;
  const BlockHandle target = d.loose("target");
  const BlockHandle h = waitingObject(d, target, "io.versioned");
  must(d.addType(2, "scale", true));
  d.upgrader->fn = [](uint32_t, ChannelEntries &c) {
    c.remove("linked");
    return Status();
  };
  RelationsWatch watch(*d.lib);
  ObjectInfo info;
  ChannelBlock channels;
  d.objRaw(h).read(info, channels);
  test_assert(d.objRaw(h).unreadFields().size() == 2 && d.upgrader->calls == 1);
  watch.check("a read", 0, 0);
  must(computeState(*d.lib, h, 0.0).status());
  test_assert(d.objRaw(h).unreadFields().size() == 1 && d.lib->usersOf(target).size() == 0);
  watch.check("readObject", 0, 1);
  /* One that leaves the references is kept by any read, the pointer field whole. */
  const BlockHandle other = waitingObject(d, target, "io.versioned");
  d.upgrader->fn = [](uint32_t, ChannelEntries &) { return Status(); };
  d.objRaw(other).read(info, channels);
  test_assert(channels.size() == 2 && d.objRaw(other).unreadFields().size() == 2);
  test_assert(strcmp(d.objRaw(other).unreadFields()[1].name.c_str(), "linked") == 0 &&
              d.objRaw(other).unreadFields()[1].refs.size() == 1);
  watch.check("a read that resolves", 0, 0);
}

void testEntries()
{
  Vector<BlockEntry> e;
  ChannelEntries c(e);
  e.append(detail::valueField("a", PropValue::ofFloat(1)));
  e.append(detail::valueField("a", PropValue::ofFloat(2)));
  BlockEntry raw = detail::valueField("raw", PropValue::ofFloat(1));
  raw.unknownTag = 200;
  e.append(raw);
  test_assert(c.get("a") == PropValue::ofFloat(2) && c.get("b").isUndefined() &&
              c.get("raw").isUndefined());
  test_assert(!c.rename("b", "a") && !c.remove("b") && e.size() == 3);
  test_assert(c.rename("a", "a") && e.size() == 3);
  test_assert(c.rename("a", "raw") && e.size() == 2 &&
              c.get("raw") == PropValue::ofFloat(2));
  c.set("raw", PropValue::ofFloat(5));
  test_assert(e.size() == 1 && c.get("raw") == PropValue::ofFloat(5));
  test_assert(c.remove("raw") && e.size() == 0);
}

/* ---- memory ---- */

/* What a load says it needs, for each object. */
void testLoadCost()
{
  IoDoc d;
  constexpr int kObjects = 2000;
  BlockHandle last;
  for (int i = 0; i < kObjects; i++) {
    const BlockHandle h = d.object(("o" + std::to_string(i)).c_str(), 1.0);
    if (last) {
      d.setParent(h, last);
    }
    last = h;
  }
  const Bytes bytes = save(*d.lib);
  uint64_t low = 0, high = uint64_t(1) << 30;
  while (low + 10000 < high) {
    const uint64_t at = (low + high) / 2;
    Library lib(&d.rt);
    Context ctx(&d.rt, &lib, d.ctx->root());
    LoadOptions options;
    options.limits.maxBytes = at;
    Result<LoadReport> r = loadLibrary(ctx, view(bytes), options);
    (r.ok() && r->issues.total == 0 ? high : low) = at;
  }
  /* Fields kept whole (unreadFields()): what a load charges for each, against the
   * litestl heap each holds after it and the most the load held at once (peakOf). Of
   * names of 8, 100 and 1,000 bytes, values and lists, of a typed object and a waiting one.
   */
  const auto limitOf = [&](const Bytes &file) {
    uint64_t lo = 0, hi = uint64_t(1) << 30;
    while (lo + 256 < hi) {
      const uint64_t at = (lo + hi) / 2;
      (loadsWithin(d, file, at) ? hi : lo) = at;
    }
    return hi;
  };
  const auto heapOf = [&](const Bytes &file, uint64_t *peak) {
    Library lib(&d.rt);
    Context ctx(&d.rt, &lib, d.ctx->root());
    const size_t before = litestl::alloc::getMemorySize();
    *peak = peakOf([&] { must(loadLibrary(ctx, view(file)).status()); });
    return uint64_t(litestl::alloc::getMemorySize() - before);
  };
  uint64_t basePeak = 0;
  const uint64_t baseLimit = limitOf(bytes), baseHeap = heapOf(bytes, &basePeak);
  for (const int nameBytes : {8, 100, 1000}) {
    const int kept = nameBytes == 1000 ? 300 : 3000;
    for (const int form : {0, 1, 2, 3}) {
      const bool list = form & 1, waiting = form & 2;
      ObjectFields f(d,
                     waiting ? "coredcc.Object:io.gone:0"
                             : "coredcc.Object:core.transform.trs:0");
      for (int i = 0; i < kept; i++) {
        std::string name = (list ? "l" : "x") + std::to_string(i);
        name.resize(size_t(nameBytes), 'n');
        Vector<PropValue> one;
        one.append(PropValue::ofFloat(i));
        f.plain(name.c_str(), list ? PropValue::ofList(std::move(one)) : PropValue::ofFloat(i));
      }
      f.value("transformType", PropValue::ofString(waiting ? "io.gone" : kTrsTransform));
      BlockHandle h;
      d.lib->setAuditRelations(false);
      must(readInto(d, kObjectType, f.payload(), &h));
      test_assert(d.obj(h).unreadFields().size() == kept && d.obj(h).unread().empty());
      d.lib->setFlag(h, BlockFlags::Root, true);
      const Bytes large = save(*d.lib);
      uint64_t peak = 0;
      const uint64_t limit = limitOf(large), heap = heapOf(large, &peak);
      const double charged = double(limit - baseLimit) / kept,
                   held = double(heap - baseHeap) / kept,
                   most = double(peak > basePeak ? peak - basePeak : 0) / kept;
      printf("a field kept whole, a %d-byte name, %s%s: %.0f bytes charged, %.0f held after "
             "the load, %.0f at most during it\n",
             nameBytes, list ? "a list" : "a value", waiting ? ", waiting" : "", charged, held,
             most);
      /* What stays, what a Vector growing by half holds while it moves (2.5 times its
       * count), and the most seen at once. */
      test_assert(charged >= 1.5 * held && charged >= most);
      /* A limit under what it held at most refuses it; one at the charge loads it. */
      test_assert(loadsWithin(d, large, limit));
      test_assert(!loadsWithin(d, large, baseLimit + uint64_t(kept * std::max(held, most)) - 1));
      d.lib->setFlag(h, BlockFlags::Root, false);
      must(d.lib->collect().status());
    }
  }
  printf("a load takes %d bytes of its limit for an object\n", int(high / kObjects));
  test_assert(high / kObjects < 5000);
}

} // namespace

int main()
{
  testLooseParents();
  testDeletedParent();
  testObjectFields();
  testNullPointerField();
  testSceneFields();
  testVersions();
  testFailedUpgrade();
  testWriteKeepsWaitingRefs();
  testResolveRewritesRefs();
  testEntries();
  testLoadCost();
  return test_end();
}
