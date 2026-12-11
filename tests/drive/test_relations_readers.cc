/* The Library's readers of the relations index (docs/plans/2026-12-08-relations-index.md,
 * stage S3): usersOf, usesOf, deletePreview, and the lifetime code's strongUserOf,
 * strongUsersOf and noticeWeakLost. Random edits on a library of objects, a scene,
 * graphs, a list of drivers and blocks of the test's own types; after each, the answers
 * are compared with the whole-library walks they replaced, kept here as reference
 * functions. Then: the readers enumerate only the users, and two cases the index can't
 * answer alone (a block left dirty by a failed rescan, a reader called during a settle).
 */
#include "items_doc.h"

#include "coredcc/command/block_commands.h"

#include "fuzz.h"

#include <map>
#include <set>
#include <string>
#include <vector>

using namespace relations_test;
using coredcc_test::SplitMix64;

test_init;

namespace {

/* ---- the walks the readers replaced ---- */

const ClientRegistry &clientsOf(const Library &lib)
{
  return lib.runtime().ext<ClientRegistry>();
}

BlockId canonical(const Library &lib, const BlockId &id)
{
  return clientsOf(lib).canonical(id);
}

/** Every reference in the library, by canonical target: its users in pool order, with
 * their counts. What Library::buildRelations made before the index. */
struct Walk {
  std::map<BlockId, std::vector<RefUse>> uses;

