#include "coredcc/command/block_snapshot.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/command/executor.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/library.h"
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

struct RefRow {
  BlockId target;
  RefKind kind;
  bool operator==(const RefRow &b) const
  {
    return target == b.target && kind == b.kind;
  }
};

/* Every reference out of the block, in order, canonical. */
Vector<RefRow> refsOf(const Library &lib, BlockHandle h)
{
  const ClientRegistry &clients = lib.runtime().ext<ClientRegistry>();
  Vector<RefRow> out;
  lib.forEachDataRef(
         h, [&](RefCell &c) { out.append(RefRow{clients.canonical(c.target), c.kind}); })
      .ignore();
  return out;
}

bool sameRows(const Vector<RefRow> &a, const Vector<RefRow> &b)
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

} // namespace

/* ---- lifetime ---- */

BlockSnapshot::~BlockSnapshot()
{
  releaseAll();
}

BlockSnapshot::BlockSnapshot(BlockSnapshot &&b) noexcept
    : entries_(std::move(b.entries_)), store_(std::move(b.store_)), rt_(b.rt_),
      lib_(std::move(b.lib_)), root_(b.root_), ended_(b.ended_),
      restoreAtDiscard_(std::exchange(b.restoreAtDiscard_, false))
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
    rt_ = b.rt_;
    lib_ = std::move(b.lib_);
    root_ = b.root_;
    ended_ = b.ended_;
    restoreAtDiscard_ = std::exchange(b.restoreAtDiscard_, false);
  }
  return *this;
}

void BlockSnapshot::release(Image &image)
{
  for (const Part &p : image.parts) {
    store_->release(p.chunk);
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
    Result<ChunkKey> key = store_->put(
        std::span<const uint8_t>(payload->bytes.data(), size_t(payload->bytes.size())));
    if (!key.ok()) {
      return key.status();
    }
    Part part;
    part.attachment = attachment;
    part.version = payload->version;
    part.chunk = *key;
    part.refs = std::move(payload->refs);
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
    if (p.attachment != q.attachment || p.version != q.version || !(p.chunk == q.chunk) ||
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
    CDCC_TRY(store_->read(p.chunk, l.payload.bytes));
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

Status BlockSnapshot::restore(Context &ctx, bool after, bool bestEffort)
{
  Result<Library *> found = detail::libraryOf(ctx, lib_);
  if (!found.ok()) {
    return found.status();
  }
  Library &lib = **found;
  Vector<int> order;
  for (int i = 0; i < int(entries_.size()); i++) {
    if (!entries_[i].unchanged) {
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
  bool refsMoved = false;
  Status failure;
  bool partial = false;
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
      const Vector<RefRow> before = refsOf(lib, h);
      s = assignAll(lib, h, parts, assigned);
      if (assigned > 0 || s.ok()) {
        touched.append(e.block.id());
        refsMoved = refsMoved || !sameRows(before, refsOf(lib, h));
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
    break;
  }
  if (refsMoved) {
    lib.noteRefsChanged();
  }
  ChangeBus &bus = ctx.runtime().ext<ChangeBus>();
  for (const BlockId &id : touched) {
    bus.notify(OwnerKey::ofBlock(id));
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
  if (const CommandRecord *rec = ex ? ex->innermost() : nullptr;
      rec && rec->subCount() > 0)
  {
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
    if (!store_) {
      store_ = rt_->ext<detail::SharedSnapshotStore>().store();
    }
  }
  Entry e;
  e.block = HistoryBlock(*lib, h);
  CDCC_TRY(capture(*lib, h, e.before));
  entries_.append(std::move(e));
  return Status();
}

Status BlockSnapshot::end(Context &ctx)
{
  ended_ = true;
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
    CDCC_TRY(capture(**found, h, e.after));
    e.unchanged = same(e.before, e.after);
    if (e.unchanged) {
      release(e.after);
    }
  }
  return Status();
}

void BlockSnapshot::undo(Context &ctx)
{
  if (entries_.size() == 0) {
    return;
  }
  Status s = restore(ctx, false, ctx.undoMode() == UndoMode::BestEffort);
  if (!s.ok()) {
    ctx.runtime().setStickyError(std::move(s));
  }
}

Status BlockSnapshot::redo(Context &ctx)
{
  if (!ended_) {
    return failed(StatusCode::FailedPrecondition, "redo: end wasn't called");
  }
  return entries_.size() == 0 ? Status() : restore(ctx, true, false);
}

Status BlockSnapshot::rollback(Context &ctx)
{
  if (entries_.size() == 0) {
    return Status();
  }
  restoreAtDiscard_ = true;
  return restore(ctx, false, true);
}

uint64_t BlockSnapshot::byteSize() const
{
  uint64_t n = sizeof(*this) + uint64_t(entries_.size()) * sizeof(Entry);
  for (const Entry &e : entries_) {
    for (const Image *image : {&e.before, &e.after}) {
      for (const Part &p : image->parts) {
        n += sizeof(Part) + store_->sizeOf(p.chunk) +
             uint64_t(p.refs.size()) * sizeof(RefCell);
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
