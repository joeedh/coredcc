/* What a migrated read keeps as a read without migration would (plan A5 §4.6, stage F3):
 * a field the chain didn't change comes out with the same value, in the same order
 * against its def, with the same bytes, type and rows when it is kept unread. A name
 * stored twice, a null pointer after a value, the kinds of references, former names and
 * the chain, and in.version(). */
#include "migrate_fixture.h"

#include "coredcc/lib/read_fields.h"

test_init;

using namespace migrate_test;

namespace {

const PayloadMigrators::Fn kSame = [](PropValue &, const Library &) { return Status(); };

/* What one read gave. */
struct Read {
  Fld f;
  uint32_t version = 0;
  Status status;
};

/* Reads `p` with `layout` into `target` by hand: with a subject (`chain`), the library's
 * read, which runs the type's migrators; without one, a read that runs none. */
void readWith(FldWorld &w,
              const FieldLayout &layout,
              const BlockPayload &p,
              Shape target,
              bool chain,
              Read &r)
{
  r.f.bag = bagOf(layout);
  BlockReader in(w.lib, p);
  if (chain) {
    detail::PayloadAccess::setSubject(in, PayloadKind::Block, kFld, 2);
  }
  if (target == Shape::View) {
    FldView view(r.f);
    in.fields(layout, view, r.f.unread);
  } else {
    in.fields(layout, r.f.bag, r.f.refs, r.f.unread);
  }
  r.version = in.version();
  r.status = in.finished();
}

bool sameEntry(const BlockEntry &a, const BlockEntry &b)
{
  bool same = strcmp(a.name.c_str(), b.name.c_str()) == 0 && a.value == b.value &&
              a.unknownTag == b.unknownTag && a.raw.size() == b.raw.size() &&
              a.refs.size() == b.refs.size();
  for (int i = 0; same && i < int(a.raw.size()); i++) {
    same = a.raw[i] == b.raw[i];
  }
  for (int i = 0; same && i < int(a.refs.size()); i++) {
    same = a.refs[i].kind == b.refs[i].kind && a.refs[i].target == b.refs[i].target;
  }
  return same;
}

/* The principle of F3's review: what the chain didn't change reads as it would without
 * migration. Each def's value and whether it is set, and each unread entry, byte for
 * byte, with its rows' kinds, in order. */
bool sameRead(const Read &a, const Read &b)
{
  if (!a.status.ok() || !b.status.ok()) {
    fprintf(stderr, "read: %s / %s\n", a.status.message(), b.status.message());
    return false;
  }
  bool same = true;
  for (int i = 0; i < a.f.bag.size(); i++) {
    const bool set = a.f.refs.isSet(a.f.bag, i);
    if (set != b.f.refs.isSet(b.f.bag, i) ||
        !(a.f.refs.value(a.f.bag, i) == b.f.refs.value(b.f.bag, i)))
    {
      fprintf(stderr, "def %s differs\n", a.f.bag.def(i).apiName().c_str());
      same = false;
    }
  }
  if (a.f.unread.size() != b.f.unread.size()) {
    fprintf(stderr, "unread: %d / %d\n", int(a.f.unread.size()), int(b.f.unread.size()));
    return false;
  }
  for (int i = 0; i < int(a.f.unread.size()); i++) {
    if (!sameEntry(a.f.unread[i], b.f.unread[i])) {
      fprintf(stderr, "unread %d (%s) differs\n", i, a.f.unread[i].name.c_str());
      same = false;
    }
  }
  return same;
}

/* `p` read with and without an identity chain, into each target: the same. A layout with
 * former names can't be read with a chain (FailedPrecondition). */
void sameBothWays(FldWorld &w, const FieldLayout &layout, const BlockPayload &p)
{
  for (const Shape target : {Shape::Fields, Shape::View}) {
    Read plain, migrated;
    readWith(w, layout, p, target, false, plain);
    readWith(w, layout, p, target, true, migrated);
    if (layout.aliases().size() > 0) {
      test_assert(plain.status.ok() && migrated.status.code() == StatusCode::FailedPrecondition);
      test_assert(has(migrated.status.message(), "rename the field in the migrator"));
      continue;
    }
    test_assert(sameRead(plain, migrated));
    test_assert(plain.version == 1 && migrated.version == 2);
  }
}

/* A payload of named entries, as a build before the move to fields wrote it. */
BlockPayload
entriesOf(Library &lib, const Vector<BlockEntry> &entries, uint32_t version = 1)
{
  BlockWriter out(lib);
  out.entries(std::span<const BlockEntry>(entries.data(), size_t(entries.size())));
  Result<BlockPayload> p = detail::PayloadAccess::take(out, version);
  test_assert(p.ok());
  return std::move(p).value();
}

FieldLayout needLayout(const Runtime &rt)
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::pointerProp("need", kMesh)); /* required */
  d.append(PropertyDef::floatProp("rough"));
  FieldLayout l = layoutOf(rt, std::move(d));
  l.formerly("need", "old");
  return l;
}

} // namespace

