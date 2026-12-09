/* The relations index (docs/plans/2026-12-08-relations-index.md, stage S1): the Library's
 * own changes reach it as deltas and dirty marks, without full rebuilds, and the audit
 * agrees with a fresh enumeration after each. */
#include "coredcc/lib/duplicate.h"
#include "coredcc/lib/io/fill.h"
#include "coredcc/lib/pin.h"

#include "io_fixture.h"

#include <optional>
#include <string>

test_init;

using namespace coredcc;
using namespace coredcc_test;

namespace {

BlockId cid(uint64_t n, ClientId client = ClientId::of(kCoredccClient))
{
  return BlockId{client, LocalId{7, n}};
}

/* Audits; the stats as they are then. */
RelationsStats settled(const Library &lib)
{
  const Status s = lib.auditRelations();
  if (!s.ok()) {
    fprintf(stderr, "audit: %s\n", s.message());
  }
  test_assert(s.ok());
  return lib.relationsStats();
}

/* Since `before`: the audit passes, no full build, and the deltas and rescans were in
 * the given ranges (a negative maximum is no limit). */
void incremental(const Library &lib,
                 const RelationsStats &before,
                 int minDeltas,
                 int maxDeltas,
                 int minRescans,
                 int maxRescans)
{
  const RelationsStats now = settled(lib);
  const int deltas = int(now.deltas - before.deltas);
  const int rescans = int(now.rescans - before.rescans);
  if (now.fullBuilds != before.fullBuilds || deltas < minDeltas ||
      (maxDeltas >= 0 && deltas > maxDeltas) || rescans < minRescans ||
      (maxRescans >= 0 && rescans > maxRescans))
  {
    fprintf(stderr,
            "full builds %d, deltas %d, rescans %d\n",
            int(now.fullBuilds - before.fullBuilds),
            deltas,
            rescans);
  }
  test_assert(now.fullBuilds == before.fullBuilds);
  test_assert(deltas >= minDeltas && (maxDeltas < 0 || deltas <= maxDeltas));
  test_assert(rescans >= minRescans && (maxRescans < 0 || rescans <= maxRescans));
}

/* The users' names, in the order usersOf gives them. */
std::string users(const Library &lib, BlockHandle target)
{
  std::string out;
  for (BlockHandle u : lib.usersOf(target)) {
    out += out.empty() ? "" : ",";
    out += lib.get(u)->name().c_str();
  }
  return out;
}

bool sameText(const std::string &got, const char *want)
{
  if (got == want) {
    return true;
  }
  fprintf(stderr, "got '%s', want '%s'\n", got.c_str(), want);
  return false;
}

/* A root "a" with an OptStrong reference to a block that was Detached: the record has a
 * name, references (to c), a slot and a note (as in test_adopt.cc). */
const BlockId kHosted = cid(5, kAcme);

Bytes sample()
{
  IoWorld w;
  const BlockHandle a = w.doc(1, "a"), c = w.doc(3, "c");
  const BlockHandle h = w.doc(5, "actor", kAcmeDoc);
  w.root(a);
  w.link(a, BlockHandle());
  w.addOptEntry(a, kHosted);
  w.link(h, c, a);
  w.note(h, 5, w.id(c));
  test_assert(w.lib.setSlot(h, kDoc, 4, w.id(a), RefKind::OptStrong).ok());
  test_assert(w.lib.onHostDestroyed(kHosted).ok());
  return w.save();
}

Doc *newDoc(IoWorld &w, BlockId mesh = BlockId())
{
  Doc *d = litestl::alloc::New<Doc>("Doc");
  d->bag = makeDocBag(w.docs);
  d->number = 77;
  d->mesh.target = mesh;
  return d;
}

} // namespace

