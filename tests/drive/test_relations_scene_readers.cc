/* The scene's readers of the relations index (docs/plans/2026-12-08-relations-index.md,
 * stage S4): the children that core.object.delete moves (detail::deletedChildren), the
 * objects that KeptWorlds remembers, and the lists of drivers that name a graph. Random
 * edits make parent chains and cycles among objects, blocks with a plain-id parent
 * (test.Host, whose provider has queryInterface, and test.Plain, whose provider hasn't),
 * a declared test type, overrides and queryInterface answers; after each, the readers are
 * compared with the whole-library walks they replaced, kept here as reference functions.
 * Then: one delete reads as many objects at any size, and the cases the index can't
 * answer alone (a block marked dirty while the library is busy, a reader during a
 * settle).
 */
#include "items_doc.h"

#include "coredcc/scene/children.h"
#include "coredcc/scene/kept_worlds.h"

#include "fuzz.h"

#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <vector>

using namespace relations_test;
using coredcc::detail::DeletedChild;
using coredcc::detail::HandleSet;
using coredcc::detail::KeptWorlds;
using coredcc_test::SplitMix64;

test_init;

namespace {

/* ---- the test's Transformables ---- */

/** What the test's Transformables share: how often one was read, and whose read throws.
 */
struct Counter {
  Runtime *rt = nullptr;
  int reads = 0;
  std::string throwing;

  void read(const std::string &name)
  {
    reads++;
    if (!throwing.empty() && throwing == name) {
      rt->setStickyError(Status::error(StatusCode::Internal, ("read: " + name).c_str()));
    }
  }
};

/** test.Counted: a parent in a reported cell, and declared so (declareParentReported). */
struct Counted {
  Counter *counter = nullptr;
  std::string name;
  RefCell parent{RefKind::Weak};
  ChannelBlock channels;

  void read(ObjectInfo &info, ChannelBlock &c) const
  {
    info = ObjectInfo();
    info.transformType = TypeId::of(kTrsTransform);
    info.parent = parent.target;
    c = channels;
    counter->read(name);
  }
  Status writeChannels(const ChannelBlock &c)
  {
    channels = c;
    return Status();
  }
  Status setParentId(const BlockId &id)
  {
    parent.target = id;
    return Status();
  }
  static lbt::Struct<Counted> *defineBindings()
  {
    auto *st = new lbt::Struct<Counted>("test::Counted", sizeof(Counted));
    BIND_STRUCT_METHOD(st, read, MARGS("info", "channels"));
    BIND_STRUCT_METHOD(st, writeChannels, MARGS("channels"));
    BIND_STRUCT_METHOD(st, setParentId, MARGS("parent"));
    return st;
  }
};

struct CountedProvider {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    v.visit(static_cast<Counted *>(b.clientData())->parent);
  }
  void destroy(const Datablock &b)
  {
    delete static_cast<Counted *>(b.clientData());
  }
  static lbt::Struct<CountedProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<CountedProvider>("test::CountedProvider",
                                                sizeof(CountedProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    return st;
  }
};

/** An override's or a queryInterface answer's Transformable: a plain-id parent. */
struct Parented {
  Counter *counter = nullptr;
  std::string name;
  BlockId parent;
  ChannelBlock channels;