/* A block of every kind, with unread entries beside it (a weak and a strong pointer, a
 * list of mixed items, a name a def has, holding another type), a required pointer whose
 * row a save nulled, each shape, read by layouts that take all of it, part of it, and
 * part of it under a former name: an identity chain changes nothing. */
static void test_same_as_unmigrated()
{
  FldWorld w(everyKind(), 2);
  test_assert(
      w.rt.ext<PayloadMigrators>().add(PayloadKind::Block, "test.Fld", 1, kSame).ok());
  const BlockHandle a = w.doc(1, "a");
  const BlockHandle b = w.doc(2, "b");
  const BlockHandle h = w.make("h");
  w.set(h, "count", PropValue::ofInt(7));
  w.set(h, "size", PropValue::ofFloat(2.5));
  w.set(h, "label", PropValue::ofString("lamp"));
  w.set(h, "mode", PropValue::ofEnum(5));
  w.set(h, "kind", PropValue::ofEnum(7));
  w.set(h, "target", pointerTo(w.id(a)));
  w.set(h, "links", list({pointerTo(w.id(b)), PropValue(), pointerTo(w.id(a))}));
  w.set(h, "pair", structOf({{"a", pointerTo(w.id(b))}, {"n", PropValue::ofInt(4)}}));
  w.set(h, "need", pointerTo(w.id(a)));
  w.f(h).refs.cell("need").target = BlockId(); /* set, then its row nulled */
  unreadOf(w.f(h)).append(entryOf("watch", pointerTo(w.id(a)), RefKind::Weak));
  unreadOf(w.f(h)).append(entryOf("own", pointerTo(w.id(a)), RefKind::Strong));
  unreadOf(w.f(h)).append(
      entryOf("mixed", list({PropValue::ofInt(1), PropValue::ofString("s")})));
  unreadOf(w.f(h)).append(entryOf("count", PropValue::ofString("seven")));
  w.lib.noteRefsChanged();

  Vector<PropertyDef> part = everyKind();
  for (const char *gone : {"count", "target", "links", "pair", "size"}) {
    for (int i = 0; i < int(part.size()); i++) {
      if (strcmp(part[i].apiName().c_str(), gone) == 0) {
        part.remove_at(i);
        break;
      }
    }
  }
  Vector<PropertyDef> renamed = everyKind();
  for (PropertyDef &d : renamed) {
    if (strcmp(d.apiName().c_str(), "label") == 0) {
      d = PropertyDef::stringProp("title");
    }
  }
  FieldLayout byOld = layoutOf(w.rt, std::move(renamed));
  byOld.formerly("title", "label");
  const FieldLayout layouts[] = {w.fld.layout, layoutOf(w.rt, std::move(part)), byOld};
  for (const Shape write : {Shape::Fields, Shape::Entries}) {
    w.fld.write = write;
    Result<BlockPayload> p = writePayload(w.lib, h);
    test_assert(p.ok());
    p->version = 1;
    for (const FieldLayout &layout : layouts) {
      sameBothWays(w, layout, *p);
    }
  }
  /* The weak and strong entries in the other order, as named entries. */
  Vector<BlockEntry> e;
  e.append(entryOf("own", pointerTo(w.id(a)), RefKind::Strong));
  e.append(entryOf("watch", pointerTo(w.id(a)), RefKind::Weak));
  e.append(entryOf("label", PropValue::ofString("first")));
  e.append(
      entryOf("label", PropValue::ofFloat(2))); /* the def can't take it: first stands */
  e.append(entryOf("size", PropValue::ofFloat(1)));
  e.append(entryOf("size", PropValue::ofFloat(99))); /* out of range: 1 stands */
  sameBothWays(w, w.fld.layout, entriesOf(w.lib, e));
}