static void test_slots()
{
  IoWorld w;
  const BlockHandle a = w.doc(1, "a"), b = w.doc(2, "b"), c = w.doc(3, "c");
  RelationsStats s = settled(w.lib);
  test_assert(s.rescans == 3); /* each record made is enumerated once */

  test_assert(w.lib.setSlot(a, kDoc, 1, w.id(b), RefKind::Weak).ok());
  test_assert(sameText(users(w.lib, b), "a"));
  incremental(w.lib, s, 1, 1, 0, 0);

  /* Another target, then another kind, then a second cell to the same target. */
  s = w.lib.relationsStats();
  test_assert(w.lib.setSlot(a, kDoc, 1, w.id(c), RefKind::Weak).ok());
  test_assert(users(w.lib, b).empty() && sameText(users(w.lib, c), "a"));
  test_assert(w.lib.setSlot(a, kDoc, 1, w.id(c), RefKind::Strong).ok());
  test_assert(w.lib.setSlot(a, kDoc, 2, w.id(c), RefKind::OptStrong).ok());
  test_assert(w.lib.setSlot(b, kDoc, 1, w.id(c), RefKind::OptStrong).ok());
  test_assert(sameText(users(w.lib, c), "a,b"));
  incremental(w.lib, s, 4, 4, 0, 0);

  /* A user goes only with its last cell. */
  s = w.lib.relationsStats();
  test_assert(w.lib.removeSlot(a, kDoc, 1).ok());
  test_assert(sameText(users(w.lib, c), "a,b"));
  test_assert(w.lib.removeSlot(a, kDoc, 2).ok());
  test_assert(sameText(users(w.lib, c), "b"));
  test_assert(w.lib.setSlot(a, kDoc, 3, BlockId(), RefKind::Weak).ok());
  incremental(w.lib, s, 3, 3, 0, 0);
  test_assert(sameText(users(w.lib, c), "b"));
}

static void test_ref_tables()
{
  IoWorld w;
  const BlockHandle b = w.doc(2, "b"), c = w.doc(3, "c");
  PlaceholderInfo info;
  info.typeName = "gone.Widget";
  info.name = "ph";
  RefCell row(RefKind::Strong);
  row.target = w.id(b);
  info.payload.refs.append(row);
  row.kind = RefKind::Weak;
  row.target = w.id(c);
  info.payload.refs.append(row);
  info.payload.refs.append(row); /* a repeat */
  Result<BlockHandle> ph = w.lib.addPlaceholder(cid(40), std::move(info));
  test_assert(ph.ok());
  RelationsStats s = settled(w.lib);
  test_assert(sameText(users(w.lib, b), "ph") && sameText(users(w.lib, c), "ph"));

  test_assert(w.lib.relinkRef(*ph, 0, w.id(c)).ok());
  test_assert(users(w.lib, b).empty() && sameText(users(w.lib, c), "ph"));
  test_assert(w.lib.unlinkRef(*ph, 1).ok() && w.lib.unlinkRef(*ph, 2).ok());
  test_assert(sameText(users(w.lib, c), "ph"));
  test_assert(w.lib.unlinkRef(*ph, 0).ok());
  test_assert(users(w.lib, c).empty());
  incremental(w.lib, s, 4, 4, 0, 0);

  /* An opaque attachment's table: attaching and detaching rescan, rows are deltas. */
  const BlockHandle a = w.doc(1, "a");
  s = settled(w.lib);
  OpaqueAttachment opaque;
  opaque.typeName = "x.Later";
  row.kind = RefKind::OptStrong;
  row.target = w.id(b);
  opaque.payload.refs.append(row);
  test_assert(w.lib.attachOpaque(a, opaque).ok());
  test_assert(sameText(users(w.lib, b), "a"));
  incremental(w.lib, s, 0, 0, 1, 1);
  s = w.lib.relationsStats();
  const TypeId later = TypeId::of("x.Later");
  test_assert(w.lib.relinkRef(a, 0, w.id(c), later).ok());
  test_assert(users(w.lib, b).empty() && sameText(users(w.lib, c), "a"));
  incremental(w.lib, s, 1, 1, 0, 0);
  s = w.lib.relationsStats();
  test_assert(w.lib.detachOpaque(a, later).ok());
  test_assert(users(w.lib, c).empty());
  incremental(w.lib, s, 0, 0, 1, 1);
}

static void test_attachments()
{
  IoWorld w;
  const BlockHandle a = w.doc(1, "a"), t = w.doc(2, "t");
  RelationsStats s = settled(w.lib);
  Note *n = w.note(a, 1, w.id(t));
  test_assert(sameText(users(w.lib, t), "a"));
  incremental(w.lib, s, 0, 0, 1, 1);

  s = w.lib.relationsStats();
  Result<void *> d = w.lib.detach(a, kNote);
  test_assert(d.ok() && *d == n && users(w.lib, t).empty());
  incremental(w.lib, s, 0, 0, 1, 1);

  s = w.lib.relationsStats();
  test_assert(w.lib.attach(a, kNote, n).ok());
  test_assert(sameText(users(w.lib, t), "a"));
  incremental(w.lib, s, 0, 0, 1, 1);
}

