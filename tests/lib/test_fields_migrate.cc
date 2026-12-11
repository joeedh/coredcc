/* Migrators of payloads (plan A5 §4.6, level 3, stage F3): a chain of two for a block
 * type from every shape and for an attachment type, through a load, a placeholder's fill
 * and an assign; where the chain starts and ends; a gap; a migrator that fails; one that
 * moves a pointer and one that adds a field no def takes; a reader without a subject; a
 * name twice; versions a file can't have; what PayloadMigrators::add refuses and who owns
 * a migrator. */
#include "coredcc/base/kit.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/io/load.h"
#include "coredcc/lib/payload_access.h"
#include "coredcc/lib/payload_migrators.h"

#include "fields_fixture.h"

#include <cstring>
#include <memory>
#include <string>

test_init;

using namespace fields_test;

namespace {

/* Version 1 of test.Fld; version 2 renamed `rough` and doubled it; version 3 moved `tgt`
 * to `owner` and added `chars`, the length of `label`. */
Vector<PropertyDef> defsV1()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::floatProp("rough"));
  d.append(PropertyDef::stringProp("label"));
  d.append(optPointer("tgt"));
  d.append(PropertyDef::listProp("links", optPointer("l")));
  return d;
}
Vector<PropertyDef> defsV2()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::floatProp("roughness"));
  d.append(PropertyDef::stringProp("label"));
  d.append(optPointer("tgt"));
  d.append(PropertyDef::listProp("links", optPointer("l")));
  return d;
}
Vector<PropertyDef> defsV3()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::floatProp("roughness"));
  d.append(PropertyDef::stringProp("label"));
  d.append(optPointer("owner"));
  d.append(PropertyDef::listProp("links", optPointer("l")));
  d.append(PropertyDef::intProp("chars"));
  return d;
}

/* Which migrators ran, in order, by their from-version. */
struct Log {
  Vector<uint32_t> ran;
  bool is(std::initializer_list<uint32_t> want) const
  {
    bool same = size_t(ran.size()) == want.size();
    int i = 0;
    for (uint32_t v : want) {
      same = same && ran[i++] == v;
    }
    if (!same) {
      std::string got;
      for (uint32_t v : ran) {
        got += std::to_string(v) + " ";
      }
      fprintf(stderr, "migrators ran: %s\n", got.c_str());
    }
    return same;
  }
};

PayloadMigrators::Fn m12(Log &log)
{
  return [&log](PropValue &f, const Library &) {
    log.ran.append(1);
    if (const std::optional<PropValue> r = f.field("rough")) {
      f = withField(
          withoutField(f, "rough"), "roughness", PropValue::ofFloat(*r->tryFloat() * 2));
    }
    return Status();
  };
}

PayloadMigrators::Fn m23(Log &log)
{
  return [&log](PropValue &f, const Library &) {
    log.ran.append(2);
    f = renamedField(f, "tgt", "owner");
    if (const std::optional<PropValue> l = f.field("label")) {
      f = withField(f, "chars", PropValue::ofInt(int64_t(l->asString().size())));
    }
    return Status();
  };
}

void addChain(Runtime &rt,
              Log &log,
              TypeNameKind kind = TypeNameKind::Block,
              const char *type = "test.Fld")
{
  PayloadMigrators &m = rt.ext<PayloadMigrators>();
  test_assert(m.add(kind, type, 1, m12(log)).ok());
  test_assert(m.add(kind, type, 2, m23(log)).ok());
}

/* A version 1 world with a root block h of every v1 field, pointing at a and b. */
struct V1 {
  FldWorld w{defsV1(), 1};
  BlockHandle a, b, h;
  BlockId ida, idb, id;
  explicit V1(Shape write = Shape::Fields)
  {
    a = w.doc(1, "a");
    b = w.doc(2, "b");
    h = w.make("h");
    w.root(h);
    w.set(h, "rough", PropValue::ofFloat(0.25));
    w.set(h, "label", PropValue::ofString("lamp"));
    w.set(h, "tgt", pointerTo(w.id(a)));
    w.set(h, "links", list({pointerTo(w.id(a)), PropValue(), pointerTo(w.id(b))}));
    w.fld.write = write;
    ida = w.id(a);
    idb = w.id(b);
    id = w.id(h);
  }
};

