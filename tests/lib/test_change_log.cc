/* The Library's change log (docs/plans/2026-12-13-evaluator-structural-changes.md §5.2,
 * stage S1): each move of the epoch names its block, or is unnamed, and a reader with a
 * cursor sees every move since, in order, or is told to look at everything. */
#include "coredcc/lib/duplicate.h"
#include "coredcc/lib/io/fill.h"
#include "coredcc/lib/pin.h"

#include "../scene/scene_doc.h"
#include "io_fixture.h"

#include <vector>

test_init;

using namespace coredcc;
using namespace coredcc_test;
using detail::ChangeEntry;
using detail::ChangeKinds;
using detail::ChangeLog;

namespace {

using Entries = std::vector<ChangeEntry>;

/* The log's entries are in epoch order, and the newest is the Library's epoch. */
bool inOrder(const Library &lib)
{
  const ChangeLog &log = lib.changeLog();
  for (int i = 1; i < log.size(); i++) {
    const ChangeEntry &a = log.at(i - 1), &b = log.at(i);
    if (a.seq >= b.seq || a.epoch > b.firstEpoch || b.firstEpoch > b.epoch) {
      fprintf(stderr, "entries %d and %d are out of order\n", i - 1, i);
      return false;
    }
  }
  if (log.lastEpoch() != lib.epoch()) {
    fprintf(stderr,
            "the epoch is %d, the log's %d\n",
            int(lib.epoch()),
            int(log.lastEpoch()));
    return false;
  }
  return true;
}

/* Reads the log as a consumer would, from a cursor. */
struct Reader {
  const Library &lib;
  uint64_t cursor;
  uint64_t epoch;

  explicit Reader(const Library &l)
      : lib(l), cursor(l.changeLog().newest()), epoch(l.epoch())
  {
  }
  /* What changesSince visits; false when it is. Each epoch move since the last read has
   * an entry, in order. */
  bool read(Entries &out)
  {
    out.clear();
    const bool ok = lib.changeLog().changesSince(
        cursor, [&](const ChangeEntry &e) { out.push_back(e); });
    test_assert(inOrder(lib));
    for (uint64_t m = epoch + 1; ok && m <= lib.epoch(); m++) {
      bool found = false;
      for (const ChangeEntry &e : out) {
        found |= e.firstEpoch <= m && m <= e.epoch;
      }
      if (!found) {
        fprintf(stderr, "epoch move %d has no entry\n", int(m));
      }
      test_assert(found);
    }
    epoch = lib.epoch();
    return ok;
  }
  /* The one entry since the last read. */
  ChangeEntry one()
  {
    Entries e;
    test_assert(read(e) && e.size() == 1);
    if (e.size() != 1) {
      fprintf(stderr, "%d entries\n", int(e.size()));
    }
    return e.empty() ? ChangeEntry() : e[0];
  }
  bool unnamed()
  {
    Entries e;
    return !read(e) && e.empty();
  }
};

bool is(const ChangeEntry &e, const Library &lib, BlockHandle h, ChangeKinds kinds)
{
  const bool ok = !e.unnamed && e.h == h && e.kinds == kinds &&
                  (!lib.get(h) || e.id == lib.get(h)->id());
  if (!ok) {
    fprintf(stderr, "entry: kinds %d, unnamed %d\n", int(e.kinds), int(e.unnamed));
  }
  return ok;
}

/* One cell: its kind, the target it had and the one it has. */
bool isCell(const ChangeEntry &e, RefKind kind, const BlockId &from, const BlockId &to)
{
  const bool ok = e.kinds == ChangeKinds::Refs && !e.delta.rescan &&
                  e.delta.kind == kind && e.delta.from == from && e.delta.to == to;
  if (!ok) {
    fprintf(
        stderr, "delta: rescan %d, kind %d\n", int(e.delta.rescan), int(e.delta.kind));
  }
  return ok;
}

bool isRescan(const ChangeEntry &e, bool members)
{
  return e.kinds == ChangeKinds::Refs && e.delta.rescan && e.delta.members == members &&
         e.delta.from.isNull() && e.delta.to.isNull();
}

} // namespace

