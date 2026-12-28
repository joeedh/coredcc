#pragma once

/** \file
 * A check for tests that commands using BlockSnapshot list every block they change, and
 * that runs which say they changed nothing didn't change any
 * (retired plan 2026-12-02-block-snapshot-undo §11.5).
 */

#include "coredcc/base/runtime.h"
#include "coredcc/lib/block.h"

#include "litestl/util/function.h"
#include "litestl/util/vector.h"

namespace coredcc {

/**
 * Off by default: it serializes every block of the Library at the start and end of each
 * exec, and around each sub-command. A Runtime extension.
 *
 * It looks at each command that called BlockSnapshot::willChange, at script commands that
 * declare snapshotUndo, and at each run that isn't recorded because it said that it
 * changed nothing (Context::setChangedNothing). For such a run, every block that changed
 * is a finding. For the others, a finding is a block that
 * - changed during the command's own code (outside its sub-commands) and wasn't listed. A
 *   block that the exec made itself is fine;
 * - had changed already when the command listed it: its before image holds the change.
 *
 * Each command with findings gets one warning (Runtime::warn) that names it and the
 * blocks. The run isn't failed.
 *
 * It looks at `exec` and `finishInteractive`, not at the drag between them, which the
 * host may edit in. It sees what payloads hold: not a deletion, a rename or a changed set
 * of attachments.
 */
class SnapshotAudit {
public:
  static constexpr const char *kExtName = "coredcc.SnapshotAudit";

  explicit SnapshotAudit(Runtime *)
  {
  }
  /** Takes effect at the next exec. */
  void setEnabled(bool on)
  {
    enabled_ = on;
  }
  bool enabled() const
  {
    return enabled_;
  }
  /** How many blocks were reported since the Runtime was made. */
  int findings() const
  {
    return findings_;
  }
  void addFindings(int n)
  {
    findings_ += n;
  }

  /** Whether a block's payload may change by being read: such a block isn't judged. */
  using SkipFn = litestl::util::function<bool(const Datablock &block)>;
  /** For the registration of a block type that has such blocks. */
  void addSkip(SkipFn fn)
  {
    skips_.append(std::move(fn));
  }
  bool skips(const Datablock &block) const
  {
    for (const SkipFn &fn : skips_) {
      if (fn(block)) {
        return true;
      }
    }
    return false;
  }

private:
  bool enabled_ = false;
  int findings_ = 0;
  litestl::util::Vector<SkipFn> skips_;
};

} // namespace coredcc
