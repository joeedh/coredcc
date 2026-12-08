/* List, struct and bytes values in block payloads: round trips, what a load forgives,
 * entries with a newer build's item kept whole, hostile bodies, a duplicate. */
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/duplicate.h"

#include "doc_fixture.h"

#include <cstring>

test_init;

using namespace coredcc;
using namespace coredcc_test;

namespace {

struct World {
  ThingHost things;
  DocHost docs;
  Runtime rt;
  Library lib{&rt};
  World()
  {
    registerThing(rt, things);
    registerDoc(rt, docs);
    lib.setAuditRelations(true);
  }
  bool valid() const
  {
    return lib.validate().ok() && rt.validateAll().ok() && !rt.hasStickyError();
  }
};

litestl::util::string ls(const char *s)
{
  return litestl::util::string(s);
}

PropValue list(std::initializer_list<PropValue> items)
{
  Vector<PropValue> v;
  for (const PropValue &p : items) {
    v.append(p);
  }
  return PropValue::ofList(std::move(v));
}

/* A stop as the bag holds it (the mode an Enum), and as a file does (its key). */
PropValue stop(double position, PropValue mode)
{
  Vector<PropValue::Field> f;
  f.append({ls("position"), PropValue::ofFloat(position)});
  f.append({ls("mode"), std::move(mode)});
  return PropValue::ofStruct(std::move(f));
}

/* A Doc whose bag has the three kinds set. */
BlockHandle makeValues(World &w, const char *name)
{
  const BlockHandle h = makeDoc(w.lib, w.docs, name);
  Doc *d = doc(w.lib, h);
  const int64_t faces[3] = {3, 7, 12};
  const uint8_t key[3] = {0x00, 0xff, 0x10};
  test_assert(d->bag.set("faces", PropValue::ofInts(faces)).ok());
  test_assert(d->bag
                  .set("stops",
                       list({stop(0.25, PropValue::ofEnum(1)), stop(1, PropValue::ofEnum(0))}))
                  .ok());
  test_assert(d->bag.set("key", PropValue::ofBytes(key)).ok());
  return h;
}

} // namespace

static void test_round_trip()
{
  World w;
  const BlockHandle h = makeValues(w, "h");
  Doc *d = doc(w.lib, h);
  /* Entries a provider writes itself take them too, nested. */
  d->entries.append(entryOf("grid", list({list({PropValue::ofInt(1)}), list({})})));
  d->entries.append(entryOf("blob", PropValue::ofBytes({})));
  d->entries.append(entryOf("none", list({PropValue(), PropValue::ofString("x")})));
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok());

  const BlockHandle h2 = emptyDoc(w.lib, "h2");
  test_assert(readPayload(w.lib, h2, *p).ok());
  Doc *e = doc(w.lib, h2);
  test_assert(e->unread.size() == 0 && e->entries.size() == 3);
  for (const char *name : {"faces", "stops", "key"}) {
    test_assert(e->bag.isSet(name) && *e->bag.get(name) == *d->bag.get(name));
  }
  test_assert(e->entries[0].value == d->entries[0].value);
  test_assert(e->entries[2].value.listItem(0).isUndefined());
  /* The same bytes again. */
  Result<BlockPayload> again = writePayload(w.lib, h2);
  test_assert(again.ok() && again->bytes.size() == p->bytes.size() &&
              memcmp(again->bytes.data(), p->bytes.data(), size_t(p->bytes.size())) == 0);
  /* An enum inside is written as its key, so a renumbered item still loads. */
  const std::string bytes(reinterpret_cast<const char *>(p->bytes.data()),
                          size_t(p->bytes.size()));
  const char key[] = {4, 1, 0, 0, 0, 'B'}; /* a String, of one byte */
  test_assert(bytes.find(std::string(key, sizeof(key))) != std::string::npos);

  /* A duplicate goes through the same payload. */
  const BlockHandle one[1] = {h};
  Result<IdMap> map = duplicateBlocks(w.lib, one);
  test_assert(map.ok() && map->size() == 1);
  const BlockHandle copy = w.lib.find(map->find(w.lib.get(h)->id()));
  test_assert(copy != h && *doc(w.lib, copy)->bag.get("stops") == *d->bag.get("stops"));
  test_assert(*doc(w.lib, copy)->bag.get("key") == *d->bag.get("key"));
  test_assert(w.valid());
}