/* §4.1's sites, each alone, in a library with no sweep or load running. */
static void test_operations()
{
  IoWorld w;
  Reader r(w.lib);
  const BlockHandle a = makeThing(w.lib, "a");
  test_assert(is(r.one(), w.lib, a, ChangeKinds::Made));
  const BlockHandle b = makeThing(w.lib, "b"), c = makeThing(w.lib, "c");
  Entries e;
  test_assert(r.read(e) && e.size() == 2 && is(e[1], w.lib, c, ChangeKinds::Made));

  test_assert(w.lib.rename(a, "a2").ok());
  test_assert(is(r.one(), w.lib, a, ChangeKinds::Renamed));
  test_assert(w.lib.markDeleted(a).ok());
  test_assert(is(r.one(), w.lib, a, ChangeKinds::State));
  test_assert(w.lib.restoreFromHistory(a).ok());
  test_assert(is(r.one(), w.lib, a, ChangeKinds::State));
  test_assert(w.lib.onHostDestroyed(w.id(a)).ok());
  test_assert(is(r.one(), w.lib, a, ChangeKinds::State));
  test_assert(w.lib.onHostRestored(w.id(a)).ok());
  test_assert(is(r.one(), w.lib, a, ChangeKinds::State));

  /* writeRef with an owner carries both targets. */
  RefCell &material = thing(w.lib, a)->material;
  test_assert(w.lib.writeRef(a, material, w.id(b)).ok());
  ChangeEntry x = r.one();
  test_assert(is(x, w.lib, a, ChangeKinds::Refs) &&
              isCell(x, RefKind::OptStrong, BlockId(), w.id(b)));
  test_assert(w.lib.writeRef(a, material, w.id(c)).ok());
  x = r.one();
  test_assert(is(x, w.lib, a, ChangeKinds::Refs) &&
              isCell(x, RefKind::OptStrong, w.id(b), w.id(c)));
  /* Without an owner, or with a null one: unnamed. */
  test_assert(w.lib.writeRef(material, w.id(b)).ok());
  test_assert(r.unnamed());
  test_assert(w.lib.writeRef(BlockHandle(), material, w.id(c)).ok());
  test_assert(r.unnamed());
  w.lib.noteRefsChanged(); /* the two above didn't name the owner */
  test_assert(r.unnamed());

  /* noteRefAdded only `to`, noteRefRemoved only `from`. */
  RefCell weak(RefKind::Weak);
  weak.target = w.id(b);
  w.lib.noteRefAdded(a, weak);
  x = r.one();
  test_assert(is(x, w.lib, a, ChangeKinds::Refs) &&
              isCell(x, RefKind::Weak, BlockId(), w.id(b)) && !x.delta.members);
  w.lib.noteRefRemoved(a, weak);
  x = r.one();
  test_assert(isCell(x, RefKind::Weak, w.id(b), BlockId()));
  w.lib.noteRefAdded(BlockHandle(), weak);
  test_assert(r.unnamed());
  w.lib.noteRefRemoved(BlockHandle(), weak);
  test_assert(r.unnamed());

  /* Rescans: of one owner, of several in one move, of everything. */
  w.lib.noteRefsChanged(a);
  x = r.one();
  test_assert(is(x, w.lib, a, ChangeKinds::Refs) && isRescan(x, false) &&
              x.delta.anyKind);
  const BlockHandle two[] = {b, c};
  w.lib.noteRefsChanged(two);
  test_assert(r.read(e) && e.size() == 2 && e[0].epoch == e[1].epoch);
  test_assert(is(e[0], w.lib, b, ChangeKinds::Refs) &&
              is(e[1], w.lib, c, ChangeKinds::Refs));
  w.lib.noteRefsChanged(BlockHandle());
  test_assert(r.unnamed());
  w.lib.noteRefsChanged();
  test_assert(r.unnamed());

  /* Slots: a new one, a new target, a new kind (a rescan), gone. */
  test_assert(w.lib.setSlot(a, kDoc, 1, w.id(b), RefKind::Weak).ok());
  test_assert(isCell(r.one(), RefKind::Weak, BlockId(), w.id(b)));
  test_assert(w.lib.setSlot(a, kDoc, 1, w.id(c), RefKind::Weak).ok());
  test_assert(isCell(r.one(), RefKind::Weak, w.id(b), w.id(c)));
  test_assert(w.lib.setSlot(a, kDoc, 1, w.id(c), RefKind::OptStrong).ok());
  test_assert(isRescan(r.one(), false));
  test_assert(w.lib.removeSlot(a, kDoc, 1).ok());
  x = r.one();
  test_assert(is(x, w.lib, a, ChangeKinds::Refs) &&
              isCell(x, RefKind::OptStrong, w.id(c), BlockId()));

  /* Overrides: set, set again, cleared. */
  const BlockProvider p = w.rt.ext<BlockTypeRegistry>().provider(kThing);
  const InterfaceId iface = InterfaceId::of(BlockProvider::ifaceName);
  test_assert(w.lib.setOverride(b, iface, p).ok());
  test_assert(is(r.one(), w.lib, b, ChangeKinds::Overrides));
  test_assert(w.lib.setOverride(b, iface, p).ok());
  test_assert(is(r.one(), w.lib, b, ChangeKinds::Overrides));
  w.lib.clearOverride(b, iface);
  test_assert(is(r.one(), w.lib, b, ChangeKinds::Overrides));

  /* Attachments, read and opaque. */
  Note *n = w.note(c, 1, w.id(b));
  test_assert(is(r.one(), w.lib, c, ChangeKinds::Attachments));
  Result<void *> d = w.lib.detach(c, kNote);
  test_assert(d.ok() && *d == n && is(r.one(), w.lib, c, ChangeKinds::Attachments));
  test_assert(w.lib.attach(c, kNote, n).ok());
  test_assert(is(r.one(), w.lib, c, ChangeKinds::Attachments));
  OpaqueAttachment o;
  o.typeName = "test.Unknown";
  test_assert(w.lib.attachOpaque(b, std::move(o)).ok());
  test_assert(is(r.one(), w.lib, b, ChangeKinds::Attachments));
  test_assert(w.lib.detachOpaque(b, TypeId::of("test.Unknown")).ok());
  test_assert(is(r.one(), w.lib, b, ChangeKinds::Attachments));

  /* A placeholder's row: relinkRef carries both targets. */
  PlaceholderInfo info;
  info.typeName = "gone.Widget";
  info.name = "ph";
  RefCell row(RefKind::Weak);
  row.target = w.id(b);
  info.payload.refs.append(row);
  Result<BlockHandle> ph = w.lib.addPlaceholder(BlockId{kAcme, LocalId{7, 40}}, info);
  test_assert(ph.ok() && is(r.one(), w.lib, *ph, ChangeKinds::Made));
  test_assert(w.lib.relinkRef(*ph, 0, w.id(c)).ok());
  x = r.one();
  test_assert(is(x, w.lib, *ph, ChangeKinds::Refs) &&
              isCell(x, RefKind::Weak, w.id(b), w.id(c)));
  test_assert(w.lib.unlinkRef(*ph, 0).ok());
  test_assert(isCell(r.one(), RefKind::Weak, w.id(c), BlockId()));

  /* A sweep names its garbage, in one move, by the ids they had. */
  test_assert(w.lib.markDeleted(*ph).ok() && w.lib.destroyFromHistory(*ph).ok());
  test_assert(r.read(e) && e.size() == 2 && is(e[0], w.lib, *ph, ChangeKinds::State));
  test_assert(e[1].kinds == ChangeKinds::Destroyed && e[1].h == *ph && !w.lib.get(*ph));
  test_assert(e[1].id == (BlockId{kAcme, LocalId{7, 40}}));
  w.root(a);
  test_assert(w.lib.writeRef(a, material, BlockId()).ok());
  test_assert(isCell(r.one(), RefKind::OptStrong, w.id(c), BlockId()));
  const BlockId bId = w.id(b), cId = w.id(c);
  test_assert(*w.lib.collect() == 2);
  test_assert(r.read(e) && e.size() == 2 && e[0].epoch == e[1].epoch);
  for (const ChangeEntry &g : e) {
    test_assert(g.kinds == ChangeKinds::Destroyed && !w.lib.get(g.h));
    test_assert((g.h == b && g.id == bId) || (g.h == c && g.id == cId));
  }
  test_assert(w.valid());
}

