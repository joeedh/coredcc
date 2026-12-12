/* Objects of a transform type at another version than the file's (the upgrade, a failed
 * one, what a file keeps when there are no unread entries), and the references of objects
 * that wait for their type. Split from test_scene_formats.cc. */
#include "io_doc.h"

#include "coredcc/lib/duplicate.h"

#include "relations_watch.h"

#include <functional>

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
    /* Channels of this build's are written after them, and read back by position (this
     * build's layout): this build's own `extra` stands, and the newer build's `scale` and
     * `extra` stay kept (master dropped `scale` and consumed `extra`). */
    ChannelBlock two(2);
    two.set(0, 9.0);
    must(writeTransform(l.ctx, l.byName("v"), two));
    Loaded mine(old, save(l.lib));
    test_assert(xOf(mine.lib, mine.byName("v")) == 9.0 && mine.obj("v").unread().empty() &&
                mine.obj("v").unreadFields().size() == 2 &&
                strcmp(mine.obj("v").unreadFields()[0].name.c_str(), "scale") == 0 &&
                strcmp(mine.obj("v").unreadFields()[1].name.c_str(), "extra") == 0);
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

} // namespace

int main()
{
  testVersions();
  testFailedUpgrade();
  testWriteKeepsWaitingRefs();
  testResolveRewritesRefs();
  return test_end();
}