/* Loads `file` into a new world of `defs` at `version`; `setup` registers its migrators.
 */
std::unique_ptr<FldWorld> loadInto(const Bytes &file,
                                   Vector<PropertyDef> defs,
                                   uint32_t version,
                                   const litestl::util::function<void(FldWorld &)> &setup,
                                   LoadReport *report = nullptr,
                                   Shape read = Shape::Fields)
{
  auto w = std::make_unique<FldWorld>(std::move(defs), version);
  w->fld.read = read;
  if (setup) {
    setup(*w);
  }
  LoadReport local;
  const Status s = w->load(file, report ? report : &local);
  test_assert(s.ok());
  if (!report && local.issues.total != 0) {
    fprintf(stderr, "%s", issueText(local.issues).c_str());
  }
  test_assert(report || local.issues.total == 0);
  return w;
}

std::string issuesOf(const LoadReport &r)
{
  return issueText(r.issues);
}

} // namespace

/* Version 1 to 3, from each shape into each target: the chain runs in order, each step on
 * what the last one gave; the pointer moves to `owner` with its block; in.version() says
 * 3 after fields; and the file saved after it reads back without running a migrator. */
static void test_chain_of_two()
{
  for (const Shape write : {Shape::Fields, Shape::Entries, Shape::View}) {
    for (const Shape read : {Shape::Fields, Shape::View}) {
      V1 v(write);
      const Bytes file = v.w.save();
      Log log;
      uint32_t seen = 0;
      std::unique_ptr<FldWorld> w = loadInto(
          file,
          defsV3(),
          3,
          [&](FldWorld &x) {
            addChain(x.rt, log);
            x.fld.afterRead = [&](BlockReader &in, Fld &) { seen = in.version(); };
          },
          nullptr,
          read);
      test_assert(log.is({1, 2}) && seen == 3);
      const BlockHandle h = w->lib.find(v.id);
      test_assert(h && w->get(h, "roughness") == PropValue::ofFloat(0.5));
      test_assert(w->get(h, "label") == PropValue::ofString("lamp"));
      test_assert(w->get(h, "owner") == pointerTo(v.ida));
      test_assert(w->get(h, "chars") == PropValue::ofInt(4));
      test_assert(w->get(h, "links") ==
                  list({pointerTo(v.ida), PropValue(), pointerTo(v.idb)}));
      test_assert(w->f(h).unread.size() == 0);
      test_assert(w->lib.usersOf(w->lib.find(v.ida)).size() == 1 &&
                  w->lib.usersOf(w->lib.find(v.idb)).size() == 1);

      /* Saved as version 3, it is read again with no migrator. */
      log.ran.clear();
      const Bytes again = w->save();
      Log log2;
      std::unique_ptr<FldWorld> w2 =
          loadInto(again, defsV3(), 3, [&](FldWorld &x) { addChain(x.rt, log2); });
      test_assert(log2.is({}) && log.is({}));
      const BlockHandle h2 = w2->lib.find(v.id);
      test_assert(h2 && w2->get(h2, "owner") == pointerTo(v.ida) &&
                  w2->get(h2, "chars") == PropValue::ofInt(4) &&
                  w2->get(h2, "roughness") == PropValue::ofFloat(0.5));
    }
  }
}