/* An alias makes ids stale; a const reader's find() renames them: unnamed. */
static void test_renormalize()
{
  IoWorld w;
  const BlockId oldId{ClientId::of("acme.old"), LocalId{3, 4}};
  Result<BlockHandle> ph = w.lib.addPlaceholder(oldId, "acme.Gadget", "gadget", {});
  test_assert(ph.ok());
  Reader r(w.lib);
  const char *aliases[] = {"acme.old"};
  test_assert(w.rt.ext<ClientRegistry>().add("acme.new", aliases).ok());
  const Library &lib = w.lib;
  test_assert(lib.find(oldId) == *ph && r.unnamed());
}

/* A cursor moves: what was read isn't read again. False moves it too. */
static void test_cursor()
{
  IoWorld w;
  Reader r(w.lib);
  const BlockHandle a = makeThing(w.lib, "a");
  test_assert(is(r.one(), w.lib, a, ChangeKinds::Made));
  Entries e;
  test_assert(r.read(e) && e.empty());
  w.lib.noteRefsChanged();
  test_assert(r.unnamed());
  test_assert(r.read(e) && e.empty());
  test_assert(w.lib.rename(a, "b").ok());
  test_assert(is(r.one(), w.lib, a, ChangeKinds::Renamed));
}

/* The ring holds kCapacity entries; one more after a cursor is an overflow. */
static void test_overflow()
{
  IoWorld w;
  const BlockHandle a = makeThing(w.lib, "a");
  Reader r(w.lib);
  for (int i = 0; i < ChangeLog::kCapacity; i++) {
    test_assert(w.lib.rename(a, "a").ok());
  }
  Entries e;
  test_assert(r.read(e) && int(e.size()) == ChangeLog::kCapacity);
  for (int i = 0; i <= ChangeLog::kCapacity; i++) {
    test_assert(w.lib.rename(a, "a").ok());
  }
  test_assert(!r.read(e) && e.empty());
  test_assert(r.read(e) && e.empty());
  test_assert(w.lib.changeLog().size() == ChangeLog::kCapacity);
  fprintf(stderr,
          "the ring: %d entries of %d bytes\n",
          ChangeLog::kCapacity,
          int(sizeof(ChangeEntry)));
}

