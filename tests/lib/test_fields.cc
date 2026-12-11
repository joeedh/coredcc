/* Payloads of fields (plan A5 §4.5, stage F2): a bag of every kind round-trips through
 * both forms of fields, an entries payload reads through fields, what a read forgives,
 * the fast path and the matchFields path both coerce, and what the writer refuses. */
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/payload_access.h"

#include "fields_fixture.h"

#include <cstring>

test_init;

using namespace fields_test;

namespace {

PropValue runtimePointer(uint64_t owner, StructId type)
{
  StableRef r;
  r.owner = OwnerKey::ofRuntime(owner);
  r.key.append(KeySegment::member("verts"));
  r.key.append(KeySegment::stringKey("a key"));
  r.key.append(KeySegment::ofHandle(3));
  r.type = type;
  return PropValue::ofPointer(r);
}

PropValue mat4()
{
  double m[16];
  for (int i = 0; i < 16; i++) {
    m[i] = i * 0.5 - 3;
  }
  return PropValue::ofComponents(PropValue::Type::Mat4, m);
}

const char *const kNames[] = {"on",  "count", "size",  "label", "blob", "at",
                              "pos", "color", "rot",   "xform", "mode", "bits",
                              "kind", "target", "ints", "links", "pair", "stops"};

/* Every field but `label` set; a list with an absent item, nested struct values. */
BlockHandle fillEvery(FldWorld &w, const char *name, BlockHandle a, BlockHandle b)
{
  const BlockHandle h = w.make(name);
  const uint8_t blob[4] = {0, 0xff, 7, 0};
  w.set(h, "on", PropValue::ofBool(true));
  w.set(h, "count", PropValue::ofInt(-1234567890123));
  w.set(h, "size", PropValue::ofFloat(2.5));
  w.set(h, "blob", PropValue::ofBytes(blob));
  w.set(h, "at", PropValue::ofVec2(1, -2));
  w.set(h, "pos", PropValue::ofVec3(1e-300, 0, -0.0));
  w.set(h, "color", PropValue::ofVec4(0.1, 0.2, 0.3, 1));
  w.set(h, "rot", PropValue::ofQuat(0, 0, 0, 1));
  w.set(h, "xform", mat4());
  w.set(h, "mode", PropValue::ofEnum(5)); /* by number: item C, the third */
  w.set(h, "bits", PropValue::ofFlags(1 | 4));
  w.set(h, "kind", PropValue::ofEnum(7)); /* an item the dynamic hook adds */
  w.set(h, "target", runtimePointer(TypeId::of("test.Thing").value, kMesh));
  w.set(h, "ints", list({PropValue::ofInt(3), PropValue::ofInt(-4)}));
  w.set(h,
        "links",
        list({pointerTo(w.id(a)), PropValue(), pointerTo(w.id(b), "faces"), pointerTo(w.id(a))}));
  w.set(h,
        "pair",
        structOf({{"a", pointerTo(w.id(b))},
                  {"n", PropValue::ofInt(9)},
                  {"inner", structOf({{"x", PropValue::ofFloat(0.5)}, {"tag", PropValue::ofString("t")}})}}));
  w.set(h,
        "stops",
        list({structOf({{"position", PropValue::ofFloat(0.25)}, {"mode", PropValue::ofEnum(1)}}),
              structOf({{"position", PropValue::ofFloat(1)}, {"mode", PropValue::ofEnum(0)}})}));
  return h;
}

bool sameFields(FldWorld &w, BlockHandle x, BlockHandle y)
{
  bool same = true;
  for (const char *name : kNames) {
    if (w.isSet(x, name) != w.isSet(y, name) || !(w.get(x, name) == w.get(y, name))) {
      fprintf(stderr, "'%s' differs\n", name);
      same = false;
    }
  }
  return same;
}

bool sameBytesOf(const BlockPayload &a, const BlockPayload &b)
{
  return a.bytes.size() == b.bytes.size() &&
         memcmp(a.bytes.data(), b.bytes.data(), size_t(a.bytes.size())) == 0 &&
         a.refs.size() == b.refs.size();
}

} // namespace