/* A payload of version 2 runs only the second migrator; one of version 3 none. */
static void test_chain_start()
{
  FldWorld v2(defsV2(), 2);
  const BlockHandle a = v2.doc(1, "a");
  const BlockHandle h = v2.make("h");
  v2.root(h);
  v2.set(h, "roughness", PropValue::ofFloat(0.25));
  v2.set(h, "label", PropValue::ofString("ab"));
  v2.set(h, "tgt", pointerTo(v2.id(a)));
  Log log;
  std::unique_ptr<FldWorld> w =
      loadInto(v2.save(), defsV3(), 3, [&](FldWorld &x) { addChain(x.rt, log); });
  test_assert(log.is({2}));
  const BlockHandle wh = w->lib.find(v2.id(h));
  test_assert(w->get(wh, "roughness") == PropValue::ofFloat(0.25) &&
              w->get(wh, "owner") == pointerTo(v2.id(a)) &&
              w->get(wh, "chars") == PropValue::ofInt(2));
}

/* A gap in the chain fails the fill, and runs none of the chain's migrators, not even
 * those before the gap. So does a type with only a later migrator. */
static void test_gap()
{
  V1 v;
  const Bytes file = v.w.save();
  Log log;
  LoadReport report;
  std::unique_ptr<FldWorld> w = loadInto(
      file,
      defsV3(),
      4,
      [&](FldWorld &x) {
        PayloadMigrators &m = x.rt.ext<PayloadMigrators>();
        test_assert(m.add(TypeNameKind::Block, "test.Fld", 1, m12(log)).ok());
        test_assert(m.add(TypeNameKind::Block, "test.Fld", 3, m23(log)).ok());
      },
      &report);
  test_assert(log.is({}) && report.issues.total == 1);
  test_assert(has(issuesOf(report), "no migrator from version 2"));
  const BlockHandle h = w->lib.find(v.id);
  test_assert(h && w->lib.get(h)->state() == BlockState::Placeholder);

  LoadReport later;
  std::unique_ptr<FldWorld> w2 = loadInto(
      file,
      defsV3(),
      3,
      [&](FldWorld &x) {
        test_assert(x.rt.ext<PayloadMigrators>()
                        .add(TypeNameKind::Block, "test.Fld", 2, m23(log))
                        .ok());
      },
      &later);
  test_assert(log.is({}) && has(issuesOf(later), "no migrator from version 1"));
}

/* The second migrator fails: the block stays a placeholder, with the error, and keeps the
 * payload as the file had it; a build whose migrators work then reads the saved file. */
static void test_failing()
{
  V1 v;
  Result<BlockPayload> original = writePayload(v.w.lib, v.h);
  test_assert(original.ok());
  const Bytes file = v.w.save();
  Log log;
  LoadReport report;
  std::unique_ptr<FldWorld> w = loadInto(
      file,
      defsV3(),
      3,
      [&](FldWorld &x) {
        PayloadMigrators &m = x.rt.ext<PayloadMigrators>();
        test_assert(m.add(TypeNameKind::Block, "test.Fld", 1, m12(log)).ok());
        test_assert(
            m.add(TypeNameKind::Block, "test.Fld", 2, [&](PropValue &, const Library &) {
               log.ran.append(2);
               return Status::error(StatusCode::InvalidArgument, "no lamps");
             }).ok());
      },
      &report);
  test_assert(log.is({1, 2}) && report.issues.total == 1);
  const std::string why = issuesOf(report);
  test_assert(has(why, "no lamps") && has(why, "from version 2") && has(why, "test.Fld"));
  const BlockHandle h = w->lib.find(v.id);
  const Datablock &b = *w->lib.get(h);
  test_assert(b.state() == BlockState::Placeholder);
  test_assert(samePayload(b.placeholderData(), *original) &&
              sameSchema(b.placeholderData().schema, original->schema));
  test_assert(report.issues.first[0].why.code() == StatusCode::InvalidArgument);

  /* A migrator that leaves something else than a struct value. */
  LoadReport odd;
  std::unique_ptr<FldWorld> w3 = loadInto(
      file,
      defsV2(),
      2,
      [&](FldWorld &x) {
        test_assert(x.rt.ext<PayloadMigrators>()
                        .add(TypeNameKind::Block,
                             "test.Fld",
                             1,
                             [](PropValue &f, const Library &) {
                               f = PropValue::ofInt(3);
                               return Status();
                             })
                        .ok());
      },
      &odd);
  test_assert(odd.issues.total == 1 && has(issuesOf(odd), "other than a struct value"));

  /* The placeholder is saved as it was, and a working chain reads it. */
  Log log2;
  std::unique_ptr<FldWorld> fixed =
      loadInto(w->save(), defsV3(), 3, [&](FldWorld &x) { addChain(x.rt, log2); });
  test_assert(log2.is({1, 2}));
  test_assert(fixed->get(fixed->lib.find(v.id), "chars") == PropValue::ofInt(4));
}