/* Reports deferred during a sweep run after it, in epoch order, and say what was
 * reported then: their owner was destroyed first, and the cell changed since. */
static void test_deferred_sweep()
{
  IoWorld w;
  const BlockHandle keep = makeThing(w.lib, "keep");
  w.root(keep);
  const BlockHandle g = makeThing(w.lib, "g"), owner = makeThing(w.lib, "owner");
  const BlockId ownerId = w.id(owner), keepId = w.id(keep);
  int calls = 0;
  w.things.onDestroy = [&](const Datablock &b) {
    if (strcmp(b.name().c_str(), "g") != 0) {
      return;
    }
    calls++;
    RefCell cell(RefKind::Weak);
    cell.target = keepId;
    w.lib.noteRefAdded(owner, cell);
    cell.target = BlockId();
    w.lib.noteRefsChanged(owner);
  };
  Reader r(w.lib);
  test_assert(*w.lib.collect() == 2 && calls == 1);
  w.things.onDestroy = nullptr;
  Entries e;
  test_assert(r.read(e) && e.size() == 4);
  test_assert(e[0].kinds == ChangeKinds::Destroyed &&
              e[1].kinds == ChangeKinds::Destroyed);
  test_assert(e[2].epoch == e[1].epoch + 1 && e[3].epoch == e[2].epoch + 1);
  test_assert(e[2].h == owner && e[2].id == ownerId && !w.lib.get(owner));
  test_assert(isCell(e[2], RefKind::Weak, BlockId(), keepId));
  test_assert(e[3].h == owner && e[3].id == ownerId && isRescan(e[3], false));
  test_assert(w.lib.get(g) == nullptr && w.valid());
}