  void read(ObjectInfo &info, ChannelBlock &c) const
  {
    info = ObjectInfo();
    info.transformType = TypeId::of(kTrsTransform);
    info.parent = parent;
    c = channels;
    counter->read(name);
  }
  Status writeChannels(const ChannelBlock &c)
  {
    channels = c;
    return Status();
  }
  Status setParentId(const BlockId &id)
  {
    parent = id;
    return Status();
  }
  static lbt::Struct<Parented> *defineBindings()
  {
    auto *st = new lbt::Struct<Parented>("test::Parented", sizeof(Parented));
    BIND_STRUCT_METHOD(st, read, MARGS("info", "channels"));
    BIND_STRUCT_METHOD(st, writeChannels, MARGS("channels"));
    BIND_STRUCT_METHOD(st, setParentId, MARGS("parent"));
    return st;
  }
};

const TypeId kCounted = TypeId::of("test.Counted");
const InterfaceId kTransformable = InterfaceId::of(Transformable::ifaceName);

/* Before World, so that they outlive the Library. */
struct Kept {
  Counter counter;
  std::deque<Parented> overrides;
  std::map<std::string, Parented> answers; /* queryInterface's, by block name */
};

struct SceneWorld : Kept, World {
  SceneWorld()
  {
    counter.rt = &rt;
    const std::string impl = "test.Counted#provider";
    must(registerImpl<BlockProvider, CountedProvider>(rt, impl));
    Result<Owned<BlockProvider>> owned =
        own<BlockProvider>(rt, impl, litestl::alloc::New<CountedProvider>("provider"));
    must(owned.status());
    BlockTypeInfo info;
    info.name = "test.Counted";
    info.client = ClientId::of(kCoredccClient);
    info.dataStruct = StructId::of("test.Counted");
    info.storage = BlockStorage::Transient;
    must(rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).status());
    ApiStruct st("test.Counted");
    st.parent(StructId::of(kSceneObjectStruct));
    must(rt.ext<ApiRegistry>().add(std::move(st)).status());
    must(registerImpl<Transformable, Counted>(rt, "test.Counted"));
    declareParentReported(rt, kCounted);
    must(registerImpl<Transformable, Parented>(rt, "test.Parented"));
    addSlotType("test.Plain", litestl::alloc::New<PlainProvider>("provider"));
    must(registerImpl<Transformable, Host>(rt, "test.Plain")); /* not declared */
    query = [this](const Datablock &b, InterfaceId iface) {
      auto it = answers.find(b.name().c_str());
      return iface == kTransformable && it != answers.end()
                 ? QueryAnswer{TypeId::of("test.Parented"), &it->second}
                 : QueryAnswer();
    };
  }
  BlockHandle counted(const char *name)
  {
    Counted *c = new Counted();
    c->counter = &counter;
    c->name = name;
    c->channels = trs->defaults();
    Result<BlockHandle> h = lib->create(kCounted, name, c);
    must(h.status());
    return *h;
  }
  Counted &countedOf(BlockHandle h)
  {
    return *static_cast<Counted *>(lib->get(h)->clientData());
  }
  /** A test.Host, or a test.Plain. */
  BlockHandle hostBlock(const char *name, const char *type = "test.Host")
  {
    const BlockHandle h = addSlot<Host>(type, name);
    hostRaw(h).info.transformType = TypeId::of(kTrsTransform);
    hostRaw(h).channels = trs->defaults();
    hostRaw(h).onRead = [this, n = std::string(name)](ObjectInfo &) { counter.read(n); };
    return h;
  }
  Parented &parented(const char *name)
  {
    Parented &p = overrides.emplace_back();
    p.counter = &counter;
    p.name = name;
    p.channels = trs->defaults();
    return p;
  }
};

/* ---- the walks the readers replaced ---- */

/* DeleteObjects::children before S4: every Live block. */
Status oldChildren(const Library &lib,
                   const HandleSet &gone,
                   double time,
                   Vector<DeletedChild> &out)
{
  Vector<BlockHandle> all;
  lib.forEach([&](BlockHandle h, const Datablock &b) {
    if (b.state() == BlockState::Live && !gone.lookup_ptr(h)) {
      all.append(h);
    }
  });
  detail::StateCache states(lib, time);
  detail::Ancestry ancestry(lib, gone);
  for (BlockHandle h : all) {
    const Transformable t = lib.query<Transformable>(h);
    if (!t || !t.hasSetParentId()) {
      continue;
    }
    Result<ObjectRead> r = readObject(lib, h);
    if (!r.ok()) {
      return r.status();
    }
    const BlockHandle p = detail::liveParent(lib, r->info.parent);
    if (!p || !gone.lookup_ptr(p)) {
      continue;
    }
    Result<detail::Ancestry::Place> place = ancestry.place(h);
    Result<detail::Ancestry::Place> above = ancestry.place(p);
    Result<TransformState> world = states.state(h);
    if (!place.ok() || !above.ok() || !world.ok()) {
      return !place.ok() ? place.status() : !above.ok() ? above.status() : world.status();
    }
    out.append(DeletedChild{
        h, place->cycle ? BlockHandle() : above->outside, *world, place->parentDepth});
  }
  std::stable_sort(
      out.data(),
      out.data() + out.size(),
      [](const DeletedChild &a, const DeletedChild &b) { return a.depth < b.depth; });
  return Status();
}