static void test_adopt()
{
  const Bytes bytes = sample();
  IoWorld w;
  RelationsStats s = settled(w.lib);
  test_assert(w.load(bytes).ok());
  incremental(w.lib, s, 0, -1, 1, -1);
  const BlockHandle h = w.lib.find(kHosted);
  const BlockHandle a = w.at(1), c = w.at(3);
  test_assert(sameText(users(w.lib, c), "actor")); /* its rows and its note */

  /* Filled: the provider reports now, and the note stays. */
  s = w.lib.relationsStats();
  const BlockHandle extra = w.doc(8, "extra");
  test_assert(w.lib.createWithId(kAcmeDoc, kHosted, "mine", newDoc(w, w.id(extra))).ok());
  test_assert(w.lib.adopted(h) && sameText(users(w.lib, extra), "mine"));
  test_assert(sameText(users(w.lib, c), "mine"));
  test_assert(w.lib.setSlot(h, kThing, 9, w.id(extra), RefKind::OptStrong).ok());
  incremental(w.lib, s, 1, 1, 1, 2);

  /* Taken back: the rows, the slot and the note again; the data's record isn't
   * indexed. */
  s = w.lib.relationsStats();
  Result<BlockHandle> kept = w.lib.unadopt(h);
  test_assert(kept.ok());
  LibraryPin pin(w.lib, *kept);
  test_assert(users(w.lib, extra).empty() && sameText(users(w.lib, c), "actor"));
  test_assert(sameText(users(w.lib, a), "actor"));
  incremental(w.lib, s, 0, 0, 1, 1);

  s = w.lib.relationsStats();
  test_assert(w.lib.readopt(h, *kept).ok());
  test_assert(sameText(users(w.lib, extra), "mine"));
  incremental(w.lib, s, 0, 0, 1, 1);
}

static void test_states()
{
  IoWorld w;
  const BlockHandle t = w.doc(1, "t"), x = w.doc(2, "x"), h = w.doc(3, "h");
  test_assert(w.lib.setSlot(h, kDoc, 1, w.id(t), RefKind::Weak).ok());
  test_assert(w.lib.setSlot(x, kDoc, 1, w.id(h), RefKind::Strong).ok());
  RelationsStats s = settled(w.lib);

  /* Deleting and restoring changes no enumeration. */
  test_assert(w.lib.markDeleted(h).ok() && w.lib.restoreFromHistory(h).ok());
  incremental(w.lib, s, 0, 0, 0, 0);

  /* The host destroys and restores: rescans. */
  s = w.lib.relationsStats();
  test_assert(w.lib.onHostDestroyed(w.id(h)).ok());
  incremental(w.lib, s, 0, 0, 1, 1);
  s = w.lib.relationsStats();
  test_assert(w.lib.onHostRestored(w.id(h)).ok());
  incremental(w.lib, s, 0, 0, 1, 1);

  /* Doomed leaves the index; back to InHistory (its id still Strong-held) comes back. */
  s = w.lib.relationsStats();
  LibraryPin pin(w.lib, h);
  test_assert(w.lib.markDeleted(x).ok() && w.lib.markDeleted(h).ok());
  test_assert(w.lib.destroyFromHistory(h).ok());
  test_assert(w.lib.get(h)->state() == BlockState::Doomed && users(w.lib, t).empty());
  incremental(w.lib, s, 0, 0, 0, 0);
  s = w.lib.relationsStats();
  test_assert(w.lib.restoreFromHistory(x).ok());
  pin.reset();
  test_assert(w.lib.get(h)->state() == BlockState::InHistory);
  test_assert(sameText(users(w.lib, t), "h"));
  incremental(w.lib, s, 0, 0, 1, 1);

  /* Destroyed: by its forward table. */
  s = w.lib.relationsStats();
  test_assert(w.lib.markDeleted(x).ok());
  test_assert(w.lib.destroyFromHistory(x).ok() && w.lib.destroyFromHistory(h).ok());
  test_assert(users(w.lib, t).empty() && !w.lib.get(h));
  incremental(w.lib, s, 0, 0, 0, 0);

  /* And by a collection, which audits. */
  const BlockHandle u = w.doc(4, "u");
  test_assert(w.lib.setSlot(u, kDoc, 1, w.id(t), RefKind::Weak).ok());
  w.root(t);
  s = settled(w.lib);
  test_assert(*w.lib.collect() == 1 && !w.lib.get(u) && users(w.lib, t).empty());
  incremental(w.lib, s, 0, 0, 0, 0);
}