/* The same during a load's scope, whose destroy runs what was deferred. */
static void test_deferred_load()
{
  IoWorld w;
  const BlockHandle t = makeThing(w.lib, "t"), owner = makeThing(w.lib, "owner");
  w.root(t);
  const BlockId ownerId = w.id(owner), tId = w.id(t);
  Reader r(w.lib);
  {
    detail::LibraryFiller::Scope scope(w.lib);
    LoadReport report;
    detail::LibraryFiller filler(w.lib, report, 1 << 20, 100);
    RefCell cell(RefKind::OptStrong);
    cell.target = tId;
    w.lib.noteRefAdded(owner, cell);
    cell.target = BlockId();
    test_assert(w.lib.epoch() == r.epoch); /* deferred */
    Vector<BlockHandle> gone;
    gone.append(owner);
    filler.destroy(gone);
  }
  Entries e;
  test_assert(r.read(e) && e.size() == 2);
  test_assert(e[0].kinds == ChangeKinds::Destroyed && e[0].id == ownerId);
  test_assert(e[1].h == owner && e[1].id == ownerId && !w.lib.get(owner));
  test_assert(isCell(e[1], RefKind::OptStrong, BlockId(), tId));
  test_assert(w.valid());
}

/* A load or an append is unnamed; its sites still have their entries before it. */
static void test_load()
{
  Bytes bytes;
  {
    IoWorld w;
    const BlockHandle a = w.doc(1, "a"), m = w.doc(2, "m");
    w.root(a);
    w.link(a, m);
    w.note(a, 3, w.id(m));
    bytes = w.save();
  }
  IoWorld w;
  Reader r(w.lib);
  test_assert(w.load(bytes).ok());
  test_assert(r.unnamed());
  const ChangeLog &log = w.lib.changeLog();
  bool attached = false;
  for (int i = 0; i < log.size(); i++) {
    attached |= log.at(i).kinds == ChangeKinds::Attachments; /* readAttachment */
  }
  bool unnamed = false;
  for (int i = 0; i < log.size(); i++) {
    unnamed |= log.at(i).unnamed; /* the end of the scope that read the file */
  }
  test_assert(attached && unnamed);
  /* An append too. */
  test_assert(w.append(bytes).ok());
  test_assert(r.unnamed());
}

/* Duplicating one block is named: each entry is about the copy. */
static void test_duplicate()
{
  Knows k;
  k.copyNotes = DuplicatePolicy::Copy;
  IoWorld w(k);
  const BlockHandle a = w.doc(1, "a"), m = w.doc(2, "m");
  w.link(a, m);
  w.note(a, 3, w.id(m));
  Reader r(w.lib);
  const BlockHandle one[] = {a};
  Result<IdMap> ids = duplicateBlocks(w.lib, one);
  test_assert(ids.ok());
  const BlockHandle copy = w.lib.find(ids->find(w.id(a)));
  Entries e;
  test_assert(copy && r.read(e) && e.size() > 0);
  bool made = false, refs = false, attached = false;
  for (const ChangeEntry &x : e) {
    test_assert(!x.unnamed && x.h == copy && x.id == w.id(copy));
    made |= x.kinds == ChangeKinds::Made;
    refs |= x.kinds == ChangeKinds::Refs && x.delta.rescan;
    attached |= x.kinds == ChangeKinds::Attachments; /* the filler's addAttachment */
  }
  test_assert(made && refs && attached);
}

/* A scene's member cells: their reports are marked, coalesce only with their own, and a
 * coalesced head that absorbs a later one is read again. */