static void test_every_kind()
{
  FldWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b");
  const BlockHandle h = fillEvery(w, "h", a, b);
  test_assert(!w.isSet(h, "label"));

  for (const Shape write : {Shape::Fields, Shape::View}) {
    for (const Shape read : {Shape::Fields, Shape::View}) {
      w.fld.write = write;
      w.fld.read = read;
      BlockPayload p;
      Result<BlockHandle> back = w.through(h, "back", &p);
      test_assert(back.ok() && p.schema && sameSchema(p.schema, w.fld.layout.schema()));
      test_assert(p.refs.size() == 4); /* three links, and pair.a; the null item has none */
      test_assert(sameFields(w, h, *back) && w.f(*back).unread.size() == 0);
      test_assert(w.get(*back, "links").listItem(1).isUndefined());
      /* Written again, the same bytes. */
      Result<BlockPayload> again = writePayload(w.lib, *back);
      test_assert(again.ok() && sameBytesOf(*again, p));
    }
  }
  w.fld.write = w.fld.read = Shape::Fields;

  /* A pointer into a Runtime owner of a name no one registered: by raw id. */
  w.set(h, "target", runtimePointer(TypeId::of("owner:tool").value, kMesh));
  /* A pointer set, whose cell a remap then nulled: a pointer with no parts. */
  w.set(h, "pair", structOf({{"n", PropValue::ofInt(1)}}));
  Result<BlockHandle> back = w.through(h, "back");
  test_assert(back.ok() && sameFields(w, h, *back));
  w.set(h, "target", pointerTo(w.id(a)));
  w.f(h).refs.cell("target").target = BlockId();
  w.lib.noteRefsChanged();
  test_assert(w.isSet(h, "target") && w.get(h, "target").isUndefined());
  /* The field is present, with no parts; a bag reads it back as it reads a null entry,
   * Undefined and not set. */
  BlockPayload np;
  Result<BlockHandle> nulled = w.through(h, "nulled", &np);
  test_assert(nulled.ok() && w.get(*nulled, "target").isUndefined() &&
              !w.isSet(*nulled, "target") && np.refs.size() == 3);
  test_assert(w.f(h).refs.reset(w.f(h).bag, "target").ok());
  Result<BlockPayload> unset = writePayload(w.lib, h);
  test_assert(unset.ok() && unset->bytes.size() < np.bytes.size());
  w.fld.write = w.fld.read = Shape::Entries;
  Result<BlockHandle> ne = w.through(*nulled, "ne");
  test_assert(ne.ok() && !w.isSet(*ne, "target"));
  w.fld.write = w.fld.read = Shape::Fields;

  /* An empty bag: no field present. */
  const BlockHandle e = w.make("e");
  BlockPayload ep;
  Result<BlockHandle> eb = w.through(e, "eb", &ep);
  test_assert(eb.ok() && ep.refs.size() == 0);
  for (const char *name : kNames) {
    test_assert(!w.isSet(*eb, name));
  }
}

namespace {

/* A view of one field, `bits`, holding what it is given: the layout is {X 1, Y 4}. */
class BitsView final : public FieldView {
public:
  PropValue value;
  int count() const override
  {
    return 1;
  }
  bool isSet(int) const override
  {
    return !value.isUndefined();
  }
  PropValue stored(int) const override
  {
    return value;
  }
  std::span<const RefCell> cells(int) const override
  {
    return {};
  }
  bool set(int, const PropValue &v) override
  {
    value = v;
    return true;
  }
};

Vector<PropertyDef> bitsDefs(bool newer)
{
  PropertyDef bits = PropertyDef::flagsProp("bits").item("X", 1).item("Y", 4);
  if (newer) {
    bits.item("Z", 2).item("W", 64);
  }
  Vector<PropertyDef> d;
  d.append(bits);
  return d;
}

} // namespace

/* Flags with bits no item names: a view writes what it is given, and the bits are written
 * beside the items, so a build whose def names them reads them all. */
static void test_itemless_values()
{
  FldWorld w;
  const FieldLayout older = layoutOf(w.rt, bitsDefs(false));
  const FieldLayout newer = layoutOf(w.rt, bitsDefs(true));
  BitsView out;
  out.value = PropValue::ofFlags(1 | 2 | 64);
  BlockWriter writer(w.lib);
  writer.fields(older, out);
  Result<BlockPayload> p = detail::PayloadAccess::take(writer, 2);
  test_assert(p.ok());
  for (const FieldLayout *l : {&older, &newer}) {
    BlockReader reader(w.lib, *p);
    BitsView in;
    Vector<BlockEntry> unread;
    reader.fields(*l, in, unread);
    test_assert(reader.finished().ok());
    if (l == &newer) {
      test_assert(in.value == PropValue::ofFlags(1 | 2 | 64) && unread.size() == 0);
    } else {
      /* This def wouldn't take them: unread, whole. */
      test_assert(in.value.isUndefined() && unread.size() == 1);
    }
  }
}

