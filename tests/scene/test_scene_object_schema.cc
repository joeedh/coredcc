/* coredcc.Object's payload as fields of a schema (docs/plans/2026-12-12-object-schema.md):
 * channel values exactly as written, one rule whenever the type registers, record names,
 * the form before schemas, numbered and pending objects, and what goes through history. */
#include "io_doc.h"

#include "coredcc/command/block_snapshot.h"
#include "coredcc/lib/duplicate.h"

#include <bit>
#include <limits>

test_init;

using namespace scene_test;

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

double nanWith(uint64_t payload)
{
  return std::bit_cast<double>(uint64_t(0x7ff8000000000000ull) | payload);
}

/* A transform type `name` with `channels`, and a model that leaves the parent's state. */
void addType(IoDoc &d, const char *name, Vector<PropertyDef> channels, uint32_t version = 0)
{
  const std::string impl = std::string(name) + "#impl";
  must(registerImpl<TransformModel, FnModel>(d.rt, impl.c_str()));
  FnModel *m = litestl::alloc::New<FnModel>("FnModel");
  m->fn = [](const EvalContext &, const TransformState &p) { return p; };
  Result<Owned<TransformModel>> owned = own<TransformModel>(d.rt, impl.c_str(), m);
  must(owned.status());
  TransformTypeInfo info;
  info.name = name;
  info.version = version;
  for (PropertyDef &c : channels) {
    info.channels.append(std::move(c));
  }
  must(d.rt.ext<TransformRegistry>().add(std::move(info), std::move(owned).value()).status());
}

/* A ranged Float and Vec3, and a Vec2, Vec4 and Quat. */
Vector<PropertyDef> rangedChannels()
{
  Vector<PropertyDef> c;
  c.append(PropertyDef::floatProp("x").range(0, 1));
  c.append(PropertyDef::vecProp("v", 3).range(0, 1));
  c.append(PropertyDef::vecProp("p", 2));
  c.append(PropertyDef::vecProp("q", 4).range(-1, 1));
  c.append(PropertyDef::quatProp("r"));
  return c;
}

BlockHandle objectOf(IoDoc &d, const char *name, const char *type)
{
  Result<BlockHandle> h = newObject(*d.lib, name, type);
  must(h.status());
  must(d.sc().add(*d.lib, d.scene, *h));
  return *h;
}

/* The record type name of a block's payload. */
std::string recordOf(Library &lib, BlockHandle h)
{
  const Result<BlockPayload> p = writePayload(lib, h);
  must(p.status());
  return p.ok() && p->schema ? std::string(p->schema->type().name()) : std::string();
}

} // namespace

/* NaN with a payload, infinities, -0.0 and values outside a channel's range, of each kind
 * a channel holds as doubles, read back bit for bit; a numbered object's too. */
static void testExactValues()
{
  IoDoc d;
  addType(d, "io.ranged", rangedChannels());
  const BlockHandle h = objectOf(d, "o", "io.ranged");
  const double values[] = {nanWith(0x1234),
                           5.0,
                           -kInf,
                           -0.0,
                           nanWith(7),
                           kInf,
                           -3.0,
                           1e300,
                           nanWith(1),
                           2.0,
                           -0.0,
                           kInf,
                           -kInf,
                           nanWith(99)};
  ChannelBlock &c = d.obj(h).channels;
  test_assert(c.size() == int32_t(std::size(values)));
  for (int i = 0; i < int(std::size(values)); i++) {
    c.set(i, values[i]);
  }
  const BlockHandle n = objectOf(d, "n", kTrsTransform);
  d.obj(n).channels = ChannelBlock(3);
  d.obj(n).channels.set(1, nanWith(0xbeef));
  d.obj(n).channels.set(2, -0.0);
  test_assert(recordOf(*d.lib, h) == "coredcc.Object:io.ranged:0" &&
              recordOf(*d.lib, n) == "coredcc.Object");
  const Bytes bytes = save(*d.lib);
  Loaded l(d, bytes);
  test_assert(sameChannels(l.obj("o").channels, c) && l.obj("o").unread().empty());
  test_assert(sameChannels(l.obj("n").channels, d.obj(n).channels));
  test_assert(same(save(l.lib), bytes));
}

/* A file whose channels this build's type refuses in part, with a NaN channel and a field
 * kept whole: the same channels and lists, by content, whether the type registers before
 * the load or after it. */
