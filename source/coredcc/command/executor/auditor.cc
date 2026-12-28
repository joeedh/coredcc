#include "coredcc/command/executor/auditor.h"

#include "coredcc/command/snapshot_audit.h"
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/payload_schema.h"

#include <cstring>
#include <string>
#include <utility>

namespace coredcc::detail {

using litestl::util::Map;
using litestl::util::Vector;

struct SnapshotAuditor::Frame {
  AuditListing listing;
  LibraryRef lib;
  Map<BlockId, Hash128> base;
  /** Skipped when first seen, or not serializable: not judged in this exec. */
  Map<BlockId, bool> unjudged;
  Map<BlockId, bool> changed;
  /** False once the library couldn't be read: nothing is judged from there on. */
  bool usable = true;
};

namespace {

void add(Vector<uint8_t> &to, std::span<const uint8_t> bytes)
{
  for (uint8_t b : bytes) {
    to.append(b);
  }
}

void add(Vector<uint8_t> &to, uint64_t v)
{
  uint8_t raw[8];
  memcpy(raw, &v, 8);
  add(to, std::span<const uint8_t>(raw, 8));
}

/* Everything that two images are compared by. */
void add(Vector<uint8_t> &to, const BlockPayload &p)
{
  add(to, uint64_t(p.version));
  add(to, uint64_t(p.bytes.size()));
  add(to, std::span<const uint8_t>(p.bytes.data(), size_t(p.bytes.size())));
  add(to, uint64_t(p.refs.size()));
  for (const RefCell &r : p.refs) {
    add(to, uint64_t(r.kind));
    add(to, uint64_t(r.target.client.value));
    add(to, r.target.local.lo);
    add(to, r.target.local.hi);
  }
  add(to, uint64_t(p.schema ? p.schema->bytes().size() : 0));
  if (p.schema) {
    add(to, p.schema->bytes());
  }
}

/* False for a block that has no data or doesn't serialize. */
bool hashOf(const Library &lib, BlockHandle h, Hash128 &out)
{
  Vector<uint8_t> all;
  Result<BlockPayload> data = writePayload(lib, h);
  if (!data.ok()) {
    return false;
  }
  add(all, *data);
  for (TypeId type : persistentAttachments(lib, h)) {
    Result<BlockPayload> p = writeAttachmentPayload(lib, h, type);
    if (!p.ok()) {
      return false;
    }
    add(all, type.value);
    add(all, *p);
  }
  out = sipHash128(lib.runtime().secretKey(),
                   std::span<const uint8_t>(all.data(), size_t(all.size())));
  return true;
}

/* Reads made by the audit aren't the command's. */
class ReadsSuspended {
public:
  explicit ReadsSuspended(Runtime &rt) : rt_(rt)
  {
    rt_.suspendReads();
  }
  ~ReadsSuspended()
  {
    rt_.resumeReads();
  }

private:
  Runtime &rt_;
};

bool readable(const Context &ctx, const LibraryRef &lib)
{
  return lib.get() && ctx.library() == lib.get() && !lib.get()->busy() &&
         !ctx.runtime().hasStickyError();
}

bool has(const Vector<BlockId> &v, const BlockId &id)
{
  for (const BlockId &b : v) {
    if (b == id) {
      return true;
    }
  }
  return false;
}

} // namespace

SnapshotAuditor::SnapshotAuditor() = default;
SnapshotAuditor::~SnapshotAuditor() = default;

void SnapshotAuditor::rebase(Context &ctx, Frame &f)
{
  f.usable = f.usable && readable(ctx, f.lib);
  if (!f.usable) {
    return;
  }
  const ReadsSuspended reads(ctx.runtime());
  const SnapshotAudit &audit = ctx.runtime().ext<SnapshotAudit>();
  const Library &lib = *f.lib.get();
  f.base.clear();
  lib.forEach([&](BlockHandle h, const Datablock &b) {
    Hash128 hash;
    if (f.unjudged.contains(b.id())) {
      return;
    }
    if (audit.skips(b) || !hashOf(lib, h, hash)) {
      f.unjudged.add(b.id(), true);
      return;
    }
    f.base.add(b.id(), hash);
  });
}

void SnapshotAuditor::compare(Context &ctx, Frame &f)
{
  f.usable = f.usable && readable(ctx, f.lib);
  if (!f.usable) {
    return;
  }
  const ReadsSuspended reads(ctx.runtime());
  const Library &lib = *f.lib.get();
  lib.forEach([&](BlockHandle h, const Datablock &b) {
    const Hash128 *was = f.base.lookup_ptr(b.id());
    Hash128 now;
    if (was && hashOf(lib, h, now) && !(now == *was)) {
      f.changed.add_overwrite(b.id(), true);
    }
  });
}

void SnapshotAuditor::begin(Context &ctx)
{
  const SnapshotAudit *audit = ctx.runtime().findExt<SnapshotAudit>();
  std::unique_ptr<Frame> f;
  if (audit && audit->enabled() && ctx.library()) {
    f = std::make_unique<Frame>();
    f->lib = ctx.library()->ref();
    rebase(ctx, *f);
  }
  frames_.append(std::move(f));
}

void SnapshotAuditor::end(Context &ctx, const CommandRecord &rec, bool ok)
{
  std::unique_ptr<Frame> f = std::move(frames_[int(frames_.size()) - 1]);
  frames_.pop_back();
  last_ = AuditListing();
  if (!f) {
    return;
  }
  for (const RecordLatch::Made &m : rec.madeBlocks()) {
    f->listing.made.append(m.id); /* also for a drag's commit: the record forgets them */
  }
  const bool nothing = rec.changedNothing();
  if (ok && (nothing || f->listing.used || rec.def().snapshotUndo())) {
    compare(ctx, *f);
    const ReadsSuspended reads(ctx.runtime());
    const Library *lib = f->lib.get();
    std::string names;
    int n = 0;
    const auto report = [&](const BlockId &id, const char *what) {
      const Datablock *b = lib ? lib->get(lib->find(id)) : nullptr;
      names +=
          std::string(n++ ? ", '" : " '") + (b ? b->name().c_str() : "?") + "' " + what;
    };
    for (const auto &c : f->changed) {
      if (nothing) {
        report(c.key, "(it said that it changed nothing)");
      } else if (!has(f->listing.listed, c.key) && !has(f->listing.made, c.key)) {
        report(c.key, "(not listed with willChange)");
      }
    }
    for (const BlockId &id : f->listing.late) {
      if (!nothing && !has(f->listing.made, id)) {
        report(id, "(changed before its willChange)");
      }
    }
    if (n > 0) {
      ctx.runtime().ext<SnapshotAudit>().addFindings(n);
      ctx.runtime().warn("snapshot audit: '" + std::string(rec.def().name().c_str()) +
                         "' changed blocks that its undo won't restore:" + names);
    }
  }
  last_ = std::move(f->listing);
}

void SnapshotAuditor::pause(Context &ctx)
{
  if (Frame *f = top()) {
    compare(ctx, *f);
  }
}

void SnapshotAuditor::resume(Context &ctx)
{
  if (Frame *f = top()) {
    rebase(ctx, *f);
  }
}

void SnapshotAuditor::listed(Context &ctx, BlockHandle h)
{
  const Datablock *b = ctx.library()->get(h);
  if (frames_.size() == 0) {
    open_.used = true; /* during a drag */
    open_.listed.append(b->id());
    return;
  }
  Frame *f = top();
  if (!f) {
    return;
  }
  f->listing.used = true;
  f->listing.listed.append(b->id());
  Hash128 now;
  if (const Hash128 *was = f->base.lookup_ptr(b->id());
      was && f->usable && readable(ctx, f->lib))
  {
    const ReadsSuspended reads(ctx.runtime());
    if (hashOf(*f->lib.get(), h, now) && !(now == *was)) {
      f->listing.late.append(b->id());
    }
  }
}

void SnapshotAuditor::keepListing()
{
  open_ = std::move(last_);
  open_.late.clear(); /* reported */
  last_ = AuditListing();
}

void SnapshotAuditor::beginCommit(Context &ctx)
{
  begin(ctx);
  if (Frame *f = top()) {
    f->listing = std::move(open_);
  }
}

void SnapshotAuditor::dropListing()
{
  open_ = AuditListing();
}

} // namespace coredcc::detail