/* A payload of named entries reads through fields, with its unread entries. */
static void test_entries_through_fields()
{
  FldWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b");
  const BlockHandle h = fillEvery(w, "h", a, b);
  w.f(h).unread.append(entryOf("gone", pointerTo(w.id(a))));
  w.lib.noteRefsChanged();
  w.fld.write = Shape::Entries;
  for (const Shape read : {Shape::Fields, Shape::View}) {
    w.fld.read = read;
    BlockPayload p;
    Result<BlockHandle> back = w.through(h, "back", &p);
    test_assert(back.ok() && !p.schema && sameFields(w, h, *back));
    test_assert(w.f(*back).unread.size() == 1 && w.f(*back).unread[0].refs.size() == 1 &&
                w.f(*back).unread[0].refs[0].target == w.id(a));
    /* Written back as fields, the unread entry is a field of its own, and stays. */
    w.fld.write = Shape::Fields;
    w.fld.read = Shape::Fields;
    BlockPayload q;
    Result<BlockHandle> again = w.through(*back, "again", &q);
    test_assert(again.ok() && q.schema && sameFields(w, h, *again));
    test_assert(w.f(*again).unread.size() == 1 && w.f(*again).unread[0].refs[0].target == w.id(a));
    /* A build with a def for it, of no target, gets the pointer with its type. */
    const FieldLayout before = w.fld.layout;
    Vector<PropertyDef> withGone = everyKind();
    withGone.append(PropertyDef::pointerProp("gone", StructId()).access(PropAccess::Optional));
    w.fld.layout = layoutOf(w.rt, std::move(withGone));
    Result<BlockHandle> typed = w.lib.create(kFld, "typed", nullptr);
    test_assert(typed.ok() && readPayload(w.lib, *typed, q).ok());
    test_assert(w.get(*typed, "gone") == pointerTo(w.id(a)) && w.f(*typed).unread.size() == 0);
    w.fld.layout = before;
    w.fld.write = Shape::Entries;
  }
  /* A name twice among entries: the last the def takes stands. */
  BlockWriter out(w.lib);
  const BlockEntry twice[] = {entryOf("count", PropValue::ofInt(1)),
                              entryOf("count", PropValue::ofString("no")),
                              entryOf("count", PropValue::ofInt(3))};
  out.entries(twice);
  Result<BlockPayload> p = detail::PayloadAccess::take(out, 2);
  w.fld.read = Shape::Fields;
  Result<BlockHandle> t = w.lib.create(kFld, "t", nullptr);
  test_assert(p.ok() && t.ok() && readPayload(w.lib, *t, *p).ok());
  test_assert(w.get(*t, "count") == PropValue::ofInt(3) && w.f(*t).unread.size() == 1);
}

static Vector<PropertyDef> without(const char *name)
{
  Vector<PropertyDef> d = everyKind(), out;
  for (const PropertyDef &x : d) {
    if (strcmp(x.apiName().c_str(), name) != 0) {
      out.append(x);
    }
  }
  return out;
}