/* A field under a former name sets a required pointer, and a later null of the def's own
 * name unsets it, in its place, with and without a chain, from each shape. */
static void test_null_after_former_name()
{
  FldWorld w(everyKind(), 2);
  test_assert(
      w.rt.ext<PayloadMigrators>().add(PayloadKind::Block, "test.Fld", 1, kSame).ok());
  const BlockHandle a = w.doc(1, "a");
  const FieldLayout layout = needLayout(w.rt);
  Vector<BlockEntry> e;
  e.append(entryOf("old", pointerTo(w.id(a))));
  e.append(entryOf("need", PropValue()));
  const BlockPayload entries = entriesOf(w.lib, e);

  Vector<PropertyDef> d;
  d.append(optPointer("old"));
  d.append(optPointer("need"));
  FldWorld v(std::move(d), 2);
  const BlockHandle va = v.doc(1, "a");
  const BlockHandle vh = v.make("h");
  v.set(vh, "old", pointerTo(v.id(va)));
  v.set(vh, "need", pointerTo(v.id(va)));
  v.f(vh).refs.cell("need").target = BlockId();
  v.lib.noteRefsChanged();
  Result<BlockPayload> record = writePayload(v.lib, vh);
  test_assert(record.ok() && record->schema);
  record->version = 1;

  for (const BlockPayload *p : {&entries, static_cast<const BlockPayload *>(&*record)}) {
    for (const Shape target : {Shape::Fields, Shape::View}) {
      Read plain, migrated;
      readWith(w, layout, *p, target, false, plain);
      readWith(w, layout, *p, target, true, migrated);
      test_assert(migrated.status.code() == StatusCode::FailedPrecondition); /* former names */
      test_assert(plain.status.ok() && !plain.f.refs.isSet(plain.f.bag, 0) &&
                  plain.f.unread.size() == 0);
    }
  }
}

/* An earlier field of a name its def takes is dropped after a chain, as without one, so
 * the value the user replaced doesn't come back from the next save. One the def can't
 * take stays unread as stored, and the earlier value stands when the later one isn't
 * taken. */
static void test_earlier_dropped()
{
  FldWorld w(everyKind(), 2);
  test_assert(
      w.rt.ext<PayloadMigrators>().add(PayloadKind::Block, "test.Fld", 1, kSame).ok());
  const BlockHandle a = w.doc(1, "a");
  const BlockId ida = w.id(a);
  Vector<BlockEntry> e;
  e.append(entryOf("need", pointerTo(ida)));
  e.append(entryOf("need", PropValue()));
  e.append(entryOf("count", PropValue::ofInt(3)));
  e.append(entryOf("count", PropValue::ofString("x"))); /* not taken: 3 stands */
  const BlockPayload p = entriesOf(w.lib, e);
  Result<BlockHandle> t = w.lib.create(kFld, "t", nullptr);
  test_assert(t.ok() && readPayload(w.lib, *t, p).ok());
  w.root(*t);
  test_assert(!w.isSet(*t, "need") && w.lib.usersOf(w.lib.find(ida)).size() == 0);
  test_assert(w.get(*t, "count") == PropValue::ofInt(3));
  test_assert(w.f(*t).unread.size() == 1 &&
              w.f(*t).unread[0].value == PropValue::ofString("x"));
  std::unique_ptr<FldWorld> back = loadInto(w.save(), everyKind(), 2, {});
  const BlockHandle bt = back->lib.find(w.id(*t));
  test_assert(bt && !back->isSet(bt, "need") &&
              back->get(bt, "count") == PropValue::ofInt(3));
}

