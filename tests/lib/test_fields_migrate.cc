/* Migrators of payloads (plan A5 §4.6, level 3, stage F3): a chain of two for a block
 * type from every shape and for an attachment type, through a load, a placeholder's fill
 * and an assign; where the chain starts and ends; a gap; a migrator that fails; one that
 * moves a pointer and one that adds a field no def takes; a reader without a subject;
 * what PayloadMigrators::add refuses, who owns a migrator, and the struct helpers. */
#include "migrate_fixture.h"

test_init;

using namespace migrate_test;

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

/* A gap in the chain above its lowest migrator fails the fill, and runs none of the
 * chain's migrators, not even those before the gap. A payload older than the lowest
 * migrator is no gap: it enters the chain there (test_enters_at_lowest). */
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
        test_assert(m.add(PayloadKind::Block, "test.Fld", 1, m12(log)).ok());
        test_assert(m.add(PayloadKind::Block, "test.Fld", 3, m23(log)).ok());
      },
      &report);
  test_assert(log.is({}) && report.issues.total == 1);
  test_assert(has(issuesOf(report), "no migrator from version 2"));
  const BlockHandle h = w->lib.find(v.id);
  test_assert(h && w->lib.get(h)->state() == BlockState::Placeholder);
}

/* The lowest migrator is from the registered version minus 1: a version 1 payload enters
 * the chain there, and only m23 runs. A version 0 payload, and one that says 1 but holds
 * version 3's fields, enter there too. in.version() is the registered one after. */
static void test_enters_at_lowest()
{
  V1 v;
  Log log;
  std::unique_ptr<FldWorld> w = loadInto(v.w.save(), defsV3(), 3, [&](FldWorld &x) {
    test_assert(x.rt.ext<PayloadMigrators>().add(PayloadKind::Block, "test.Fld", 2, m23(log)).ok());
  });
  test_assert(log.is({2}));
  const BlockHandle h = w->lib.find(v.id);
  test_assert(h && w->lib.get(h)->state() == BlockState::Live);
  test_assert(w->get(h, "owner") == pointerTo(v.ida) && w->get(h, "chars") == PropValue::ofInt(4));
  test_assert(!w->isSet(h, "roughness")); /* m12 never ran: `rough` stays unread */
  for (const uint32_t version : {0u, 1u}) {
    Result<BlockPayload> p = writePayload(w->lib, h);
    test_assert(p.ok());
    p->version = version;
    BlockReader in(w->lib, *p);
    detail::PayloadAccess::setSubject(in, PayloadKind::Block, kFld, 3);
    Fld f;
    f.bag = bagOf(w->fld.layout);
    log.ran.clear();
    in.fields(w->fld.layout, f.bag, f.refs, f.unread);
    test_assert(in.finished().ok() && in.version() == 3 && log.is({2}));
  }
}

/* Former names and migrators together: refused for every payload, with what to write
 * instead; the same type without migrators reads by the former name. */
static void test_former_names_with_migrators()
{
  V1 v;
  const Bytes file = v.w.save();
  for (const bool withMigrator : {false, true}) {
    Log log;
    LoadReport report;
    std::unique_ptr<FldWorld> w = loadInto(
        file,
        defsV2(),
        2,
        [&](FldWorld &x) {
          x.fld.layout.formerly("roughness", "rough");
          if (withMigrator) {
            test_assert(x.rt.ext<PayloadMigrators>().add(PayloadKind::Block, "test.Fld", 1, m12(log)).ok());
          }
        },
        &report);
    const BlockHandle h = w->lib.find(v.id);
    if (!withMigrator) {
      test_assert(report.issues.total == 0 && w->get(h, "roughness") == PropValue::ofFloat(0.25));
      continue;
    }
    test_assert(log.is({}) && w->lib.get(h)->state() == BlockState::Placeholder);
    test_assert(has(issuesOf(report), "has migrators and its layout has former names (rough for roughness)") &&
                has(issuesOf(report), "fieldedit::renameField, and drop formerly()"));
  }
  /* A write is refused alike, so a save can't make a file that no read takes. */
  FldWorld w(defsV2(), 2);
  w.fld.layout.formerly("roughness", "rough");
  Log log;
  test_assert(w.rt.ext<PayloadMigrators>().add(PayloadKind::Block, "test.Fld", 1, m12(log)).ok());
  const BlockHandle h = w.make("h");
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(!p.ok() && p.status().code() == StatusCode::FailedPrecondition &&
              has(p.status().message(), "drop formerly()"));
}