/* A migrator that adds a field no def takes, holding a pointer: unread, its row the
 * pointer's block, reported to the library, and written back with a type made from the
 * value, which a build that has the def reads. */
static void test_added_field()
{
  for (const Shape write : {Shape::Fields, Shape::Entries}) {
    V1 v(write);
    const Bytes file = v.w.save();
    std::unique_ptr<FldWorld> w = loadInto(file, defsV2(), 2, [&](FldWorld &x) {
      test_assert(x.rt.ext<PayloadMigrators>()
                      .add(TypeNameKind::Block,
                           "test.Fld",
                           1,
                           [&](PropValue &f, const Library &) {
                             f = withField(f, "extra", pointerTo(v.idb, "faces"));
                             f = withoutField(f, "tgt");
                             return Status();
                           })
                      .ok());
    });
    const BlockHandle h = w->lib.find(v.id);
    test_assert(!w->isSet(h, "tgt") && w->get(h, "rough").isUndefined());
    /* `rough` has no def now and the migrator left it: unread too. */
    test_assert(w->f(h).unread.size() == 2);
    const BlockEntry *extra = nullptr;
    for (const BlockEntry &e : w->f(h).unread) {
      extra = strcmp(e.name.c_str(), "extra") == 0 ? &e : extra;
    }
    test_assert(extra && extra->refs.size() == 1 && extra->refs[0].target == v.idb &&
                extra->refs[0].kind == RefKind::OptStrong);
    /* a is now only in links; b in links and extra */
    test_assert(w->lib.usersOf(w->lib.find(v.idb)).size() == 1);

    Vector<PropertyDef> withExtra = defsV2();
    withExtra.append(optPointer("extra"));
    withExtra.append(PropertyDef::floatProp("rough"));
    std::unique_ptr<FldWorld> back = loadInto(w->save(), std::move(withExtra), 2, {});
    const BlockHandle bh = back->lib.find(v.id);
    test_assert(back->get(bh, "extra") == pointerTo(v.idb, "faces"));
    test_assert(back->get(bh, "rough") == PropValue::ofFloat(0.25));
    test_assert(back->f(bh).unread.size() == 0);
  }
}

/* A reader the library made no subject for, as a test makes one, runs no migrator, and
 * in.version() stays the payload's. One given a subject by hand runs the chain. */