static void testTypeBeforeOrAfter()
{
  IoDoc a;
  a.addEveryKind();
  a.lib->setAuditRelations(false);
  ObjectFields other(a);
  other.pointer("link", a.loose("target"));
  ObjectFields f(a, typedRecord("io.type"));
  f.keep(other)
      .value("transformType", PropValue::ofString("io.type"))
      .value("on", PropValue::ofBool(true))
      .value("size", PropValue::ofFloat(2.5))
      .value("count", PropValue::ofInt(7))
      .value("mode", PropValue::ofString("THREE"))
      .value("extra", PropValue::ofVec3(8, 9, 10))
      .value("at", PropValue::ofVec2(nanWith(0x77), 12));
  BlockHandle h;
  must(readInto(a, kObjectType, f.payload(), &h));
  must(a.sc().add(*a.lib, a.scene, h));
  test_assert(a.obj(h).unread().empty() && a.obj(h).unreadFields().size() == 1);
  const Bytes bytes = save(*a.lib);
  IoDoc before, after;
  before.addEveryKind(1);
  Loaded b(before, bytes);
  Loaded l(after, bytes);
  /* Waiting: the eight channels A wrote and `link`, kept whole. */
  test_assert(l.obj("read").channels.size() == 0 && l.obj("read").unreadFields().size() == 9 &&
              l.obj("read").unread().empty());
  after.addEveryKind(1);
  ObjectInfo info;
  ChannelBlock read;
  l.obj("read").read(info, read);
  const Object &x = b.obj("read"), &y = l.obj("read");
  test_assert(sameChannels(x.channels, y.channels) && x.channels.size() > 0);
  test_assert(sameBits(x.channels.get(4), nanWith(0x77))); /* at.x, B's */
  /* link, and size 2.5, mode THREE, extra: refused; all kept whole, in the file's order. */
  test_assert(x.unread().empty() && y.unread().empty());
  test_assert(x.unreadFields().size() == 4 && x.unreadFields() == y.unreadFields());
  test_assert(same(save(b.lib), save(l.lib)));
}

/* Bool, Int and Enum channels hold doubles that their kinds don't: a save writes them by
 * the kind, as master's decodeChannels did, so 0.5 comes back 1, 2.5 comes back 3, and an
 * Enum number no item has comes back as the first item. Pinned, not chosen here. */
static void testLossyKinds()
{
  IoDoc d;
  Vector<PropertyDef> c;
  c.append(PropertyDef::boolProp("b"));
  c.append(PropertyDef::intProp("i"));
  PropertyDef e = PropertyDef::enumProp("e");
  e.item("A", 5).item("B", 7).defaultValue(PropValue::ofEnum(7));
  c.append(std::move(e));
  addType(d, "io.lossy", std::move(c));
  const BlockHandle h = objectOf(d, "o", "io.lossy");
  d.obj(h).channels.set(0, 0.5);
  d.obj(h).channels.set(1, 2.5);
  d.obj(h).channels.set(2, 6.0);
  Loaded l(d, save(*d.lib));
  const ChannelBlock &got = l.obj("o").channels;
  test_assert(got.get(0) == 1.0 && got.get(1) == 3.0 && got.get(2) == 5.0);
}

/* Names of transform types that a record name holds, and names it can't. */
static void testRecordNames()
{
  IoDoc d;
  addType(d, "io:colon.type", rangedChannels(), 12);
  const BlockHandle colon = objectOf(d, "colon", "io:colon.type");
  d.obj(colon).channels.set(0, 0.25);
  test_assert(recordOf(*d.lib, colon) == "coredcc.Object:io:colon.type:12");
  const std::string longName = "io." + std::string(1100, 'l');
  addType(d, longName.c_str(), rangedChannels());
  const BlockHandle tooLong = objectOf(d, "long", longName.c_str());
  d.obj(tooLong).channels.set(0, 0.5);
  test_assert(recordOf(*d.lib, tooLong) == "coredcc.Object");
  test_assert(recordOf(*d.lib, d.loose("trs")) == "coredcc.Object:core.transform.trs:0");
  Loaded l(d, save(*d.lib));
  test_assert(l.obj("colon").channels.get(0) == 0.25 && l.obj("long").channels.get(0) == 0.5);
  test_assert(strcmp(l.obj("long").transformType().c_str(), longName.c_str()) == 0);

  /* Names that aren't an object's, and fields that disagree with the name. */
  for (const char *bad : {"coredcc.Objects",
                          "coredcc.Object:core.transform.trs",
                          "coredcc.Object:core.transform.trs:00",
                          "coredcc.Object:core.transform.trs:2147483648"})
  {
    ObjectFields f(d, bad);
    f.value("transformType", PropValue::ofString(kTrsTransform));
    test_assert(isError(readInto(d, kObjectType, f.payload()), StatusCode::InvalidArgument));
  }
  ObjectFields version(d, typedRecord(kTrsTransform, 1));
  version.value("transformType", PropValue::ofString(kTrsTransform));
  test_assert(isError(readInto(d, kObjectType, version.payload()), StatusCode::InvalidArgument));
  ObjectFields type(d, typedRecord(kTrsTransform));
  type.value("transformType", PropValue::ofString("core.transform.matrix"));
  test_assert(isError(readInto(d, kObjectType, type.payload()), StatusCode::InvalidArgument));
}