/* KeptWorlds::remember before S4. */
Status oldKept(const Library &lib,
               const HandleSet &changing,
               double time,
               Vector<KeptWorlds::Place> &out)
{
  Vector<BlockHandle> all;
  lib.forEach([&](BlockHandle h, const Datablock &b) {
    if (b.state() == BlockState::Live) {
      all.append(h);
    }
  });
  detail::StateCache states(lib, time);
  detail::Ancestry ancestry(lib, changing);
  for (BlockHandle h : all) {
    if (!lib.query<Transformable>(h) || changing.lookup_ptr(h)) {
      continue;
    }
    Result<detail::Ancestry::Place> place = ancestry.place(h);
    if (!place.ok()) {
      return place.status();
    }
    if (place->within) {
      Result<TransformState> s = states.state(h);
      if (!s.ok()) {
        return s.status();
      }
      out.append(KeptWorlds::Place{h, s->world});
    }
  }
  return Status();
}

/* drive's listsNaming before S4. */
Vector<BlockHandle> oldListsNaming(const Library &lib, const BlockId &graph)
{
  Vector<BlockHandle> out;
  const TypeId type = TypeId::of(kDriverListType);
  lib.forEach([&](BlockHandle h, const Datablock &b) {
    const DriverList *l = b.type() == type && b.state() == BlockState::Live
                              ? DriverList::of(lib, h)
                              : nullptr;
    if (l && detail::placesOf(lib, *l, graph).size() > 0) {
      out.append(h);
    }
  });
  return out;
}

/* ---- answers as text ---- */

std::string nameOf(const Library &lib, BlockHandle h)
{
  return h ? lib.get(h)->name().c_str() : "-";
}

template <class T> std::string bits(const T &v)
{
  uint64_t hash = 1469598103934665603ull;
  const auto *p = reinterpret_cast<const unsigned char *>(&v);
  for (size_t i = 0; i < sizeof(T); i++) {
    hash = (hash ^ p[i]) * 1099511628211ull;
  }
  return std::to_string(hash % 100000);
}

std::string errorText(const Status &s)
{
  return std::string("error: ") + s.message();
}

std::string
childrenText(const Library &lib, const Status &s, const Vector<DeletedChild> &v)
{
  if (!s.ok()) {
    return errorText(s);
  }
  std::string out;
  for (const DeletedChild &c : v) {
    out += nameOf(lib, c.object) + ">" + nameOf(lib, c.parent) + "@" +
           std::to_string(c.depth) + "#" + bits(c.world) + ";";
  }
  return out;
}

std::string
keptText(const Library &lib, const Status &s, const Vector<KeptWorlds::Place> &v)
{
  if (!s.ok()) {
    return errorText(s);
  }
  std::string out;
  for (const KeptWorlds::Place &p : v) {
    out += nameOf(lib, p.object) + "#" + bits(p.world) + ";";
  }
  return out;
}

std::string listsText(const Library &lib, const Vector<BlockHandle> &v)
{
  std::string out;
  for (BlockHandle h : v) {
    out += nameOf(lib, h) + ";";
  }
  return out;
}

/* The readers, new (the index) or old (the walks), as text. */
std::string children(SceneWorld &w, const HandleSet &gone, bool now)
{
  Vector<DeletedChild> out;
  const Status s = now ? detail::deletedChildren(*w.lib, gone, 0.0, out)
                       : oldChildren(*w.lib, gone, 0.0, out);
  test_assert(!w.rt.hasStickyError());
  return childrenText(*w.lib, s, out);
}

std::string kept(SceneWorld &w, const HandleSet &changing, bool now)
{
  Vector<KeptWorlds::Place> out;
  Status s;
  if (now) {
    KeptWorlds k;
    s = k.remember(*w.lib, changing, 0.0);
    out = k.places();
  } else {
    s = oldKept(*w.lib, changing, 0.0, out);
  }
  test_assert(!w.rt.hasStickyError());
  return keptText(*w.lib, s, out);
}

std::string lists(SceneWorld &w, const BlockId &graph, bool now)
{
  return listsText(
      *w.lib, now ? detail::listsNaming(*w.lib, graph) : oldListsNaming(*w.lib, graph));
}

/* ---- the random edits ---- */

class Edits {
public:
  Edits(SceneWorld &w, uint64_t seed) : w_(w), lib_(*w.lib), rng_(seed)
  {
  }

