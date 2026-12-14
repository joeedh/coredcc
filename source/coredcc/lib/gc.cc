/* Library relations and garbage collection (architecture §8a, "Lifetime and garbage
 * collection"). */
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/library.h"

#include <algorithm>
#include <string>

namespace coredcc {

using litestl::util::Map;
using litestl::util::Vector;

Vector<BlockHandle> Library::usersOf(BlockHandle target) const
{
  const Datablock *t = rec(target);
  if (!t) {
    return {};
  }
  if (!busy()) {
    relations_.settle(); /* busy: as of the last settle; the data may be half made */
  }
  return relations_.usersOf(keyOf(clients_.canonical(t->id_)));
}

Vector<RefUse> Library::usesOf(BlockHandle target) const
{
  const Datablock *t = rec(target);
  if (!t) {
    return {};
  }
  if (!busy()) {
    relations_.settle();
  }
  return relations_.usesOf(keyOf(clients_.canonical(t->id_)), false);
}

Vector<Library::TargetUse>
Library::usesNow(std::span<const BlockIdKey> targets,
                 litestl::util::function<bool(const Datablock &)> wanted) const
{
  if (!busy()) {
    relations_.settle();
  }
  Map<BlockIdKey, int> which;
  for (int i = 0; i < int(targets.size()); i++) {
    which.add(targets[i], i);
  }
  Vector<TargetUse> out;
  Map<int, RefCounts> counts;
  const auto enumerate = [&](BlockHandle h) {
    if (!wanted(*rec(h))) {
      return;
    }
    counts.clear();
    forEachRef(h, [&](RefCell &cell) {
      if (!cell.target.isNull()) {
        if (const int *t = which.lookup_ptr(keyOf(clients_.canonical(cell.target)))) {
          counts[*t].of(cell.kind)++;
        }
      }
    }).ignore(); /* a provider's failure is sticky; its block counts as far as it got */
    for (auto &pair : counts) {
      out.append(TargetUse{h, pair.key, pair.value});
    }
  };
  if (!relations_.whole()) {
    forEach([&](BlockHandle h, const Datablock &) { enumerate(h); });
  } else {
    for (int i = 0; i < int(targets.size()); i++) {
      for (const RefUse &use : relations_.usesOf(targets[i], true)) {
        if (wanted(*rec(use.user))) {
          out.append(TargetUse{use.user, i, use.counts});
        }
      }
    }
    for (BlockHandle h : relations_.dirtyBlocks()) {
      enumerate(h);
    }
  }
  std::stable_sort(
      out.data(), out.data() + out.size(), [](const TargetUse &a, const TargetUse &b) {
        return a.user.index < b.user.index;
      });
  return out;
}

bool Library::mayReference(std::span<const BlockId> targets, Vector<BlockHandle> &out) const
{
  out.clear();
  if (!busy()) {
    relations_.settle();
  }
  if (!relations_.whole()) {
    return false;
  }
  for (const BlockId &target : targets) {
    for (const RefUse &use : relations_.usesOf(keyOf(clients_.canonical(target)), true)) {
      out.append(use.user);
    }
  }
  for (BlockHandle h : relations_.dirtyBlocks()) {
    out.append(h);
  }
  std::sort(out.data(), out.data() + out.size(), [](BlockHandle a, BlockHandle b) {
    return a.index < b.index;
  });
  int kept = 0;
  for (int i = 0; i < int(out.size()); i++) {
    if (kept == 0 || !(out[kept - 1] == out[i])) {
      out[kept++] = out[i];
    }
  }
  out.resize(kept);
  return true;
}

Status Library::auditRelations() const
{
  CDCC_TRY(busyIfSweeping("auditRelations"));
  relations_.settle();
  CDCC_TRY(kinds_.audit(*this));
  return relations_.audit();
}

void Library::endNoCollect()
{
  CDCC_CHECK(noCollect_ > 0, "endNoCollect without beginNoCollect");
  noCollect_--;
  releaseDoomed();
}

Result<int> Library::collect()
{
  if (noCollect_ > 0) {
    return Status::error(StatusCode::Busy,
                         "collect: an interactive command or an evaluation is running");
  }
  CDCC_TRY(busyIfSweeping("collect"));
  if (rt_.hasStickyError()) {
    return Status::error(StatusCode::FailedPrecondition,
                         "collect: a sticky error is pending; take it first");
  }
  renormalizeIds();
  /* Providers' forEachRef runs during the settle and the mark: library calls from it are
   * Busy too. */
  collecting_ = true;
  struct ClearOnExit {
    bool &flag;
    Library &lib;
    ~ClearOnExit()
    {
      flag = false;
      lib.releaseDoomed(); /* unpinned while marking */
    }
  } clearOnExit{collecting_, *this};
  auto providerFailure = [this](Status s) {
    Status sticky = rt_.takeStickyError();
    return sticky.ok() ? s : sticky;
  };

  if (audit_) {
    relations_.settle();
    if (rt_.hasStickyError()) {
      return rt_.takeStickyError(); /* a rescan failed: no enumeration can be trusted */
    }
    if (Status s = relations_.audit(); !s.ok()) {
      return providerFailure(
          Status::error(s.code(), ("collect: " + std::string(s.message())).c_str()));
    }
  }

  /* Mark. Every record that isn't Live is held by something (the history, the host, a
   * file, a Doomed block's Host pins), so it is a root too, unless it only stands for a
   * missing block. */
  Map<BlockHandle, bool> marked;
  Vector<BlockHandle> stack;
  pool_.forEach([&](BlockHandle h, Datablock &b) {
    const bool held = b.state_ != BlockState::Live &&
                      (b.state_ != BlockState::Placeholder || b.type_ ||
                       b.placeholderReason_ != PlaceholderReason::MissingBlock);
    if (held || b.hasFlag(BlockFlags::Root) || b.hasFlag(BlockFlags::FakeUser) ||
        b.pins() > 0)
    {
      marked.add(h, true);
      stack.append(h);
    }
  });
  while (stack.size() > 0) {
    const BlockHandle h = stack.pop_back();
    Status s = forEachRef(h, [&](RefCell &cell) {
      if (!isStrong(cell.kind) || cell.target.isNull()) {
        return;
      }
      const BlockHandle t = find(cell.target);
      if (t && !marked.lookup_ptr(t)) {
        marked.add(t, true);
        stack.append(t);
      }
    });
    if (!s.ok()) {
      return providerFailure(s);
    }
  }

  Vector<BlockHandle> garbage;
  forEach([&](BlockHandle h, const Datablock &) {
    if (!marked.lookup_ptr(h)) {
      garbage.append(h);
    }
  });
  collecting_ = false; /* the sweep has its own guard */
  destroyBlocks(garbage);
  if (rt_.hasStickyError()) {
    /* A provider failed during the sweep; the blocks are gone regardless. */
    return rt_.takeStickyError();
  }
  releaseDoomed();
  if (Status s = takeDeferredErrors(); !s.ok()) {
    return s;
  }
  return int(garbage.size());
}

void Library::noticeWeakLost(const Vector<BlockHandle> &lost)
{
  Map<BlockIdKey, bool> dying;
  Vector<BlockIdKey> keys;
  for (BlockHandle h : lost) {
    if (rec(h)->state_ != BlockState::Doomed) {
      const BlockIdKey key = keyOf(clients_.canonical(rec(h)->id_));
      if (dying.add(key, true)) {
        keys.append(key);
      }
    }
  }
  if (dying.size() == 0) {
    return;
  }
  /* Those that may hold a Weak ref into `lost`: by the index, its Weak users and the
   * blocks it doesn't know now; every block when it can't answer (the settle before the
   * sweep didn't run, or runs). The code below finds what each holds. */
  Vector<BlockHandle> users;
  if (relations_.whole()) {
    for (const BlockIdKey &key : keys) {
      for (const RefUse &use : relations_.usesOf(key, true)) {
        if (use.counts.weak > 0) {
          users.append(use.user);
        }
      }
    }
    for (BlockHandle h : relations_.dirtyBlocks()) {
      users.append(h);
    }
  } else {
    forEach([&](BlockHandle h, const Datablock &) { users.append(h); });
  }
  std::sort(users.data(), users.data() + users.size(), [](BlockHandle a, BlockHandle b) {
    return a.index < b.index;
  });
  for (int i = 0; i < int(users.size()); i++) {
    const BlockHandle user = users[i];
    if ((i > 0 && users[i - 1] == user) ||
        dying.lookup_ptr(keyOf(clients_.canonical(rec(user)->id_))))
    {
      continue;
    }
    const Datablock &u = *rec(user);
    Vector<BlockHandle> hit;
    litestl::util::function<void(RefCell &)> note = [&](RefCell &cell) {
      if (cell.kind == RefKind::Weak && !cell.target.isNull() &&
          dying.lookup_ptr(keyOf(clients_.canonical(cell.target))))
      {
        hit.append(find(cell.target));
      }
    };
    /* Only a block that has its data: not a placeholder, and not a Detached one. */
    BlockProvider p = types_.provider(u.type_);
    if (p && p.hasOnWeakTargetLost() && u.dataState() == BlockState::Live) {
      forEachDataRef(user, note).ignore();
      for (BlockHandle l : hit) {
        p.onWeakTargetLost(u, *rec(l));
      }
    }
    for (const Datablock::Attachment &a : u.attachments_) {
      AttachmentProvider ap = attachmentTypes_.find(a.type)->provider.get();
      if (!ap.hasOnWeakTargetLost() || !ap.hasForeachRef()) {
        continue;
      }
      hit.clear();
      forEachRefWith(u, note, [&](RefVisitor &v) {
        ap.forEachRef(u, a.data, v);
      }).ignore();
      for (BlockHandle l : hit) {
        ap.onWeakTargetLost(u, a.data, *rec(l));
      }
    }
  }
}

void Library::destroyBlocks(const Vector<BlockHandle> &garbage)
{
  if (garbage.size() == 0) {
    return;
  }
  const bool settle = !busy();
  sweeping_ = true; /* providers called by the settle see the sweep's Busy rules */
  if (settle) {
    relations_.settle(); /* so the notices read current references */
  }
  /* Phase 1a: tell survivors that hold weak refs into the garbage. */
  noticeWeakLost(garbage);
  /* Phase 1b: sever every reference out of the garbage, so no destroy reaches another
   * dying block through one. */
  for (BlockHandle h : garbage) {
    forEachRef(h, [](RefCell &cell) {
      cell.target = BlockId();
      cell.cache = BlockHandle();
    }).ignore();
  }
  /* Phase 2: destroy. The change log names each by the id it had. */
  Vector<BlockId> ids;
  for (BlockHandle h : garbage) {
    Datablock *b = rec(h);
    ids.append(b->id_);
    if (BlockProvider p = types_.provider(b->type_);
        p && b->dataState() != BlockState::Placeholder)
    {
      p.destroy(*b);
    }
    for (Datablock::Attachment &a : b->attachments_) {
      AttachmentProvider p = attachmentTypes_.find(a.type)->provider.get();
      p.destroy(a.data);
    }
    relations_.remove(h); /* by its forward table: its cells are severed */
    kinds_.remove(h);
    if (b->state_ == BlockState::Doomed) {
      doomedCount_--; /* its id may be another record's */
    } else {
      byId_.remove(keyOf(b->id_));
      removed_++;
    }
    pool_.destroy(h);
  }
  sweeping_ = false;
  moveEpoch();
  for (int i = 0; i < int(garbage.size()); i++) {
    name(garbage[i], ids[i], detail::ChangeKinds::Destroyed);
  }
  runDeferred();
}

void Library::runDeferred()
{
  Vector<litestl::util::function<void()>> later = std::move(deferred_);
  deferred_.clear();
  for (auto &fn : later) {
    fn();
  }
}

} // namespace coredcc
