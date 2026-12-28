#include "coredcc/command/block_snapshot.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/command/executor.h"
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/payload_schema.h"
#include "coredcc/lib/registry.h"

#include <string>
#include <utility>

namespace coredcc {

using litestl::util::Vector;

struct BlockSnapshot::Loaded {
  TypeId attachment;
  BlockPayload payload;
};

namespace {

Status failed(StatusCode code, const std::string &msg)
{
  return Status::error(code, msg.c_str());
}

void gather(Status &into, const Status &s)
{
  if (s.ok()) {
    return;
  }
  into = into.ok()
             ? s
             : Status::error(
                   into.code(),
                   (std::string(into.message()) + "; also: " + s.message()).c_str());
}

std::string quoted(const Library &lib, BlockHandle h)
{
  const Datablock *b = lib.get(h);
  return b ? "'" + std::string(b->name().c_str()) + "'" : std::string("a block");
}

/* Equal bytes split into the same chunks (SnapshotStore::putChunks). */
bool sameKeys(const ChunkKeys &a, const ChunkKeys &b)
{
  if (a.size() != b.size()) {
    return false;
  }
  for (int i = 0; i < int(a.size()); i++) {
    if (!(a[i] == b[i])) {
      return false;
    }
  }
  return true;
}

/* Whether the two lists have the same types, in any order. */
bool sameTypes(const Vector<TypeId> &a, const Vector<TypeId> &b)
{
  if (a.size() != b.size()) {
    return false;
  }
  for (TypeId t : a) {
    bool found = false;
    for (TypeId u : b) {
      found = found || t == u;
    }
    if (!found) {
      return false;
    }
  }
  return true;
}

/* The record whose exec runs, else the open interactive command's; null for neither. */
const CommandRecord *recordOf(const Context &ctx)
{
  const CommandExecutor *ex = ctx.executor();
  const CommandRecord *rec = ex ? ex->innermost() : nullptr;
  return rec ? rec : ex ? ex->openRecord() : nullptr;
}

/* Takes a pending sticky error out of the way: payloads aren't read or written while
 * there is one. It is pending again after, ahead of any error set meanwhile. */
class StickyAside {
public:
  explicit StickyAside(Runtime &rt) : rt_(rt), held_(rt.takeStickyError())
  {
  }
  ~StickyAside()
  {
    if (!held_.ok()) {
      gather(held_, rt_.takeStickyError());
      rt_.setStickyError(std::move(held_));
    }
  }
  StickyAside(const StickyAside &) = delete;
  StickyAside &operator=(const StickyAside &) = delete;

private:
  Runtime &rt_;
  Status held_;
};

} // namespace

/* ---- lifetime ---- */

BlockSnapshot::~BlockSnapshot()
{
  releaseAll();
}

BlockSnapshot::BlockSnapshot(BlockSnapshot &&b) noexcept
    : entries_(std::move(b.entries_)), store_(std::move(b.store_)), counted_(b.counted_),
      rt_(b.rt_), lib_(std::move(b.lib_)), root_(b.root_), ended_(b.ended_),
      restoreAtDiscard_(std::exchange(b.restoreAtDiscard_, false)), live_(b.live_)
{
  b.entries_.clear();
}

BlockSnapshot &BlockSnapshot::operator=(BlockSnapshot &&b) noexcept
{
  if (this != &b) {
    releaseAll();
    entries_ = std::move(b.entries_);
    b.entries_.clear();
    store_ = std::move(b.store_);
    counted_ = b.counted_;
    rt_ = b.rt_;
    lib_ = std::move(b.lib_);
    root_ = b.root_;
    ended_ = b.ended_;
    restoreAtDiscard_ = std::exchange(b.restoreAtDiscard_, false);
    live_ = b.live_;
  }
  return *this;
}

void BlockSnapshot::release(Image &image)
{
  for (Part &p : image.parts) {
    store_->releaseChunks(p.chunks);
  }
  image.parts.clear();
  image.pins.clear();
}

void BlockSnapshot::releaseAll()
{
  for (Entry &e : entries_) {
    release(e.before);
    release(e.after);
  }
  entries_.clear();
}

/* ---- images ---- */

Status BlockSnapshot::capture(Library &lib, BlockHandle h, Image &out)
{
  Image image;
  const auto put = [&](TypeId attachment, Result<BlockPayload> payload) -> Status {
    if (!payload.ok()) {
      return payload.status();
    }
    Part part;
    CDCC_TRY(store_->putChunks(
        std::span<const uint8_t>(payload->bytes.data(), size_t(payload->bytes.size())),
        part.chunks));
    part.attachment = attachment;
    part.version = payload->version;
    part.refs = std::move(payload->refs);
    part.schema = std::move(payload->schema);
    image.parts.append(std::move(part));
    return Status();
  };
  Status s = put(TypeId(), writePayload(lib, h));
  for (TypeId type : persistentAttachments(lib, h)) {
    if (s.ok()) {
      s = put(type, writeAttachmentPayload(lib, h, type));
    }
  }
  if (!s.ok()) {
    release(image);
    return Status::error(
        s.code(),
        ("taking a snapshot of " + quoted(lib, h) + ": " + s.message()).c_str());
  }
  litestl::util::Map<BlockHandle, bool> seen;
  for (const Part &p : image.parts) {
    for (const RefCell &cell : p.refs) {
      const BlockHandle t = lib.find(cell.target);
      if (t && seen.add(t, true)) {
        image.pins.append(HistoryBlock(lib, t));
      }
    }
  }
  release(out);
  out = std::move(image);
  return Status();
}

bool BlockSnapshot::same(const Image &a, const Image &b) const
{
  if (a.parts.size() != b.parts.size()) {
    return false;
  }
  for (int i = 0; i < int(a.parts.size()); i++) {
    const Part &p = a.parts[i], &q = b.parts[i];
    if (p.attachment != q.attachment || p.version != q.version ||
        !sameKeys(p.chunks, q.chunks) || !sameSchema(p.schema, q.schema) ||
        p.refs.size() != q.refs.size())
    {
      return false;
    }
    for (int r = 0; r < int(p.refs.size()); r++) {
      if (p.refs[r].target != q.refs[r].target || p.refs[r].kind != q.refs[r].kind) {
        return false;
      }
    }
  }
  return true;
}

Status BlockSnapshot::load(const Image &image, Parts &out) const
{
  out.clear();
  for (const Part &p : image.parts) {
    Loaded l;
    l.attachment = p.attachment;
    l.payload.version = p.version;
    l.payload.refs = p.refs;
    l.payload.schema = p.schema;
    CDCC_TRY(store_->readChunks(p.chunks, l.payload.bytes));
    out.append(std::move(l));
  }
  return Status();
}

namespace {

/* The block's state now, as parts: what an all-or-nothing restore puts back. */
template <class Parts> Status current(const Library &lib, BlockHandle h, Parts &out)
{
  out.clear();
  Result<BlockPayload> data = writePayload(lib, h);
  if (!data.ok()) {
    return data.status();
  }
  out.append({TypeId(), std::move(data).value()});
  for (TypeId type : persistentAttachments(lib, h)) {
    Result<BlockPayload> p = writeAttachmentPayload(lib, h, type);
    if (!p.ok()) {
      return p.status();
    }
    out.append({type, std::move(p).value()});
  }
  return Status();
}

/* Assigns the parts in order; `done` counts those that were. */
template <class Parts>
Status assignAll(Library &lib, BlockHandle h, const Parts &parts, int &done)
{
  done = 0;
  for (const auto &p : parts) {
    CDCC_TRY(p.attachment.isNull()
                 ? assignPayload(lib, h, p.payload)
                 : assignAttachmentPayload(lib, h, p.attachment, p.payload));
    done++;
  }
  return Status();
}

} // namespace

/* ---- restoring ---- */

Status
BlockSnapshot::restore(Context &ctx, bool after, bool bestEffort, const ThenFn *then)
{
  Runtime &rt = ctx.runtime();
  /* Its sticky error is taken, so that blocks can be put back. */
  const auto runThen = [&]() -> Status {
    Status s = (*then)();
    if (rt.hasStickyError()) {
      gather(s, rt.takeStickyError());
    }
    return s;
  };
  if (entries_.size() == 0) {
    return then ? runThen() : Status(); /* no Library was noted */
  }
  Result<Library *> found = detail::libraryOf(ctx, lib_);
  if (!found.ok()) {
    Status s = found.status();
    if (then && bestEffort) {
      gather(s, runThen());
    }
    return s;
  }
  Library &lib = **found;
  const bool all = bestEffort && live_;
  Vector<int> order;
  for (int i = 0; i < int(entries_.size()); i++) {
    if (all || !entries_[i].unchanged) {
      order.append(i);
    }
  }
  if (!after) {
    for (int i = 0, j = int(order.size()) - 1; i < j; i++, j--) {
      std::swap(order[i], order[j]);
    }
  }
  struct Done {
    BlockHandle h;
    Parts backup;
  };
  Vector<Done> done;
  Vector<BlockId> touched;
  /* Restored data may hold other references: each block touched is enumerated again. */
  Vector<BlockHandle> restored;
  Status failure;
  bool partial = false;
  const auto announce = [&] {
    if (restored.size() > 0) {
      lib.noteRefsChanged(
          std::span<const BlockHandle>(restored.data(), size_t(restored.size())));
    }
    ChangeBus &bus = rt.ext<ChangeBus>();
    for (const BlockId &id : touched) {
      bus.notify(OwnerKey::ofBlock(id));
    }
  };
  /* Gives the blocks restored so far the state they had before this call; `back` is what
   * already went wrong doing so. */
  const auto putBack = [&](Status back) {
    int ignored = 0;
    for (int d = int(done.size()) - 1; d >= 0; d--) {
      gather(back, assignAll(lib, done[d].h, done[d].backup, ignored));
    }
    if (!back.ok()) {
      partial = true;
      failure = Status::error(
          failure.code(),
          (std::string(failure.message()) +
           "; putting back what it had restored failed too: " + back.message())
              .c_str());
    }
  };
  for (int i : order) {
    Entry &e = entries_[i];
    const Image &image = after ? e.after : e.before;
    const BlockHandle h = e.block.get();
    const Datablock *b = lib.get(h);
    Status s;
    if (!b || b->dataState() != BlockState::Live || b->state() == BlockState::Doomed ||
        !b->clientData())
    {
      s = failed(StatusCode::FailedPrecondition,
                 "restoring " + quoted(lib, h) + ": it has no data to restore into");
    } else if (!image.taken()) {
      s = failed(StatusCode::FailedPrecondition,
                 "restoring " + quoted(lib, h) + ": no image was taken");
    } else {
      Vector<TypeId> had;
      for (int p = 1; p < int(image.parts.size()); p++) {
        had.append(image.parts[p].attachment);
      }
      if (!sameTypes(had, persistentAttachments(lib, h))) {
        s = failed(StatusCode::FailedPrecondition,
                   "restoring " + quoted(lib, h) +
                       ": its attachments changed outside the history");
      }
    }
    Parts parts, backup;
    if (s.ok()) {
      s = load(image, parts);
    }
    if (s.ok() && !bestEffort) {
      s = current(lib, h, backup);
    }
    int assigned = 0;
    if (s.ok()) {
      s = assignAll(lib, h, parts, assigned);
      if (assigned > 0 || s.ok()) {
        touched.append(e.block.id());
        restored.append(h);
      }
    }
    if (s.ok()) {
      if (!bestEffort) {
        done.append(Done{h, std::move(backup)});
      }
      continue;
    }
    if (bestEffort) {
      gather(failure, s);
      continue;
    }
    /* All or nothing: put back this block's parts, then the blocks restored before it. */
    failure = s;
    Status back;
    int ignored = 0;
    if (assigned > 0) {
      gather(back, assignAll(lib, h, backup, ignored));
    }
    putBack(std::move(back));
    break;
  }
  announce();
  if (then && (bestEffort || failure.ok())) {
    if (Status s = runThen(); !s.ok()) {
      gather(failure, s);
      if (!bestEffort) {
        putBack(Status());
        announce();
      }
    }
  }
  if (partial) {
    ctx.setLeftPartial(true);
  }
  return failure;
}

Status BlockSnapshot::sameLibrary(Context &ctx) const
{
  return detail::libraryOf(ctx, lib_).status();
}

/* ---- the slots ---- */

Status BlockSnapshot::willChange(Context &ctx, BlockHandle h)
{
  Library *lib = ctx.library();
  if (!lib) {
    return failed(StatusCode::FailedPrecondition,
                  "willChange: the context has no library");
  }
  if (rt_) {
    CDCC_TRY(sameLibrary(ctx));
  }
  CommandExecutor *ex = ctx.executor();
  if (const CommandRecord *rec = recordOf(ctx); rec && rec->subCount() > 0) {
    return failed(StatusCode::FailedPrecondition,
                  "call willChange for every block before running sub-commands");
  }
  const Datablock *b = lib->get(h);
  if (!b) {
    return failed(StatusCode::NotFound, "willChange: no such block");
  }
  if (b->state() != BlockState::Live) {
    return failed(StatusCode::FailedPrecondition,
                  "willChange: " + quoted(*lib, h) + " is " + blockStateName(b->state()) +
                      ", not Live");
  }
  for (const Entry &e : entries_) {
    if (e.block.get() == h) {
      return Status();
    }
  }
  CDCC_TRY(checkAssignable(*lib, h));
  if (!rt_) {
    rt_ = &ctx.runtime();
    lib_ = lib->ref();
    root_ = ctx.root();
  }
  if (!store_) {
    UndoHistory *history = ex ? ex->history() : nullptr;
    store_ = history ? history->snapshotStore(*rt_) : nullptr;
    counted_ = store_ != nullptr;
    if (!store_) {
      store_ = rt_->ext<detail::SharedSnapshotStore>().store();
    }
  }
  Entry e;
  e.block = HistoryBlock(*lib, h);
  CDCC_TRY(capture(*lib, h, e.before));
  entries_.append(std::move(e));
  if (ex) {
    ex->noteListed(ctx, h);
  }
  return Status();
}

Status BlockSnapshot::end(Context &ctx)
{
  ended_ = true;
  const CommandRecord *rec = recordOf(ctx);
  const bool subs = rec && rec->subCount() > 0;
  if (rec && !rec->isSub() && rec->def().has(CommandFlags::Interactive)) {
    live_ = true;
  }
  if (entries_.size() == 0) {
    return Status();
  }
  Result<Library *> found = detail::libraryOf(ctx, lib_);
  if (!found.ok()) {
    return found.status();
  }
  for (Entry &e : entries_) {
    const BlockHandle h = e.block.get();
    if (!h) {
      return failed(StatusCode::FailedPrecondition,
                    "end: a block that willChange listed is gone");
    }
    CDCC_TRY(checkAssignable(**found, h));
    CDCC_TRY(capture(**found, h, e.after));
    /* With sub-commands it isn't that simple: from 1, a raw write of 2 and then a
     * sub-command that sets 1 again leave equal images, but undoing the sub-command gives
     * 2. */
    e.unchanged = !subs && same(e.before, e.after);
    if (e.unchanged) {
      release(e.after);
    }
  }
  if (ctx.changedNothing() && !subs && size() > 0) {
    ctx.setChangedNothing(false);
    ctx.runtime().warn("'" + std::string(rec ? rec->def().name().c_str() : "?") +
                       "' said that it changed nothing, but a block that it listed with "
                       "willChange did change: the claim is ignored");
  }
  return Status();
}

void BlockSnapshot::undoWith(Context &ctx, const ThenFn *then)
{
  const bool bestEffort = ctx.undoMode() == UndoMode::BestEffort;
  live_ = live_ && bestEffort;
  Status s = restore(ctx, false, bestEffort, then);
  if (!s.ok()) {
    ctx.runtime().setStickyError(std::move(s));
  }
}

void BlockSnapshot::undo(Context &ctx)
{
  undoWith(ctx, nullptr);
}

void BlockSnapshot::undo(Context &ctx, ThenFn then)
{
  undoWith(ctx, &then);
}

Status BlockSnapshot::redoWith(Context &ctx, const ThenFn *then)
{
  if (!ended_) {
    return failed(StatusCode::FailedPrecondition, "redo: end wasn't called");
  }
  live_ = false;
  return restore(ctx, true, false, then);
}

Status BlockSnapshot::redo(Context &ctx)
{
  return redoWith(ctx, nullptr);
}

Status BlockSnapshot::redo(Context &ctx, ThenFn then)
{
  return redoWith(ctx, &then);
}

Status BlockSnapshot::rollback(Context &ctx)
{
  if (entries_.size() == 0) {
    return Status();
  }
  restoreAtDiscard_ = true;
  const StickyAside aside(ctx.runtime());
  Status s = restore(ctx, false, true);
  const CommandRecord *rec = recordOf(ctx);
  return rec && rec->subCount() > 0 ? Status() : s;
}

Status BlockSnapshot::putBack(Context &ctx, bool applied)
{
  return restore(ctx, applied, true);
}

Status BlockSnapshot::check(Context &ctx) const
{
  if (entries_.size() == 0) {
    return Status();
  }
  if (!lib_.get()) {
    return failed(StatusCode::HistoryLost, "the command's Library is gone");
  }
  Result<Library *> found = detail::libraryOf(ctx, lib_);
  if (!found.ok()) {
    return found.status(); /* a Context of another document: that can pass */
  }
  const Library &lib = **found;
  const UndoPreflight *pass = ctx.preflight();
  const bool first = !pass || pass->stepsBefore() == 0;
  const BlockTypeRegistry &types = rt_->ext<BlockTypeRegistry>();
  const AttachmentTypeRegistry &attachments = rt_->ext<AttachmentTypeRegistry>();
  for (const Entry &e : entries_) {
    if (e.unchanged) {
      continue;
    }
    const BlockHandle h = e.block.get();
    const Datablock *b = lib.get(h);
    if (!b || b->state() == BlockState::Doomed) {
      if (first) {
        return failed(StatusCode::HistoryLost, "a block it changed is gone");
      }
      continue;
    }
    if (b->dataState() != BlockState::Live) {
      if (first) {
        return failed(StatusCode::FailedPrecondition,
                      quoted(lib, h) + " is " + blockStateName(b->dataState()) +
                          " and has no data to restore into");
      }
      continue; /* a Placeholder may not have the type either */
    }
    for (const Part &p : e.before.parts) {
      int64_t version = -1; /* a type that can't restore any */
      if (p.attachment.isNull()) {
        const BlockTypeRegistry::Entry *t = types.find(b->type());
        version = t && t->provider->hasAssign() ? int64_t(t->info.payloadVersion) : -1;
      } else {
        const AttachmentTypeRegistry::Entry *t = attachments.find(p.attachment);
        version = t && t->provider->hasAssign() ? int64_t(t->info.payloadVersion) : -1;
      }
      if (version < int64_t(p.version)) {
        return failed(StatusCode::HistoryLost,
                      quoted(lib, h) +
                          " can't be restored: its type, or an attachment's, is gone or "
                          "older than the snapshot");
      }
    }
  }
  return Status();
}

Status BlockSnapshot::checkUndo(Context &ctx) const
{
  return check(ctx);
}

Status BlockSnapshot::checkRedo(Context &ctx) const
{
  return ended_ ? check(ctx)
                : failed(StatusCode::FailedPrecondition, "redo: end wasn't called");
}

bool BlockSnapshot::continuedBy(const BlockSnapshot &next) const
{
  if (!ended_ || !next.ended_) {
    return false;
  }
  if (entries_.size() == 0 || next.entries_.size() == 0) {
    return true;
  }
  if (store_ != next.store_) {
    return false; /* chunk keys of two stores aren't comparable */
  }
  litestl::util::Map<BlockId, int> mine;
  for (int i = 0; i < int(entries_.size()); i++) {
    mine.add(entries_[i].block.id(), i);
  }
  for (const Entry &n : next.entries_) {
    const int *at = mine.lookup_ptr(n.block.id());
    if (!at) {
      continue;
    }
    const Entry &e = entries_[*at];
    if (!same(e.unchanged ? e.before : e.after, n.before)) {
      return false;
    }
  }
  return true;
}

bool BlockSnapshot::foldFrom(BlockSnapshot &next)
{
  if (!ended_ || !next.ended_ || restoreAtDiscard_ || next.restoreAtDiscard_) {
    return false;
  }
  if (next.entries_.size() == 0) {
    return true;
  }
  if (entries_.size() == 0) {
    *this = std::move(next);
    live_ = false;
    return true;
  }
  if (lib_.get() != next.lib_.get() || !lib_.get() || store_ != next.store_) {
    return false;
  }
  /* Decided before anything moves. */
  const auto typesOf = [](const Image &image) {
    Vector<TypeId> out;
    for (int p = 1; p < int(image.parts.size()); p++) {
      out.append(image.parts[p].attachment);
    }
    return out;
  };
  litestl::util::Map<BlockId, int> mine;
  for (int i = 0; i < int(entries_.size()); i++) {
    mine.add(entries_[i].block.id(), i);
  }
  for (const Entry &n : next.entries_) {
    const int *at = mine.lookup_ptr(n.block.id());
    if (at && !sameTypes(typesOf(entries_[*at].before),
                         typesOf(n.unchanged ? n.before : n.after)))
    {
      return false;
    }
  }
  for (Entry &n : next.entries_) {
    const int *at = mine.lookup_ptr(n.block.id());
    if (!at) {
      if (!n.unchanged) {
        entries_.append(std::move(n));
        n.before.parts.clear(); /* the keys moved */
        n.after.parts.clear();
      }
      continue;
    }
    Entry &e = entries_[*at];
    Image &last = n.unchanged ? n.before : n.after;
    release(e.after);
    e.after = std::move(last);
    last.parts.clear();
    last.pins.clear();
    e.unchanged = same(e.before, e.after);
    if (e.unchanged) {
      release(e.after);
    }
  }
  live_ = false;
  return true;
}

uint64_t BlockSnapshot::byteSize() const
{
  uint64_t n = sizeof(*this) + uint64_t(entries_.size()) * sizeof(Entry);
  for (const Entry &e : entries_) {
    for (const Image *image : {&e.before, &e.after}) {
      for (const Part &p : image->parts) {
        n += sizeof(Part) + uint64_t(p.refs.size()) * sizeof(RefCell) +
             uint64_t(p.chunks.size()) * sizeof(ChunkKey);
        for (int c = 0; !counted_ && c < int(p.chunks.size()); c++) {
          n += store_->sizeOf(p.chunks[c]);
        }
      }
      n += uint64_t(image->pins.size()) * sizeof(HistoryBlock);
    }
  }
  return n;
}

void BlockSnapshot::discard()
{
  if (std::exchange(restoreAtDiscard_, false) && rt_ && lib_.get()) {
    Context ctx(rt_, lib_.get(), root_);
    const StickyAside aside(*rt_);
    if (Status s = restore(ctx, false, true); !s.ok()) {
      rt_->setStickyError(std::move(s));
    }
  }
  releaseAll();
}

int BlockSnapshot::size() const
{
  int n = 0;
  for (const Entry &e : entries_) {
    n += e.unchanged ? 0 : 1;
  }
  return n;
}

} // namespace coredcc