  void run(int steps)
  {
    for (int i = 0; i < 6; i++) {
      newBlock();
    }
    newGraph();
    for (int step = 0; step < steps; step++) {
      edit();
      compare();
    }
  }

  int compared = 0;
  int nonEmpty = 0;
  int errors = 0;
  /* The old walk failed on a block that isn't a candidate, and the reader didn't. */
  int expected = 0;

private:
  SceneWorld &w_;
  Library &lib_;
  SplitMix64 rng_;
  std::vector<BlockHandle> handles_;
  std::vector<BlockHandle> graphs_;
  std::vector<BlockHandle> overridden_;
  int made_ = 0;
  int aliases_ = 0;

  std::string nextName(const char *prefix)
  {
    return prefix + std::to_string(made_++);
  }
  BlockHandle made(BlockHandle h)
  {
    handles_.push_back(h);
    return h;
  }
  BlockHandle pick(const std::vector<BlockHandle> &from)
  {
    return from.empty() ? BlockHandle() : from[rng_.below(uint32_t(from.size()))];
  }
  /** Blocks with a record, not Doomed, that pass `want`. */
  template <class Fn> std::vector<BlockHandle> blocks(Fn &&want)
  {
    std::vector<BlockHandle> out;
    for (BlockHandle h : handles_) {
      if (const Datablock *b = lib_.get(h);
          b && b->state() != BlockState::Doomed && want(*b))
      {
        out.push_back(h);
      }
    }
    return out;
  }
  BlockHandle live()
  {
    return pick(blocks([](const Datablock &b) { return b.state() == BlockState::Live; }));
  }
  /** Mostly a block that may be Transformable. */
  BlockHandle placed()
  {
    const BlockHandle h = pick(blocks([&](const Datablock &b) {
      return b.type() != kItem && b.type() != kMute &&
             b.type() != TypeId::of(kDriverListType) &&
             b.type() != TypeId::of(kGraphDefType);
    }));
    return h && rng_.below(8) ? h : pick(handles_);
  }
  /** A parent: mostly a block that may be Transformable; or null, an alias, no record. */
  BlockId parentId()
  {
    const uint32_t r = rng_.below(12);
    if (r == 0) {
      return BlockId();
    }
    if (r == 1) {
      return BlockId{ClientId::of(kCoredccClient), LocalId{99, 1 + rng_.below(3)}};
    }
    const BlockHandle h = placed();
    if (!h || !lib_.get(h)) {
      return BlockId();
    }
    BlockId id = lib_.get(h)->id();
    if (r == 2) {
      id.client = ClientId::of(("old." + std::to_string(rng_.below(3))).c_str());
    }
    return id;
  }