static void test_no_subject()
{
  V1 v;
  Result<BlockPayload> p = writePayload(v.w.lib, v.h);
  test_assert(p.ok() && p->version == 1);
  FldWorld w(defsV3(), 3);
  Log log;
  addChain(w.rt, log);
  Fld f;
  f.bag = bagOf(w.fld.layout);
  BlockReader in(w.lib, *p);
  in.fields(w.fld.layout, f.bag, f.refs, f.unread);
  test_assert(in.finished().ok() && log.is({}) && in.version() == 1);
  /* By name only: rough and tgt have no def. */
  test_assert(f.unread.size() == 2);

  /* With a subject, the chain; and a payload newer than the subject's version fails
   * before any migrator, though every caller in the library checks that first. */
  Fld g;
  g.bag = bagOf(w.fld.layout);
  BlockReader with(w.lib, *p);
  detail::PayloadAccess::setSubject(with, TypeNameKind::Block, kFld, 3);
  with.fields(w.fld.layout, g.bag, g.refs, g.unread);
  test_assert(with.finished().ok() && log.is({1, 2}) && with.version() == 3);
  log.ran.clear();
  BlockPayload newer = *p;
  newer.version = 4;
  Fld n;
  n.bag = bagOf(w.fld.layout);
  BlockReader over(w.lib, newer);
  detail::PayloadAccess::setSubject(over, TypeNameKind::Block, kFld, 3);
  over.fields(w.fld.layout, n.bag, n.refs, n.unread);
  test_assert(over.finished().code() == StatusCode::Unsupported && log.is({}));
  test_assert(hasMsg(over.finished(), "newer"));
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
                    .add(TypeNameKind::Block,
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
                    .add(TypeNameKind::Block,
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
                                .add(TypeNameKind::Block, "test.Fld", 1, m12(log))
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

/* Versions a payload can't have, in a placeholder that a type registered later fills: 0
 * (no migrator starts there), the type's next and the largest (newer). Each fails that
 * block's fill and runs no migrator; a type without migrators still reads version 0. */
static void test_hostile_versions()
{
  for (const uint32_t version : {0u, 4u, UINT32_MAX, 1u}) {
    FldWorld w(defsV3(), 3);
    Log log;
    addChain(w.rt, log);
    const BlockHandle h = w.make("h");
    w.set(h, "label", PropValue::ofString("abc"));
    Result<BlockPayload> p = writePayload(w.lib, h);
    test_assert(p.ok());
    p->version = version;
    PlaceholderInfo info;
    info.typeName = "test.Fld";
    info.name = "ph";
    info.payload = *p;
    const BlockId id{ClientId::of(kCoredccClient), LocalId{7, 50}};
    test_assert(w.lib.addPlaceholder(id, std::move(info)).ok());
    Result<LoadReport> r = detail::resolvePlaceholders(w.lib);
    test_assert(r.ok());
    const Datablock &b = *w.lib.get(w.lib.find(id));
    if (version == 1) {
      test_assert(r->issues.total == 0 && b.state() == BlockState::Live &&
                  log.is({1, 2}));
      continue;
    }
    test_assert(r->issues.total == 1 && b.state() == BlockState::Placeholder &&
                log.is({}));
    test_assert(
        has(issueText(r->issues), version == 0 ? "no migrator from version 0" : "newer"));
    test_assert(b.placeholderData().version == version);
  }
  /* No migrators: version 0 reads by name, as before migrators existed. */
  FldWorld w(defsV3(), 3);
  const BlockHandle h = w.make("h");
  w.set(h, "label", PropValue::ofString("abc"));
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok());
  p->version = 0;
  Result<BlockHandle> t = w.lib.create(kFld, "t", nullptr);
  test_assert(t.ok() && readPayload(w.lib, *t, *p).ok());
  test_assert(w.get(*t, "label") == PropValue::ofString("abc"));
}

/* Damaged payloads through a migrator, in each shape: cut at every byte and each bit
 * flipped, a read fails cleanly or reads, never passes its budget, and a migrator only
 * ever sees a struct value. The block has a kept field and an entry kept in a field. The
 * same damage without migration once tripped an assertion: a negative handle in a key. */
static void test_damage_migrated()
{
  for (const Shape write : {Shape::Fields, Shape::Entries}) {
    FldWorld w(everyKind(), 2);
    int runs = 0;
    test_assert(w.rt.ext<PayloadMigrators>()
                    .add(TypeNameKind::Block,
                         "test.Fld",
                         1,
                         [&](PropValue &f, const Library &) {
                           runs++;
                           test_assert(f.type() == PropValue::Type::Struct);
                           f = renamedField(f, "size", "count");
                           return Status();
                         })
                    .ok());
    const BlockHandle a = w.doc(1, "a");
    const BlockHandle h = w.make("h");
    w.set(h, "count", PropValue::ofInt(7));
    w.set(h, "label", PropValue::ofString("label"));
    w.set(h, "mode", PropValue::ofEnum(1));
    w.set(h, "kind", PropValue::ofEnum(7));
    w.set(h, "target", pointerTo(w.id(a)));
    w.set(h, "links", list({pointerTo(w.id(a)), PropValue()}));
    w.set(h, "pair", structOf({{"n", PropValue::ofInt(4)}}));
    w.f(h).unread.append(
        entryOf("mixed", list({PropValue::ofInt(1), PropValue::ofString("s")})));
    w.f(h).unread.append(entryOf("gone", pointerTo(w.id(a))));
    w.lib.noteRefsChanged();
    w.fld.write = write;
    Result<BlockPayload> good = writePayload(w.lib, h);
    test_assert(good.ok());
    good->version = 1;
    Result<BlockHandle> whole = w.lib.create(kFld, "whole", nullptr);
    test_assert(readPayload(w.lib, *whole, *good).ok() && runs == 1);
    /* The migrator renamed size, which wasn't set, so count kept its value. */
    test_assert(w.get(*whole, "count") == PropValue::ofInt(7) &&
                w.get(*whole, "kind") == PropValue::ofEnum(7) &&
                w.f(*whole).unread.size() == 2);

    const uint64_t kBudget = 1u << 20;
    uint64_t left = kBudget;
    w.fld.onDeserialize = [&left](BlockReader &in) {
      detail::PayloadAccess::setBudget(in, &left);
    };
    int n = 0;
    const auto tryRead = [&](const BlockPayload &p) {
      left = kBudget;
      Result<BlockHandle> x =
          w.lib.create(kFld, ("x" + std::to_string(n++)).c_str(), nullptr);
      test_assert(x.ok());
      const Status s = readPayload(w.lib, *x, p);
      test_assert(left <= kBudget);
      return s;
    };
    const size_t size = size_t(good->bytes.size());
    /* Version 1 is migrated; version 2 is read as it is, by the same damage. */
    for (const uint32_t version : {1u, 2u}) {
      good->version = version;
      for (size_t cut = 0; cut < size; cut++) {
        BlockPayload p = *good;
        p.bytes.resize(cut);
        test_assert(!tryRead(p).ok());
      }
      for (size_t at = 0; at < size; at++) {
        for (int bit = 0; bit < 8; bit++) {
          BlockPayload p = *good;
          p.bytes[int(at)] ^= uint8_t(1 << bit);
          tryRead(p).ignore();
        }
      }
    }
    w.fld.onDeserialize = nullptr;
    test_assert(w.valid());
  }
}

/* ---- an attachment type of fields ---- */

namespace {

struct FNoteHost {
  FieldLayout layout;
  Vector<uint32_t> versions; /* in.version() after each read */
};

struct FNoteProvider {
  FNoteHost *host = nullptr;
  void destroy(void *data)
  {
    litestl::alloc::Delete(static_cast<Fld *>(data));
  }
  Status serialize(const Datablock &, const void *data, BlockWriter &out) const
  {
    const Fld *f = static_cast<const Fld *>(data);
    out.fields(host->layout,
               f->bag,
               f->refs,
               std::span<const BlockEntry>(f->unread.data(), size_t(f->unread.size())));
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Fld *f = litestl::alloc::New<Fld>("Fld");
    f->bag = bagOf(host->layout);
    in.setData(f);
    in.fields(host->layout, f->bag, f->refs, f->unread);
    host->versions.append(in.version());
    return Status();
  }
  Status assign(const Datablock &, void *data, BlockReader &in)
  {
    Fld next;
    next.bag = bagOf(host->layout);
    in.fields(host->layout, next.bag, next.refs, next.unread);
    CDCC_TRY(in.finished());
    *static_cast<Fld *>(data) = std::move(next);
    return Status();
  }
  void forEachRef(const Datablock &, const void *data, RefVisitor &v) const
  {
    Fld *f = const_cast<Fld *>(static_cast<const Fld *>(data));
    f->refs.forEachRef(v);
  }
  static lbt::Struct<FNoteProvider> *defineBindings()
  {
    auto *st =
        new lbt::Struct<FNoteProvider>("test::FNoteProvider", sizeof(FNoteProvider));
    BIND_STRUCT_METHOD(st, destroy, MARGS("data"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "data", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, assign, MARGS("block", "data", "in"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "data", "visitor"));
    return st;
  }
};

const TypeId kFNote = TypeId::of("test.FNote");

void registerFNote(FldWorld &w,
                   FNoteHost &host,
                   Vector<PropertyDef> defs,
                   uint32_t version)
{
  host.layout = layoutOf(w.rt, std::move(defs));
  const char *impl = "test.FNote#provider";
  test_assert((registerImpl<AttachmentProvider, FNoteProvider>(w.rt, impl).ok()));
  FNoteProvider *p = litestl::alloc::New<FNoteProvider>("provider");
  p->host = &host;
  AttachmentTypeInfo info;
  info.name = "test.FNote";
  info.payloadVersion = version;
  Result<Owned<AttachmentProvider>> owned = own<AttachmentProvider>(w.rt, impl, p);
  test_assert(
      owned.ok() &&
      w.rt.ext<AttachmentTypeRegistry>().add(info, std::move(owned).value()).ok());
}

Vector<PropertyDef> noteV1()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::floatProp("rough"));
  d.append(PropertyDef::stringProp("label"));
  return d;
}
Vector<PropertyDef> noteV3()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::floatProp("roughness"));
  d.append(PropertyDef::stringProp("label"));
  d.append(PropertyDef::intProp("chars"));
  return d;
}

} // namespace