/* A payload of the form before schemas fails with the words of the issue. A whole file of
 * them: test_library_v1. Version 0, or a version 1 with a schema, is damage (a later
 * version lib refuses). */
static void testOldForm()
{
  IoDoc d;
  BlockWriter out(*d.lib);
  out.entry(detail::valueField("transformType", PropValue::ofString(kTrsTransform)));
  const Status s = readInto(d, kObjectType, *PayloadAccess::take(out, 1));
  test_assert(s.code() == StatusCode::Unsupported &&
              strcmp(s.message(),
                     "this object was saved before objects had a schema, and only a build "
                     "from before that change can read it: this build keeps it and saves it "
                     "unchanged, so open the file in such a build to work with it") == 0);
  const auto damaged = [&](const BlockPayload &p, const char *words) {
    const Status r = readInto(d, kObjectType, p);
    return r.code() == StatusCode::InvalidArgument && strcmp(r.message(), words) == 0;
  };
  BlockWriter two(*d.lib);
  two.entry(detail::valueField("transformType", PropValue::ofString(kTrsTransform)));
  test_assert(damaged(*PayloadAccess::take(two, 2),
                      "an object payload without a schema: the file is damaged"));
  BlockWriter zero(*d.lib);
  zero.entry(detail::valueField("transformType", PropValue::ofString(kTrsTransform)));
  test_assert(damaged(*PayloadAccess::take(zero, 0),
                      "an object payload of version 0: the file is damaged"));
  ObjectFields f(d);
  f.value("transformType", PropValue::ofString(kTrsTransform));
  BlockPayload one = f.payload();
  one.version = 1;
  test_assert(damaged(one, "an object payload of version 1, with a schema: the file is damaged"));
}

/* A numbered payload names its type: one without, or with an empty name, is damage, not
 * an object of type "". */
static void testNoTypeName()
{
  IoDoc d;
  const char *words = "an object payload without a transform type: the file is damaged";
  ObjectFields none(d, "coredcc.Object");
  none.value("flags", PropValue::ofInt(1));
  Status s = readInto(d, kObjectType, none.payload());
  test_assert(s.code() == StatusCode::InvalidArgument && strcmp(s.message(), words) == 0);
  ObjectFields empty(d, "coredcc.Object");
  empty.value("transformType", PropValue::ofString(""));
  s = readInto(d, kObjectType, empty.payload());
  test_assert(s.code() == StatusCode::InvalidArgument && strcmp(s.message(), words) == 0);
  /* Typed, the record names it: an empty field disagrees with it. */
  ObjectFields typed(d);
  typed.value("transformType", PropValue::ofString(""));
  test_assert(isError(readInto(d, kObjectType, typed.payload()), StatusCode::InvalidArgument));
}

/* Numbered channels are Floats, or Ints a double holds; any other item refuses the list,
 * which is then kept whole. */
static void testNumberedItems()
{
  IoDoc d;
  const auto read = [&](std::initializer_list<int64_t> items) {
    Vector<PropValue> list;
    for (int64_t i : items) {
      list.append(PropValue::ofInt(i));
    }
    ObjectFields f(d, detail::kObjectRecord);
    f.value("transformType", PropValue::ofString(kTrsTransform))
        .field(PropertyDef::listProp("channels", PropertyDef::intProp("item")),
               PropValue::ofList(std::move(list)));
    BlockHandle h;
    must(readInto(d, kObjectType, f.payload(), &h));
    return h;
  };
  const BlockHandle whole = read({5, -6});
  test_assert(d.obj(whole).channels.size() == 2 && d.obj(whole).channels.get(1) == -6.0);
  const BlockHandle large = read({5, (int64_t(1) << 53) + 1});
  test_assert(sameChannels(d.obj(large).channels, d.trs->defaults()) &&
              d.obj(large).unreadFields().size() == 1);
}