static void test_load_append_duplicate()
{
  const Bytes bytes = sample();
  {
    /* A load and an append: one rescan per record made or refilled. */
    IoWorld w;
    RelationsStats s = settled(w.lib);
    LoadReport report;
    test_assert(w.load(bytes, &report).ok());
    const int loaded = int(report.blocks.size());
    incremental(w.lib, s, 0, -1, loaded, loaded);
    for (int i = 0; i < 20; i++) {
      w.doc(100 + uint64_t(i), "more");
    }
    s = settled(w.lib);
    Result<AppendResult> r = w.append(bytes);
    test_assert(r.ok());
    const int appended = int(r->report.blocks.size());
    test_assert(appended > 0 && appended < 20);
    incremental(w.lib, s, 0, -1, appended, appended);
  }
  {
    IoWorld w;
    const BlockHandle a = w.doc(1, "a"), t = w.doc(2, "t");
    test_assert(w.lib.setSlot(a, kDoc, 1, w.id(t), RefKind::Weak).ok());
    w.note(a, 1, w.id(a));
    RelationsStats s = settled(w.lib);
    const BlockHandle both[] = {a, t};
    Result<IdMap> ids = duplicateBlocks(w.lib, both);
    test_assert(ids.ok());
    const BlockHandle a2 = w.lib.find(ids->find(w.id(a)));
    const BlockHandle t2 = w.lib.find(ids->find(w.id(t)));
    test_assert(a2 && t2 && sameText(users(w.lib, t2), "a"));
    test_assert(sameText(users(w.lib, t), "a"));
    incremental(w.lib, s, 0, -1, 2, 2);
  }
}

/* A provider that calls back in while the index is being settled: it reads, changes a
 * reference and drops the last pin of a Doomed block. */
static void test_reentry()
{
  IoWorld w;
  const BlockHandle b = makeThing(w.lib, "b"), t = makeThing(w.lib, "t");
  const BlockHandle a = makeThing(w.lib, "a"), d = makeThing(w.lib, "d");
  test_assert(w.lib.writeRef(thing(w.lib, a)->material, w.id(t)).ok());
  std::optional<LibraryPin> pin(std::in_place, w.lib, d);
  test_assert(w.lib.markDeleted(d).ok() && w.lib.destroyFromHistory(d).ok());
  RelationsStats s = settled(w.lib);
  test_assert(sameText(users(w.lib, t), "a"));

  /* A full rebuild: a's enumeration calls back, after b's (b, t, a: d is Doomed). */
  bool once = true;
  int calls = 0;
  std::string inside;
  w.things.onForeach = [&]() {
    if (!once || calls++ != 2) {
      return;
    }
    once = false;
    inside = users(w.lib, t); /* the index as last settled */
    test_assert(w.lib.setSlot(b, kDoc, 1, w.id(t), RefKind::Weak).ok());
    pin.reset();
  };
  thing(w.lib, a)->material.target = BlockId();
  w.lib.noteRefsChanged();
  test_assert(sameText(users(w.lib, t), "b"));
  test_assert(!once && sameText(inside, "a"));
  test_assert(!w.lib.get(d)); /* released when the settle ended */
  const RelationsStats now = settled(w.lib);
  test_assert(now.fullBuilds == s.fullBuilds + 1);

  /* A rescan that calls back the same way. The change it makes is a rescan too: the
   * settle may have counted it already. */
  s = now;
  once = true;
  w.things.onForeach = [&]() {
    if (!once) {
      return;
    }
    once = false;
    inside = users(w.lib, t);
    test_assert(w.lib.removeSlot(b, kDoc, 1).ok());
  };
  thing(w.lib, a)->owner.target = w.id(t);
  test_assert(w.lib.onHostDestroyed(w.id(a)).ok());
  test_assert(sameText(users(w.lib, t), "a"));
  test_assert(!once && sameText(inside, "b"));
  incremental(w.lib, s, 0, 0, 2, 2);
  w.things.onForeach = nullptr;
}