/* docs/values.md, "In files": what a read forgives, through the matchFields path. */
static void test_forgives()
{
  FldWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b");
  const BlockHandle h = fillEvery(w, "h", a, b);
  const FieldLayout full = w.fld.layout;
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok());

  /* A field the program has gained is at its default. */
  w.fld.layout = layoutOf(w.rt, without("count"));
  const BlockHandle older = w.make("older");
  for (const char *name : kNames) {
    if (strcmp(name, "count") != 0 && w.isSet(h, name)) {
      w.set(older, name, w.get(h, name));
    }
  }
  Result<BlockPayload> po = writePayload(w.lib, older);
  w.fld.layout = full;
  Result<BlockHandle> gained = w.lib.create(kFld, "gained", nullptr);
  test_assert(po.ok() && gained.ok() && readPayload(w.lib, *gained, *po).ok());
  test_assert(!w.isSet(*gained, "count") && w.f(*gained).unread.size() == 0);
  test_assert(w.get(*gained, "links") == w.get(h, "links"));

  /* A field the program no longer has goes to unread, and is written back as it was. */
  w.fld.layout = layoutOf(w.rt, without("pair"));
  Result<BlockHandle> lost = w.lib.create(kFld, "lost", nullptr);
  test_assert(readPayload(w.lib, *lost, *p).ok());
  Fld &l = w.f(*lost);
  test_assert(l.unread.size() == 1 && strcmp(l.unread[0].name.c_str(), "pair") == 0);
  test_assert(l.unread[0].unknownTag == kKeptFieldTag && l.unread[0].refs.size() == 1 &&
              l.unread[0].refs[0].target == w.id(b));
  test_assert(w.lib.usersOf(b).size() >= 2); /* its row is the block's reference */
  Result<BlockPayload> kept = writePayload(w.lib, *lost);
  w.fld.layout = full;
  Result<BlockHandle> back = w.lib.create(kFld, "back", nullptr);
  test_assert(kept.ok() && back.ok() && readPayload(w.lib, *back, *kept).ok());
  test_assert(w.get(*back, "pair") == w.get(h, "pair") && w.f(*back).unread.size() == 0);
  test_assert(sameFields(w, h, *back));

  /* A stored value the def wouldn't take as it is: a String where a Float is, and a Float
   * past the def's range. Both go to unread and come back. */
  Vector<PropertyDef> stringy = without("size");
  stringy.append(PropertyDef::stringProp("size"));
  w.fld.layout = layoutOf(w.rt, std::move(stringy));
  const BlockHandle s = w.make("s");
  w.set(s, "size", PropValue::ofString("big"));
  Result<BlockPayload> ps = writePayload(w.lib, s);
  w.fld.layout = full;
  Result<BlockHandle> rs = w.lib.create(kFld, "rs", nullptr);
  test_assert(ps.ok() && rs.ok() && readPayload(w.lib, *rs, *ps).ok());
  test_assert(!w.isSet(*rs, "size") && w.f(*rs).unread.size() == 1);

  /* An enum key is matched by name: items renumbered and reordered. */
  Vector<PropertyDef> renumbered = without("mode");
  renumbered.append(PropertyDef::enumProp("mode").item("C", 2).item("B", 9).item("A", 0));
  w.fld.layout = layoutOf(w.rt, std::move(renumbered));
  Result<BlockHandle> rn = w.lib.create(kFld, "rn", nullptr);
  test_assert(readPayload(w.lib, *rn, *p).ok());
  test_assert(w.get(*rn, "mode") == PropValue::ofEnum(2) && w.f(*rn).unread.size() == 0);
  /* A dynamic def's value is stored as its key: an item renumbered at run time still loads. */
  Vector<PropertyDef> moved = without("kind");
  moved.append(PropertyDef::enumProp("kind").item("BASE", 0).dynamic(
      [](PropertyDef &def, const void *) { def.item("RUN", 8); }));
  w.fld.layout = layoutOf(w.rt, std::move(moved));
  Result<BlockHandle> mv = w.lib.create(kFld, "mv", nullptr);
  test_assert(readPayload(w.lib, *mv, *p).ok());
  test_assert(w.get(*mv, "kind") == PropValue::ofEnum(8) && w.f(*mv).unread.size() == 0);
  /* A key the program no longer has: unread. */
  Vector<PropertyDef> fewer = without("mode");
  fewer.append(PropertyDef::enumProp("mode").item("A", 0).item("B", 1));
  w.fld.layout = layoutOf(w.rt, std::move(fewer));
  Result<BlockHandle> fw = w.lib.create(kFld, "fw", nullptr);
  test_assert(readPayload(w.lib, *fw, *p).ok());
  test_assert(!w.isSet(*fw, "mode") && w.f(*fw).unread.size() == 1);
  w.fld.layout = full;
  test_assert(w.valid());
}

/* Each value is coerced by its def on the fast path too: a view writes what it is given,
 * so a Float past its range reaches the reader, which keeps it unread. */