/* A value the chain changed, kept unread, keeps the kinds of its field's rows by
 * position: a weak pointer stays weak, and a list's weak and strong items keep theirs. */
static void test_changed_keeps_kinds()
{
  FldWorld w(everyKind(), 2);
  const BlockHandle a = w.doc(1, "a");
  const BlockHandle b = w.doc(2, "b");
  test_assert(w.rt.ext<PayloadMigrators>()
                  .add(PayloadKind::Block,
                       "test.Fld",
                       1,
                       [&](PropValue &f, const Library &) {
                         const std::optional<PropValue> v = f.field("watch");
                         CDCC_TRY(v ? fieldedit::setField(f, "watch", list({*v})) : Status());
                         const std::optional<PropValue> two = f.field("two");
                         return two ? fieldedit::setField(f,
                                               "two",
                                               list({two->listItem(0),
                                                     two->listItem(1),
                                                     pointerTo(w.id(a))}))
                                    : Status();
                       })
                  .ok());
  Vector<BlockEntry> e;
  e.append(entryOf("own", pointerTo(w.id(b)), RefKind::Strong));
  e.append(entryOf("watch", pointerTo(w.id(a)), RefKind::Weak));
  BlockEntry two = entryOf("two", list({pointerTo(w.id(a)), pointerTo(w.id(b))}));
  RefCell weak(RefKind::Weak), strong(RefKind::Strong);
  weak.target = w.id(a);
  strong.target = w.id(b);
  two.refs.append(weak);
  two.refs.append(strong);
  e.append(std::move(two));
  Read r;
  readWith(w, w.fld.layout, entriesOf(w.lib, e), Shape::Fields, true, r);
  test_assert(r.status.ok() && r.f.unread.size() == 3);
  /* Its third pointer, which the chain added, had no row: OptStrong. */
  const BlockEntry &both = r.f.unread[2];
  test_assert(both.refs.size() == 3 && both.refs[0].kind == RefKind::Weak &&
              both.refs[1].kind == RefKind::Strong &&
              both.refs[2].kind == RefKind::OptStrong);
  const BlockEntry &watch = r.f.unread[1];
  test_assert(strcmp(watch.name.c_str(), "watch") == 0 &&
              watch.value == list({pointerTo(w.id(a))}) && watch.refs.size() == 1 &&
              watch.refs[0].kind == RefKind::Weak && watch.refs[0].target == w.id(a));
  test_assert(r.f.unread[0].refs.size() == 1 &&
              r.f.unread[0].refs[0].kind == RefKind::Strong);
}

/* in.version() answers the registered version only when a chain ran: a type without
 * migrators, or a chain that failed, leaves the stored one. */
static void test_version()
{
  for (const bool withMigrators : {false, true}) {
    FldWorld w(everyKind(), 2);
    if (withMigrators) {
      test_assert(w.rt.ext<PayloadMigrators>()
                      .add(PayloadKind::Block, "test.Fld", 1, kSame)
                      .ok());
    }
    Vector<BlockEntry> e;
    e.append(entryOf("count", PropValue::ofInt(3)));
    Read r;
    readWith(w, w.fld.layout, entriesOf(w.lib, e), Shape::Fields, true, r);
    test_assert(r.status.ok() && r.version == (withMigrators ? 2u : 1u));
  }
  FldWorld w(everyKind(), 2);
  test_assert(w.rt.ext<PayloadMigrators>()
                  .add(PayloadKind::Block,
                       "test.Fld",
                       1,
                       [](PropValue &, const Library &) {
                         return Status::error(StatusCode::InvalidArgument, "no");
                       })
                  .ok());
  Vector<BlockEntry> e;
  e.append(entryOf("count", PropValue::ofInt(3)));
  Read r;
  readWith(w, w.fld.layout, entriesOf(w.lib, e), Shape::Fields, true, r);
  test_assert(!r.status.ok() && r.version == 1);
}

/* A type with migrators renames in a migrator: v2 renamed `a` to `b`, v3 doubles `b`.
 * Renaming in the v1 migrator gives 2. formerly("b", "a") as well fails the read
 * (FailedPrecondition), at any payload version, rather than give 1 silently. */