  explicit Walk(const Library &lib)
  {
    lib.forEach([&](BlockHandle h, const Datablock &) {
      lib.forEachRef(h,
                     [&](RefCell &cell) {
                       if (cell.target.isNull()) {
                         return;
                       }
                       std::vector<RefUse> &v = uses[canonical(lib, cell.target)];
                       if (v.empty() || !(v.back().user == h)) {
                         v.push_back(RefUse{h, RefCounts()});
                       }
                       v.back().counts.of(cell.kind)++;
                     })
          .ignore();
    });
  }
  const std::vector<RefUse> &of(const BlockId &id) const
  {
    static const std::vector<RefUse> none;
    auto it = uses.find(id);
    return it == uses.end() ? none : it->second;
  }
};

/* deletePreview before S3, with the walk's users in place of usersOf. */
std::vector<BlockHandle> oldDeletePreview(const Library &lib,
                                          const Walk &walk,
                                          const std::vector<BlockHandle> &targets)
{
  std::vector<BlockHandle> out;
  std::set<uint32_t> in;
  const auto add = [&](BlockHandle h) {
    if (lib.get(h) && in.insert(h.index).second) {
      out.push_back(h);
    }
  };
  for (BlockHandle h : targets) {
    add(h);
  }
  std::map<BlockId, std::set<uint32_t>> strong;
  std::set<uint32_t> scanned;
  for (size_t i = 0; i < out.size(); i++) {
    const BlockId gone = lib.get(out[i])->id();
    for (const RefUse &use : walk.of(canonical(lib, gone))) {
      const BlockHandle user = use.user;
      const BlockState state = lib.get(user)->state();
      if (in.count(user.index) ||
          (state != BlockState::Live && state != BlockState::Placeholder))
      {
        continue;
      }
      if (scanned.insert(user.index).second) {
        lib.forEachRef(user,
                       [&](RefCell &cell) {
                         if (cell.kind == RefKind::Strong && !cell.target.isNull()) {
                           strong[canonical(lib, cell.target)].insert(user.index);
                         }
                       })
            .ignore();
      }
      auto it = strong.find(gone);
      if (it != strong.end() && it->second.count(user.index)) {
        add(user);
      }
    }
  }
  return out;
}

/* strongUserOf before S3. */
const Datablock *oldStrongUserOf(const Library &lib, const BlockId &id)
{
  const Datablock *found = nullptr;
  lib.forEach([&](BlockHandle h, const Datablock &u) {
    if (found || u.state() == BlockState::InHistory) {
      return;
    }
    lib.forEachRef(h,
                   [&](RefCell &cell) {
                     if (cell.kind == RefKind::Strong && !cell.target.isNull() &&
                         canonical(lib, cell.target) == id)
                     {
                       found = &u;
                     }
                   })
        .ignore();
  });
  return found;
}

/* noticeWeakLost before S3, as the hooks would log it. `gone`: users that went Doomed
 * since (forEach skips them). */
std::string oldWeakLost(World &w,
                        const std::vector<BlockHandle> &lost,
                        const std::set<uint32_t> &gone = {})
{
  const Library &lib = *w.lib;
  std::set<BlockId> dying;
  for (BlockHandle h : lost) {
    if (lib.get(h)->state() != BlockState::Doomed) {
      dying.insert(canonical(lib, lib.get(h)->id()));
    }
  }
  std::string log;
  if (dying.empty()) {
    return log;
  }
  lib.forEach([&](BlockHandle user, const Datablock &u) {
    if (gone.count(user.index) || dying.count(canonical(lib, u.id()))) {
      return;
    }
    const auto note = [&](const char *prefix, RefCell &cell) {
      if (cell.kind == RefKind::Weak && !cell.target.isNull() &&
          dying.count(canonical(lib, cell.target)))
      {
        log += std::string(prefix) + u.name().c_str() + ">" +
               lib.get(lib.find(cell.target))->name().c_str() + ";";
      }
    };
    if (u.type() == kItem && u.dataState() == BlockState::Live) {
      lib.forEachDataRef(user, [&](RefCell &cell) { note("p:", cell); }).ignore();
    }
    lib.forEachAttachment(user, [&](TypeId type, void *data) {
      if (type == kTag) {
        for (RefCell &cell : static_cast<Cells *>(data)->cells) {
          note("a:", cell);
        }
      }
    });
  });
  return log;
}

/** What destroyFromHistory(blocks) did before S3: its error and the hooks' log. */
struct OldDestroy {
  std::string error;
  std::string log;
};

OldDestroy oldDestroy(World &w, const std::vector<BlockHandle> &blocks)
{
  const Library &lib = *w.lib;
  /* strongUsersOf */
  std::map<BlockId, const Datablock *> users;
  for (BlockHandle h : blocks) {
    if (const Datablock *b = lib.get(h)) {
      users[b->id()] = nullptr;
    }
  }
  lib.forEach([&](BlockHandle h, const Datablock &u) {
    if (u.state() == BlockState::InHistory) {
      return;
    }
    lib.forEachRef(h,
                   [&](RefCell &cell) {
                     if (cell.kind == RefKind::Strong && !cell.target.isNull()) {
                       auto it = users.find(canonical(lib, cell.target));
                       if (it != users.end() && !it->second) {
                         it->second = &u;
                       }
                     }
                   })
        .ignore();
  });
  OldDestroy out;
  const auto refuse = [&](const std::string &what) {
    if (out.error.empty()) {
      out.error = "destroyFromHistory: " + what;
    }
  };
  std::vector<BlockHandle> pinned, unpinned;
  std::set<uint32_t> seen;
  for (BlockHandle h : blocks) {
    const Datablock *b = lib.get(h);
    if (!b) {
      refuse("no such block");
      continue;
    }
    if (b->state() != BlockState::InHistory) {
      refuse(std::string("block '") + b->name().c_str() + "' is " +
             blockStateName(b->state()) + ", not InHistory");
      continue;
    }
    if (const Datablock *u = users[b->id()]) {
      refuse("'" + std::string(u->name().c_str()) + "' still holds a Strong ref to '" +
             b->name().c_str() + "'");
      continue;
    }
    if (seen.insert(h.index).second) {
      (b->pins(PinKind::Host) > 0 ? pinned : unpinned).push_back(h);
    }
  }
  std::set<uint32_t> doomed;
  for (BlockHandle h : pinned) {
    doomed.insert(h.index);
  }
  out.log = oldWeakLost(w, pinned) + oldWeakLost(w, unpinned, doomed);
  return out;
}

/* ---- comparing ---- */

bool sameUses(const Library &lib, BlockHandle target, const Walk &walk)
{
  const std::vector<RefUse> &want = walk.of(canonical(lib, lib.get(target)->id()));
  const Vector<RefUse> uses = lib.usesOf(target);
  const Vector<BlockHandle> users = lib.usersOf(target);
  bool same = uses.size() == want.size() && users.size() == uses.size();
  for (int i = 0; same && i < int(want.size()); i++) {
    same = uses[i].user == want[size_t(i)].user && users[i] == want[size_t(i)].user &&
           uses[i].counts == want[size_t(i)].counts;
  }
  if (!same) {
    fprintf(stderr,
            "users of '%s' differ from the walk's\n",
            lib.get(target)->name().c_str());
  }
  return same;
}

bool samePreview(const Library &lib, const Walk &walk, const std::vector<BlockHandle> &t)
{
  const std::vector<BlockHandle> want = oldDeletePreview(lib, walk, t);
  const Vector<BlockHandle> got =
      deletePreview(lib, std::span<const BlockHandle>(t.data(), t.size()));
  bool same = got.size() == want.size();
  for (int i = 0; same && i < int(want.size()); i++) {
    same = got[i] == want[size_t(i)];
  }
  if (!same) {
    fprintf(stderr,
            "deletePreview of '%s': %d blocks, the walk's %d\n",
            lib.get(t[0])->name().c_str(),
            int(got.size()),
            int(want.size()));
  }
  return same;
}

bool sameText(const std::string &got, const std::string &want, const char *what)
{
  if (got == want) {
    return true;
  }
  fprintf(stderr, "%s: got '%s', want '%s'\n", what, got.c_str(), want.c_str());
  return false;
}

/* ---- the random edits ---- */

class Edits {
public:
  Edits(World &w, uint64_t seed) : w_(w), lib_(*w.lib), rng_(seed)
  {
  }