static void test_coerced_on_both_paths()
{
  FldWorld w;
  const BlockHandle h = w.make("h");
  Fld &f = w.f(h);
  /* Past the bag's range: set through a bag of a def without one. */
  f.bag = PropertyBag();
  Vector<PropertyDef> loose = everyKind();
  loose[2] = PropertyDef::floatProp("size");
  for (const PropertyDef &d : loose) {
    test_assert(f.bag.add(d).ok());
  }
  test_assert(f.bag.set("size", PropValue::ofFloat(20)).ok());
  test_assert(f.bag.set("count", PropValue::ofInt(4)).ok());
  w.fld.write = Shape::View;
  /* The layout's own schema: the fast path. */
  Result<BlockHandle> fast = w.through(h, "fast");
  test_assert(fast.ok() && !w.isSet(*fast, "size") && w.f(*fast).unread.size() == 1);
  test_assert(w.get(*fast, "count") == PropValue::ofInt(4));
  /* Another schema of the same defs but a field's name: the matchFields path. */
  Result<BlockPayload> p = writePayload(w.lib, h);
  Vector<PropertyDef> renamed = everyKind();
  renamed[0] = PropertyDef::boolProp("enabled");
  w.fld.layout = layoutOf(w.rt, std::move(renamed));
  Result<BlockHandle> slow = w.lib.create(kFld, "slow", nullptr);
  test_assert(p.ok() && slow.ok() && readPayload(w.lib, *slow, *p).ok());
  test_assert(!w.isSet(*slow, "size") && w.get(*slow, "count") == PropValue::ofInt(4));
  test_assert(w.f(*slow).unread.size() == 1);
}

/* A layout whose defs differ in one field's name reads by name: the rest by matchFields,
 * the old name unread. Inside a load, the mapping is kept for the load. */
static void test_match_path()
{
  FldWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b");
  BlockHandle hs[3];
  for (int i = 0; i < 3; i++) {
    hs[i] = fillEvery(w, ("h" + std::to_string(i)).c_str(), a, b);
    w.root(hs[i]);
  }
  const Bytes file = w.save();
  FldWorld r;
  Vector<PropertyDef> renamed = everyKind();
  renamed[0] = PropertyDef::boolProp("enabled");
  r.fld.layout = layoutOf(r.rt, std::move(renamed));
  int reads = 0;
  r.fld.onDeserialize = [&](BlockReader &) { reads++; };
  LoadReport report;
  const Status loaded = r.load(file, &report);
  if (!loaded.ok() || report.issues.total != 0) {
    fprintf(stderr, "load: %s\n%s", loaded.message(), issueText(report.issues).c_str());
  }
  test_assert(loaded.ok() && report.issues.total == 0 && reads == 3);
  for (const BlockHandle h : hs) {
    const BlockHandle x = r.lib.find(w.id(h));
    test_assert(x && r.lib.get(x)->state() == BlockState::Live);
    if (!x || r.lib.get(x)->state() != BlockState::Live) {
      continue;
    }
    test_assert(!r.isSet(x, "enabled") && r.f(x).unread.size() == 1);
    test_assert(strcmp(r.f(x).unread[0].name.c_str(), "on") == 0);
    test_assert(r.get(x, "links") == w.get(h, "links") && r.get(x, "pair") == w.get(h, "pair"));
  }
  /* The mapping went with the load. */
  test_assert(r.valid());
}

/* §5: a payload of fields opened with in.bag or in.entries is Unsupported, and a payload
 * whose table has fewer rows than its Refs fails. */
static void test_shapes_refused()
{
  FldWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b");
  const BlockHandle h = fillEvery(w, "h", a, b);
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok());
  w.fld.read = Shape::Entries;
  Result<BlockHandle> x = w.lib.create(kFld, "x", nullptr);
  const Status s = readPayload(w.lib, *x, *p);
  test_assert(s.code() == StatusCode::Unsupported && hasMsg(s, "read it with fields"));
  w.fld.read = Shape::Fields;
  BlockPayload fewer = *p;
  fewer.refs.resize(fewer.refs.size() - 1);
  Result<BlockHandle> y = w.lib.create(kFld, "y", nullptr);
  test_assert(!readPayload(w.lib, *y, fewer).ok());
  BlockPayload more = *p;
  more.refs.append(more.refs[0]);
  Result<BlockHandle> z = w.lib.create(kFld, "z", nullptr);
  test_assert(!readPayload(w.lib, *z, more).ok());
}