/* A type with a channel named like an object's own field is written numbered, with its
 * locks by number, and read back. */
static void testOwnName()
{
  IoDoc d;
  Vector<PropertyDef> c;
  c.append(PropertyDef::floatProp("flags"));
  c.append(PropertyDef::floatProp("y"));
  addType(d, "io.flagged", std::move(c));
  const BlockHandle h = objectOf(d, "f", "io.flagged");
  d.obj(h).channels.set(0, 3.5);
  d.obj(h).flags = ObjectFlags::Hidden;
  must(d.obj(h).setLocks(2));
  test_assert(recordOf(*d.lib, h) == "coredcc.Object");
  Loaded l(d, save(*d.lib));
  const Object &o = l.obj("f");
  ObjectInfo info;
  ChannelBlock read;
  o.read(info, read);
  test_assert(read.size() == 2 && read.get(0) == 3.5 && o.flags == ObjectFlags::Hidden);
  test_assert(info.locks == 2 && strcmp(o.transformType().c_str(), "io.flagged") == 0);
}

/* An object whose type isn't there is written back with what it read: its channels, the
 * fields of other builds, all of it; the type then reads them. */
static void testPendingWrittenBack()
{
  IoDoc a;
  a.addEveryKind();
  const BlockHandle h = objectOf(a, "odd", "io.type");
  a.obj(h).channels.set(1, 2.5);
  const Bytes bytes = save(*a.lib);
  IoDoc none;
  {
    Loaded l(none, bytes);
    test_assert(l.obj("odd").unreadFields().size() == 8 && same(save(l.lib), bytes));
  }
  /* With fields of other builds. */
  ObjectFields other(none);
  const BlockHandle target = none.loose("target");
  other.pointer("link", target).value("later", PropValue::ofInt(4));
  ObjectFields f(none, typedRecord("io.type"));
  f.keep(other)
      .plain("loose", PropValue::ofString("x"))
      .value("transformType", PropValue::ofString("io.type"))
      .value("size", PropValue::ofFloat(6.0))
      .value("mode", PropValue::ofString("TWO"))
      .value("unknown", PropValue::ofVec2(1, 2));
  none.lib->setAuditRelations(false);
  BlockHandle p;
  must(readInto(none, kObjectType, f.payload(), &p));
  const Object &o = none.obj(p);
  /* Everything but the own fields waits, kept whole: link, later, loose, size, mode,
   * unknown. */
  test_assert(o.unread().empty() && o.unreadFields().size() == 6);
  const Result<BlockPayload> again = writePayload(*none.lib, p);
  must(again.status());
  BlockHandle p2;
  must(readInto(none, kObjectType, *again, &p2));
  test_assert(none.obj(p2).unreadFields() == o.unreadFields());
  test_assert(same(writePayload(*none.lib, p2)->bytes, again->bytes));
  none.addEveryKind();
  ObjectInfo info;
  ChannelBlock read;
  none.obj(p2).read(info, read);
  /* size and mode taken; link, later, loose and unknown stay as they came. */
  test_assert(read.get(1) == 6.0 && read.get(3) == 2.0 && none.obj(p2).unread().empty() &&
              none.obj(p2).unreadFields().size() == 4);
}

/* A Runtime that knows nothing of objects lists an object's fields by name. */
static void testForeignReader()
{
  IoDoc d;
  const BlockHandle h = d.object("o", 4.0);
  const Result<BlockPayload> p = writePayload(*d.lib, h);
  must(p.status());
  Runtime bare;
  Library lib(&bare);
  const Result<FieldValues> v = readPayloadFields(lib, *p);
  test_assert(v.ok());
  test_assert(v.ok() &&
              v->fields.field("transformType") == PropValue::ofString(kTrsTransform));
  const std::optional<PropValue> at = v.ok() ? v->fields.field("location") : std::nullopt;
  test_assert(at && *at == PropValue::ofVec3(4, 0, 0));
}

/* Payloads of one object with a field of another build, written and read 10,000 times
 * outside a load: no waiting plan is made, and the field stays. */
static void testPlansBounded()
{
  IoDoc d;
  ObjectFields other(d);
  other.value("later", PropValue::ofInt(1));
  ObjectFields f(d);
  f.keep(other).value("transformType", PropValue::ofString(kTrsTransform));
  BlockHandle h;
  must(readInto(d, kObjectType, f.payload(), &h));
  ObjectLayouts &layouts = d.rt.ext<ObjectLayouts>();
  int64_t most = 0;
  for (int i = 0; i < 10000; i++) {
    const Result<BlockPayload> p = writePayload(*d.lib, h);
    must(p.status());
    must(assignPayload(*d.lib, h, *p));
    most = std::max(most, layouts.pendingPlans());
  }
  test_assert(most == 0 && d.obj(h).unreadFields().size() == 1 && d.obj(h).unread().empty());
}