/* An attachment type's chain of two, through a load and through assign. A block type of
 * the same name has a migrator that fails, which an attachment never runs. */
static void test_attachment_chain()
{
  FNoteHost h1;
  FldWorld v1(defsV1(), 1);
  registerFNote(v1, h1, noteV1(), 1);
  const BlockHandle d = v1.doc(1, "d");
  v1.root(d);
  Fld *note = litestl::alloc::New<Fld>("Fld");
  note->bag = bagOf(h1.layout);
  test_assert(note->bag.set("rough", PropValue::ofFloat(0.25)).ok() &&
              note->bag.set("label", PropValue::ofString("lamp")).ok());
  test_assert(v1.lib.attach(d, kFNote, note).ok());
  Result<BlockPayload> old = writeAttachmentPayload(v1.lib, d, kFNote);
  test_assert(old.ok() && old->version == 1);
  const Bytes file = v1.save();

  FNoteHost h3;
  Log log, blockLog;
  std::unique_ptr<FldWorld> w = loadInto(file, defsV3(), 3, [&](FldWorld &x) {
    registerFNote(x, h3, noteV3(), 3);
    addChain(x.rt, log, TypeNameKind::Attachment, "test.FNote");
    test_assert(x.rt.ext<PayloadMigrators>()
                    .add(TypeNameKind::Block,
                         "test.FNote",
                         1,
                         [&](PropValue &, const Library &) {
                           blockLog.ran.append(1);
                           return Status::error(StatusCode::Internal, "the wrong kind");
                         })
                    .ok());
  });
  test_assert(log.is({1, 2}) && blockLog.is({}));
  test_assert(h3.versions.size() == 1 && h3.versions[0] == 3);
  const BlockHandle wd = w->lib.find(v1.id(d));
  const Fld *n3 = static_cast<const Fld *>(w->lib.attachment(wd, kFNote));
  test_assert(n3 &&
              n3->bag.value(n3->bag.indexOf("roughness")) == PropValue::ofFloat(0.5));
  test_assert(n3->bag.value(n3->bag.indexOf("chars")) == PropValue::ofInt(4));

  /* assign of the old payload into the attachment that exists: the chain runs again. */
  log.ran.clear();
  test_assert(assignAttachmentPayload(w->lib, wd, kFNote, *old).ok());
  test_assert(log.is({1, 2}));
  const Fld *n4 = static_cast<const Fld *>(w->lib.attachment(wd, kFNote));
  test_assert(n4->bag.value(n4->bag.indexOf("chars")) == PropValue::ofInt(4));
}