/* Client aliases (plan §3.5's first gap, §4.6). */
static void test_aliases()
{
  {
    /* A weak reference under a name that becomes an alias later is found. */
    IoWorld w;
    const BlockHandle h = w.doc(5, "target", kAcmeDoc);
    const BlockHandle a = makeThing(w.lib, "a");
    thing(w.lib, a)->parent.target = cid(5, ClientId::of("acme.old"));
    w.lib.noteRefsChanged();
    test_assert(users(w.lib, h).empty());
    const char *const aliases[] = {"acme.old"};
    test_assert(w.rt.ext<ClientRegistry>().add("acme", aliases).ok());
    test_assert(sameText(users(w.lib, h), "a"));
    settled(w.lib);
  }
  {
    /* A delta between the alias and the next read: a full build, no false underflow. */
    IoWorld w;
    const BlockHandle h = w.doc(5, "target", kAcmeDoc);
    const BlockHandle a = w.doc(1, "a");
    test_assert(
        w.lib.setSlot(a, kDoc, 1, cid(5, ClientId::of("acme.old")), RefKind::Weak).ok());
    const RelationsStats s = settled(w.lib);
    const char *const aliases[] = {"acme.old"};
    test_assert(w.rt.ext<ClientRegistry>().add("acme", aliases).ok());
    test_assert(w.lib.removeSlot(a, kDoc, 1).ok());
    const RelationsStats now = settled(w.lib);
    test_assert(now.fullBuilds == s.fullBuilds + 1 && users(w.lib, h).empty());
    test_assert(now.deltas == s.deltas); /* not applied against the old keys */
  }
}

/* A delta that finds no cell to take away: the forward table was wrong already. */
static void test_underflow()
{
  IoWorld w;
  const BlockHandle b = w.doc(2, "b"), c = w.doc(3, "c");
  PlaceholderInfo info;
  info.typeName = "gone.Widget";
  info.name = "ph";
  RefCell row(RefKind::Weak);
  row.target = w.id(b);
  info.payload.refs.append(row);
  Result<BlockHandle> ph = w.lib.addPlaceholder(cid(40), std::move(info));
  test_assert(ph.ok());
  settled(w.lib);

  /* A row rewritten behind the library's back, then relinked. */
  auto *rows = const_cast<Vector<RefCell> *>(w.lib.refTable(*ph));
  (*rows)[0].target = w.id(c);
  test_assert(w.lib.relinkRef(*ph, 0, w.id(b)).ok());
  Status s = w.lib.auditRelations();
  test_assert(s.code() == StatusCode::Internal && hasMsg(s, "'ph' to 'c'"));
  /* Reported once; the block was rescanned. */
  settled(w.lib);
  test_assert(sameText(users(w.lib, b), "ph") && users(w.lib, c).empty());

  /* A full rebuild forgets an underflow: it was measured against tables that are gone. */
  (*rows)[0].target = w.id(c);
  test_assert(w.lib.relinkRef(*ph, 0, w.id(b)).ok());
  w.lib.noteRefsChanged();
  settled(w.lib);

  /* And collect() reports one. */
  (*rows)[0].target = w.id(c);
  test_assert(w.lib.relinkRef(*ph, 0, w.id(b)).ok());
  Result<int> n = w.lib.collect();
  test_assert(n.status().code() == StatusCode::Internal && hasMsg(n.status(), "stale"));
}

/* Readers during a load see the index as last settled, and call no provider. */
static void test_busy()
{
  IoWorld w;
  const BlockHandle a = makeThing(w.lib, "a"), t = makeThing(w.lib, "t");
  test_assert(w.lib.writeRef(thing(w.lib, a)->owner, w.id(t)).ok());
  test_assert(sameText(users(w.lib, t), "a"));
  thing(w.lib, a)->owner.target = w.id(a);
  w.lib.noteRefsChanged();
  {
    detail::LibraryFiller::Scope scope(w.lib);
    int calls = 0;
    w.things.onForeach = [&]() { calls++; };
    test_assert(sameText(users(w.lib, t), "a") && calls == 0);
    test_assert(w.lib.auditRelations().code() == StatusCode::Busy);
    w.things.onForeach = nullptr;
  }
  test_assert(users(w.lib, t).empty() && sameText(users(w.lib, a), "a"));
  settled(w.lib);
}

int main()
{
  test_slots();
  test_ref_tables();
  test_attachments();
  test_adopt();
  test_states();
  test_load_append_duplicate();
  test_reentry();
  test_aliases();
  test_underflow();
  test_busy();
  return test_end();
}