  void run(int steps)
  {
    for (int i = 0; i < 12; i++) {
      newItem();
    }
    for (int i = 0; i < 4; i++) {
      newObject();
    }
    newGraph();
    for (int step = 0; step < steps; step++) {
      edit();
      compare();
    }
    for (auto &[index, pins] : pins_) {
      for (; pins > 0; pins--) {
        lib_.unpin(handles_[index]);
      }
    }
  }

  int destroyed = 0;
  int refused = 0;
  int resurrected = 0;
  int hookCalls = 0;

private:
  World &w_;
  Library &lib_;
  SplitMix64 rng_;
  std::vector<BlockHandle> handles_; /* every block made, by handle index */
  std::vector<BlockHandle> graphs_;
  std::vector<std::pair<BlockHandle, NodeId>> nodes_;
  std::map<uint32_t, int> pins_; /* the test's Host pins, by handle index */
  int made_ = 0;
  int aliases_ = 0;

  void made(BlockHandle h)
  {
    if (handles_.size() <= h.index) {
      handles_.resize(h.index + 1);
    }
    handles_[h.index] = h;
  }
  /** Blocks with a record, Doomed ones included, that pass `want`. */
  template <class Fn> std::vector<BlockHandle> blocks(Fn &&want)
  {
    std::vector<BlockHandle> out;
    for (BlockHandle h : handles_) {
      if (const Datablock *b = h ? lib_.get(h) : nullptr; b && want(*b)) {
        out.push_back(h);
      }
    }
    return out;
  }
  BlockHandle pick(const std::vector<BlockHandle> &from)
  {
    return from.empty() ? BlockHandle() : from[rng_.below(uint32_t(from.size()))];
  }
  BlockHandle anyBlock()
  {
    return pick(blocks([](const Datablock &) { return true; }));
  }
  BlockHandle ofType(TypeId type, bool live)
  {
    return pick(blocks([&](const Datablock &b) {
      return b.type() == type && (!live || b.state() == BlockState::Live);
    }));
  }
  bool protectedBlock(BlockHandle h)
  {
    return h == w_.scene || h == DriverList::find(lib_);
  }
  /** A target: a block (any state), the same under an alias of its client, or an id
   * with no record. */
  BlockId target()
  {
    const uint32_t r = rng_.below(10);
    const BlockHandle h = r == 2 ? pick(blocks([](const Datablock &b) {
      return b.state() == BlockState::Doomed;
    }))
                                 : anyBlock();
    if (!h || r == 0) {
      return BlockId{ClientId::of(kCoredccClient), LocalId{99, 1 + rng_.below(4)}};
    }
    BlockId id = lib_.get(h)->id();
    if (r == 1) {
      id.client = ClientId::of(("old." + std::to_string(rng_.below(3))).c_str());
    }
    return id;
  }
  RefKind kind()
  {
    const uint32_t r = rng_.below(4);
    return r == 0 ? RefKind::Strong : (r == 1 ? RefKind::OptStrong : RefKind::Weak);
  }
  std::string nextName(const char *prefix)
  {
    return prefix + std::to_string(made_++);
  }

