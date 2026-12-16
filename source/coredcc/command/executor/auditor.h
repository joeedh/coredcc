#pragma once

/** \file
 * One executor's running audits (command/snapshot_audit.h). Not part of the API.
 */

#include "coredcc/base/sip_hash.h"
#include "coredcc/command/executor.h"

#include "litestl/util/map.h"
#include "litestl/util/vector.h"

#include <memory>

namespace coredcc::detail {

/** What a command listed with willChange. */
struct AuditListing {
  /** It called willChange. */
  bool used = false;
  litestl::util::Vector<BlockId> listed;
  /** The exec made them itself. */
  litestl::util::Vector<BlockId> made;
  /** Changed already when they were listed. */
  litestl::util::Vector<BlockId> late;
};

/**
 * A frame for each exec, and for a finishInteractive. The frame holds a hash of each
 * block from the start of the window that the command's own code runs in now; pause ends
 * a window before a sub-command, and resume starts the next.
 */
class SnapshotAuditor {
public:
  SnapshotAuditor();
  ~SnapshotAuditor();

  void begin(Context &ctx);
  /** The exec is done. `ok`: it succeeded, so what it found is reported. */
  void end(Context &ctx, const CommandRecord &rec, bool ok);
  void pause(Context &ctx);
  void resume(Context &ctx);
  /** willChange listed the block. */
  void listed(Context &ctx, BlockHandle h);

  /** An interactive command's listing lasts from its exec to its commit. */
  void keepListing();
  void beginCommit(Context &ctx);
  void dropListing();

private:
  struct Frame;
  Frame *top() const
  {
    return frames_.size() > 0 ? frames_[int(frames_.size()) - 1].get() : nullptr;
  }
  /** Adds the blocks that changed in this window to the frame's list. */
  void compare(Context &ctx, Frame &f);
  /** Starts a window. */
  void rebase(Context &ctx, Frame &f);

  /* Null for an exec that isn't audited, so that a nested one's frame is never taken for
   * its parent's. */
  litestl::util::Vector<std::unique_ptr<Frame>> frames_;
  AuditListing last_;
  AuditListing open_;
};

} // namespace coredcc::detail