  void newBlock()
  {
    const uint32_t r = rng_.below(7);
    const std::string name = nextName(r == 0   ? "o"
                                      : r == 1 ? "h"
                                      : r == 2 ? "c"
                                      : r == 6 ? "p"
                                               : "s");
    BlockHandle h;
    if (r == 0 || r == 4) {
      h = w_.loose(name.c_str());
    } else if (r == 1) {
      h = w_.hostBlock(name.c_str());
    } else if (r == 6) {
      h = w_.hostBlock(name.c_str(), "test.Plain");
    } else if (r == 2 || r == 5) {
      h = w_.counted(name.c_str());
    } else {
      h = w_.shapeBlock(name.c_str(), 1.0);
      if (rng_.below(2)) {
        Parented &a = w_.answers[name];
        a.counter = &w_.counter;
        a.name = name;
        a.channels = w_.trs->defaults();
      }
    }
    made(h);
    if (r != 3 && rng_.below(3)) {
      w_.sc().add(lib_, w_.scene, h).ignore();
    }
  }
  void newItem()
  {
    const BlockHandle h = made(w_.item(nextName("i").c_str()));
    for (int n = 1 + int(rng_.below(2)); n > 0; n--) {
      w_.addCell(h, w_.cellsOf(h).cells, RefKind::Weak, parentId());
    }
  }
  void newGraph()
  {
    const BlockHandle list = w_.listBlock();
    const BlockHandle g = made(w_.graph(nextName("g").c_str(), false));
    graphs_.push_back(g);
    if (rng_.below(2)) {
      DriverList::of(lib_, list)->insert(lib_, list, lib_.get(g)->id()).ignore();
    }
  }
  void newList()
  {
    Result<BlockHandle> l = newDriverList(lib_);
    must(l.status());
    made(*l);
  }
  void editList()
  {
    const BlockHandle list = pick(blocks([](const Datablock &b) {
      return b.type() == TypeId::of(kDriverListType) && b.state() == BlockState::Live;
    }));
    const BlockHandle g = pick(graphs_);
    DriverList *l = list ? DriverList::of(lib_, list) : nullptr;
    if (!l || !g || !lib_.get(g)) {
      return;
    }
    BlockId id = lib_.get(g)->id();
    if (rng_.below(4) == 0) {
      id.client = ClientId::of(("old." + std::to_string(rng_.below(3))).c_str());
    }
    if (rng_.below(2)) {
      l->insertCell(lib_, list, id, -1).ignore();
    } else {
      l->remove(lib_, list, id).status().ignore();
    }
  }
  void setParent()
  {
    const BlockHandle h = placed();
    const Datablock *b = h ? lib_.get(h) : nullptr;
    if (!b || b->state() == BlockState::Doomed) {
      return;
    }
    const BlockId to = rng_.below(10) == 0 ? b->id() : parentId(); /* itself: a cycle */
    if (b->type() == TypeId::of("test.Host") || b->type() == TypeId::of("test.Plain")) {
      w_.hostRaw(h).info.parent = to; /* a plain id: nothing to report */
    } else if (auto it = w_.answers.find(b->name().c_str()); it != w_.answers.end()) {
      it->second.parent = to;
    } else if (b->state() == BlockState::Live) {
      writeParent(*w_.ctx, h, to).ignore(); /* an override's, or a reported cell */
    }
  }
  void editOverride()
  {
    const std::vector<BlockHandle> on =
        blocks([&](const Datablock &b) { return b.hasFlag(BlockFlags::HasOverrides); });
    if (!on.empty() && rng_.below(3) == 0) {
      lib_.clearOverride(pick(on), kTransformable);
      return;
    }
    const BlockHandle h = rng_.below(4) ? placed() : pick(handles_);
    if (!h || !lib_.get(h)) {
      return;
    }
    Parented &p = w_.parented(lib_.get(h)->name().c_str());
    p.parent = parentId();
    const IfaceRef ref(w_.rt.ifaces().find(TypeId::of("test.Parented"), kTransformable),
                       &p);
    lib_.setOverride(h, kTransformable, ref).ignore();
  }
  void deleteOrRestore()
  {
    const BlockHandle h = pick(handles_);
    const Datablock *b = h ? lib_.get(h) : nullptr;
    if (!b || h == w_.scene) {
      return;
    }
    if (b->state() == BlockState::InHistory) {
      must(lib_.restoreFromHistory(h));
    } else if (b->state() != BlockState::Doomed) {
      must(lib_.markDeleted(h));
    }
  }
  void throwing()
  {
    const BlockHandle h = rng_.below(3) ? BlockHandle() : placed();
    w_.counter.throwing = h && lib_.get(h) ? lib_.get(h)->name().c_str() : "";
  }
  void addAlias()
  {
    if (aliases_ < 3) {
      const std::string alias = "old." + std::to_string(aliases_++);
      const char *const names[] = {alias.c_str()};
      must(w_.rt.ext<ClientRegistry>().add(kCoredccClient, names).status());
    }
  }

  void edit()
  {
    const uint32_t r = rng_.below(100);
    if (r < 14) {
      newBlock();
    } else if (r < 18) {
      newItem();
    } else if (r < 20) {
      newGraph();
    } else if (r < 21) {
      newList();
    } else if (r < 27) {
      editList();
    } else if (r < 62) {
      setParent();
    } else if (r < 72) {
      editOverride();
    } else if (r < 86) {
      deleteOrRestore();
    } else if (r < 96) {
      throwing();
    } else if (r < 97) {
      addAlias();
    }
  }

