#include "coredcc/scene/scene.h"

#include "coredcc/api/attachments.h"
#include "coredcc/api/format.h"
#include "coredcc/api/ref_text.h"
#include "coredcc/base/kit.h"
#include "coredcc/lib/provider.h"
#include "coredcc/scene/custom_properties.h"
#include "coredcc/scene/evaluator.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <algorithm>
#include <string>

namespace coredcc {

namespace lbt = litestl::binding::types;
using litestl::util::Vector;

Scene::Scene() : evaluator_(std::make_unique<detail::SceneEvaluator>())
{
}
Scene::~Scene() = default;

Scene *Scene::of(const Library &lib, BlockHandle h)
{
  const Datablock *b = lib.get(h);
  return b && b->type() == TypeId::of(kSceneType) ? static_cast<Scene *>(lib.data(h))
                                                  : nullptr;
}

/* ---- members ---- */

BlockHandle Scene::ownerOf(const Library &lib, BlockHandle scene) const
{
  const Datablock *b = lib.get(scene);
  return b && b->clientData() == this ? scene : BlockHandle();
}

void Scene::ensureIndex(const Library &lib) const
{
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();
  if (indexValid_ && indexCount_ == int(cells_.size()) &&
      indexGeneration_ == clients.generation())
  {
    return;
  }
  index_.clear();
  indexDoubles_ = false;
  for (int i = 0; i < int(cells_.size()); i++) {
    if (!cells_[i].isNull() && !index_.add(clients.canonical(cells_[i].target), i)) {
      indexDoubles_ = true;
    }
  }
  indexValid_ = true;
  indexEpoch_ = lib.epoch();
  indexCount_ = int(cells_.size());
  indexGeneration_ = clients.generation();
}

int Scene::indexOf(const Library &lib, const BlockId &id) const
{
  const int i = lookup(lib, id);
  if (i >= 0 || id.isNull() || indexEpoch_ == lib.epoch()) {
    return i;
  }
  ensureFreshIndex(lib);
  return lookup(lib, id);
}

void Scene::ensureFreshIndex(const Library &lib) const
{
  indexValid_ = indexValid_ && indexEpoch_ == lib.epoch();
  ensureIndex(lib);
}

int Scene::lookup(const Library &lib, const BlockId &id) const
{
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();
  const BlockId want = clients.canonical(id);
  ensureIndex(lib);
  const int *i = index_.lookup_ptr(want);
  if (i && clients.canonical(cells_[*i].target) != want) {
    indexValid_ = false;
    ensureIndex(lib);
    i = index_.lookup_ptr(want);
  }
  return i && !want.isNull() ? *i : -1;
}

int Scene::indexOf(const Library &lib, BlockHandle h) const
{
  const Datablock *b = lib.get(h);
  return b ? indexOf(lib, b->id()) : -1;
}

const Vector<BlockHandle> &Scene::objects(const Library &lib) const
{
  const uint64_t clients = lib.runtime().ext<ClientRegistry>().generation();
  if (liveEpoch_ != lib.epoch() || liveGeneration_ != clients) {
    evaluator_->counters.objectsRebuilds++;
    live_.clear();
    Vector<uint8_t> seen;
    for (const RefCell &c : cells_) {
      const BlockHandle h = lib.resolveRef(c);
      if (!h) {
        continue;
      }
      while (seen.size() <= h.index) {
        seen.append(0);
      }
      if (!seen[h.index]) {
        seen[h.index] = 1;
        live_.append(h);
      }
    }
    liveEpoch_ = lib.epoch();
    liveGeneration_ = clients;
  }
  return live_;
}

Status Scene::add(Library &lib, BlockHandle scene, BlockHandle h, int index)
{
  const Datablock *b = lib.get(h);
  if (!b) {
    return Status::error(StatusCode::NotFound, "Scene::add: no such block");
  }
  if (lookup(lib, b->id()) >= 0) {
    return Status::error(
        StatusCode::AlreadyExists,
        ("'" + std::string(b->name().c_str()) + "' is in the scene").c_str());
  }
  RefCell cell(RefKind::OptStrong);
  CDCC_TRY(lib.initRef(cell, b->id()));
  const int n = int(cells_.size());
  cells_.append(cell);
  /* Moves the epoch, which objects() reads; a member cell's report (MemberCell). */
  lib.noteRefAdded(ownerOf(lib, scene), cell, detail::MemberCell());
  if (index < 0 || index >= n) {
    index_.add(cell.target, n);
    indexCount_ = n + 1;
    return Status();
  }
  for (int i = n; i > index; i--) {
    cells_[i] = cells_[i - 1];
  }
  cells_[index] = cell;
  return Status();
}

Result<int> Scene::remove(Library &lib, BlockHandle scene, const BlockId &id)
{
  Result<Vector<Place>> places = removeMany(lib, scene, std::span<const BlockId>(&id, 1));
  return places.ok() ? Result<int>((*places)[0].index) : Result<int>(places.status());
}

Result<Vector<Scene::Place>>
Scene::removeMany(Library &lib, BlockHandle scene, std::span<const BlockId> ids)
{
  if (lib.busy()) {
    return Status::error(StatusCode::Busy, "Scene::remove: the library is busy");
  }
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();
  Vector<Place> places;
  litestl::util::Map<BlockId, char> wanted;
  const Status missing =
      Status::error(StatusCode::NotFound, "Scene::remove: the block isn't in the scene");
  for (const BlockId &id : ids) {
    if (id.isNull()) {
      return missing;
    }
    wanted.add(clients.canonical(id), 0);
  }
  if (ids.empty()) {
    return places;
  }
  /* One id, as undo has it for each step, needs no lookups. */
  const BlockId only = ids.size() == 1 ? clients.canonical(ids[0]) : BlockId();
  const auto isWanted = [&](const RefCell &c) {
    return ids.size() == 1
               ? c.target.local == only.local && clients.canonical(c.target) == only
               : wanted.lookup_ptr(clients.canonical(c.target)) != nullptr;
  };
  Vector<int> at;
  BlockId previous;
  litestl::util::Map<BlockId, char> found;
  for (int i = 0; i < int(cells_.size()); i++) {
    if (isWanted(cells_[i])) {
      at.append(i);
      if (found.add(clients.canonical(cells_[i].target), 0)) {
        places.append(Place{cells_[i].target, previous, i});
      }
    }
    previous = cells_[i].target;
  }
  if (places.size() != wanted.size()) {
    return missing;
  }
  const BlockHandle owner = ownerOf(lib, scene);
  int kept = at[0], next = 0;
  for (int i = at[0]; i < int(cells_.size()); i++) {
    if (next < int(at.size()) && at[next] == i) {
      lib.noteRefRemoved(owner, cells_[i], detail::MemberCell());
      next++;
      continue;
    }
    cells_[kept++] = cells_[i];
  }
  const bool last = at.size() == 1 && at[0] == kept;
  cells_.resize(kept);
  if (last && indexValid_ && indexCount_ == kept + 1) {
    index_.remove(clients.canonical(places[0].id)); /* the others are where they were */
    indexCount_ = kept;
  } else {
    indexValid_ = false;
  }
  return places;
}

Status Scene::putBack(Library &lib, BlockHandle scene, std::span<const Place> places)
{
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();
  const auto canonical = [&](const BlockId &id) {
    return id.isNull() ? id : clients.canonical(id);
  };
  struct Item {
    RefCell cell;
    BlockId previous;
    int index;
    bool put = false;
  };
  Status first;
  Vector<Item> items;
  litestl::util::Map<BlockId, int> itemOf,
      behind; /* by its own id, and by the one before it */
  ensureFreshIndex(lib);
  for (const Place &p : places) {
    RefCell cell(RefKind::OptStrong);
    Status s;
    if (!lib.find(p.id)) {
      s = Status::error(StatusCode::NotFound, "Scene::putBack: no such block");
    } else if (lookup(lib, p.id) >= 0 || itemOf.lookup_ptr(canonical(p.id))) {
      s = Status::error(StatusCode::AlreadyExists,
                        "Scene::putBack: the block is in the scene");
    } else {
      s = lib.initRef(cell, p.id);
    }
    if (!s.ok()) {
      first = first.ok() ? s : first;
      continue;
    }
    itemOf.add(cell.target, int(items.size()));
    items.append(Item{cell, canonical(p.previous), p.index});
  }
  Vector<int> byIndex;
  for (int i = 0; i < int(items.size()); i++) {
    const BlockId &p = items[i].previous;
    const bool known = !p.isNull() && (lookup(lib, p) >= 0 || itemOf.lookup_ptr(p));
    if (!known || !behind.add(p, i)) {
      byIndex.append(i);
    }
  }
  std::stable_sort(byIndex.data(), byIndex.data() + byIndex.size(), [&](int a, int b) {
    return items[a].index < items[b].index;
  });

  Vector<RefCell> out;
  out.ensure_capacity(cells_.size() + items.size());
  /* A cell, and those that come behind it. */
  const auto append = [&](const RefCell &cell) {
    out.append(cell);
    const int *i = cell.isNull() ? nullptr : behind.lookup_ptr(canonical(cell.target));
    while (i && !items[*i].put) {
      items[*i].put = true;
      out.append(items[*i].cell);
      i = behind.lookup_ptr(items[*i].cell.target);
    }
  };
  const auto put = [&](int i) {
    if (!items[i].put) {
      items[i].put = true;
      append(items[i].cell);
    }
  };
  int next = 0;
  for (const RefCell &c : cells_) {
    for (; next < int(byIndex.size()) && items[byIndex[next]].index <= int(out.size());
         next++)
    {
      put(byIndex[next]);
    }
    append(c);
  }
  for (; next < int(byIndex.size()); next++) {
    put(byIndex[next]);
  }
  for (int i = 0; i < int(items.size()); i++) {
    put(i); /* those that name each other */
  }
  cells_ = std::move(out);
  indexValid_ = false;
  const BlockHandle owner = ownerOf(lib, scene);
  for (const Item &item : items) {
    lib.noteRefAdded(owner, item.cell, detail::MemberCell());
  }
  return first;
}

Status
Scene::addMany(Library &lib, BlockHandle scene, std::span<const BlockHandle> blocks)
{
  if (lib.busy()) {
    return Status::error(StatusCode::Busy, "Scene::addMany: the library is busy");
  }
  litestl::util::Map<BlockHandle, char> seen;
  for (BlockHandle h : blocks) {
    const Datablock *b = lib.get(h);
    if (!b) {
      return Status::error(StatusCode::NotFound, "Scene::add: no such block");
    }
    if (lookup(lib, b->id()) >= 0 || !seen.add(h, 0)) {
      return Status::error(
          StatusCode::AlreadyExists,
          ("'" + std::string(b->name().c_str()) + "' is in the scene").c_str());
    }
  }
  const BlockHandle owner = ownerOf(lib, scene);
  for (BlockHandle h : blocks) {
    RefCell cell(RefKind::OptStrong);
    CDCC_TRY(lib.initRef(cell, lib.get(h)->id())); /* only Busy */
    index_.add(cell.target, int(cells_.size()));
    cells_.append(cell);
    indexCount_ = int(cells_.size());
    lib.noteRefAdded(owner, cell, detail::MemberCell());
  }
  return Status();
}

int Scene::prune(Library &lib, BlockHandle scene)
{
  const BlockHandle owner = ownerOf(lib, scene);
  int kept = 0;
  const int n = int(cells_.size());
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();
  ensureFreshIndex(lib);
  for (int i = 0; i < n; i++) {
    const bool dropped =
        cells_[i].isNull() || !lib.find(cells_[i].target) ||
        (indexDoubles_ && *index_.lookup_ptr(clients.canonical(cells_[i].target)) != i);
    if (dropped) {
      lib.noteRefRemoved(owner, cells_[i], detail::MemberCell());
    } else {
      cells_[kept++] = cells_[i];
    }
  }
  if (kept < n) {
    cells_.resize(kept);
  }
  prunedAt_ = lib.removedCount();
  return n - kept;
}

void Scene::pruneRemoved(Library &lib, BlockHandle scene)
{
  if (prunedAt_ != lib.removedCount()) {
    prune(lib, scene);
  }
}

/* ---- member counts ---- */

void Scene::syncMemberCounts(const Library &lib, BlockHandle self) const
{
  CDCC_ASSERT(!lib.busy(), "Scene::syncMemberCounts with reports deferred");
  const uint64_t generation = lib.runtime().ext<ClientRegistry>().generation();
  bool rebuild = !countsValid_ || countGeneration_ != generation;
  Vector<detail::RefDelta> deltas;
  const bool named = lib.changeLog().changesSince(countCursor_, [&](const detail::ChangeEntry &e) {
    if (rebuild || e.h != self || !detail::has(e.kinds, detail::ChangeKinds::Refs)) {
      return;
    }
    const detail::RefDelta &d = e.delta;
    if (d.members && !d.rescan) {
      deltas.append(d);
    } else if (d.members || d.anyKind || d.kind == RefKind::OptStrong) {
      rebuild = true; /* no targets, or a cell that may be a member's but isn't said to be */
    }
  });
  if (rebuild || !named) {
    rebuildMemberCounts(lib);
    return;
  }
  for (const detail::RefDelta &d : deltas) {
    if (!d.to.isNull()) {
      int *n = nullptr;
      if (memberCount_.add_uninitialized(d.to, &n)) {
        *n = 0;
      }
      (*n)++;
    }
    if (!d.from.isNull()) {
      int *n = memberCount_.lookup_ptr(d.from);
      if (!n) {
        rebuildMemberCounts(lib); /* a cell that wasn't counted: written unreported */
        return;
      }
      if (--*n == 0) {
        memberCount_.remove(d.from);
      }
    }
  }
}

void Scene::rebuildMemberCounts(const Library &lib) const
{
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();
  memberCount_.clear();
  for (const RefCell &c : cells_) {
    if (c.isNull()) {
      continue;
    }
    int *n = nullptr;
    if (memberCount_.add_uninitialized(clients.canonical(c.target), &n)) {
      *n = 0;
    }
    (*n)++;
  }
  countsValid_ = true;
  countCursor_ = lib.changeLog().newest();
  countGeneration_ = clients.generation();
  membersRebuilt_++;
}

Status Scene::auditMemberCounts(const Library &lib) const
{
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();
  litestl::util::Map<BlockId, int> fresh;
  for (const RefCell &c : cells_) {
    if (!c.isNull()) {
      int *n = nullptr;
      if (fresh.add_uninitialized(clients.canonical(c.target), &n)) {
        *n = 0;
      }
      (*n)++;
    }
  }
  for (const auto &pair : fresh) {
    if (memberCells(pair.key) != pair.value) {
      return Status::error(StatusCode::Internal,
                           ("auditLookups: the scene counts " +
                            std::to_string(memberCells(pair.key)) + " member cells of " +
                            formatBlockId(lib.runtime(), pair.key) + ", its cells " +
                            std::to_string(pair.value))
                               .c_str());
    }
  }
  if (fresh.size() != memberCount_.size()) {
    return Status::error(StatusCode::Internal,
                         "auditLookups: the scene counts member cells of an id that no "
                         "cell names");
  }
  return Status();
}

const Vector<BlockHandle> &Scene::selected(const Library &lib) const
{
  const uint64_t clients = lib.runtime().ext<ClientRegistry>().generation();
  if (selectedEpoch_ != lib.epoch() || selectedGeneration_ != clients) {
    selected_.clear();
    for (const RefCell &c : selection_) {
      const BlockHandle h = lib.resolveRef(c);
      if (h && contains(lib, h)) {
        selected_.append(h);
      }
    }
    selectedEpoch_ = lib.epoch();
    selectedGeneration_ = clients;
  }
  return selected_;
}

void Scene::setSelection(Library &lib, BlockHandle scene, const Vector<BlockId> &ids)
{
  const BlockHandle owner = ownerOf(lib, scene);
  litestl::util::Map<BlockId, int> seen;
  for (const RefCell &c : selection_) {
    lib.noteRefRemoved(owner, c);
  }
  selection_.clear();
  for (const BlockId &id : ids) {
    if (id.isNull() || !seen.add(id, 0)) {
      continue;
    }
    RefCell cell(RefKind::Weak);
    cell.target = id;
    selection_.append(cell);
    lib.noteRefAdded(owner, cell);
  }
}

/* ---- evaluation ---- */

bool Scene::evaluated(BlockHandle h, ObjectEval &out) const
{
  const ObjectEval *e = evaluator_->front().find(h);
  if (e) {
    out = *e;
  }
  return e != nullptr;
}

const Vector<BlockHandle> &Scene::evaluatedObjects() const
{
  const detail::EvaluatedStore &s = evaluator_->front();
  return s.index ? s.index->handles() : evaluator_->none;
}

const Vector<BlockHandle> &Scene::recordedObjects(const Library &lib) const
{
  return evaluator_->recorded(lib);
}

std::span<const ObjectEval> Scene::results() const
{
  const detail::EvaluatedStore &s = evaluator_->front();
  return std::span<const ObjectEval>(s.objects.data(), size_t(s.objects.size()));
}

std::span<const BlockHandle> Scene::children(BlockHandle h) const
{
  return evaluator_->children(h);
}

const Scene::Counters &Scene::counters() const
{
  return evaluator_->counters;
}

const Scene::Changes &Scene::lastChanges() const
{
  return evaluator_->changes;
}

const SceneBvh &Scene::bvh() const
{
  return evaluator_->bvh;
}

/* ---- the block ---- */

namespace {

constexpr uint32_t kScenePayload = 1;

struct SceneProvider {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    if (Scene *s = static_cast<Scene *>(b.clientData())) {
      s->forEachCell([&v](RefCell &cell) { v.visit(cell); });
    }
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<Scene *>(b.clientData()));
  }
  Status serialize(const Datablock &b, BlockWriter &out) const
  {
    if (!b.clientData()) {
      return Status::error(StatusCode::FailedPrecondition, "a scene without data");
    }
    static_cast<Scene *>(b.clientData())->write(out);
    return Status(); /* or the writer's */
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Scene *s = litestl::alloc::New<Scene>("coredcc::Scene");
    s->readFrom(in);
    in.setData(s);
    return Status(); /* or the reader's: `destroy` gets it back */
  }
  Status assign(const Datablock &b, BlockReader &in)
  {
    if (!b.clientData()) {
      return Status::error(StatusCode::FailedPrecondition, "a scene without data");
    }
    return static_cast<Scene *>(b.clientData())->assign(in);
  }
  Status duplicate(const Datablock &src, BlockCopy &out)
  {
    if (!src.clientData()) {
      return Status::error(StatusCode::FailedPrecondition, "a scene without data");
    }
    out.setData(static_cast<Scene *>(src.clientData())->duplicate());
    return Status();
  }
  uint64_t byteSize(const Datablock &b) const
  {
    const Scene *s = static_cast<Scene *>(b.clientData());
    return s ? s->byteSize() : 0;
  }
  static lbt::Struct<SceneProvider> *defineBindings()
  {
    auto *st =
        new lbt::Struct<SceneProvider>("coredcc::SceneProvider", sizeof(SceneProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, assign, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, duplicate, MARGS("src", "out"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS("block"));
    return st;
  }
};

} // namespace

Result<BlockHandle> newScene(Library &lib, std::string_view name)
{
  Scene *s = litestl::alloc::New<Scene>("coredcc::Scene");
  Result<BlockHandle> h = lib.create(TypeId::of(kSceneType), name, s);
  if (!h.ok()) {
    litestl::alloc::Delete(s);
    return h;
  }
  lib.setFlag(*h, BlockFlags::Root, true);
  return h;
}

Scene *activeScene(const Context &ctx)
{
  return ctx.library() ? Scene::of(*ctx.library(), ctx.scene()) : nullptr;
}

/* ---- the datapath ---- */

namespace detail {

namespace {

Scene &self(const PointerRef &p)
{
  return *static_cast<Scene *>(p.data);
}

/* A handle as a collection key. */
int64_t packed(BlockHandle h)
{
  return (int64_t(h.generation & 0x7fffffffu) << 32) | int64_t(h.index);
}

/* Both collections: the members, and the selected ones. */
CollectionAccessor collectionOf(bool selectedOnly)
{
  using Handles = Vector<BlockHandle>;
  const auto list = [selectedOnly](const PointerRef &p, Context &ctx) -> const Handles & {
    return selectedOnly ? self(p).selected(*ctx.library())
                        : self(p).objects(*ctx.library());
  };
  CollectionAccessor c;
  c.itemStruct = StructId::of(kSceneObjectStruct);
  c.length = [list](const PointerRef &p, Context &ctx) {
    return ctx.library() ? int64_t(list(p, ctx).size()) : int64_t(0);
  };
  c.at = [list](const PointerRef &p, Context &ctx, int64_t i) {
    if (!ctx.library()) {
      return PointerRef();
    }
    const Handles &l = list(p, ctx);
    return i >= 0 && i < int64_t(l.size()) ? blockRoot(ctx, l[int(i)]) : PointerRef();
  };
  c.lookup = [selectedOnly,
              list](const PointerRef &p, Context &ctx, const KeySegment &key) {
    const Library *lib = ctx.library();
    if (!lib) {
      return PointerRef();
    }
    if (key.kind == KeySegment::Kind::Handle) {
      BlockHandle h;
      h.index = uint32_t(key.handle & 0xffffffff);
      h.generation = uint32_t(key.handle >> 32);
      const bool in = selectedOnly ? list(p, ctx).contains(h) : self(p).contains(*lib, h);
      return in ? blockRoot(ctx, h) : PointerRef();
    }
    for (BlockHandle h : list(p, ctx)) {
      if (lib->get(h)->name() == key.text) {
        return blockRoot(ctx, h);
      }
    }
    return PointerRef();
  };
  c.keyOf = [](const PointerRef &, Context &ctx, const PointerRef &item) {
    return KeySegment::ofHandle(
        ctx.library() ? packed(ctx.library()->find(item.owner.block)) : 0);
  };
  return c;
}

ApiStruct sceneStruct(Runtime &rt)
{
  ApiStruct st(kSceneType);
  st.uiName("Scene").description("Objects, and the time.");

  ValueAccessor name;
  name.get = [](const PointerRef &p, Context &ctx) {
    const Library *lib = ctx.library();
    const Datablock *b = lib ? lib->get(lib->find(p.owner.block)) : nullptr;
    return PropValue::ofString(b ? b->name().c_str() : "");
  };
  st.add(PropertyDef::stringProp("name"), std::move(name));

  const StructId object = StructId::of(kSceneObjectStruct);
  CollectionAccessor objects = collectionOf(false);
  objects.active = [](const PointerRef &p, Context &ctx) {
    return ctx.library() ? blockRoot(ctx, self(p).active(*ctx.library())) : PointerRef();
  };
  objects.activeMember = "activeObject";
  st.addCollection(PropertyDef::collectionProp("objects", object), std::move(objects));
  st.addCollection(PropertyDef::collectionProp("selectedObjects", object),
                   collectionOf(true));

  PointerAccessor active;
  active.target = object;
  active.get = [](const PointerRef &p, Context &ctx) {
    return ctx.library() ? blockRoot(ctx, self(p).active(*ctx.library())) : PointerRef();
  };
  active.set = [](const PointerRef &p, Context &ctx, const PointerRef &target) {
    Library &lib = *ctx.library();
    const BlockHandle scene = lib.find(p.owner.block);
    if (target.isNull()) {
      return lib.writeRef(scene, self(p).activeCell(), BlockId());
    }
    if (target.owner.kind != OwnerKey::Kind::Block ||
        self(p).indexOf(lib, target.owner.block) < 0)
    {
      return Status::error(StatusCode::FailedPrecondition,
                           "the object isn't in the scene");
    }
    return lib.writeRef(scene, self(p).activeCell(), target.owner.block);
  };
  active.cell = [](const PointerRef &p, Context &) { return &self(p).activeCell(); };
  st.addPointer(
      PropertyDef::pointerProp("activeObject", object).access(PropAccess::Optional),
      std::move(active));

  ValueAccessor frame;
  frame.get = [](const PointerRef &p, Context &) {
    return PropValue::ofFloat(self(p).frame);
  };
  frame.set = [](const PointerRef &p, Context &, const PropValue &v) {
    self(p).frame = v.asFloat();
    return Status();
  };
  st.add(PropertyDef::floatProp("frame"), std::move(frame));

  addUnitSettings(st, [](const PointerRef &p) { return &self(p).units; });
  addCustomProperties(st);
  addAttachments(st, rt);
  return st;
}

} // namespace

Status registerSceneType(Runtime &rt)
{
  CoreKitScope kitScope(rt);
  CDCC_TRY(registerUnitSettings(rt));
  CDCC_TRY(rt.ext<ApiRegistry>().add(sceneStruct(rt)).status());
  const std::string impl = std::string(kSceneType) + "#provider";
  CDCC_TRY((registerImpl<BlockProvider, SceneProvider>(rt, impl)));
  Result<Owned<BlockProvider>> provider = own<BlockProvider>(
      rt, impl, litestl::alloc::New<SceneProvider>("coredcc::SceneProvider"));
  if (!provider.ok()) {
    return provider.status();
  }
  BlockTypeInfo info;
  info.name = kSceneType;
  info.client = ClientId::of(kCoredccClient);
  info.dataStruct = StructId::of(kSceneType);
  info.payloadVersion = kScenePayload;
  info.storage = BlockStorage::Payload;
  return rt.ext<BlockTypeRegistry>().add(std::move(info), std::move(*provider)).status();
}

} // namespace detail

} // namespace coredcc