static void test_former_name_and_chain()
{
  for (const bool inMigrator : {false, true}) {
    Vector<PropertyDef> d;
    d.append(PropertyDef::floatProp("b"));
    FldWorld w(std::move(d), 3);
    if (!inMigrator) {
      w.fld.layout.formerly("b", "a");
    }
    PayloadMigrators &m = w.rt.ext<PayloadMigrators>();
    test_assert(m.add(PayloadKind::Block,
                      "test.Fld",
                      1,
                      [inMigrator](PropValue &f, const Library &) {
                        return inMigrator ? fieldedit::renameField(f, "a", "b") : Status();
                      })
                    .ok());
    test_assert(
        m.add(PayloadKind::Block, "test.Fld", 2, [](PropValue &f, const Library &) {
           const std::optional<PropValue> b = f.field("b");
           const std::optional<double> x = b ? b->tryFloat() : std::nullopt;
           return x ? fieldedit::setField(f, "b", PropValue::ofFloat(*x * 2)) : Status();
         }).ok());
    Vector<BlockEntry> e;
    e.append(entryOf("a", PropValue::ofFloat(1)));
    Result<BlockHandle> t = w.lib.create(kFld, "t", nullptr);
    test_assert(t.ok());
    const Status read = readPayload(w.lib, *t, entriesOf(w.lib, e));
    if (!inMigrator) {
      test_assert(read.code() == StatusCode::FailedPrecondition && has(read.message(), "drop formerly()"));
      test_assert(readPayload(w.lib, *t, entriesOf(w.lib, e, 3)).code() == StatusCode::FailedPrecondition);
      continue;
    }
    test_assert(read.ok() && w.get(*t, "b") == PropValue::ofFloat(2));
  }
}

/* A name stored twice (a newer build's struct kept unread, then this build's Float): the
 * migrator sees the last, and the earlier one stays unread, unseen. */
static void test_name_twice()
{
  Vector<PropertyDef> nd;
  Vector<PropertyDef> sz;
  sz.append(PropertyDef::floatProp("w"));
  nd.append(PropertyDef::structProp("rough", std::move(sz)));
  FldWorld n(std::move(nd), 1);
  const BlockHandle h = n.make("h");
  n.root(h);
  const PropValue big = structOf({{"w", PropValue::ofFloat(3)}});
  n.set(h, "rough", big);
  const BlockId id = n.id(h);

  std::unique_ptr<FldWorld> o = loadInto(n.save(), defsV1(), 1, {});
  const BlockHandle oh = o->lib.find(id);
  test_assert(o->f(oh).unread.size() == 1);
  o->set(oh, "rough", PropValue::ofFloat(0.5));

  Log log;
  PropValue seen;
  std::unique_ptr<FldWorld> w = loadInto(o->save(), defsV2(), 2, [&](FldWorld &x) {
    test_assert(x.rt.ext<PayloadMigrators>()
                    .add(PayloadKind::Block,
                         "test.Fld",
                         1,
                         [&](PropValue &f, const Library &l) {
                           seen = f;
                           return m12(log)(f, l);
                         })
                    .ok());
  });
  test_assert(log.is({1}));
  test_assert(seen == structOf({{"rough", PropValue::ofFloat(0.5)}}));
  const BlockHandle wh = w->lib.find(id);
  test_assert(w->get(wh, "roughness") == PropValue::ofFloat(1));
  test_assert(w->f(wh).unread.size() == 1 &&
              strcmp(w->f(wh).unread[0].name.c_str(), "rough") == 0);
  /* The newer build still has its struct. */
  Vector<PropertyDef> back;
  Vector<PropertyDef> sz2;
  sz2.append(PropertyDef::floatProp("w"));
  back.append(PropertyDef::structProp("rough", std::move(sz2)));
  back.append(PropertyDef::floatProp("roughness"));
  std::unique_ptr<FldWorld> nb = loadInto(w->save(), std::move(back), 2, {});
  test_assert(nb->get(nb->lib.find(id), "rough") == big);

  /* Named entries that hold a name twice: the migrator sees the last plain one. */
  for (const Shape read : {Shape::Fields, Shape::View}) {
    FldWorld e(defsV2(), 2);
    e.fld.read = read;
    Log elog;
    PropValue eseen;
    test_assert(e.rt.ext<PayloadMigrators>()
                    .add(PayloadKind::Block,
                         "test.Fld",
                         1,
                         [&](PropValue &f, const Library &l) {
                           eseen = f;
                           return m12(elog)(f, l);
                         })
                    .ok());
    BlockWriter out(e.lib);
    const BlockEntry twice[] = {entryOf("rough", PropValue::ofFloat(4)),
                                entryOf("label", PropValue::ofString("x")),
                                entryOf("rough", PropValue::ofFloat(0.5))};
    out.entries(twice);
    Result<BlockPayload> p = detail::PayloadAccess::take(out, 1);
    Result<BlockHandle> t = e.lib.create(kFld, "t", nullptr);
    test_assert(p.ok() && t.ok() && readPayload(e.lib, *t, *p).ok());
    test_assert(eseen == structOf({{"label", PropValue::ofString("x")},
                                   {"rough", PropValue::ofFloat(0.5)}}));
    test_assert(e.get(*t, "roughness") == PropValue::ofFloat(1));
    test_assert(e.f(*t).unread.size() == 1 &&
                e.f(*t).unread[0].value == PropValue::ofFloat(4));
  }
}