  void newItem()
  {
    const std::string name = nextName("i");
    const BlockHandle h = w_.item(name.c_str(), rng_.below(4) ? kItem : kMute);
    made(h);
    for (int n = int(rng_.below(4)); n > 0; n--) {
      w_.addCell(h, w_.cellsOf(h).cells, kind(), target());
    }
  }
  void newObject()
  {
    const std::string name = nextName("o");
    const BlockHandle h = w_.loose(name.c_str());
    made(h);
    if (Scene *scene = Scene::of(lib_, w_.scene); scene && rng_.below(3)) {
      must(scene->add(lib_, w_.scene, h));
    }
  }
  void newGraph()
  {
    const std::string name = nextName("g");
    const BlockHandle g =
        w_.graph(name.c_str(), DriverList::of(lib_, DriverList::find(lib_)));
    made(g);
    graphs_.push_back(g);
    made(DriverList::find(lib_));
    made(w_.scene);
  }
  /** One of an item's cell lists: its data's, or an attachment's. */
  std::vector<RefCell> *cellList(BlockHandle h)
  {
    const Datablock *b = lib_.get(h);
    if (rng_.below(3) == 0) {
      for (TypeId t : {kTag, kQuiet}) {
        if (void *a = lib_.attachment(h, t)) {
          return &static_cast<Cells *>(a)->cells;
        }
      }
    }
    return b->type() == kItem || b->type() == kMute ? &w_.cellsOf(h).cells : nullptr;
  }