/* What a def's change does to a saved value. */
static void test_def_changes()
{
  World w;
  const BlockHandle h = makeValues(w, "h");
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.ok());
  const PropValue saved = *doc(w.lib, h)->bag.get("stops");

  /* A field the def has gained: kept, with the field at its default. */
  w.docs.stopsDef = 1;
  const BlockHandle gained = emptyDoc(w.lib, "gained");
  test_assert(readPayload(w.lib, gained, *p).ok());
  Doc *g = doc(w.lib, gained);
  test_assert(g->unread.size() == 0 && g->bag.isSet("stops"));
  const PropValue first = g->bag.get("stops")->listItem(0);
  test_assert(first.structSize() == 3 && *first.field("weight") == PropValue::ofInt(2));
  test_assert(*first.field("position") == PropValue::ofFloat(0.25) &&
              *first.field("mode") == PropValue::ofEnum(1));

  /* A field the def has lost, and a number outside its range: the entry is left unread,
   * whole, and the property is at its default. Written by that build and read by one
   * with the first def again, nothing is lost. */
  for (const int def : {2, 3}) {
    w.docs.stopsDef = def;
    const BlockHandle old = emptyDoc(w.lib, def == 2 ? "lost" : "narrow");
    test_assert(readPayload(w.lib, old, *p).ok());
    Doc *o = doc(w.lib, old);
    test_assert(o->unread.size() == 1 && !o->bag.isSet("stops"));
    test_assert(strcmp(o->unread[0].name.c_str(), "stops") == 0);
    test_assert(o->bag.get("stops")->listSize() == 0);
    test_assert(o->bag.isSet("faces") && o->bag.isSet("key")); /* the others load */
    Result<BlockPayload> through = writePayload(w.lib, old);
    w.docs.stopsDef = 0;
    const BlockHandle back = emptyDoc(w.lib, def == 2 ? "back2" : "back3");
    test_assert(through.ok() && readPayload(w.lib, back, *through).ok());
    test_assert(doc(w.lib, back)->unread.size() == 0);
    test_assert(*doc(w.lib, back)->bag.get("stops") == saved);
  }
  /* A vector that a def, now a list of clamped numbers, would change: unread too. */
  {
    const BlockHandle hv = makeDoc(w.lib, w.docs, "vec");
    doc(w.lib, hv)->unread.append(entryOf("faces", PropValue::ofVec3(5, 6, 7)));
    doc(w.lib, hv)->unread.append(entryOf("stops", PropValue::ofVec2(1, 2)));
    doc(w.lib, hv)->unread.append(entryOf("key", list({PropValue::ofInt(1)})));
    Result<BlockPayload> pv = writePayload(w.lib, hv);
    const BlockHandle hr = emptyDoc(w.lib, "vecRead");
    test_assert(pv.ok() && readPayload(w.lib, hr, *pv).ok());
    Doc *r = doc(w.lib, hr);
    /* A list of Ints takes the three whole numbers, exactly. */
    test_assert(r->bag.isSet("faces") && r->bag.get("faces")->listSize() == 3);
    test_assert(r->bag.get("faces")->listItem(2) == PropValue::ofInt(7));
    /* A list of struct values doesn't take a vector, and bytes don't take a list. */
    test_assert(!r->bag.isSet("stops") && !r->bag.isSet("key") && r->unread.size() == 2);
  }
  /* No def at all: unread too, and back again. */
  w.docs.bagHasExtra = false;
  const BlockHandle none = emptyDoc(w.lib, "none");
  test_assert(readPayload(w.lib, none, *p).ok() && doc(w.lib, none)->unread.size() == 3);
  Result<BlockPayload> through = writePayload(w.lib, none);
  w.docs.bagHasExtra = true;
  const BlockHandle back = emptyDoc(w.lib, "back");
  test_assert(through.ok() && readPayload(w.lib, back, *through).ok());
  test_assert(*doc(w.lib, back)->bag.get("stops") == saved);
  test_assert(w.valid());
}

/* A Doc's payload with `bagEntry` as its bag's one entry. */
static Result<BlockPayload> payloadWith(World &w, const BlockEntry &bagEntry)
{
  BlockWriter out(w.lib);
  out.bytes().i64(5);
  out.ref(RefCell(RefKind::Weak));
  out.ref(RefCell(RefKind::Strong));
  out.entries(std::span<const BlockEntry>());
  out.entries(std::span<const BlockEntry>(&bagEntry, 1));
  return PayloadAccess::take(out, 3);
}