/* A pointer whose row a save nulled reads as not set whether or not a chain runs, into
 * either target; one of a name no def has stays unread, unseen by the migrator. */
static void test_nulled_pointer()
{
  for (const Shape write : {Shape::Fields, Shape::Entries})
    for (const Shape read : {Shape::Fields, Shape::View}) {
      V1 v(write);
      v.w.f(v.h).refs.cell("tgt").target = BlockId();
      v.w.lib.noteRefsChanged();
      const Bytes file = v.w.save();
      bool isSet[2] = {};
      for (const bool migrate : {false, true}) {
        Log log;
        std::unique_ptr<FldWorld> w = loadInto(
            file,
            defsV2(),
            2,
            [&](FldWorld &x) {
              if (migrate) {
                test_assert(x.rt.ext<PayloadMigrators>()
                                .add(PayloadKind::Block, "test.Fld", 1, m12(log))
                                .ok());
              }
            },
            nullptr,
            read);
        const BlockHandle h = w->lib.find(v.id);
        test_assert(w->get(h, "tgt").isUndefined());
        for (const BlockEntry &e : w->f(h).unread) {
          test_assert(strcmp(e.name.c_str(), "tgt") !=
                      0); /* a pointer def's: never unread */
        }
        isSet[migrate] = w->isSet(h, "tgt");
        test_assert(log.is(migrate ? std::initializer_list<uint32_t>{1}
                                   : std::initializer_list<uint32_t>{}));
      }
      test_assert(isSet[0] == isSet[1]);
    }
}

/* A migrator's input depends on the file alone: the v1 migrator sees the same fields
 * whether the layout keeps, drops, retypes or renumbers the fields it reads. Read by the
 * layout, a dropped enum read as its key ("C") and a renumbered one as the new number. The
 * chain sees a static item's value as its key. */