/* What a waiting object keeps counts toward a load's limit: 2,000 channels of a type that
 * isn't there, each kept whole, cost at least what each holds. */
static void testWaitingCost()
{
  IoDoc d;
  constexpr int kChannels = 2000;
  ObjectFields f(d, typedRecord("io.gone"));
  f.value("transformType", PropValue::ofString("io.gone"));
  for (int i = 0; i < kChannels; i++) {
    f.value(("c" + std::to_string(i)).c_str(), PropValue::ofFloat(i));
  }
  BlockHandle h;
  must(readInto(d, kObjectType, f.payload(), &h));
  d.lib->setFlag(h, BlockFlags::Root, true);
  const Bytes bytes = save(*d.lib);
  uint64_t low = 0, high = uint64_t(1) << 30;
  while (low + 1000 < high) {
    const uint64_t at = (low + high) / 2;
    Library lib(&d.rt);
    Context ctx(&d.rt, &lib, d.ctx->root());
    LoadOptions options;
    options.limits.maxBytes = at;
    Result<LoadReport> r = loadLibrary(ctx, view(bytes), options);
    (r.ok() && r->issues.total == 0 ? high : low) = at;
  }
  test_assert(high > kChannels * (3 * sizeof(BlockEntry) + 64));
}

/* Undo, duplicate and append of typed, numbered and pending objects. */
static void testHistory()
{
  IoDoc a;
  a.addEveryKind();
  objectOf(a, "pending", "io.type");
  const Bytes withType = save(*a.lib);
  IoDoc d;
  const BlockHandle typed = d.object("typed", 1.0), numbered = d.object("numbered", 2.0);
  d.obj(numbered).channels = ChannelBlock(3);
  d.obj(numbered).channels.set(0, 9.0);
  must(appendLibrary(*d.ctx, view(withType)).status());
  const BlockHandle pending = d.byName("pending");
  test_assert(pending && d.obj(pending).unreadFields().size() == 8);
  must(d.sc().add(*d.lib, d.scene, pending));
  const ChannelBlock was = d.obj(numbered).channels;
  for (BlockHandle h : {typed, numbered, pending}) {
    const Result<BlockPayload> snapshot = writePayload(*d.lib, h);
    must(snapshot.status());
    d.obj(h).flags = ObjectFlags::Hidden;
    must(assignPayload(*d.lib, h, *snapshot));
    test_assert(d.obj(h).flags == ObjectFlags::None);
    Result<IdMap> ids = duplicateBlocks(*d.lib, std::span<const BlockHandle>(&h, 1));
    must(ids.status());
    const Object &copy = d.obj(d.lib->find(ids->find(d.idOf(h))));
    test_assert(sameChannels(copy.channels, d.obj(h).channels) &&
                copy.unreadFields() == d.obj(h).unreadFields());
  }
  test_assert(sameChannels(d.obj(numbered).channels, was));
  test_assert(d.obj(pending).unreadFields().size() == 8 && d.obj(pending).channels.size() == 0);
  /* Undo of a command on each. */
  for (BlockHandle h : {typed, numbered, pending}) {
    const ChannelBlock before = d.obj(h).channels;
    const std::string path =
        "scene.objects[\"" + std::string(d.lib->get(h)->name().c_str()) + "\"].flags";
    must(setValueUndo(*d.ctx, path, PropValue::ofFlags(uint64_t(ObjectFlags::Hidden))));
    test_assert(d.obj(h).flags == ObjectFlags::Hidden);
    d.undo();
    test_assert(d.obj(h).flags == ObjectFlags::None && sameChannels(d.obj(h).channels, before));
  }
  test_assert(d.obj(pending).unreadFields().size() == 8);
  Loaded l(d, save(*d.lib));
  test_assert(l.obj("pending").unreadFields().size() == 8 &&
              sameChannels(l.obj("numbered").channels, was));
}

int main()
{
  testExactValues();
  testTypeBeforeOrAfter();
  testLossyKinds();
  testRecordNames();
  testOldForm();
  testNoTypeName();
  testNumberedItems();
  testOwnName();
  testPendingWrittenBack();
  testForeignReader();
  testPlansBounded();
  testWaitingCost();
  testHistory();
  return test_end();
}