static BlockEntry rawEntry(const char *name, uint8_t tag, std::initializer_list<int> bytes)
{
  BlockEntry e;
  e.name = name;
  e.unknownTag = tag;
  for (const int b : bytes) {
    e.raw.append(uint8_t(b));
  }
  return e;
}

/* An item of a tag this build doesn't know, inside a list or struct: the entry is kept
 * as its bytes and written back the same. */
static void test_newer_items_kept()
{
  World w;
  const BlockHandle a = makeThing(w.lib, "a"), b = makeThing(w.lib, "b");
  const auto cell = [&](BlockHandle h) {
    RefCell c(RefKind::OptStrong);
    c.target = w.lib.get(h)->id();
    return c;
  };
  /* [5, <tag 17: an item of a later build, two refs>] */
  BlockEntry faces = rawEntry(
      "faces", 13, {2, 0, 0, 0, 2, 5, 0, 0, 0, 0, 0, 0, 0, 17, 0, 0, 0, 0, 1, 0, 0, 0});
  faces.refs.append(cell(a));
  faces.refs.append(cell(b));
  Result<BlockPayload> p = payloadWith(w, faces);
  test_assert(p.ok());
  const BlockHandle h = emptyDoc(w.lib, "h");
  test_assert(readPayload(w.lib, h, *p).ok());
  Doc *d = doc(w.lib, h);
  test_assert(d->unread.size() == 1 && !d->bag.isSet("faces"));
  test_assert(d->unread[0].unknownTag == 13 && d->unread[0].value.isUndefined());
  test_assert(d->unread[0].refs.size() == 2 &&
              d->unread[0].raw.size() == faces.raw.size());
  test_assert(
      memcmp(d->unread[0].raw.data(), faces.raw.data(), size_t(faces.raw.size())) == 0);
  /* Its references are the block's, so the collector and a remap see them. */
  test_assert(w.lib.usersOf(a).size() == 1 && w.lib.usersOf(b).size() == 1);
  Result<BlockPayload> again = writePayload(w.lib, h);
  test_assert(again.ok() && again->bytes.size() == p->bytes.size() &&
              memcmp(again->bytes.data(), p->bytes.data(), size_t(p->bytes.size())) == 0);
  test_assert(again->refs.size() == p->refs.size());

  /* The top-level Pointer's tag in there is as unknown: it would lose its reference. */
  Result<BlockPayload> twelve =
      payloadWith(w, rawEntry("faces", 13, {1, 0, 0, 0, 12, 0, 0, 0, 0}));
  const BlockHandle h2 = emptyDoc(w.lib, "h2");
  test_assert(twelve.ok() && readPayload(w.lib, h2, *twelve).ok());
  test_assert(doc(w.lib, h2)->unread.size() == 1 && doc(w.lib, h2)->unread[0].unknownTag == 13);
  /* In a struct, and deep inside. */
  Result<BlockPayload> st = payloadWith(
      w, rawEntry("stops", 14, {1, 0, 0, 0, 1, 0, 0, 0, 'f', 13, 1, 0, 0, 0, 99}));
  const BlockHandle h3 = emptyDoc(w.lib, "h3");
  test_assert(st.ok() && readPayload(w.lib, h3, *st).ok());
  test_assert(doc(w.lib, h3)->unread.size() == 1 && doc(w.lib, h3)->unread[0].unknownTag == 14);

  /* A body that is wrong, and not newer, still fails the read. */
  const auto fails = [&](const char *name, std::initializer_list<int> raw, const char *why) {
    Result<BlockPayload> bad = payloadWith(w, rawEntry("faces", 13, raw));
    const BlockHandle hb = emptyDoc(w.lib, name);
    Status s = bad.ok() ? readPayload(w.lib, hb, *bad) : bad.status();
    return !s.ok() && hasMsg(s, why);
  };
  test_assert(fails("short", {5, 0, 0, 0, 2, 5, 0, 0, 0, 0, 0, 0, 0}, ""));
  test_assert(fails("left", {0, 0, 0, 0, 7}, "bytes left over"));
  test_assert(fails("huge", {255, 255, 255, 255, 1}, ""));
  /* Two fields of one name, in a struct inside the list. */
  test_assert(fails("twice",
                    {1, 0, 0, 0, 14, 2, 0, 0, 0, 1, 0, 0, 0, 'f', 1, 0, 1, 0, 0, 0, 'f', 1, 0},
                    "two fields called"));
  /* Nested far past the limit: 100,000 lists of one list each. Refused at the 33rd, so
   * the reader doesn't recurse that deep. */
  BlockEntry deep = rawEntry("faces", 13, {});
  for (int i = 0; i < 100000; i++) {
    for (const int x : {1, 0, 0, 0, 13}) {
      deep.raw.append(uint8_t(x));
    }
  }
  for (int i = 0; i < 4; i++) {
    deep.raw.append(0);
  }
  Result<BlockPayload> tooDeep = payloadWith(w, deep);
  const BlockHandle hd = emptyDoc(w.lib, "deep");
  test_assert(tooDeep.ok() && hasMsg(readPayload(w.lib, hd, *tooDeep), "32 levels"));
  test_assert(w.valid());
}