  /* `run(now)` gives a reader's answer. Where the old walk failed on a block that the
   * reader doesn't read, the reader must give what the walk gives without the failure. */
  template <class Fn> void same(const char *what, Fn &&run)
  {
    const std::string got = run(true), want = run(false);
    compared++;
    nonEmpty += got.empty() ? 0 : 1;
    errors += got.rfind("error: ", 0) == 0 ? 1 : 0;
    if (got == want) {
      return;
    }
    if (want.rfind("error: ", 0) == 0 && got.rfind("error: ", 0) != 0 &&
        !alwaysRead(w_.counter.throwing))
    {
      const std::string thrower = std::exchange(w_.counter.throwing, "");
      const std::string calm = run(false);
      w_.counter.throwing = thrower;
      if (got == calm) {
        expected++;
        return;
      }
    }
    fprintf(stderr, "%s: got '%s', want '%s'\n", what, got.c_str(), want.c_str());
    test_assert(false);
  }
  /** Whether the readers read the block of that name whatever they look for: one whose
   * parent the index may not know. */
  bool alwaysRead(const std::string &name)
  {
    for (BlockHandle h :
         blocks([&](const Datablock &b) { return name == b.name().c_str(); }))
    {
      const TypeId t = lib_.get(h)->type();
      bool overridden = false;
      lib_.forEachOverride(h, [&](InterfaceId i, const IfaceRef &) {
        overridden = overridden || i == kTransformable;
      });
      if (overridden || t == TypeId::of("test.Host") || t == TypeId::of("test.Plain") ||
          t == TypeId::of("test.Shape"))
      {
        return true;
      }
    }
    return false;
  }
  HandleSet someBlocks()
  {
    HandleSet set;
    for (int n = 1 + int(rng_.below(3)); n > 0; n--) {
      if (const BlockHandle h = rng_.below(5) ? placed() : live();
          h && lib_.get(h) && lib_.get(h)->state() == BlockState::Live)
      {
        set.add(h, 0);
      }
    }
    return set;
  }

  void compare()
  {
    const Status audit = lib_.auditRelations();
    if (!audit.ok()) {
      fprintf(stderr, "audit: %s\n", audit.message());
    }
    test_assert(audit.ok());
    for (int i = 0; i < 2; i++) {
      const HandleSet gone = someBlocks();
      same("children", [&](bool now) { return children(w_, gone, now); });
      const HandleSet changing = someBlocks();
      same("kept worlds", [&](bool now) { return kept(w_, changing, now); });
    }
    for (BlockHandle g : graphs_) {
      if (const Datablock *b = lib_.get(g)) {
        BlockId id = b->id();
        same("lists", [&](bool now) { return lists(w_, id, now); });
        id.client = ClientId::of("old.0"); /* an alias, once one is registered */
        same("lists by an alias", [&](bool now) { return lists(w_, id, now); });
      }
    }
  }
};

void testRandomEdits()
{
  int compared = 0, nonEmpty = 0, errors = 0, expected = 0;
  const int steps = 300 * coredcc_test::testScale();
  for (uint64_t seed = 1; seed <= 12; seed++) {
    SceneWorld w;
    Edits e(w, seed * 104729);
    e.run(steps);
    compared += e.compared;
    nonEmpty += e.nonEmpty;
    errors += e.errors;
    expected += e.expected;
  }
  /* The cases the comparison is about happened. */
  fprintf(stderr,
          "compared %d, not empty %d, errors %d, old walk only failed %d\n",
          compared,
          nonEmpty,
          errors,
          expected);
  test_assert(nonEmpty > compared / 5 && errors > 50 && expected > 50);
}

/* ---- what one delete reads ---- */

struct Read {
  int reads = 0;
  uint64_t cells = 0;
  uint64_t fullBuilds = 0;
};

/* `fillers` test.Counted in the scene, in chains of four, and one more chain a > b > c;
 * deleting b keeps c's world. Counts the objects read and the cells the index enumerated.
 */
Read oneDelete(int fillers)
{
  SceneWorld w;
  Library &lib = *w.lib;
  BlockHandle prev;
  for (int i = 0; i < fillers; i++) {
    const BlockHandle f = w.counted(("f" + std::to_string(i)).c_str());
    must(w.sc().add(lib, w.scene, f));
    if (i % 4) {
      must(writeParent(*w.ctx, f, lib.get(prev)->id()));
    }
    prev = f;
  }
  const BlockHandle a = w.counted("a"), b = w.counted("b"), c = w.counted("c");
  for (BlockHandle h : {a, b, c}) {
    must(w.sc().add(lib, w.scene, h));
  }
  must(writeParent(*w.ctx, b, w.idOf(a)));
  must(writeParent(*w.ctx, c, w.idOf(b)));
  test_assert(lib.auditRelations().ok());
  w.select({b});
  const RelationsStats before = lib.relationsStats();
  w.counter.reads = 0;
  w.ok(kDeleteObjectCommand);
  Read out;
  out.reads = w.counter.reads;
  out.cells = lib.relationsStats().cells - before.cells;
  out.fullBuilds = lib.relationsStats().fullBuilds - before.fullBuilds;
  test_assert(w.countedOf(c).parent.target == w.idOf(a));
  return out;
}