  void editCells()
  {
    const BlockHandle h = pick(blocks([](const Datablock &b) {
      return (b.type() == kItem || b.type() == kMute) && b.state() != BlockState::Doomed;
    }));
    std::vector<RefCell> *cells = h ? cellList(h) : nullptr;
    if (!cells) {
      return;
    }
    const uint32_t r = rng_.below(3);
    if (r == 0 || cells->empty()) {
      w_.addCell(h, *cells, kind(), target());
    } else if (r == 1) {
      const size_t i = rng_.below(uint32_t(cells->size()));
      lib_.noteRefRemoved(h, (*cells)[i]);
      cells->erase(cells->begin() + int64_t(i));
    } else {
      RefCell &cell = (*cells)[rng_.below(uint32_t(cells->size()))];
      const BlockId to = target();
      if (!(cell.kind == RefKind::Strong && to.isNull())) {
        must(lib_.writeRef(h, cell, to));
      }
    }
  }
  void editSlotOrAttachment()
  {
    const BlockHandle h = pick(blocks([](const Datablock &b) {
      return b.state() != BlockState::Doomed && b.dataState() != BlockState::Placeholder;
    }));
    if (!h) {
      return;
    }
    switch (rng_.below(4)) {
    case 0:
      must(lib_.setSlot(h, kItem, rng_.below(3), target(), kind()));
      break;
    case 1:
      if (lib_.slot(h, kItem, 0)) {
        must(lib_.removeSlot(h, kItem, 0));
      }
      break;
    default: {
      const TypeId t = rng_.below(2) ? kTag : kQuiet;
      if (lib_.hasAttachment(h, t)) {
        Result<void *> data = lib_.detach(h, t);
        must(data.status());
        delete static_cast<Cells *>(*data);
        break;
      }
      Cells *c = new Cells();
      for (int n = 1 + int(rng_.below(2)); n > 0; n--) {
        RefCell cell(rng_.below(3) ? RefKind::Weak : kind());
        must(lib_.initRef(cell, target()));
        c->cells.push_back(cell);
      }
      must(lib_.attach(h, t, c));
    }
    }
  }
  void editScene()
  {
    const BlockHandle o = ofType(TypeId::of(kObjectType), false);
    Scene *scene = Scene::of(lib_, w_.scene);
    if (!o) {
      return;
    }
    switch (rng_.below(3)) {
    case 0:
      writeParent(*w_.ctx, o, rng_.below(4) ? target() : BlockId()).ignore();
      break;
    case 1:
      if (scene && !scene->contains(lib_, o)) {
        scene->add(lib_, w_.scene, o).ignore();
      } else if (scene) {
        scene->remove(lib_, w_.scene, lib_.get(o)->id()).status().ignore();
      }
      break;
    default:
      if (scene) {
        Vector<BlockId> ids;
        ids.append(lib_.get(o)->id());
        scene->setSelection(lib_, w_.scene, ids);
      }
    }
  }
  void editGraph()
  {
    const BlockHandle g = pick(graphs_);
    GraphDef *def = g ? graphDefOf(lib_, g) : nullptr;
    const uint32_t r = rng_.below(4);
    if (r == 0 || !def) {
      if (DriverList *list = DriverList::of(lib_, DriverList::find(lib_)); list && g) {
        const BlockHandle self = DriverList::find(lib_);
        if (rng_.below(2)) {
          list->insert(lib_, self, lib_.get(g)->id()).ignore();
        } else {
          list->remove(lib_, self, lib_.get(g)->id()).status().ignore();
        }
      }
      return;
    }
    if (r == 1 || nodes_.empty()) {
      Result<NodeId> n = def->addNode(kStateNode);
      must(n.status());
      nodes_.push_back({g, *n});
    }
    const auto [owner, node] = nodes_[rng_.below(uint32_t(nodes_.size()))];
    if (GraphDef *d = graphDefOf(lib_, owner)) {
      d->setParam(node, "object", pointerTo(target())).ignore();
    }
  }
  void addPlaceholder()
  {
    PlaceholderInfo info;
    info.typeName = "gone.Widget";
    const std::string name = nextName("ph");
    info.name = name.c_str();
    for (int n = int(rng_.below(3)); n > 0; n--) {
      RefCell row(kind());
      row.target = canonical(lib_, target());
      info.payload.refs.append(row);
    }
    Result<BlockHandle> h = lib_.addPlaceholder(
        BlockId{ClientId::of(kCoredccClient), LocalId{98, uint64_t(made_)}},
        std::move(info));
    must(h.status());
    made(*h);
  }
  void relinkPlaceholder()
  {
    const BlockHandle h = pick(blocks([&](const Datablock &b) {
      return b.dataState() == BlockState::Placeholder && b.state() != BlockState::Doomed;
    }));
    const Vector<RefCell> *rows = h ? lib_.refTable(h) : nullptr;
    if (rows && rows->size() > 0) {
      must(lib_.relinkRef(h, int(rng_.below(uint32_t(rows->size()))), target()));
    }
  }
  void hostChange()
  {
    const BlockHandle h = pick(blocks([](const Datablock &b) {
      return (b.type() == kItem || b.type() == kMute) && b.state() != BlockState::Doomed;
    }));
    if (!h) {
      return;
    }
    const BlockId id = lib_.get(h)->id();
    if (lib_.get(h)->dataState() == BlockState::Detached) {
      must(lib_.onHostRestored(id));
    } else if (lib_.get(h)->dataState() == BlockState::Live) {
      must(lib_.onHostDestroyed(id));
    }
  }
  void deleteOrRestore()
  {
    const BlockHandle h = anyBlock();
    if (!h) {
      return;
    }
    const BlockState s = lib_.get(h)->state();
    if (s == BlockState::InHistory) {
      must(lib_.restoreFromHistory(h));
    } else if (s != BlockState::Doomed) {
      must(lib_.markDeleted(h));
    }
  }
  void pinOrUnpin()
  {
    if (rng_.below(2) || pins_.empty()) {
      /* Mostly deleted ones, which a destroy then dooms. */
      const BlockHandle h = rng_.below(4) ? pick(blocks([](const Datablock &b) {
        return b.state() == BlockState::InHistory;
      }))
                                          : anyBlock();
      if (h && lib_.get(h)->state() != BlockState::Doomed) {
        lib_.pin(h);
        pins_[h.index]++;
      }
      return;
    }
    auto it = pins_.begin();
    std::advance(it, rng_.below(uint32_t(pins_.size())));
    const BlockHandle h = handles_[it->first];
    const Datablock *b = lib_.get(h);
    /* strongUserOf decides, when the last pin of a Doomed block goes. */
    const bool last =
        b && b->state() == BlockState::Doomed && b->pins(PinKind::Host) == 1;
    const BlockId id = b ? canonical(lib_, b->id()) : BlockId();
    const bool back = last && !lib_.find(id) && oldStrongUserOf(lib_, id);
    w_.hooks.log.clear();
    lib_.unpin(h);
    if (--it->second == 0) {
      pins_.erase(it);
    }
    test_assert(sameText(w_.hooks.log, "", "the hooks while unpinning"));
    if (last) {
      const Datablock *now = lib_.get(h);
      test_assert(back ? now && now->state() == BlockState::InHistory : !now);
      resurrected += back ? 1 : 0;
      destroyed += back ? 0 : 1;
    }
  }
  void destroy()
  {
    std::vector<BlockHandle> chosen;
    const std::vector<BlockHandle> deleted =
        blocks([](const Datablock &b) { return b.state() == BlockState::InHistory; });
    for (int n = 1 + int(rng_.below(3)); n > 0 && !deleted.empty(); n--) {
      const BlockHandle h = pick(deleted);
      if (!protectedBlock(h)) {
        chosen.push_back(h);
      }
    }
    if (rng_.below(6) == 0) {
      const BlockHandle h = anyBlock(); /* maybe one that isn't InHistory: an error */
      if (h && !protectedBlock(h)) {
        chosen.push_back(h);
      }
    }
    if (chosen.empty()) {
      return;
    }
    const OldDestroy want = oldDestroy(w_, chosen);
    w_.hooks.log.clear();
    const Status s = lib_.destroyFromHistory(
        std::span<const BlockHandle>(chosen.data(), chosen.size()));
    test_assert(sameText(s.ok() ? "" : s.message(), want.error, "destroyFromHistory"));
    test_assert(sameText(w_.hooks.log, want.log, "the weak-lost hooks"));
    for (size_t i = 0; i < w_.hooks.log.size(); i++) {
      hookCalls += w_.hooks.log[i] == ';' ? 1 : 0;
    }
    (s.ok() ? destroyed : refused)++;
  }
  void reviveDoomed()
  {
    const BlockHandle h =
        pick(blocks([](const Datablock &b) { return b.state() == BlockState::Doomed; }));
    if (h && !lib_.find(lib_.get(h)->id())) {
      const std::string name = nextName("r");
      Result<BlockHandle> r = lib_.reviveAs(kItem, lib_.get(h)->id(), name, new Cells());
      must(r.status());
      made(*r);
    }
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
    if (r < 8) {
      newItem();
    } else if (r < 10) {
      newObject();
    } else if (r < 11) {
      newGraph();
    } else if (r < 30) {
      editCells();
    } else if (r < 38) {
      editSlotOrAttachment();
    } else if (r < 44) {
      editScene();
    } else if (r < 49) {
      editGraph();
    } else if (r < 51) {
      addPlaceholder();
    } else if (r < 53) {
      relinkPlaceholder();
    } else if (r < 56) {
      hostChange();
    } else if (r < 70) {
      deleteOrRestore();
    } else if (r < 80) {
      pinOrUnpin();
    } else if (r < 94) {
      destroy();
    } else if (r < 96) {
      reviveDoomed();
    } else if (r < 97) {
      addAlias();
    }
  }