static void test_scene_members()
{
  scene_test::Doc d;
  Library &lib = *d.lib;
  Scene &sc = d.sc();
  Vector<BlockHandle> objs;
  for (int i = 0; i < 21; i++) {
    objs.append(d.loose("o"));
  }
  Reader r(lib);
  test_assert(sc.add(lib, d.scene, objs[0]).ok());
  ChangeEntry x = r.one();
  test_assert(is(x, lib, d.scene, ChangeKinds::Refs) && x.delta.members &&
              isCell(x, RefKind::OptStrong, BlockId(), d.idOf(objs[0])));
  test_assert(sc.remove(lib, d.scene, d.idOf(objs[0])).ok());
  x = r.one();
  test_assert(x.delta.members &&
              isCell(x, RefKind::OptStrong, d.idOf(objs[0]), BlockId()));

  /* Link 20, read, link 1, read: the last is seen. */
  test_assert(
      sc.addMany(lib, d.scene, std::span<const BlockHandle>(objs.data(), 20)).ok());
  x = r.one();
  test_assert(is(x, lib, d.scene, ChangeKinds::Refs) && isRescan(x, true));
  test_assert(x.delta.kind == RefKind::OptStrong && !x.delta.anyKind);
  /* The add and remove above, read already, were the run's first two. */
  test_assert(x.epoch - x.firstEpoch == 21);
  test_assert(sc.add(lib, d.scene, objs[20]).ok());
  x = r.one();
  test_assert(isRescan(x, true) && x.epoch - x.firstEpoch == 22);

  /* A slot on the scene, OptStrong too, isn't a member cell: not absorbed. */
  test_assert(lib.setSlot(d.scene, kDoc, 1, d.idOf(objs[0]), RefKind::OptStrong).ok());
  x = r.one();
  test_assert(!x.delta.members &&
              isCell(x, RefKind::OptStrong, BlockId(), d.idOf(objs[0])));
  test_assert(lib.removeSlot(d.scene, kDoc, 1).ok());
  r.one();

  /* Select-all: one entry, Weak, no members. */
  Vector<BlockId> all;
  for (BlockHandle h : objs) {
    all.append(d.idOf(h));
  }
  sc.setSelection(lib, d.scene, all);
  x = r.one();
  test_assert(isRescan(x, false) && x.delta.kind == RefKind::Weak && x.h == d.scene);
  sc.setSelection(lib, d.scene, all); /* 21 out and 21 in */
  test_assert(isRescan(r.one(), false));

  /* removeMany and putBack, under 16: one delta each. */
  const BlockId some[] = {d.idOf(objs[3]), d.idOf(objs[5])};
  Result<Vector<Scene::Place>> places = sc.removeMany(lib, d.scene, some);
  Entries e;
  test_assert(places.ok() && r.read(e) && e.size() == 2);
  test_assert(e[0].delta.members && e[1].delta.members && !e[0].delta.from.isNull());
  test_assert(sc.putBack(lib,
                         d.scene,
                         std::span<const Scene::Place>(places->data(), places->size()))
                  .ok());
  test_assert(r.read(e) && e.size() == 2 && e[0].delta.members &&
              !e[1].delta.to.isNull());

  /* prune drops a member whose record went. */
  const BlockId gone = d.idOf(objs[7]);
  test_assert(lib.markDeleted(objs[7]).ok() && lib.destroyFromHistory(objs[7]).ok());
  bool destroyed = false;
  test_assert(r.read(e));
  for (const ChangeEntry &g : e) {
    destroyed |= g.kinds == ChangeKinds::Destroyed && g.id == gone;
  }
  test_assert(destroyed && sc.prune(lib, d.scene) == 1);
  x = r.one();
  test_assert(x.delta.members && isCell(x, RefKind::OptStrong, gone, BlockId()));

  /* A report through a handle that isn't the scene's names no owner. */
  const BlockHandle p = d.loose("p");
  test_assert(r.read(e));
  test_assert(sc.add(lib, objs[1], p).ok());
  test_assert(r.unnamed());
}

int main()
{
  test_operations();
  test_renormalize();
  test_cursor();
  test_overflow();
  test_deferred_sweep();
  test_deferred_load();
  test_load();
  test_duplicate();
  test_scene_members();
  return test_end();
}