static void test_input_from_file_alone()
{
  Vector<PropertyDef> v1;
  v1.append(PropertyDef::enumProp("mode").item("A", 0).item("B", 1).item("C", 5));
  v1.append(PropertyDef::floatProp("rough"));
  v1.append(PropertyDef::stringProp("label"));
  FldWorld n(std::move(v1), 1);
  const BlockHandle h = n.make("h");
  n.root(h);
  n.set(h, "mode", PropValue::ofEnum(5));
  n.set(h, "rough", PropValue::ofFloat(0.25));
  n.set(h, "label", PropValue::ofString("lamp"));
  const Bytes file = n.save();

  const auto layout = [](int which) {
    Vector<PropertyDef> d;
    if (which == 0) { /* as v1 */
      d.append(PropertyDef::enumProp("mode").item("A", 0).item("B", 1).item("C", 5));
      d.append(PropertyDef::floatProp("rough"));
    } else if (which == 2) { /* retyped */
      d.append(PropertyDef::stringProp("mode"));
      d.append(PropertyDef::intProp("rough"));
    } else if (which == 3) { /* renumbered */
      d.append(PropertyDef::enumProp("mode").item("A", 10).item("B", 11).item("C", 15));
      d.append(PropertyDef::floatProp("rough"));
    } /* 1: both dropped */
    d.append(PropertyDef::stringProp("label"));
    return d;
  };
  Vector<PropValue> seen;
  for (int which = 0; which < 4; which++) {
    std::unique_ptr<FldWorld> w = loadInto(file, layout(which), 2, [&](FldWorld &x) {
      test_assert(x.rt.ext<PayloadMigrators>()
                      .add(PayloadKind::Block, "test.Fld", 1, [&](PropValue &f, const Library &) {
                        seen.append(f);
                        return Status();
                      })
                      .ok());
    });
    test_assert(int(seen.size()) == which + 1 && seen[which] == seen[0]);
  }
  test_assert(seen[0].field("mode") == PropValue::ofString("C") && seen[0].field("rough") == PropValue::ofFloat(0.25) &&
              seen[0].field("label") == PropValue::ofString("lamp"));

  /* Of every kind: what the chain sees is what readFields gives, but static items as keys,
   * read by a layout that takes none of the fields and by one that takes all. */
  FldWorld e(everyKind(), 2);
  const BlockHandle a = e.doc(1, "a");
  const BlockHandle b = e.doc(2, "b");
  const BlockHandle k = e.make("k");
  e.set(k, "count", PropValue::ofInt(7));
  e.set(k, "size", PropValue::ofFloat(2.5));
  e.set(k, "label", PropValue::ofString("lamp"));
  e.set(k, "mode", PropValue::ofEnum(5));
  e.set(k, "bits", PropValue::ofFlags(5));
  e.set(k, "kind", PropValue::ofEnum(7));
  e.set(k, "target", pointerTo(e.id(a)));
  e.set(k, "links", list({pointerTo(e.id(b)), PropValue(), pointerTo(e.id(a))}));
  e.set(k, "pair", structOf({{"a", pointerTo(e.id(b))}, {"n", PropValue::ofInt(4)}}));
  e.set(k, "need", pointerTo(e.id(a)));
  e.lib.noteRefsChanged();
  Result<BlockPayload> p = writePayload(e.lib, k);
  test_assert(p.ok() && p->schema);
  p->version = 1;
  Result<FieldValues> fv = readPayloadFields(e.lib, *p);
  test_assert(fv.ok());
  PropValue want = fv->fields;
  test_assert(fieldedit::setField(want, "mode", PropValue::ofString("C")).ok());
  test_assert(fieldedit::setField(want, "bits", PropValue::ofString("X|Y")).ok());
  test_assert(want.field("kind") == PropValue::ofString("RUN")); /* items at run time: stored as keys */
  PropValue got;
  test_assert(e.rt.ext<PayloadMigrators>()
                  .add(PayloadKind::Block, "test.Fld", 1, [&](PropValue &f, const Library &) {
                    got = f;
                    return Status();
                  })
                  .ok());
  Vector<PropertyDef> none;
  none.append(PropertyDef::boolProp("unrelated"));
  for (const FieldLayout *l : {static_cast<const FieldLayout *>(&e.fld.layout), static_cast<const FieldLayout *>(nullptr)}) {
    const FieldLayout other = layoutOf(e.rt, Vector<PropertyDef>(none));
    Read r;
    got = PropValue();
    readWith(e, l ? *l : other, *p, Shape::Fields, true, r);
    test_assert(r.status.ok() && got == want);
  }
}

int main()
{
  test_same_as_unmigrated();
  test_null_after_former_name();
  test_earlier_dropped();
  test_changed_keeps_kinds();
  test_version();
  test_former_name_and_chain();
  test_name_twice();
  test_nulled_pointer();
  test_input_from_file_alone();
  return test_end();
}