  void compare()
  {
    const Status audit = lib_.auditRelations(); /* settles: ids are canonical after */
    if (!audit.ok()) {
      fprintf(stderr, "audit: %s\n", audit.message());
    }
    test_assert(audit.ok());
    const Walk walk(lib_);
    for (BlockHandle h : blocks([](const Datablock &) { return true; })) {
      test_assert(sameUses(lib_, h, walk));
    }
    const std::vector<BlockHandle> any =
        blocks([](const Datablock &b) { return b.state() != BlockState::Doomed; });
    for (int i = 0; i < 3 && !any.empty(); i++) {
      std::vector<BlockHandle> t{pick(any)};
      if (i == 2) {
        t.push_back(pick(any));
        t.push_back(pick(any));
      }
      test_assert(samePreview(lib_, walk, t));
    }
  }
};

void testRandomEdits()
{
  int destroyed = 0, refused = 0, resurrected = 0, hookCalls = 0;
  const int steps = 400 * coredcc_test::testScale();
  for (uint64_t seed = 1; seed <= 16; seed++) {
    World w;
    Edits e(w, seed * 7919);
    e.run(steps);
    destroyed += e.destroyed;
    refused += e.refused;
    resurrected += e.resurrected;
    hookCalls += e.hookCalls;
  }
  /* The cases the comparison is about happened. */
  fprintf(stderr,
          "destroyed %d, refused %d, resurrected %d, weak-lost hook calls %d\n",
          destroyed,
          refused,
          resurrected,
          hookCalls);
  test_assert(destroyed > 100 && refused > 100 && resurrected > 3 && hookCalls > 50);
}

/* ---- what the readers enumerate ---- */

struct Counted {
  int enumerations = 0;
  uint64_t cells = 0;
  uint64_t fullBuilds = 0;
  int previewed = 0;
};

/* A hub with three Strong and three Weak users (one through an attachment), among
 * `fillers` blocks that reference each other. Counts the providers' enumerations of a
 * deletePreview, a destroyFromHistory, and the doom and release of a pinned block. */
Counted countReaders(int fillers)
{
  World w;
  Library &lib = *w.lib;
  const BlockHandle hub = w.item("hub"), held = w.item("held");
  BlockHandle prev = hub;
  for (int i = 0; i < fillers; i++) {
    const BlockHandle f =
        w.item(("f" + std::to_string(i)).c_str(), i % 2 ? kItem : kMute);
    w.addCell(f, w.cellsOf(f).cells, RefKind::Weak, lib.get(prev)->id());
    w.addCell(f, w.cellsOf(f).cells, RefKind::OptStrong, lib.get(held)->id());
    prev = f == hub ? hub : f;
    if (i == 0) {
      w.cellsOf(f).cells.clear(); /* the first doesn't point at the hub */
      lib.noteRefsChanged(f);
    }
  }
  std::vector<BlockHandle> strong;
  for (int i = 0; i < 3; i++) {
    const BlockHandle s = w.item(("s" + std::to_string(i)).c_str());
    w.addCell(s, w.cellsOf(s).cells, RefKind::Strong, lib.get(hub)->id());
    strong.push_back(s);
    const BlockHandle k = w.item(("w" + std::to_string(i)).c_str());
    if (i < 2) {
      w.addCell(k, w.cellsOf(k).cells, RefKind::Weak, lib.get(hub)->id());
    } else {
      Cells *c = new Cells();
      RefCell cell(RefKind::Weak);
      must(lib.initRef(cell, lib.get(hub)->id()));
      c->cells.push_back(cell);
      must(lib.attach(k, kTag, c));
    }
  }
  test_assert(lib.auditRelations().ok());
  const int before = w.hooks.enumerations;
  const RelationsStats stats = lib.relationsStats();
  Counted out;
  out.previewed = int(deletePreview(lib, hub).size());
  test_assert(w.hooks.enumerations == before); /* the counts are in the index */

  for (BlockHandle s : strong) {
    must(lib.markDeleted(s));
  }
  must(lib.markDeleted(hub));
  std::vector<BlockHandle> gone = strong;
  gone.push_back(hub);
  w.hooks.log.clear();
  must(lib.destroyFromHistory(std::span<const BlockHandle>(gone.data(), gone.size())));
  test_assert(sameText(w.hooks.log, "p:w0>hub;p:w1>hub;a:w2>hub;", "the hooks"));

  /* A pinned block is doomed, then released: strongUserOf decides. */
  lib.pin(held);
  must(lib.markDeleted(held));
  must(lib.destroyFromHistory(held));
  test_assert(lib.get(held)->state() == BlockState::Doomed);
  lib.unpin(held);
  test_assert(!lib.get(held));

  out.enumerations = w.hooks.enumerations - before;
  out.cells = lib.relationsStats().cells - stats.cells;
  out.fullBuilds = lib.relationsStats().fullBuilds - stats.fullBuilds;
  return out;
}

void testBoundedByUsers()
{
  const Counted small = countReaders(40);
  const Counted large = countReaders(2000);
  fprintf(stderr,
          "enumerations %d and %d, cells %d and %d\n",
          small.enumerations,
          large.enumerations,
          int(small.cells),
          int(large.cells));
  test_assert(small.previewed == 4 && large.previewed == 4);
  test_assert(small.fullBuilds == 0 && large.fullBuilds == 0);
  /* The five destroyed (one forEachRef each, to sever them), and the three weak users
   * with a hook (to find what they hit; w2 twice, its data and its attachment); the 40 or
   * 2000 others aren't looked at. */
  test_assert(small.enumerations == large.enumerations);
  test_assert(small.enumerations == 5 + 4);
  test_assert(small.cells == large.cells);
}

/* ---- what the index can't answer alone ---- */

/* A rescan fails: the block stays dirty with its old counts. usesOf answers with those,
 * as usersOf does; the lifetime code enumerates the block itself. */
void testDirtyAfterFailure()
{
  World w;
  Library &lib = *w.lib;
  const BlockHandle x = w.item("x"), u = w.item("u");
  w.addCell(u, w.cellsOf(u).cells, RefKind::Weak, lib.get(x)->id());
  must(lib.markDeleted(x));
  test_assert(lib.auditRelations().ok());
  /* A Strong cell, under a client name that becomes an alias of x's later. */
  RefCell cell(RefKind::Strong);
  must(lib.initRef(cell, BlockId{ClientId::of("old.x"), lib.get(x)->id().local}));
  w.cellsOf(u).cells.push_back(cell);
  lib.noteRefsChanged(u);
  w.hooks.failing = "u";
  w.hooks.failures = 1;
  const Vector<RefUse> uses = lib.usesOf(x);
  test_assert(uses.size() == 1 && uses[0].user == u && uses[0].counts.weak == 1 &&
              uses[0].counts.strong == 0);
  test_assert(lib.usersOf(x).size() == 1); /* settled again, without failing */
  w.rt.takeStickyError().ignore();

  /* The alias makes it a Strong ref to x; the full rebuild fails on u. b, a Strong user
   * the index knows, comes after u, so the error names u. */
  const BlockHandle b = w.item("b");
  w.addCell(b, w.cellsOf(b).cells, RefKind::Strong, lib.get(x)->id());
  const char *const aliases[] = {"old.x"};
  must(w.rt.ext<ClientRegistry>().add(kCoredccClient, aliases).status());
  w.hooks.failures = 1;
  const Status s = lib.destroyFromHistory(x);
  test_assert(sameText(s.message(),
                       "destroyFromHistory: 'u' still holds a Strong ref to 'x'",
                       "a dirty user"));
  test_assert(lib.get(x) && lib.get(x)->state() == BlockState::InHistory);
  test_assert(lib.auditRelations().ok());
}

/* A weak user whose rescan before the sweep failed is still told. destroyFromHistory
 * dooms the pinned y1, whose weak user's hook gives k a Weak ref to y2 (reported, but k's
 * rescan fails), and then destroys y2. */
void testWeakUserDirty()
{
  World w;
  Library &lib = *w.lib;
  const BlockHandle y1 = w.item("y1"), y2 = w.item("y2"), h = w.item("h"),
                    k = w.item("k");
  w.addCell(h, w.cellsOf(h).cells, RefKind::Weak, lib.get(y1)->id());
  must(lib.markDeleted(y1));
  must(lib.markDeleted(y2));
  lib.pin(y1);
  test_assert(lib.auditRelations().ok());
  w.hooks.onLost = [&]() {
    RefCell weak(RefKind::Weak); /* initRef is Busy during the sweep */
    weak.target = lib.get(y2)->id();
    w.cellsOf(k).cells.push_back(weak);
    lib.noteRefsChanged(k); /* deferred to the sweep's end */
    w.hooks.onLost = nullptr;
  };
  w.hooks.failing = "k";
  w.hooks.failures = 1;
  w.hooks.log.clear();
  const BlockHandle both[] = {y1, y2};
  const Status s = lib.destroyFromHistory(both);
  test_assert(sameText(s.message(), "forEachRef threw", "the failed rescan"));
  test_assert(lib.get(y1)->state() == BlockState::Doomed && !lib.get(y2));
  test_assert(w.hooks.failures == 0);
  test_assert(sameText(w.hooks.log, "p:h>y1;p:k>y2;", "a dirty weak user"));
  test_assert(lib.auditRelations().ok());
  lib.unpin(y1);
}

/* A provider destroys blocks during a full rebuild: the old tables are no answer, so the
 * readers walk. x is held by a Strong ref, y by a Weak one, both unknown to the old
 * tables.
 */
void testReaderDuringSettle()
{
  World w;
  Library &lib = *w.lib;
  const BlockHandle v = w.item("v"), x = w.item("x"), u = w.item("u");
  const BlockHandle y = w.item("y"), z = w.item("z");
  must(lib.markDeleted(x));
  must(lib.markDeleted(y));
  test_assert(lib.auditRelations().ok());
  RefCell strong(RefKind::Strong), weak(RefKind::Weak);
  must(lib.initRef(strong, lib.get(x)->id()));
  must(lib.initRef(weak, lib.get(y)->id()));
  w.cellsOf(u).cells.push_back(strong);
  w.cellsOf(z).cells.push_back(weak);
  lib.noteRefsChanged(); /* a full rebuild: v is enumerated first */
  Status refused, destroyed;
  bool asked = false;
  w.hooks.onEnumerate = [&]() {
    if (!std::exchange(asked, true)) {
      refused = lib.destroyFromHistory(x);
      destroyed = lib.destroyFromHistory(y);
    }
  };
  w.hooks.log.clear();
  test_assert(lib.usersOf(x).size() == 1);
  w.hooks.onEnumerate = nullptr;
  test_assert(asked);
  test_assert(sameText(refused.message(),
                       "destroyFromHistory: 'u' still holds a Strong ref to 'x'",
                       "during a settle"));
  test_assert(destroyed.ok() && !lib.get(y));
  test_assert(sameText(w.hooks.log, "p:z>y;", "the hooks during a settle"));
  test_assert(lib.get(x) && lib.get(v));
  test_assert(lib.auditRelations().ok());
}

} // namespace

int main()
{
  testRandomEdits();
  testBoundedByUsers();
  testDirtyAfterFailure();
  testWeakUserDirty();
  testReaderDuringSettle();
  return test_end();
}