/* What the writer refuses. */
static void test_writer_refuses()
{
  World w;
  const BlockHandle a = makeThing(w.lib, "a");
  const BlockHandle h = makeDoc(w.lib, w.docs, "h");
  /* A pointer inside a list needs a ref of its own in the entry (test_kept_pointers.cc). */
  BlockEntry bare;
  bare.name = "refs";
  bare.value = list({pointerTo(w.lib.get(a)->id())});
  doc(w.lib, h)->entries.append(bare);
  Result<BlockPayload> p = writePayload(w.lib, h);
  test_assert(p.status().code() == StatusCode::Internal &&
              hasMsg(p.status(), "has no ref for it"));
  /* Raw bytes under the tag of a type this build reads whole are a mistake. */
  doc(w.lib, h)->entries.clear();
  doc(w.lib, h)->entries.append(rawEntry("n", 2, {1, 0, 0, 0, 0, 0, 0, 0}));
  test_assert(writePayload(w.lib, h).status().code() == StatusCode::Internal);
  doc(w.lib, h)->entries.clear();
  doc(w.lib, h)->entries.append(rawEntry("y", 15, {0, 0, 0, 0}));
  test_assert(writePayload(w.lib, h).status().code() == StatusCode::Internal);
}

/* A load's budget is charged for what a list and bytes will take, before they are made. */
static void test_budget()
{
  World w;
  const BlockHandle h = makeDoc(w.lib, w.docs, "h");
  Vector<PropValue> many;
  for (int i = 0; i < 10000; i++) {
    many.append(PropValue::ofInt(i));
  }
  test_assert(doc(w.lib, h)->bag.set("faces", PropValue::ofList(std::move(many))).ok());
  Result<BlockPayload> lists = writePayload(w.lib, h);
  const BlockHandle hb = makeDoc(w.lib, w.docs, "hb");
  Vector<uint8_t> blob;
  blob.resize(100000);
  test_assert(doc(w.lib, hb)
                  ->bag.set("key", PropValue::ofBytes({blob.data(), size_t(blob.size())}))
                  .ok());
  Result<BlockPayload> bytes = writePayload(w.lib, hb);
  test_assert(lists.ok() && bytes.ok());

  uint64_t budget = 0;
  w.docs.onDeserialize = [&budget](BlockReader &in) {
    PayloadAccess::setBudget(in, &budget);
  };
  int n = 0;
  const auto reads = [&](const BlockPayload &p, uint64_t allowed) {
    budget = allowed;
    const std::string name = "r" + std::to_string(n++);
    return readPayload(w.lib, emptyDoc(w.lib, name.c_str()), p);
  };
  /* The values alone are 480,000 bytes; a budget of that is too little, a roomy one
   * enough. */
  test_assert(reads(*lists, 10000 * sizeof(PropValue)).code() == StatusCode::OutOfRange);
  test_assert(reads(*lists, 64u << 20).ok());
  test_assert(reads(*bytes, 50000).code() == StatusCode::OutOfRange);
  test_assert(reads(*bytes, 64u << 20).ok());
  w.docs.onDeserialize = nullptr;
  test_assert(w.valid());
}

int main()
{
  test_round_trip();
  test_budget();
  test_def_changes();
  test_newer_items_kept();
  test_writer_refuses();
  return test_end();
}
