/* What a coredcc.Object payload's read and write promise, whatever the builds (the object
 * schema plan's "Second review" to "Fifth review"):
 * - I1: a field nothing consumes is written back as it came: its bytes, its type, its def
 *   or none, absent or present. Read by name (another build's layout), a channel consumes
 *   each field of its name it accepts (the last stands); every other field is kept. For
 *   typed objects, waiting ones, after the type arrives and after an upgrade. Read by
 *   position (this build's layout), every kept field stays kept.
 * - I3: a save that changes nothing changes no byte, the schema included, on the first
 *   re-save.
 * - I4: a read is linear in its fields, or n log n at worst.
 * - Const paths change nothing: a save, a snapshot, a copy and readPayloadFields leave the
 *   object's kept fields and the Library's relations as they were.
 * I5 (the load limit covers the peak) is testLoadCost in test_scene_formats. Master's
 * results for sequences across builds are in test_scene_object_master. */
#include "object_state.h"

#include "coredcc/command/block_snapshot.h"
#include "coredcc/lib/duplicate.h"
#include "coredcc/lib/field_map.h"

#include "relations_watch.h"

#include <chrono>
#include <initializer_list>
#include <vector>

test_init;

using namespace scene_test;
using coredcc_test::RelationsWatch;

namespace {

/* Every field of `p` as a field kept whole, but the last of each name in `taken`: what a
 * read through a layout without them keeps. */
UnreadFields keptOf(IoDoc &d, const BlockPayload &p, std::initializer_list<const char *> taken)
{
  Result<FieldLayout> none = FieldLayout::make(d.rt, "test.none", Vector<PropertyDef>());
  must(none.status());
  BlockReader in(*d.lib, p);
  ValuesView nothing;
  UnreadFields all;
  in.fields(*none, nothing, all);
  must(in.finished());
  const auto view = detail::UnreadAccess::view(all);
  std::vector<bool> skip(view.size(), false);
  for (const char *name : taken) {
    for (int i = int(view.size()) - 1; i >= 0; i--) {
      if (strcmp(view[i].name.c_str(), name) == 0) {
        skip[i] = true;
        break;
      }
    }
  }
  UnreadFields out;
  for (int i = 0; i < int(view.size()); i++) {
    if (!skip[i]) {
      detail::UnreadAccess::entries(out).append(view[i]);
    }
  }
  return out;
}

/* A payload for io.type of another build (version 1: `size` an Int, no `extra`), whose
 * kept fields are `kept`: `extra` twice (a Vec3 with a def, a String without), `size` 2.5
 * (a Float, which version 1 refuses), `flags` as a pointer, `tone` an Enum of its own, and
 * a later type's field (tag 201, a reference in it). After them, `size` 4, which version 1
 * takes. */
BlockPayload mixed(IoDoc &d, BlockHandle target, UnreadFields *kept)
{
  ObjectFields first(d);
  first.value("extra", PropValue::ofVec3(1, 2, 3))
      .value("size", PropValue::ofFloat(2.5))
      .pointer("flags", target);
  PropertyDef tone = PropertyDef::enumProp("tone");
  tone.item("LOW", 1).item("HIGH", 2);
  first.field(std::move(tone), PropValue::ofEnum(2));
  ObjectFields f(d, typedRecord("io.type"));
  f.keep(first).plain("extra", PropValue::ofString("text"));
  BlockEntry later = detail::valueField("later", PropValue());
  later.unknownTag = 201;
  later.raw.append(7);
  RefCell cell(RefKind::Strong);
  cell.target = d.idOf(target);
  later.refs.append(cell);
  detail::UnreadAccess::entries(f.kept).append(later);
  *kept = f.kept;
  f.value("transformType", PropValue::ofString("io.type")).value("size", PropValue::ofInt(4));
  return f.payload();
}

/* Registers `info` with a model that changes nothing. */
void addInfo(IoDoc &d, TransformTypeInfo info)
{
  const std::string impl = std::string(info.name.c_str()) + "#v" + std::to_string(info.version);
  must(registerImpl<TransformModel, FnModel>(d.rt, impl.c_str()));
  FnModel *m = litestl::alloc::New<FnModel>("FnModel");
  m->fn = [](const EvalContext &, const TransformState &p) { return p; };
  Result<Owned<TransformModel>> owned = own<TransformModel>(d.rt, impl.c_str(), m);
  must(owned.status());
  must(d.rt.ext<TransformRegistry>().add(std::move(info), std::move(owned).value()).status());
}

size_t countNamed(const UnreadFields &u, const char *name)
{
  size_t n = 0;
  for (int i = 0; i < u.size(); i++) {
    n += strcmp(u[i].name.c_str(), name) == 0;
  }
  return n;
}

void testNothingLost()
{
  IoDoc b;
  b.addEveryKind(1);
  b.lib->setAuditRelations(false);
  const BlockHandle target = b.loose("target");
  UnreadFields made;
  const BlockPayload p = mixed(b, target, &made);
  const UnreadFields kept = keptOf(b, p, {"transformType", "size"});
  test_assert(kept.size() == made.size());
  BlockHandle h;
  must(readInto(b, kObjectType, p, &h));
  /* Everything kept, as it came and in its order; `size` 4 is the channel's. */
  test_assert(b.obj(h).unreadFields() == kept && b.obj(h).unread().empty());
  test_assert(b.obj(h).channels.get(1) == 4.0);
  Result<BlockPayload> again = writePayload(*b.lib, h);
  must(again.status());
  BlockHandle h2;
  must(readInto(b, kObjectType, *again, &h2));
  test_assert(b.obj(h2).unreadFields() == kept && b.obj(h2).channels.get(1) == 4.0);
  /* In a build with `extra`, the Vec3 is the channel's and the String stays. */
  IoDoc a;
  a.addEveryKind(0);
  a.lib->setAuditRelations(false);
  const BlockHandle t = a.loose("target");
  UnreadFields keptA;
  BlockHandle k;
  must(readInto(a, kObjectType, mixed(a, t, &keptA), &k));
  const UnreadFields &u = a.obj(k).unreadFields();
  test_assert(countNamed(u, "extra") == 1 && countNamed(u, "flags") == 1 &&
              countNamed(u, "later") == 1);
  test_assert(a.obj(k).channels.get(4) == 1.0 && a.obj(k).channels.get(6) == 3.0);
}

/* The same payload where the type isn't there (every field but the own ones kept), after
 * it arrives at the file's version (the fields it accepts consumed), and after it arrives
 * at another version, through an upgrade that changes nothing (the plain values offered,
 * the rest kept whole, definitions and types intact). */
void testNothingLostWaiting()
{
  for (const int version : {0, 1}) {
    IoDoc b;
    b.lib->setAuditRelations(false);
    const BlockHandle target = b.loose("target");
    UnreadFields made;
    const BlockPayload p = mixed(b, target, &made);
    BlockHandle h;
    must(readInto(b, kObjectType, p, &h));
    test_assert(b.obj(h).unreadFields() == keptOf(b, p, {"transformType"}));
    /* The waiting form re-saves byte for byte (from its own write: the hand-made payload's
     * own fields aren't the six a writer writes). */
    Result<BlockPayload> w = writePayload(*b.lib, h);
    must(w.status());
    BlockHandle hw;
    must(readInto(b, kObjectType, *w, &hw));
    const Result<BlockPayload> w2 = writePayload(*b.lib, hw);
    must(w2.status());
    test_assert(same(w2->bytes, w->bytes) && sameSchema(w2->schema, w->schema));
    test_assert(b.obj(hw).unreadFields() == b.obj(h).unreadFields());
    TransformTypeInfo info = everyKind(1); /* `size` an Int, at version 0 or 1 */
    info.version = uint32_t(version);
    addInfo(b, std::move(info));
    must(readObject(*b.lib, h).status());
    const UnreadFields after = keptOf(b, p, {"transformType", "size"});
    test_assert(b.obj(h).unreadFields() == after && b.obj(h).channels.get(1) == 4.0);
    /* An Enum stays an Enum, of its def (an upgrade that converted it gave a String). */
    const Result<BlockPayload> typed = writePayload(*b.lib, h);
    must(typed.status());
    const Result<Vector<FieldDefInfo>> defs = payloadFieldDefs(*b.lib, *typed);
    must(defs.status());
    bool enumTone = false;
    for (const FieldDefInfo &x : defs.ok() ? *defs : Vector<FieldDefInfo>()) {
      enumTone = enumTone || (strcmp(x.name.c_str(), "tone") == 0 && x.def &&
                             x.def->kind() == PropKind::Enum);
    }
    test_assert(enumTone);
    /* And the first re-save of that is what it reads back as. */
    Result<BlockPayload> s1 = writePayload(*b.lib, h);
    must(s1.status());
    BlockHandle h2;
    must(readInto(b, kObjectType, *s1, &h2));
    test_assert(b.obj(h2).unreadFields() == after);
    test_assert(same(writePayload(*b.lib, h2)->bytes, s1->bytes));
  }
}

/* Fields the record left out, one named like a channel (`extra`) and one not: kept as
 * left out while the object waits, and re-saved byte for byte. The type's arrival consumes
 * the one of the channel, as a typed read does; the first re-save after it is the second. */
void testAbsentAtArrival()
{
  IoDoc d;
  ObjectFields f(d, typedRecord("io.type"));
  f.field(PropertyDef::vecProp("extra", 3), PropValue())
      .field(PropertyDef::floatProp("a0"), PropValue())
      .value("transformType", PropValue::ofString("io.type"));
  BlockHandle h;
  must(readInto(d, kObjectType, f.payload(), &h));
  test_assert(d.obj(h).unreadFields().size() == 2);
  const Result<BlockPayload> w1 = writePayload(*d.lib, h);
  must(w1.status());
  BlockHandle h1;
  must(readInto(d, kObjectType, *w1, &h1));
  test_assert(same(writePayload(*d.lib, h1)->bytes, w1->bytes));
  d.addEveryKind(0);
  must(readObject(*d.lib, h).status());
  test_assert(d.obj(h).unreadFields().size() == 1 &&
              strcmp(d.obj(h).unreadFields()[0].name.c_str(), "a0") == 0);
  const Result<BlockPayload> s1 = writePayload(*d.lib, h);
  must(s1.status());
  BlockHandle h2;
  must(readInto(d, kObjectType, *s1, &h2));
  const Result<BlockPayload> s2 = writePayload(*d.lib, h2);
  must(s2.status());
  test_assert(same(s2->bytes, s1->bytes) && sameSchema(s2->schema, s1->schema));
  test_assert(d.obj(h2).unreadFields() == d.obj(h).unreadFields());
}

/* Save, snapshot, copy and readPayloadFields of objects with kept fields (a pointer among
 * them), typed and waiting, change neither the object nor the relations. */
void testConstPaths()
{
  for (const bool waiting : {false, true}) {
    IoDoc d;
    if (!waiting) {
      d.addEveryKind(1);
    }
    const BlockHandle target = d.loose("target");
    UnreadFields made;
    d.lib->setAuditRelations(false);
    BlockHandle h;
    must(readInto(d, kObjectType, mixed(d, target, &made), &h));
    d.lib->setAuditRelations(true);
    d.lib->setFlag(h, BlockFlags::Root, true);
    const UnreadFields fields = d.obj(h).unreadFields();
    const size_t unread = d.obj(h).unread().size(), users = d.lib->usersOf(target).size();
    size_t copies = 0; /* a copy holds the pointer field too */
    const auto unchanged = [&](const char *what) {
      test_assert(d.obj(h).unreadFields() == fields && d.obj(h).unread().size() == unread);
      test_assert(d.lib->usersOf(target).size() == users + copies);
      const Status s = d.lib->auditRelations();
      if (!s.ok()) {
        printf("%s: %s\n", what, s.message());
      }
      test_assert(s.ok());
    };
    RelationsWatch watch(*d.lib);
    save(*d.lib);
    unchanged("save");
    {
      BlockSnapshot snap;
      must(snap.willChange(*d.ctx, h));
      unchanged("snapshot");
      snap.discard();
    }
    Result<BlockPayload> p = writePayload(*d.lib, h);
    must(p.status());
    must(readPayloadFields(*d.lib, *p).status());
    unchanged("readPayloadFields");
    watch.check("const paths", 0, 0);
    Result<IdMap> ids = duplicateBlocks(*d.lib, std::span<const BlockHandle>(&h, 1));
    must(ids.status());
    copies = users;
    unchanged("duplicate");
    const BlockHandle copy = d.lib->find(ids->find(d.idOf(h)));
    test_assert(d.obj(copy).unreadFields() == fields);
  }
}

/* A save of what a load gave, with nothing changed, is the file: an object that waits for
 * its type, one with values its type refuses, and one with fields kept whole. (A build's
 * first save of another build's file is in its own layout, which is no other change.) */
void testSameBytes()
{
  IoDoc a, b, none;
  a.addEveryKind(0);
  b.addEveryKind(1);
  const BlockHandle h = a.object("odd");
  Object &o = a.obj(h);
  o.setTransformType("io.type");
  o.channels = a.rt.ext<TransformRegistry>().find("io.type")->defaults();
  o.channels.set(1, 2.5);
  o.channels.set(4, 8.0);
  const Bytes fromA = save(*a.lib);
  {
    Loaded waits(none, fromA);
    test_assert(waits.obj("odd").unreadFields().size() > 0);
    test_assert(same(save(waits.lib), fromA));
  }
  Bytes fromB;
  {
    Loaded inB(b, fromA);
    test_assert(inB.obj("odd").unreadFields().size() == 2);
    fromB = save(inB.lib);
  }
  {
    Loaded again(b, fromB);
    test_assert(same(save(again.lib), fromB));
    Loaded waits(none, fromB);
    test_assert(same(save(waits.lib), fromB));
  }
  {
    /* B's file in a build without the type, which then gets B's type: its first re-save
     * reads back as itself, and A then reads B's `size` (0), the last it accepts. */
    Loaded waits(none, fromB);
    none.addEveryKind(1);
    must(readObject(waits.lib, waits.byName("odd")).status());
    const Bytes s1 = save(waits.lib);
    Loaded again(none, s1);
    test_assert(same(save(again.lib), s1));
    Loaded inA(a, s1);
    test_assert(inA.obj("odd").channels.get(1) == 0.0);
  }
  /* Fields kept whole, and two of a name, written by hand. */
  b.lib->setAuditRelations(false);
  UnreadFields kept;
  BlockHandle k;
  must(readInto(b, kObjectType, mixed(b, b.loose("target"), &kept), &k));
  b.lib->setFlag(k, BlockFlags::Root, true);
  const Bytes mine = save(*b.lib);
  Loaded again(b, mine);
  test_assert(same(save(again.lib), mine));
}

/* Kept fields a definition of this build would take by name: a Float `size` under io.type
 * (whose channel `size` accepts it), an Int `flags` and a pointer `parent` (own fields).
 * Nothing loses them, the const paths change nothing, and the first re-save is the file. */
void testKeptTakeable()
{
  for (int which = 0; which < 3; which++) {
    IoDoc d;
    d.addEveryKind(0);
    const BlockHandle target = d.loose("target");
    ObjectFields ptrs(d);
    ObjectFields f(d);
    if (which == 0) {
      f.plain("size", PropValue::ofFloat(2.5));
    } else if (which == 1) {
      f.plain("flags", PropValue::ofInt(1));
    } else {
      ptrs.pointer("parent", target);
      f.keep(ptrs);
    }
    d.lib->setAuditRelations(false);
    BlockHandle h;
    must(readInto(d, kObjectType, thisBuild(d, f.kept, kTrsTransform, false), &h));
    d.lib->setAuditRelations(true);
    d.lib->setFlag(h, BlockFlags::Root, true);
    if (which == 0) {
      must(writeTransformType(*d.ctx, h, typeIn(d, "io.type").id(),
                              typeIn(d, "io.type").defaults()));
    }
    const UnreadFields fields = d.obj(h).unreadFields();
    const size_t users = d.lib->usersOf(target).size();
    test_assert(fields.size() == 1 && users == (which == 2 ? 1u : 0u));
    test_assert(d.obj(h).parent.cell().isNull() && d.obj(h).flags == ObjectFlags::None);
    const auto unchanged = [&] {
      test_assert(d.obj(h).unreadFields() == fields && d.lib->usersOf(target).size() == users);
      must(d.lib->auditRelations());
    };
    const Bytes first = save(*d.lib);
    unchanged();
    {
      BlockSnapshot snap;
      must(snap.willChange(*d.ctx, h));
      snap.discard();
      unchanged();
    }
    must(readPayloadFields(*d.lib, writePayload(*d.lib, h).value()).status());
    unchanged();
    {
      BlockSnapshot snap; /* an undo assigns the payload back */
      must(snap.willChange(*d.ctx, h));
      ChannelBlock c = d.obj(h).channels;
      c.set(0, 7.0);
      must(writeTransform(*d.ctx, h, c));
      must(snap.end(*d.ctx));
      snap.undo(*d.ctx);
      unchanged();
    }
    Loaded l(d, first);
    test_assert(l.obj("read").unreadFields() == fields);
    test_assert(same(save(l.lib), first));
  }
}

/* The schema written for kept fields: shared by objects whose kept fields are alike,
 * counted whole in each one's byteSize whoever else holds it, and let go of with its last
 * object. */
void testSchemaShare()
{
  IoDoc d;
  const size_t before = detail::internedSchemas(*d.lib);
  /* Read from a payload of only `transformType` and the field: its schema isn't the
   * one a write gives, so the first write makes one. */
  const auto withKept = [&](const char *field) {
    ObjectFields f(d);
    f.plain(field, PropValue::ofString(std::string(400, 'v').c_str()));
    f.value("transformType", PropValue::ofString(kTrsTransform));
    BlockHandle h;
    must(readInto(d, kObjectType, f.payload(), &h));
    return h;
  };
  const BlockHandle a = withKept(std::string(500, 'a').c_str());
  const uint64_t alone = d.obj(a).byteSize();
  must(writePayload(*d.lib, a).status());
  const uint64_t written = d.obj(a).byteSize();
  test_assert(written > alone + 500 && detail::internedSchemas(*d.lib) == before + 1);
  /* Another alike shares it; each counts it whole, as before. */
  const BlockHandle b = withKept(std::string(500, 'a').c_str());
  must(writePayload(*d.lib, b).status());
  test_assert(detail::internedSchemas(*d.lib) == before + 1);
  test_assert(d.obj(a).byteSize() == written && d.obj(b).byteSize() == written);
  /* One of other fields has its own; each goes with its last object. */
  const BlockHandle c = withKept(std::string(500, 'c').c_str());
  must(writePayload(*d.lib, c).status());
  test_assert(detail::internedSchemas(*d.lib) == before + 2);
  for (const BlockHandle h : {a, b, c}) {
    must(d.lib->markDeleted(h));
    must(d.lib->destroyFromHistory(h));
  }
  test_assert(detail::internedSchemas(*d.lib) == before);
}

/* The best of `reps` reads of an object with `n` fields no channel takes, in seconds. */
double readTime(IoDoc &d, int n, int reps)
{
  Vector<BlockEntry> plain;
  for (int i = 0; i < n; i++) {
    BlockEntry e;
    e.name = ("f" + std::to_string(i)).c_str();
    e.value = PropValue::ofFloat(i);
    plain.append(std::move(e));
  }
  ObjectFields f(d);
  Result<UnreadFields> kept =
      UnreadFields().withPlain(std::span<const BlockEntry>(plain.data(), size_t(plain.size())));
  must(kept.status());
  f.kept = std::move(kept).value();
  f.value("transformType", PropValue::ofString(kTrsTransform));
  const BlockPayload p = f.payload();
  double best = 1e30;
  for (int rep = 0; rep < reps; rep++) {
    const auto t0 = std::chrono::steady_clock::now();
    BlockHandle h;
    must(readInto(d, kObjectType, p, &h));
    const std::chrono::duration<double> t = std::chrono::steady_clock::now() - t0;
    best = std::min(best, t.count());
    test_assert(d.obj(h).unreadFields().size() == n);
  }
  return best;
}

/* 32 times the fields: linear is 32 times the time, quadratic 1,024. The linear code
 * measures about 80, since the large read doesn't fit the cache, and up to 99 on a busy
 * machine. The bound is 320: three times that, and a third of quadratic. */
void testLinearRead()
{
  IoDoc d;
  const double small = readTime(d, 2048, 9), large = readTime(d, 65536, 3);
  printf("a read of 2,048 fields: %.2f ms; of 65,536: %.2f ms (%.1f times)\n",
         small * 1e3, large * 1e3, large / small);
  test_assert(large < 320 * small);
}

} // namespace

int main()
{
  testNothingLost();
  testNothingLostWaiting();
  testAbsentAtArrival();
  testSameBytes();
  testConstPaths();
  testKeptTakeable();
  testSchemaShare();
  testLinearRead();
  return test_end();
}
