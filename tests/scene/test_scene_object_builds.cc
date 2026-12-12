/* coredcc.Object's payload between builds and Runtimes that differ (the object schema
 * plan's "Review" and "Second review"): values one build's type has no channel for, two
 * fields of a name, a type known by an alias, and how long waiting plans stay. */
#include "io_doc.h"

test_init;

using namespace scene_test;

namespace {

/* on, size, count, mode, extra, at, four, turn: everyKind(0)'s channels. */
BlockHandle addOdd(IoDoc &d)
{
  const BlockHandle h = d.object("odd");
  Object &o = d.obj(h);
  o.setTransformType("io.type");
  o.channels = d.rt.ext<TransformRegistry>().find("io.type")->defaults();
  const double v[] = {1, 2.5, 7, 3, 8, 9, 10, 11, 12, 13, 14, 15, 16, 0.5, -0.5, 0.5, 2.0};
  for (int i = 0; i < int(std::size(v)); i++) {
    o.channels.set(i, v[i]);
  }
  return h;
}

size_t payloadSize(const Loaded &l, const char *name)
{
  const Result<BlockPayload> p = writePayload(const_cast<Library &>(l.lib), l.byName(name));
  must(p.status());
  return p.ok() ? size_t(p->bytes.size()) : 0;
}

/* Whether the payload's record name and its `transformType` field name one type. */
bool agrees(Library &lib, BlockHandle h)
{
  const Result<BlockPayload> p = writePayload(lib, h);
  must(p.status());
  if (!p.ok() || !p->schema) {
    return false;
  }
  const std::optional<detail::ObjectRecordName> rec =
      detail::parseObjectRecord(p->schema->type().name());
  const Result<FieldValues> v = readPayloadFields(lib, *p);
  must(v.status());
  const std::optional<PropValue> type = v.ok() ? v->fields.field("transformType") : std::nullopt;
  if (!rec || !type || type->type() != PropValue::Type::String) {
    return false;
  }
  return rec->numbered ? type->asString().size() > 0
                       : std::string(type->asString().c_str()) == rec->type;
}

/* A, whose type has `extra`, and B, whose type of the same name and version hasn't, saving
 * one file in turn (master's rule): `extra` comes back to A each time; for what B refuses
 * (2.5 isn't B's Int, THREE isn't B's), B writes its own value after A's, and A, which
 * accepts B's, reads B's (0, TWO), as master did. Nothing grows after the first round, and
 * each build's save of its own load is the same bytes. */
void testTwoBuilds()
{
  IoDoc a, b;
  a.addEveryKind();
  b.addEveryKind(1);
  const BlockHandle h = addOdd(a);
  ChannelBlock want = a.obj(h).channels;
  want.set(1, 0.0); /* B's size */
  want.set(3, 2.0); /* B's mode TWO, A's 2 */
  Bytes bytes = save(*a.lib);
  size_t sizeA = 0, sizeB = 0;
  for (int round = 0; round < 10; round++) {
    Loaded inB(b, bytes);
    const Object &ob = inB.obj("odd");
    /* size 2.5, mode THREE, extra the first time; then only extra. */
    test_assert(ob.unread().empty() && ob.unreadFields().size() == (round == 0 ? 3 : 1));
    const Bytes fromB = save(inB.lib);
    {
      Loaded again(b, fromB);
      test_assert(same(save(again.lib), fromB));
    }
    Loaded inA(a, fromB);
    const Object &oa = inA.obj("odd");
    test_assert(sameChannels(oa.channels, want));
    test_assert(oa.unread().empty() && oa.unreadFields().empty());
    if (round == 1) {
      sizeA = payloadSize(inA, "odd");
      sizeB = payloadSize(inB, "odd");
    }
    test_assert(round < 1 ||
                (payloadSize(inA, "odd") == sizeA && payloadSize(inB, "odd") == sizeB));
    bytes = save(inA.lib);
  }
}

/* Two fields of one name in a payload: a channel of the name takes both, the last
 * standing; without one, both are kept whole, in order, as master kept both entries. */
void testTwoOfAName()
{
  IoDoc a, b;
  a.addEveryKind();
  b.addEveryKind(1);
  const auto payload = [](IoDoc &d) {
    ObjectFields first(d);
    first.value("extra", PropValue::ofVec3(1, 2, 3));
    ObjectFields f(d, typedRecord("io.type"));
    f.keep(first)
        .plain("extra", PropValue::ofVec3(4, 5, 6))
        .value("transformType", PropValue::ofString("io.type"));
    return f.payload();
  };
  a.lib->setAuditRelations(false);
  BlockHandle h;
  must(readInto(a, kObjectType, payload(a), &h));
  test_assert(a.obj(h).channels.get(4) == 4.0 && a.obj(h).channels.get(6) == 6.0 &&
              a.obj(h).unread().empty() && a.obj(h).unreadFields().empty());
  b.lib->setAuditRelations(false);
  BlockHandle k;
  must(readInto(b, kObjectType, payload(b), &k));
  test_assert(b.obj(k).unread().empty() && b.obj(k).unreadFields().size() == 2);
  test_assert(*plainKeptValue(b.obj(k).unreadFields()[1]) == PropValue::ofVec3(4, 5, 6) &&
              *plainKeptValue(b.obj(k).unreadFields()[0]) == PropValue::ofVec3(1, 2, 3));
  const Result<BlockPayload> once = writePayload(*b.lib, k);
  must(once.status());
  BlockHandle k2;
  must(readInto(b, kObjectType, *once, &k2));
  test_assert(b.obj(k2).unreadFields() == b.obj(k).unreadFields() &&
              same(writePayload(*b.lib, k2)->bytes, once->bytes));
}

/* A type known by an old name: what a Runtime with the alias but not the type writes, a
 * Runtime with the type under the old name and no alias reads. */
void testAliasPending()
{
  IoDoc a;
  a.addEveryKind();
  const BlockHandle h = addOdd(a);
  const ChannelBlock want = a.obj(h).channels;
  test_assert(agrees(*a.lib, h));
  IoDoc m;
  must(m.rt.ext<TypeAliases>().add(TypeNameKind::Transform, "io.type", "io.renamed"));
  Loaded pending(m, save(*a.lib));
  test_assert(pending.obj("odd").channels.size() == 0);
  test_assert(agrees(pending.lib, pending.byName("odd")));
  IoDoc c;
  c.addEveryKind();
  Loaded back(c, save(pending.lib));
  test_assert(strcmp(back.obj("odd").transformType().c_str(), "io.type") == 0 &&
              sameChannels(back.obj("odd").channels, want));
}

/* Every form an object is written in has a record name and a `transformType` that agree:
 * typed, numbered, waiting; with an alias and without. */
void testWritesAgree()
{
  IoDoc a;
  a.addEveryKind();
  const BlockHandle typed = addOdd(a);
  const BlockHandle numbered = a.object("numbered");
  a.obj(numbered).channels = ChannelBlock(2);
  test_assert(agrees(*a.lib, typed) && agrees(*a.lib, numbered));
  const Bytes bytes = save(*a.lib);
  /* The type under a new name, with the alias. */
  IoDoc r;
  r.addEveryKind(0, "io.renamed");
  must(r.rt.ext<TypeAliases>().add(TypeNameKind::Transform, "io.type", "io.renamed"));
  Loaded renamed(r, bytes);
  test_assert(agrees(renamed.lib, renamed.byName("odd")) &&
              agrees(renamed.lib, renamed.byName("numbered")));
  /* Neither the type nor the alias: waiting. */
  IoDoc none;
  Loaded stored(none, bytes);
  test_assert(agrees(stored.lib, stored.byName("odd")) &&
              agrees(stored.lib, stored.byName("numbered")));
  /* The alias alone. */
  IoDoc m;
  must(m.rt.ext<TypeAliases>().add(TypeNameKind::Transform, "io.type", "io.renamed"));
  Loaded aliased(m, bytes);
  test_assert(agrees(aliased.lib, aliased.byName("odd")) &&
              agrees(aliased.lib, aliased.byName("numbered")));
  /* What those without the type wrote reads where it is, under its old name; the type's
   * new name is one only Runtimes with it know. */
  for (const Library *lib : {&stored.lib, &aliased.lib}) {
    const Bytes again = save(*lib);
    IoDoc c;
    c.addEveryKind();
    Loaded l(c, again);
    test_assert(sameChannels(l.obj("odd").channels, a.obj(typed).channels));
  }
}

/* 3,000 objects of 3,000 schemas, a field of another build each: none makes a plan. 3,000
 * waiting objects of seven types share seven plans, which their objects hold and nothing
 * else: not a load, not 10,000 reads outside one, not commands and their undo; with the
 * Library they go. */
void testPlansGoWithTheObjects()
{
  constexpr int kObjects = 3000, kTypes = 7;
  IoDoc d, gone;
  gone.lib->setAuditRelations(false);
  d.lib->setAuditRelations(false);
  for (int i = 0; i < kObjects; i++) {
    const std::string name = "k" + std::to_string(i);
    ObjectFields other(d);
    other.value(name.c_str(), PropValue::ofInt(i));
    ObjectFields f(d);
    f.keep(other).value("transformType", PropValue::ofString(kTrsTransform));
    BlockHandle h;
    must(readInto(d, kObjectType, f.payload(), &h));
    d.lib->setFlag(h, BlockFlags::Root, true);
    const std::string type = "io.gone" + std::to_string(i % kTypes);
    ObjectFields g(gone, typedRecord(type.c_str()));
    g.value("transformType", PropValue::ofString(type.c_str()))
        .value(name.c_str(), PropValue::ofFloat(i));
    must(readInto(gone, kObjectType, g.payload(), &h));
    gone.lib->setFlag(h, BlockFlags::Root, true);
  }
  ObjectLayouts &dl = d.rt.ext<ObjectLayouts>();
  ObjectLayouts &gl = gone.rt.ext<ObjectLayouts>();
  test_assert(dl.pendingPlans() == 0 && gl.pendingPlans() == kTypes);
  const Bytes known = save(*d.lib), waiting = save(*gone.lib);
  {
    Loaded l(d, known);
    test_assert(dl.pendingPlans() == 0);
    int kept = 0;
    l.lib.forEach([&](BlockHandle, const Datablock &b) {
      if (b.type() == TypeId::of(kObjectType) && b.clientData()) {
        kept += static_cast<const Object *>(b.clientData())->unreadFields().size();
      }
    });
    test_assert(kept == kObjects);
  }
  {
    Loaded l(gone, waiting);
    test_assert(gl.pendingPlans() == kTypes);
  }
  {
    IoDoc fresh;
    ObjectLayouts &fl = fresh.rt.ext<ObjectLayouts>();
    {
      Loaded l(fresh, waiting);
      test_assert(fl.pendingPlans() == kTypes);
    }
    test_assert(fl.pendingPlans() == 0 && fl.pendingEntries() <= 64);
  }
  /* Reads outside a load make none: 10,000 writes and reads, and commands undone. */
  BlockHandle any;
  gone.lib->forEach([&](BlockHandle x, const Datablock &b) {
    any = b.type() == TypeId::of(kObjectType) ? x : any;
  });
  for (int i = 0; i < 10000; i++) {
    const Result<BlockPayload> p = writePayload(*gone.lib, any);
    must(p.status());
    must(assignPayload(*gone.lib, any, *p));
  }
  test_assert(gl.pendingPlans() == kTypes);
  /* One of them in the scene, its flags set and undone 1,000 times, then the history
   * cleared. */
  must(gone.sc().add(*gone.lib, gone.scene, any));
  for (int i = 0; i < 1000; i++) {
    must(setValueUndo(*gone.ctx,
                      "scene.objects[\"read\"].flags",
                      PropValue::ofFlags(uint64_t(ObjectFlags::Hidden))));
    gone.undo();
  }
  test_assert(gone.obj(any).flags == ObjectFlags::None);
  gone.history->clear();
  test_assert(gl.pendingPlans() == kTypes);
}

const uint8_t kV1[] = {
#include "library_v1.inc"
};

int64_t oldIssues(const LoadReport &r)
{
  int64_t n = 0;
  for (const IoIssue &i : r.issues.first) {
    n += strstr(i.why.message(), "saved before objects had a schema") != nullptr;
  }
  return n;
}

bool isPlaceholder(const Library &lib, const char *name)
{
  bool found = false;
  lib.forEach([&](BlockHandle, const Datablock &b) {
    found = found || (strcmp(b.name().c_str(), name) == 0 && b.state() == BlockState::Placeholder);
  });
  return found;
}

/* Objects of the form before schemas (the version 1 fixture's four): placeholders with
 * one issue each, through an evaluation of a scene of nothing else, a script's read, a
 * save and a load, an append beside live objects, and a delete and its undo. */
void testOldObjects()
{
  const std::span<const uint8_t> v1(kV1, sizeof(kV1));
  IoDoc d;
  Library lib(&d.rt);
  Context ctx(&d.rt, &lib, d.ctx->root());
  Result<LoadReport> r = loadLibrary(ctx, v1);
  must(r.status());
  test_assert(r.ok() && oldIssues(*r) == 4 && r->missingType >= 4);
  for (const char *name : {"Root", "Child", "Grandchild", "Loose"}) {
    test_assert(isPlaceholder(lib, name));
  }
  BlockHandle scene;
  lib.forEach([&](BlockHandle h, const Datablock &b) {
    scene = b.type() == TypeId::of(kSceneType) ? h : scene;
  });
  ctx.setScene(scene);
  /* Every object of the scene is one: it evaluates to nothing, and a read finds none. */
  must(evaluateScene(ctx));
  ObjectEval e;
  lib.forEach([&](BlockHandle h, const Datablock &b) {
    if (b.type() == TypeId::of(kObjectType)) {
      test_assert(!Scene::of(lib, scene)->evaluated(h, e));
    }
  });
  const Result<PropValue> flags = getValue(ctx, "scene.objects[\"Root\"].flags");
  test_assert(!flags.ok());
  /* Saved unchanged, and loaded again the same way. */
  const Bytes saved = save(lib);
  {
    Library again(&d.rt);
    Context c2(&d.rt, &again, d.ctx->root());
    Result<LoadReport> r2 = loadLibrary(c2, view(saved));
    must(r2.status());
    test_assert(r2.ok() && oldIssues(*r2) == 4 && same(save(again), saved));
  }
  /* Beside live objects: a file of both forms. */
  const BlockHandle live = d.object("live", 2.0);
  Result<AppendResult> appended = appendLibrary(*d.ctx, v1);
  must(appended.status());
  test_assert(appended.ok() && oldIssues(appended->report) == 4 &&
              isPlaceholder(*d.lib, "Root"));
  const Bytes both = save(*d.lib);
  {
    Loaded l(d, both, appended->report.issues.total);
    test_assert(oldIssues(l.report) == 4 && isPlaceholder(l.lib, "Root") &&
                l.obj("live").channels.get(0) == 2.0);
    test_assert(same(save(l.lib), both));
  }
  /* A delete and its undo. */
  BlockHandle root;
  d.lib->forEach([&](BlockHandle h, const Datablock &b) {
    root = strcmp(b.name().c_str(), "Root") == 0 ? h : root;
  });
  must(d.lib->markDeleted(root));
  must(d.lib->restoreFromHistory(root));
  test_assert(isPlaceholder(*d.lib, "Root") && same(save(*d.lib), both) && d.lib->get(live));
}

/* Whether `bytes` loads within `limit`; `code`, the first issue's. */
bool loadsWithin(IoDoc &d, const Bytes &bytes, uint64_t limit, StatusCode *code = nullptr)
{
  Library lib(&d.rt);
  Context ctx(&d.rt, &lib, d.ctx->root());
  LoadOptions options;
  options.limits.maxBytes = limit;
  Result<LoadReport> r = loadLibrary(ctx, view(bytes), options);
  if (code) {
    *code = !r.ok()                      ? r.status().code()
            : r->issues.first.size() > 0 ? r->issues.first[0].why.code()
                                         : StatusCode::Ok;
  }
  return r.ok() && r->issues.total == 0;
}

/* A numbered `channels` list of 2^20 items and a String of 64 MiB (2^16 and 8 MiB where
 * pointers are 32 bits, whose default limit is 128 MiB) in a field no channel takes: they
 * load within the default limit, are charged at least their bytes, and a limit below that
 * refuses them, the object a placeholder. There is no limit on items of their own: the
 * load's is the one. */
void testLargeValues()
{
  IoDoc d;
  const BlockHandle n = d.object("numbered");
  d.lib->setFlag(n, BlockFlags::Root, true);
  const int32_t items = sizeof(void *) == 8 ? 1 << 20 : 1 << 16;
  d.obj(n).channels = ChannelBlock(items);
  d.obj(n).channels.set(items - 1, 4.5);
  const Bytes list = save(*d.lib);
  {
    Loaded l(d, list);
    test_assert(l.obj("numbered").channels.size() == items &&
                l.obj("numbered").channels.get(items - 1) == 4.5);
  }
  StatusCode code = StatusCode::Ok;
  test_assert(!loadsWithin(d, list, uint64_t(items) * sizeof(double), &code) &&
              code == StatusCode::OutOfRange);
  d.lib->setFlag(n, BlockFlags::Root, false);
  must(d.lib->collect().status());

  const size_t big = sizeof(void *) == 8 ? size_t(64) << 20 : size_t(8) << 20;
  const std::string text(big, 'x');
  ObjectFields f(d);
  f.plain("huge", PropValue::ofString(text.c_str()))
      .value("transformType", PropValue::ofString(kTrsTransform));
  d.lib->setAuditRelations(false);
  BlockHandle h;
  must(readInto(d, kObjectType, f.payload(), &h));
  test_assert(d.obj(h).unreadFields().size() == 1);
  d.lib->setFlag(h, BlockFlags::Root, true);
  const Bytes bytes = save(*d.lib);
  {
    Loaded l(d, bytes);
    const std::optional<PropValue> v = l.obj("read").unreadFields().size() == 1
                                           ? plainKeptValue(l.obj("read").unreadFields()[0])
                                           : std::nullopt;
    test_assert(v && v->asString().size() == big);
  }
  test_assert(!loadsWithin(d, bytes, big, &code) && code == StatusCode::OutOfRange);
}

} // namespace

int main()
{
  testTwoBuilds();
  testTwoOfAName();
  testAliasPending();
  testWritesAgree();
  testPlansGoWithTheObjects();
  testOldObjects();
  testLargeValues();
  return test_end();
}