/* What add refuses; a migrator belongs to the kit in scope; strict mode refuses one
 * outside a kit; and the struct helpers. */
static void test_registry()
{
  Runtime rt;
  PayloadMigrators &m = rt.ext<PayloadMigrators>();
  const PayloadMigrators::Fn ok = [](PropValue &, const Library &) { return Status(); };
  test_assert(m.add(TypeNameKind::Slot, "t", 1, ok).code() ==
              StatusCode::InvalidArgument);
  test_assert(m.add(TypeNameKind::Block, "", 1, ok).code() ==
              StatusCode::InvalidArgument);
  test_assert(m.add(TypeNameKind::Block, "t", 0, ok).code() ==
              StatusCode::InvalidArgument);
  test_assert(m.add(TypeNameKind::Block, "t", UINT32_MAX, ok).code() ==
              StatusCode::InvalidArgument);
  test_assert(m.add(TypeNameKind::Block, "t", 1, {}).code() ==
              StatusCode::InvalidArgument);
  test_assert(m.add(TypeNameKind::Block, "t", 1, ok).ok());
  test_assert(m.add(TypeNameKind::Block, "t", 1, ok).code() == StatusCode::AlreadyExists);
  test_assert(m.add(TypeNameKind::Attachment, "t", 1, ok).ok());
  test_assert(m.size() == 2 && m.has(TypeNameKind::Block, TypeId::of("t")) &&
              !m.has(TypeNameKind::Block, TypeId::of("u")) &&
              m.find(TypeNameKind::Attachment, TypeId::of("t"), 1) &&
              !m.find(TypeNameKind::Attachment, TypeId::of("t"), 2));

  KitDef def("test.migrate");
  def.registerFn([&](Runtime &r) {
    return r.ext<PayloadMigrators>().add(TypeNameKind::Block, "acme.Light", 1, ok);
  });
  Result<const Kit *> kit = rt.kits().add(std::move(def));
  test_assert(kit.ok() &&
              rt.kits().ownerOf<PayloadMigrators>("block:acme.Light:1") == *kit &&
              !rt.kits().ownerOf<PayloadMigrators>("block:t:1"));
  rt.kits().setStrict();
  test_assert(m.add(TypeNameKind::Block, "acme.Light", 2, ok).code() ==
              StatusCode::FailedPrecondition);

  const PropValue s = structOf({{"a", PropValue::ofInt(1)}, {"b", PropValue::ofInt(2)}});
  test_assert(withField(s, "a", PropValue::ofInt(5)) ==
              structOf({{"a", PropValue::ofInt(5)}, {"b", PropValue::ofInt(2)}}));
  test_assert(withField(s, "c", PropValue::ofInt(3)) ==
              structOf({{"a", PropValue::ofInt(1)},
                        {"b", PropValue::ofInt(2)},
                        {"c", PropValue::ofInt(3)}}));
  test_assert(withoutField(s, "a") == structOf({{"b", PropValue::ofInt(2)}}));
  test_assert(renamedField(s, "a", "z") ==
              structOf({{"z", PropValue::ofInt(1)}, {"b", PropValue::ofInt(2)}}));
  test_assert(renamedField(s, "a", "b") == structOf({{"b", PropValue::ofInt(1)}}));
  test_assert(renamedField(s, "q", "z") == s);
  test_assert(withField(PropValue(), "a", PropValue::ofInt(1)) ==
              structOf({{"a", PropValue::ofInt(1)}}));
}

int main()
{
  test_chain_of_two();
  test_chain_start();
  test_gap();
  test_failing();
  test_added_field();
  test_no_subject();
  test_name_twice();
  test_nulled_pointer();
  test_hostile_versions();
  test_damage_migrated();
  test_attachment_chain();
  test_registry();
  return test_end();
}
