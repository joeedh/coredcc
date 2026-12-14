#include "coredcc/lib/library.h"

#include "coredcc/lib/attachment.h"
#include "coredcc/lib/pin.h"
#include "coredcc/lib/type_names.h"

#include <cstring>
#include <string>
#include <utility>

namespace coredcc {

using litestl::util::string;
using litestl::util::Vector;

const char *blockStateName(BlockState state)
{
  switch (state) {
  case BlockState::Live:
    return "Live";
  case BlockState::InHistory:
    return "InHistory";
  case BlockState::Detached:
    return "Detached";
  case BlockState::Placeholder:
    return "Placeholder";
  case BlockState::Doomed:
    return "Doomed";
  }
  return "?";
}

namespace {

string toLs(std::string_view s)
{
  return string(std::string(s).c_str());
}

Status wrongState(const Datablock &b, const char *op, BlockState want)
{
  return Status::error(StatusCode::FailedPrecondition,
                       (std::string(op) + ": block '" + b.name().c_str() + "' is " +
                        blockStateName(b.state()) + ", not " + blockStateName(want))
                           .c_str());
}

Status noBlock(const char *op)
{
  return Status::error(StatusCode::NotFound,
                       (std::string(op) + ": no such block").c_str());
}

} // namespace

Library::Library(Runtime *rt)
    : rt_(*rt), types_(rt->ext<BlockTypeRegistry>()), clients_(rt->ext<ClientRegistry>()),
      attachmentTypes_(rt->ext<AttachmentTypeRegistry>()), hasher_(rt->newLocalId()),
      token_(std::make_shared<detail::LibraryToken>())
{
  token_->lib = this;
#ifdef NDEBUG
  audit_ = false;
#else
  audit_ = true;
#endif
}

Library::~Library()
{
  token_->lib = nullptr; /* LibraryRefs and LibraryPins are dead from here on */
  relations_.disable();
  Vector<BlockHandle> all;
  pool_.forEach([&all](BlockHandle h, Datablock &) { all.append(h); });
  destroyBlocks(all);
}

Status Library::busyIfSweeping(const char *what) const
{
  if (!busy()) {
    return Status();
  }
  return Status::error(StatusCode::Busy,
                       (std::string(what) +
                        ": the library is busy (called from a provider "
                        "during a sweep, a load or a save)")
                           .c_str());
}

/* ---- the change log ---- */

void Library::moveEpoch()
{
  /* Each move names at least one block or is unnamed, so the log keeps up. */
  CDCC_ASSERT(log_.lastEpoch() == epoch_, "the epoch moved without a change-log entry");
  epoch_++;
}

void Library::name(BlockHandle h,
                   const BlockId &id,
                   detail::ChangeKinds kinds,
                   const detail::RefDelta &delta)
{
  if (h.isNull() || id.isNull()) {
    log_.addUnnamed(epoch_);
  } else {
    log_.add(epoch_, h, id, kinds, delta);
  }
}

void Library::changed(BlockHandle h,
                      detail::ChangeKinds kinds,
                      const detail::RefDelta &delta)
{
  moveEpoch();
  name(h, idOf(h), kinds, delta);
}

void Library::changedUnnamed()
{
  moveEpoch();
  log_.addUnnamed(epoch_);
}

/* ---- creating ---- */

Result<BlockHandle>
Library::addRecord(TypeId type, BlockId id, std::string_view name, void *clientData)
{
  const BlockHandle h = pool_.create();
  Datablock *b = rec(h);
  b->lib_ = this;
  b->id_ = id;
  b->type_ = type;
  b->name_ = toLs(name);
  b->clientData_ = clientData;
  byId_.add(keyOf(id), h);
  relations_.markDirty(h);
  kinds_.update(h, *b);
  changed(h, detail::ChangeKinds::Made);
  if (BlockLatch *latch = rt_.blockLatch()) {
    latch->blockMade(*this, id);
  }
  return h;
}

Result<BlockHandle> Library::create(TypeId type, std::string_view name, void *clientData)
{
  CDCC_TRY(busyIfSweeping("create"));
  const BlockTypeRegistry::Entry *entry = types_.find(type);
  if (!entry) {
    return Status::error(StatusCode::NotFound,
                         "create: the block type is not registered");
  }
  /* A repeated id from the GUID source would corrupt the index; retry, then fail. */
  for (int attempt = 0; attempt < 4; attempt++) {
    const BlockId id{entry->info.client, rt_.newLocalId()};
    if (!id.local.isNull() && !find(id)) {
      return addRecord(type, id, name, clientData);
    }
  }
  return Status::error(StatusCode::Internal,
                       "create: the GUID source keeps returning ids that are in use");
}

Result<BlockHandle>
Library::createWithId(TypeId type, BlockId id, std::string_view name, void *clientData)
{
  CDCC_TRY(busyIfSweeping("createWithId"));
  const BlockTypeRegistry::Entry *entry = types_.find(type);
  if (!entry) {
    return Status::error(StatusCode::NotFound,
                         "createWithId: the block type is not registered");
  }
  id = clients_.canonical(id);
  if (id.local.isNull()) {
    return Status::error(StatusCode::InvalidArgument,
                         "createWithId: the LocalId is null");
  }
  if (id.client != entry->info.client) {
    return Status::error(StatusCode::InvalidArgument,
                         "createWithId: the id's client is not the block type's client");
  }
  if (const BlockHandle existing = find(id)) {
    const Datablock &b = *rec(existing);
    if (b.state_ == BlockState::Placeholder &&
        b.placeholderReason_ == PlaceholderReason::MissingBlock)
    {
      return adopt(existing, *entry, name, clientData);
    }
    return Status::error(StatusCode::AlreadyExists,
                         ("createWithId: a block with this id exists ('" +
                          std::string(b.name_.c_str()) + "')")
                             .c_str());
  }
  return addRecord(type, id, name, clientData);
}

Result<BlockHandle>
Library::reviveAs(TypeId type, BlockId id, std::string_view name, void *clientData)
{
  CDCC_TRY(busyIfSweeping("reviveAs"));
  if (const BlockHandle h = find(id)) {
    const Datablock &b = *rec(h);
    if (b.state_ == BlockState::Live) {
      return Status::error(
          StatusCode::AlreadyExists,
          ("reviveAs: block '" + std::string(b.name_.c_str()) + "' is already Live")
              .c_str());
    }
    if (b.state_ == BlockState::Placeholder &&
        b.placeholderReason_ == PlaceholderReason::MissingBlock)
    {
      return createWithId(type, id, name, clientData);
    }
    return Status::error(StatusCode::FailedPrecondition,
                         ("reviveAs: block '" + std::string(b.name_.c_str()) + "' is " +
                          blockStateName(b.state_) + "; restore it instead")
                             .c_str());
  }
  return createWithId(type, id, name, clientData);
}

/* ---- finding ---- */

void Library::renormalizeIds() const
{
  if (clientGeneration_ == clients_.generation()) {
    return;
  }
  clientGeneration_ = clients_.generation();
  Library *self = const_cast<Library *>(this);
  Vector<BlockHandle> stale;
  forEach([&](BlockHandle h, const Datablock &b) {
    if (!(clients_.canonical(b.id_) == b.id_)) {
      stale.append(h);
    }
  });
  for (BlockHandle h : stale) {
    Datablock *b = self->rec(h);
    const BlockId c = clients_.canonical(b->id_);
    if (byId_.lookup_ptr(keyOf(c))) {
      /* Two records for one block: keep both findable by their old ids and say so. */
      rt_.setStickyError(Status::error(
          StatusCode::AlreadyExists,
          ("Library: block '" + std::string(b->name_.c_str()) +
           "' was saved under a client that is now an alias, and its canonical id has "
           "another record")
              .c_str()));
      continue;
    }
    self->byId_.remove(keyOf(b->id_));
    b->id_ = c;
    self->byId_.add(keyOf(c), h);
  }
  if (stale.size() > 0) {
    self->changedUnnamed(); /* bulk, and from a const reader */
  }
}

BlockHandle Library::find(BlockId id) const
{
  CDCC_ASSERT(!log_.visiting(), "a change-log visitor called Library::find");
  renormalizeIds();
  const BlockHandle *h = byId_.lookup_ptr(keyOf(clients_.canonical(id)));
  return h ? *h : BlockHandle();
}

const Datablock *Library::get(BlockHandle h) const
{
  return rec(h);
}

/* ---- states ---- */

Status Library::markDeleted(BlockHandle h)
{
  CDCC_TRY(busyIfSweeping("markDeleted"));
  Datablock *b = rec(h);
  if (!b) {
    return noBlock("markDeleted");
  }
  if (b->state_ == BlockState::InHistory || b->state_ == BlockState::Doomed) {
    return wrongState(*b, "markDeleted", BlockState::Live);
  }
  b->deletedFrom_ = b->state_;
  setState(h, BlockState::InHistory);
  return Status();
}

Status Library::restoreFromHistory(BlockHandle h)
{
  CDCC_TRY(busyIfSweeping("restoreFromHistory"));
  Datablock *b = rec(h);
  if (!b) {
    return noBlock("restoreFromHistory");
  }
  if (b->state_ != BlockState::InHistory) {
    return wrongState(*b, "restoreFromHistory", BlockState::InHistory);
  }
  setState(h, b->deletedFrom_);
  revived(h);
  return Status();
}

void Library::revived(BlockHandle h)
{
  const Datablock *b = rec(h);
  if (b && b->state_ == BlockState::Live) {
    for (int i = 0; i < int(reviveListeners_.size()); i++) {
      reviveListeners_[i](*this, h);
    }
  }
}

void Library::setState(BlockHandle h, BlockState state)
{
  Datablock &b = *rec(h);
  const BlockState wasState = b.state_;
  const bool wasPlaceholder = b.dataState() == BlockState::Placeholder;
  b.state_ = state;
  b.stateChanges_++;
  changed(h, detail::ChangeKinds::State);
  if (state == BlockState::Doomed) {
    relations_.remove(h); /* Doomed records aren't enumerated */
    kinds_.remove(h);
    return;
  }
  kinds_.update(h, b); /* adopt, unadopt and readopt change the type before */
  if (wasState == BlockState::Doomed ||
      wasPlaceholder != (b.dataState() == BlockState::Placeholder))
  {
    relations_.markDirty(h); /* back, or now the provider's refs or the rows */
  }
}

Status Library::hostChanged(BlockHandle h, const char *op, BlockState from, BlockState to)
{
  Datablock &b = *rec(h);
  if (b.state_ == BlockState::Placeholder && b.adoption_) {
    /* Its data was taken out by unadopt, and may come back. */
    if (Datablock *k = rec(b.adoption_->kept); k && k->deletedFrom_ == from) {
      k->deletedFrom_ = to;
      return Status();
    }
  }
  if (b.dataState() != from) {
    return wrongState(b, op, from);
  }
  if (b.state_ == BlockState::InHistory) {
    b.deletedFrom_ = to;
    setState(h, BlockState::InHistory); /* a transition of its data */
  } else {
    setState(h, to);
  }
  /* A host provider may report differently while its data is gone. */
  relations_.markDirty(h);
  return Status();
}

Status Library::onHostDestroyed(BlockId id)
{
  CDCC_TRY(busyIfSweeping("onHostDestroyed"));
  const BlockHandle h = find(id);
  if (!rec(h)) {
    return noBlock("onHostDestroyed");
  }
  return hostChanged(h, "onHostDestroyed", BlockState::Live, BlockState::Detached);
}

Status Library::onHostRestored(BlockId id)
{
  CDCC_TRY(busyIfSweeping("onHostRestored"));
  const BlockHandle h = find(id);
  if (!rec(h)) {
    return noBlock("onHostRestored");
  }
  CDCC_TRY(hostChanged(h, "onHostRestored", BlockState::Detached, BlockState::Live));
  revived(find(id));
  return Status();
}

/* ---- flags and pins ---- */

void Library::setFlag(BlockHandle h, BlockFlags flag, bool on)
{
  CDCC_CHECK(flag != BlockFlags::HasOverrides, "HasOverrides follows setOverride");
  runOrDefer([this, h, flag, on]() {
    if (Datablock *b = rec(h)) {
      b->flags_ = on ? (b->flags_ | flag) : (b->flags_ & ~flag);
    }
  });
}

/* ---- data and references ---- */

void *Library::data(BlockHandle h) const
{
  const Datablock *b = rec(h);
  if (!b || b->state_ != BlockState::Live) {
    return nullptr;
  }
  BlockProvider p = types_.provider(b->type_);
  return p ? p.data(*b) : nullptr;
}

BlockHandle Library::resolveRef(const RefCell &cell) const
{
  if (cell.target.isNull()) {
    return BlockHandle();
  }
  const BlockId want = clients_.canonical(cell.target);
  const Datablock *cached = rec(cell.cache);
  /* A Doomed record keeps its old id, which may name another record by now. */
  if (!cached || cached->id_ != want || cached->state_ == BlockState::Doomed) {
    cell.cache = find(want);
    cached = rec(cell.cache);
  }
  return cached && cached->state_ == BlockState::Live ? cell.cache : BlockHandle();
}

Status Library::setRefCell(RefCell &cell, BlockId target, const char *what)
{
  CDCC_TRY(busyIfSweeping(what));
  if (cell.kind == RefKind::Strong && target.isNull()) {
    return Status::error(StatusCode::InvalidArgument,
                         (std::string(what) + ": a Strong ref can't be null").c_str());
  }
  cell.target = target.isNull() ? target : clients_.canonical(target);
  cell.cache = find(cell.target);
  return Status();
}

Status Library::writeRef(BlockHandle owner, RefCell &cell, BlockId target)
{
  const detail::RelationsIndex::Cell out{cell.target, cell.kind};
  CDCC_TRY(setRefCell(cell, target, "writeRef"));
  relations_.change(owner, out, {cell.target, cell.kind});
  changed(owner,
          detail::ChangeKinds::Refs,
          detail::RefDelta::cell(cell.kind, canonicalOrNull(out.target), cell.target));
  return Status();
}

Status Library::writeRef(RefCell &cell, BlockId target)
{
  CDCC_TRY(setRefCell(cell, target, "writeRef"));
  relations_.setFull(); /* whose cell it is isn't known */
  changedUnnamed();
  return Status();
}

Status Library::initRef(RefCell &cell, BlockId target)
{
  return setRefCell(cell, target, "initRef");
}

void Library::noteRef(BlockHandle owner, const RefCell &cell, bool added, bool members)
{
  const detail::RelationsIndex::Cell c{cell.target, cell.kind}, none;
  relations_.change(owner, added ? none : c, added ? c : none);
  /* Deferred, it must say what was reported then: by value. */
  const BlockId target = canonicalOrNull(cell.target);
  detail::RefDelta delta = detail::RefDelta::cell(
      cell.kind, added ? BlockId() : target, added ? target : BlockId());
  delta.members = members;
  runOrDefer([this, owner, id = idOf(owner), delta]() {
    moveEpoch();
    name(owner, id, detail::ChangeKinds::Refs, delta);
  });
}

void Library::noteRefAdded(BlockHandle owner, const RefCell &cell)
{
  noteRef(owner, cell, true, false);
}

void Library::noteRefRemoved(BlockHandle owner, const RefCell &cell)
{
  noteRef(owner, cell, false, false);
}

void Library::noteRefAdded(BlockHandle owner, const RefCell &cell, detail::MemberCell)
{
  noteRef(owner, cell, true, true);
}

void Library::noteRefRemoved(BlockHandle owner, const RefCell &cell, detail::MemberCell)
{
  noteRef(owner, cell, false, true);
}

void Library::noteRefsChanged(BlockHandle owner)
{
  relations_.markDirty(owner);
  runOrDefer([this, owner, id = idOf(owner)]() {
    moveEpoch();
    name(owner, id, detail::ChangeKinds::Refs, detail::RefDelta::rescanAll());
  });
}

void Library::noteRefsChanged(std::span<const BlockHandle> owners)
{
  struct Named {
    BlockHandle h;
    BlockId id;
  };
  Vector<Named> named;
  for (BlockHandle h : owners) {
    relations_.markDirty(h);
    named.append(Named{h, idOf(h)});
  }
  runOrDefer([this, named = std::move(named)]() {
    moveEpoch();
    for (const Named &n : named) {
      name(n.h, n.id, detail::ChangeKinds::Refs, detail::RefDelta::rescanAll());
    }
    if (named.size() == 0) {
      log_.addUnnamed(epoch_); /* names nothing, but moved */
    }
  });
}

void Library::noteRefsChanged()
{
  relations_.setFull();
  runOrDefer([this]() { changedUnnamed(); });
}

/* ---- slots ---- */

Status
Library::setSlot(BlockHandle owner, TypeId ns, int64_t key, BlockId target, RefKind kind)
{
  CDCC_TRY(busyIfSweeping("setSlot"));
  Datablock *b = rec(owner);
  if (!b) {
    return noBlock("setSlot");
  }
  if (kind == RefKind::Strong && target.isNull()) {
    return Status::error(StatusCode::InvalidArgument,
                         "setSlot: a Strong ref can't be null");
  }
  Datablock::Slot *slot = nullptr;
  for (Datablock::Slot &s : b->slots_) {
    if (s.ns == ns && s.key == key) {
      slot = &s;
    }
  }
  detail::RelationsIndex::Cell before;
  if (slot) {
    before = {slot->cell.target, slot->cell.kind};
  } else {
    b->slots_.append(Datablock::Slot{ns, key, RefCell(kind)});
    slot = &b->slots_.last();
  }
  slot->cell.kind = kind;
  slot->cell.target = target.isNull() ? target : clients_.canonical(target);
  slot->cell.cache = find(slot->cell.target);
  relations_.change(owner, before, {slot->cell.target, kind});
  /* A slot that changes kind is two deltas of different kinds: a rescan. */
  changed(owner,
          detail::ChangeKinds::Refs,
          !before.target.isNull() && before.kind != kind
              ? detail::RefDelta::rescanAll()
              : detail::RefDelta::cell(
                    kind, canonicalOrNull(before.target), slot->cell.target));
  return Status();
}

const RefCell *Library::slot(BlockHandle owner, TypeId ns, int64_t key) const
{
  const Datablock *b = rec(owner);
  if (!b) {
    return nullptr;
  }
  for (const Datablock::Slot &s : b->slots_) {
    if (s.ns == ns && s.key == key) {
      return &s.cell;
    }
  }
  return nullptr;
}

Status Library::removeSlot(BlockHandle owner, TypeId ns, int64_t key)
{
  CDCC_TRY(busyIfSweeping("removeSlot"));
  Datablock *b = rec(owner);
  if (!b) {
    return noBlock("removeSlot");
  }
  for (int i = 0; i < int(b->slots_.size()); i++) {
    if (b->slots_[i].ns == ns && b->slots_[i].key == key) {
      const RefCell gone = b->slots_[i].cell;
      b->slots_.remove_at(i);
      relations_.change(owner, {gone.target, gone.kind}, {});
      changed(owner,
              detail::ChangeKinds::Refs,
              detail::RefDelta::cell(gone.kind, canonicalOrNull(gone.target), BlockId()));
      return Status();
    }
  }
  return Status::error(StatusCode::NotFound, "removeSlot: no such slot");
}

Status Library::forEachRefWith(const Datablock &b,
                               litestl::util::function<void(RefCell &)> &fn,
                               litestl::util::function<void(RefVisitor &)> visit) const
{
  /* A pending sticky error is set aside, so a provider's failure shows even behind one
   * nobody took yet. The earlier error stays sticky (the first error wins); the
   * provider's then reaches the caller only through the returned Status. */
  Status earlier = rt_.takeStickyError();
  RefVisitor visitor(
      [](void *ctx, RefCell &cell) {
        (*static_cast<litestl::util::function<void(RefCell &)> *>(ctx))(cell);
      },
      &fn);
  visit(visitor);
  Status mine = rt_.takeStickyError();
  rt_.setStickyError(earlier.ok() ? mine : std::move(earlier));
  if (!mine.ok()) {
    return Status::error(StatusCode::Internal,
                         ("forEachRef: a provider of '" + std::string(b.name_.c_str()) +
                          "' failed: " + mine.message())
                             .c_str());
  }
  return Status();
}

Status Library::forEachDataRef(BlockHandle h,
                               litestl::util::function<void(RefCell &)> fn) const
{
  const Datablock *b = rec(h);
  if (!b) {
    return noBlock("forEachDataRef");
  }
  /* The provider can enumerate while its data or wrapper exists: Live, held by the
   * history, Detached (whose targets must survive until the host restores it), or Doomed
   * (whose pinned data may reach them). */
  BlockProvider p = types_.provider(b->type_);
  if (b->dataState() == BlockState::Placeholder) {
    for (RefCell &cell : const_cast<Datablock *>(b)->placeholderData_.refs) {
      fn(cell);
    }
    return Status();
  }
  if (!p) {
    return Status();
  }
  return forEachRefWith(*b, fn, [&](RefVisitor &v) { p.forEachRef(*b, v); });
}

Status Library::forEachRef(BlockHandle h,
                           litestl::util::function<void(RefCell &)> fn) const
{
  CDCC_TRY(forEachDataRef(h, fn));
  Datablock *b = const_cast<Library *>(this)->rec(h);
  for (Datablock::Slot &s : b->slots_) {
    fn(s.cell);
  }
  for (const Datablock::Attachment &a : b->attachments_) {
    const AttachmentProvider p = attachmentTypes_.find(a.type)->provider.get();
    if (p.hasForeachRef()) {
      CDCC_TRY(
          forEachRefWith(*b, fn, [&](RefVisitor &v) { p.forEachRef(*b, a.data, v); }));
    }
  }
  if (b->opaque_) {
    for (OpaqueAttachment &o : *b->opaque_) {
      for (RefCell &cell : o.payload.refs) {
        fn(cell);
      }
    }
  }
  return Status();
}

/* ---- interfaces ---- */

IfaceRef Library::queryRaw(BlockHandle h, InterfaceId iface) const
{
  const Datablock *b = rec(h);
  if (!b || b->state_ != BlockState::Live) {
    return IfaceRef();
  }
  if (b->hasFlag(BlockFlags::HasOverrides)) {
    for (const Datablock::Override &o : b->overrides_) {
      if (o.iface == iface) {
        return o.ref;
      }
    }
  }
  if (void *self = data(h)) {
    if (const IfaceTable *t = rt_.ifaces().find(b->type_, iface)) {
      return IfaceRef(t, self);
    }
  }
  BlockProvider p = types_.provider(b->type_);
  if (p && p.hasQueryInterface()) {
    const QueryAnswer a = p.queryInterface(*b, iface);
    if (a.implType) {
      if (const IfaceTable *t = rt_.ifaces().find(a.implType, iface)) {
        return IfaceRef(t, a.self);
      }
    }
  }
  return IfaceRef();
}

Status Library::setOverride(BlockHandle h, InterfaceId iface, IfaceRef ref)
{
  CDCC_TRY(busyIfSweeping("setOverride"));
  Datablock *b = rec(h);
  if (!b) {
    return noBlock("setOverride");
  }
  if (!ref || ref.table()->iface != iface) {
    return Status::error(
        StatusCode::TypeMismatch,
        "setOverride: the interface value is null or of another interface");
  }
  for (Datablock::Override &o : b->overrides_) {
    if (o.iface == iface) {
      o.ref = ref;
      changed(h, detail::ChangeKinds::Overrides); /* what query() answers changed */
      return Status();
    }
  }
  b->overrides_.append(Datablock::Override{iface, ref});
  b->flags_ = b->flags_ | BlockFlags::HasOverrides;
  changed(h, detail::ChangeKinds::Overrides);
  if (b->state_ != BlockState::Doomed) {
    kinds_.update(h, *b);
  }
  return Status();
}

void Library::clearOverride(BlockHandle h, InterfaceId iface)
{
  runOrDefer([this, h, iface]() {
    Datablock *b = rec(h);
    if (!b) {
      return;
    }
    for (int i = 0; i < int(b->overrides_.size()); i++) {
      if (b->overrides_[i].iface == iface) {
        b->overrides_.remove_at(i);
        changed(h, detail::ChangeKinds::Overrides);
        break;
      }
    }
    if (b->overrides_.size() == 0) {
      b->flags_ = b->flags_ & ~BlockFlags::HasOverrides;
    }
    if (b->state_ != BlockState::Doomed) {
      kinds_.update(h, *b);
    }
  });
}

/* ---- attachments ---- */

Status Library::attach(BlockHandle h, TypeId type, void *data)
{
  CDCC_TRY(busyIfSweeping("attach"));
  Datablock *b = rec(h);
  if (!b) {
    return noBlock("attach");
  }
  if (!attachmentTypes_.find(type)) {
    const char *name = rt_.nameOf(type);
    return Status::error(StatusCode::NotFound,
                         ("attach: '" + std::string(name ? name : "?") +
                          "' is not a registered attachment type")
                             .c_str());
  }
  if (!data) {
    return Status::error(StatusCode::InvalidArgument, "attach: the data is null");
  }
  if (hasAttachment(h, type)) {
    return Status::error(StatusCode::AlreadyExists,
                         "attach: the block has this attachment");
  }
  b->attachments_.append(Datablock::Attachment{type, data});
  relations_.markDirty(h);
  changed(h, detail::ChangeKinds::Attachments);
  return Status();
}

Result<void *> Library::detach(BlockHandle h, TypeId type)
{
  CDCC_TRY(busyIfSweeping("detach"));
  Datablock *b = rec(h);
  if (!b) {
    return noBlock("detach");
  }
  for (int i = 0; i < int(b->attachments_.size()); i++) {
    if (b->attachments_[i].type == type) {
      void *data = b->attachments_[i].data;
      b->attachments_.remove_at(i);
      relations_.markDirty(h);
      changed(h, detail::ChangeKinds::Attachments);
      return data;
    }
  }
  return Status::error(StatusCode::NotFound, "detach: no such attachment");
}

bool Library::hasAttachment(BlockHandle h, TypeId type) const
{
  bool has = false;
  forEachAttachment(h, [&](TypeId t, void *) { has |= t == type; });
  forEachOpaqueAttachment(h, [&](const OpaqueAttachment &o) {
    has |= detail::typeNamed(o.typeName.c_str()) == type;
  });
  return has;
}

Result<OpaqueAttachment> Library::detachOpaque(BlockHandle h, TypeId type)
{
  CDCC_TRY(busyIfSweeping("detachOpaque"));
  Datablock *b = rec(h);
  if (!b) {
    return noBlock("detachOpaque");
  }
  for (int i = 0; b->opaque_ && i < int(b->opaque_->size()); i++) {
    if (detail::typeNamed((*b->opaque_)[i].typeName.c_str()) == type) {
      OpaqueAttachment out = std::move((*b->opaque_)[i]);
      b->opaque_->remove_at(i);
      if (b->opaque_->size() == 0) {
        b->opaque_.reset();
      }
      relations_.markDirty(h);
      changed(h, detail::ChangeKinds::Attachments);
      return out;
    }
  }
  return Status::error(StatusCode::NotFound, "detachOpaque: no such attachment");
}

Status Library::attachOpaque(BlockHandle h, OpaqueAttachment attachment)
{
  CDCC_TRY(busyIfSweeping("attachOpaque"));
  Datablock *b = rec(h);
  if (!b) {
    return noBlock("attachOpaque");
  }
  const TypeId type = detail::typeNamed(attachment.typeName.c_str());
  if (!type) {
    return Status::error(StatusCode::InvalidArgument, "attachOpaque: no type name");
  }
  if (hasAttachment(h, type)) {
    return Status::error(StatusCode::AlreadyExists,
                         "attachOpaque: the block has this attachment");
  }
  b->addOpaque(std::move(attachment));
  relations_.markDirty(h);
  changed(h, detail::ChangeKinds::Attachments);
  return Status();
}

void *Library::attachment(BlockHandle h, TypeId type) const
{
  const Datablock *b = rec(h);
  if (!b) {
    return nullptr;
  }
  for (const Datablock::Attachment &a : b->attachments_) {
    if (a.type == type) {
      return a.data;
    }
  }
  return nullptr;
}

/* ---- payloads ---- */

void Library::adoptData(BlockHandle h, void *data, bool keep)
{
  Datablock *b = rec(h);
  if (!b) {
    return;
  }
  b->clientData_ = data;
  relations_.markDirty(h);
  changed(h, detail::ChangeKinds::Data);
  if (keep) {
    return;
  }
  /* Sever and destroy, as a sweep does. */
  forEachDataRef(h, [](RefCell &cell) {
    cell.target = BlockId();
    cell.cache = BlockHandle();
  }).ignore();
  sweeping_ = true;
  types_.provider(b->type_).destroy(*b);
  sweeping_ = false;
  b->clientData_ = nullptr;
  if (!loading_) {
    runDeferred();
  }
}

uint64_t Library::byteSize(BlockHandle h) const
{
  const Datablock *b = rec(h);
  if (!b) {
    return 0;
  }
  uint64_t n = sizeof(Datablock) + uint64_t(b->placeholderData_.bytes.size()) +
               uint64_t(b->placeholderData_.refs.size()) * sizeof(RefCell);
  const BlockProvider p = types_.provider(b->type_);
  return p && p.hasByteSize() && b->dataState() == BlockState::Live ? n + p.byteSize(*b)
                                                                    : n;
}

/* ---- validation ---- */

Status Library::validate() const
{
  if (int(byId_.size()) != size()) {
    return Status::error(StatusCode::Internal,
                         "Library: the id index and the records differ in size");
  }
  int doomed = 0;
  const_cast<Library *>(this)->pool_.forEach([&doomed](BlockHandle, Datablock &b) {
    doomed += b.state_ == BlockState::Doomed ? 1 : 0;
  });
  if (doomed != doomedCount_) {
    return Status::error(StatusCode::Internal,
                         "Library: the Doomed count is out of date");
  }
  renormalizeIds();
  Status status;
  forEach([&](BlockHandle h, const Datablock &b) {
    const BlockHandle *indexed = byId_.lookup_ptr(keyOf(b.id_));
    if (status.ok() && (!indexed || *indexed != h)) {
      status = Status::error(StatusCode::Internal,
                             ("Library: block '" + std::string(b.name_.c_str()) +
                              "' is not indexed under its id, or shares it")
                                 .c_str());
    }
    if (status.ok() && b.hasFlag(BlockFlags::HasOverrides) != (b.overrides_.size() > 0)) {
      status =
          Status::error(StatusCode::Internal, "Library: HasOverrides is out of date");
    }
  });
  return status.ok() ? kinds_.audit(*this) : status;
}

} // namespace coredcc