void testBoundedByChildren()
{
  const Read small = oneDelete(40), large = oneDelete(2000);
  fprintf(stderr,
          "reads %d and %d, cells %d and %d\n",
          small.reads,
          large.reads,
          int(small.cells),
          int(large.cells));
  test_assert(small.fullBuilds == 0 && large.fullBuilds == 0);
  test_assert(small.reads == large.reads && small.reads > 0);
  test_assert(small.cells == large.cells);
}

/* ---- what the index can't answer alone ---- */

/* While the library is busy nothing settles: a block marked dirty then is enumerated by
 * the readers themselves. During a sweep, a weak-lost hook moves x from under p to under
 * q and reports it; the readers, called from the hook, find x under q. */
void testDirtyWhileBusy()
{
  SceneWorld w;
  Library &lib = *w.lib;
  const BlockHandle p = w.counted("p"), q = w.counted("q"), x = w.counted("x");
  must(writeParent(*w.ctx, x, w.idOf(p)));
  const BlockHandle dying = w.item("dying"), user = w.item("user");
  w.addCell(user, w.cellsOf(user).cells, RefKind::Weak, w.idOf(dying));
  must(lib.markDeleted(dying));
  test_assert(lib.auditRelations().ok());
  std::string got, want, gotKept, wantKept;
  w.hooks.onLost = [&]() {
    test_assert(lib.busy());
    w.countedOf(x).parent.target = w.idOf(q);
    lib.noteRefsChanged(x);
    HandleSet under;
    under.add(q, 0);
    got = children(w, under, true);
    want = children(w, under, false);
    gotKept = kept(w, under, true);
    wantKept = kept(w, under, false);
    w.hooks.onLost = nullptr;
  };
  must(lib.destroyFromHistory(dying));
  test_assert(sameText(got, want, "children while busy"));
  test_assert(sameText(gotKept, wantKept, "kept worlds while busy"));
  test_assert(got.rfind("x>-@", 0) == 0 && gotKept.rfind("x#", 0) == 0);
  test_assert(lib.auditRelations().ok());
}

/* A provider calls the readers during a full rebuild: the old tables are no answer, so
 * the readers walk. x's parent and a list's cell were written behind the index's back,
 * then everything was reported changed. */
void testReaderDuringSettle()
{
  SceneWorld w;
  Library &lib = *w.lib;
  const BlockHandle v = w.item("v");
  const BlockHandle p = w.counted("p"), x = w.counted("x");
  const BlockHandle list = w.listBlock(), g = w.graph("g", false);
  test_assert(lib.auditRelations().ok());
  w.countedOf(x).parent.target = w.idOf(p);
  RefCell cell(RefKind::OptStrong);
  cell.target = w.idOf(g);
  const_cast<Vector<RefCell> &>(DriverList::of(lib, list)->cells()).append(cell);
  lib.noteRefsChanged(); /* a full rebuild: v is enumerated first */
  std::string got, want, gotLists, wantLists;
  bool asked = false;
  w.hooks.onEnumerate = [&]() {
    if (!std::exchange(asked, true)) {
      HandleSet under;
      under.add(p, 0);
      got = children(w, under, true);
      want = children(w, under, false);
      gotLists = lists(w, w.idOf(g), true);
      wantLists = lists(w, w.idOf(g), false);
    }
  };
  test_assert(lib.usersOf(v).size() == 0);
  w.hooks.onEnumerate = nullptr;
  test_assert(asked);
  test_assert(sameText(got, want, "children during a settle"));
  test_assert(sameText(gotLists, wantLists, "lists during a settle"));
  test_assert(got.rfind("x>-@", 0) == 0 && gotLists == "Drivers;");
  test_assert(lib.auditRelations().ok());
}

} // namespace

int main()
{
  testRandomEdits();
  testBoundedByChildren();
  testDirtyWhileBusy();
  testReaderDuringSettle();
  return test_end();
}