/* A lowest migrator at or above the version the type registered would never run: refused
 * on read and on write, naming the type and both versions. */
static void test_migrator_above_the_version()
{
  V1 v;
  const Bytes file = v.w.save();
  for (const uint32_t from : {2u, 3u}) {
    Log log;
    LoadReport report;
    std::unique_ptr<FldWorld> w = loadInto(
        file,
        defsV2(),
        2,
        [&](FldWorld &x) {
          test_assert(x.rt.ext<PayloadMigrators>().add(PayloadKind::Block, "test.Fld", from, m12(log)).ok());
        },
        &report);
    const BlockHandle h = w->lib.find(v.id);
    test_assert(log.is({}) && w->lib.get(h)->state() == BlockState::Placeholder);
    const std::string why = "the block type 'test.Fld' has its lowest migrator from version " +
                            std::to_string(from) + ", not below the version it registered, 2";
    test_assert(has(issuesOf(report), why.c_str()));

    FldWorld fresh(defsV2(), 2);
    test_assert(fresh.rt.ext<PayloadMigrators>().add(PayloadKind::Block, "test.Fld", from, m12(log)).ok());
    Result<BlockPayload> p = writePayload(fresh.lib, fresh.make("n"));
    test_assert(!p.ok() && p.status().code() == StatusCode::FailedPrecondition &&
                has(p.status().message(), why.c_str()));
  }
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
        test_assert(m.add(PayloadKind::Block, "test.Fld", 1, m12(log)).ok());
        test_assert(
            m.add(PayloadKind::Block, "test.Fld", 2, [&](PropValue &, const Library &) {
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
                        .add(PayloadKind::Block,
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
                      .add(PayloadKind::Block,
                           "test.Fld",
                           1,
                           [&](PropValue &f, const Library &) {
                             CDCC_TRY(fieldedit::setField(f, "extra", pointerTo(v.idb, "faces")));
                             return fieldedit::removeField(f, "tgt");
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
  detail::PayloadAccess::setSubject(with, PayloadKind::Block, kFld, 3);
  with.fields(w.fld.layout, g.bag, g.refs, g.unread);
  test_assert(with.finished().ok() && log.is({1, 2}) && with.version() == 3);
  log.ran.clear();
  BlockPayload newer = *p;
  newer.version = 4;
  Fld n;
  n.bag = bagOf(w.fld.layout);
  BlockReader over(w.lib, newer);
  detail::PayloadAccess::setSubject(over, PayloadKind::Block, kFld, 3);
  over.fields(w.fld.layout, n.bag, n.refs, n.unread);
  test_assert(over.finished().code() == StatusCode::Unsupported && log.is({}));
  test_assert(hasMsg(over.finished(), "newer"));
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
               f->unread);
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
    addChain(x.rt, log, PayloadKind::Attachment, "test.FNote");
    test_assert(x.rt.ext<PayloadMigrators>()
                    .add(PayloadKind::Block,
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
  test_assert(m.add(PayloadKind(2), "t", 1, ok) /* not a kind: from a cast */.code() ==
              StatusCode::InvalidArgument);
  test_assert(m.add(PayloadKind::Block, "", 1, ok).code() ==
              StatusCode::InvalidArgument);
  test_assert(m.add(PayloadKind::Block, "t", 0, ok).code() ==
              StatusCode::InvalidArgument);
  test_assert(m.add(PayloadKind::Block, "t", UINT32_MAX, ok).code() ==
              StatusCode::InvalidArgument);
  test_assert(m.add(PayloadKind::Block, "t", 1, {}).code() ==
              StatusCode::InvalidArgument);
  test_assert(m.add(PayloadKind::Block, "t", 1, ok).ok());
  test_assert(m.add(PayloadKind::Block, "t", 1, ok).code() == StatusCode::AlreadyExists);
  test_assert(m.add(PayloadKind::Attachment, "t", 1, ok).ok());
  test_assert(m.size() == 2 && m.has(PayloadKind::Block, TypeId::of("t")) &&
              !m.has(PayloadKind::Block, TypeId::of("u")) &&
              m.find(PayloadKind::Attachment, TypeId::of("t"), 1) &&
              !m.find(PayloadKind::Attachment, TypeId::of("t"), 2));

  KitDef def("test.migrate");
  def.registerFn([&](Runtime &r) {
    return r.ext<PayloadMigrators>().add(PayloadKind::Block, "acme.Light", 1, ok);
  });
  Result<const Kit *> kit = rt.kits().add(std::move(def));
  test_assert(kit.ok() &&
              rt.kits().ownerOf<PayloadMigrators>("block:acme.Light:1") == *kit &&
              !rt.kits().ownerOf<PayloadMigrators>("block:t:1"));
  rt.kits().setStrict();
  test_assert(m.add(PayloadKind::Block, "acme.Light", 2, ok).code() ==
              StatusCode::FailedPrecondition);

  const PropValue s = structOf({{"a", PropValue::ofInt(1)}, {"b", PropValue::ofInt(2)}});
  const auto edit = [&](const litestl::util::function<Status(PropValue &)> &fn) {
    PropValue v = s;
    const Status st = fn(v);
    test_assert(st.ok() || v == s); /* a refused edit leaves it as it was */
    return st.ok() ? v : PropValue::ofString("refused");
  };
  test_assert(edit([](PropValue &v) { return fieldedit::setField(v, "a", PropValue::ofInt(5)); }) ==
              structOf({{"a", PropValue::ofInt(5)}, {"b", PropValue::ofInt(2)}}));
  test_assert(edit([](PropValue &v) { return fieldedit::setField(v, "c", PropValue::ofInt(3)); }) ==
              structOf({{"a", PropValue::ofInt(1)},
                        {"b", PropValue::ofInt(2)},
                        {"c", PropValue::ofInt(3)}}));
  test_assert(edit([](PropValue &v) { return fieldedit::removeField(v, "a"); }) ==
              structOf({{"b", PropValue::ofInt(2)}}));
  test_assert(edit([](PropValue &v) { return fieldedit::renameField(v, "a", "z"); }) ==
              structOf({{"z", PropValue::ofInt(1)}, {"b", PropValue::ofInt(2)}}));
  test_assert(edit([](PropValue &v) { return fieldedit::renameField(v, "a", "b"); }) ==
              structOf({{"b", PropValue::ofInt(1)}}));
  test_assert(edit([](PropValue &v) { return fieldedit::renameField(v, "q", "z"); }) == s);
  PropValue none;
  test_assert(fieldedit::setField(none, "a", PropValue::ofInt(1)).ok() &&
              none == structOf({{"a", PropValue::ofInt(1)}}));

  /* File data can't make them assert: each refuses, and leaves the value as it was. */
  const std::string_view nul("a\0b", 3);
  const PropValue one = PropValue::ofInt(1);
  test_assert(edit([&](PropValue &v) { return fieldedit::setField(v, "", one); }) ==
              PropValue::ofString("refused"));
  test_assert(edit([&](PropValue &v) { return fieldedit::setField(v, nul, one); }) ==
              PropValue::ofString("refused"));
  test_assert(edit([&](PropValue &v) { return fieldedit::renameField(v, "a", ""); }) ==
              PropValue::ofString("refused"));
  test_assert(edit([&](PropValue &v) { return fieldedit::renameField(v, "a", nul); }) ==
              PropValue::ofString("refused"));
  PropValue notStruct = PropValue::ofInt(3);
  test_assert(fieldedit::setField(notStruct, "a", one).code() == StatusCode::InvalidArgument &&
              fieldedit::renameField(notStruct, "a", "b").code() == StatusCode::InvalidArgument &&
              fieldedit::removeField(notStruct, "a").code() == StatusCode::InvalidArgument &&
              notStruct == PropValue::ofInt(3));
  Vector<PropValue::Field> many;
  for (size_t i = 0; i < kStructMaxFields; i++) {
    many.append(
        PropValue::Field{ls(("f" + std::to_string(i)).c_str()), PropValue::ofBool(true)});
  }
  PropValue full = PropValue::ofStruct(std::move(many));
  const Status over = fieldedit::setField(full, "one more", one);
  test_assert(!over.ok() && full.structSize() == kStructMaxFields);
}

/* A migrator that renames enum and flags fields into defs numbered otherwise: the chain
 * sees static items as keys, so the current def takes each by key, at the top level, in a
 * list and in a struct value; numbers that don't overlap the new ones too. A migrator that
 * writes an enum by key gets the current def's number. */
static void test_enum_renamed_renumbered()
{
  const auto ab = [](const char *name) { return PropertyDef::enumProp(name).item("A", 0).item("B", 1); };
  const auto ba = [](const char *name) { return PropertyDef::enumProp(name).item("B", 0).item("A", 1); };
  Vector<PropertyDef> v1;
  v1.append(ab("mode"));
  v1.append(PropertyDef::flagsProp("bits").item("X", 1).item("Y", 2));
  v1.append(PropertyDef::listProp("modes", ab("m")));
  Vector<PropertyDef> pair1;
  pair1.append(ab("m"));
  v1.append(PropertyDef::structProp("pair", std::move(pair1)));
  v1.append(PropertyDef::enumProp("far").item("P", 0).item("Q", 1));
  FldWorld n(std::move(v1), 1);
  const BlockHandle h = n.make("h");
  n.root(h);
  n.set(h, "mode", PropValue::ofEnum(1));
  n.set(h, "bits", PropValue::ofFlags(2));
  n.set(h, "modes", list({PropValue::ofEnum(1), PropValue::ofEnum(0)}));
  n.set(h, "pair", structOf({{"m", PropValue::ofEnum(1)}}));
  n.set(h, "far", PropValue::ofEnum(1));
  const BlockId id = n.id(h);
  const Bytes file = n.save();

  Vector<PropertyDef> v2;
  v2.append(ba("style"));
  v2.append(PropertyDef::flagsProp("fl").item("Y", 1).item("X", 2));
  v2.append(PropertyDef::listProp("ms", ba("m")));
  Vector<PropertyDef> pair2;
  pair2.append(ba("m"));
  v2.append(PropertyDef::structProp("pr", std::move(pair2)));
  v2.append(PropertyDef::enumProp("far2").item("P", 10).item("Q", 11));
  v2.append(ba("made"));
  std::unique_ptr<FldWorld> w = loadInto(file, std::move(v2), 2, [](FldWorld &x) {
    test_assert(x.rt.ext<PayloadMigrators>()
                    .add(PayloadKind::Block, "test.Fld", 1,
                         [](PropValue &f, const Library &) {
                           for (const auto &[from, to] : {std::pair{"mode", "style"},
                                                          std::pair{"bits", "fl"},
                                                          std::pair{"modes", "ms"},
                                                          std::pair{"pair", "pr"},
                                                          std::pair{"far", "far2"}})
                           {
                             CDCC_TRY(fieldedit::renameField(f, from, to));
                           }
                           return fieldedit::setField(f, "made", PropValue::ofString("A"));
                         })
                    .ok());
  });
  const BlockHandle g = w->lib.find(id);
  test_assert(g && w->get(g, "style") == PropValue::ofEnum(0)); /* B */
  test_assert(w->get(g, "fl") == PropValue::ofFlags(1));       /* Y */
  test_assert(w->get(g, "ms") == list({PropValue::ofEnum(0), PropValue::ofEnum(1)}));
  test_assert(w->get(g, "pr") == structOf({{"m", PropValue::ofEnum(0)}}));
  test_assert(w->get(g, "far2") == PropValue::ofEnum(11)); /* Q */
  test_assert(w->get(g, "made") == PropValue::ofEnum(1));  /* A */
  test_assert(w->f(g).unread.empty());
}

int main()
{
  test_chain_of_two();
  test_chain_start();
  test_gap();
  test_enters_at_lowest();
  test_former_names_with_migrators();
  test_migrator_above_the_version();
  test_failing();
  test_added_field();
  test_no_subject();
  test_attachment_chain();
  test_registry();
  test_enum_renamed_renumbered();
  return test_end();
}