/* What the writer refuses: anything beside fields, a bag of other defs, a second call. */
static void test_writer_refuses()
{
  FldWorld w;
  const BlockHandle h = w.make("h");
  w.set(h, "count", PropValue::ofInt(2));
  const auto fails = [&](litestl::util::function<void(BlockWriter &)> extra, const char *why) {
    w.fld.onSerialize = std::move(extra);
    Result<BlockPayload> p = writePayload(w.lib, h);
    w.fld.onSerialize = nullptr;
    return p.status().code() == StatusCode::Internal && hasMsg(p.status(), why);
  };
  /* onSerialize runs before fields: anything written first is refused by fields... */
  test_assert(fails([](BlockWriter &out) { out.bytes().u8(1); }, "holds nothing else"));
  test_assert(fails([](BlockWriter &out) { out.ref(RefCell(RefKind::Weak)); },
                    "holds nothing else"));
  test_assert(fails([](BlockWriter &out) { out.entries(std::span<const BlockEntry>()); },
                    "holds nothing else"));
  /* ...and after it, by the write. */
  BlockWriter out(w.lib);
  out.fields(w.fld.layout, w.f(h).bag, w.f(h).refs);
  out.bytes().u8(1);
  test_assert(detail::PayloadAccess::take(out, 2).status().code() == StatusCode::Internal);
  BlockWriter twice(w.lib);
  twice.fields(w.fld.layout, w.f(h).bag, w.f(h).refs);
  twice.fields(w.fld.layout, w.f(h).bag, w.f(h).refs);
  test_assert(detail::PayloadAccess::take(twice, 2).status().code() == StatusCode::Internal);
  BlockWriter late(w.lib);
  late.fields(w.fld.layout, w.f(h).bag, w.f(h).refs);
  late.setSchema(w.fld.layout.schema());
  test_assert(detail::PayloadAccess::take(late, 2).status().code() == StatusCode::Internal);
  /* A bag that doesn't hold the layout's defs in order. */
  PropertyBag other;
  test_assert(other.add(PropertyDef::intProp("count")).ok());
  BlockWriter wrong(w.lib);
  wrong.fields(w.fld.layout, other, w.f(h).refs);
  test_assert(hasMsg(detail::PayloadAccess::take(wrong, 2).status(), "layout's defs"));
  /* A layout of another Runtime. */
  Runtime rt2;
  const FieldLayout foreign = layoutOf(rt2, everyKind());
  BlockWriter far(w.lib);
  far.fields(foreign, w.f(h).bag, w.f(h).refs);
  test_assert(hasMsg(detail::PayloadAccess::take(far, 2).status(), "another Runtime"));
}

/* What FieldLayout::make refuses. */
static void test_layout_refuses()
{
  Runtime rt;
  const auto refused = [&](Vector<PropertyDef> defs, const char *why) {
    Result<FieldLayout> l = FieldLayout::make(rt, "t", std::move(defs));
    return l.status().code() == StatusCode::InvalidArgument && hasMsg(l.status(), why);
  };
  Vector<PropertyDef> c;
  c.append(PropertyDef::collectionProp("items", kMesh));
  test_assert(refused(std::move(c), "Collection"));
  Vector<PropertyDef> two;
  two.append(PropertyDef::intProp("n"));
  two.append(PropertyDef::floatProp("n"));
  test_assert(refused(std::move(two), "two defs"));
  Vector<PropertyDef> hollow;
  hollow.append(PropertyDef::listProp("l", PropertyDef::structProp("s", Vector<PropertyDef>())));
  test_assert(!FieldLayout::make(rt, "t", std::move(hollow)).ok());
  test_assert(!FieldLayout::make(rt, "", everyKind()).ok());
  /* An alias is kept for F3. */
  Result<FieldLayout> l = FieldLayout::make(rt, "t", everyKind());
  test_assert(l.ok());
  l->formerly("size", "scale");
  test_assert(l->aliases().size() == 1 && l->indexOf("size") == 2 && l->indexOf("scale") < 0);
}

int main()
{
  test_every_kind();
  test_itemless_values();
  test_entries_through_fields();
  test_forgives();
  test_coerced_on_both_paths();
  test_match_path();
  test_shapes_refused();
  test_writer_refuses();
  test_layout_refuses();
  return test_end();
}
