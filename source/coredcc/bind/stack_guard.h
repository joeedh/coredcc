#pragma once

/** \file
 * The stack guard on calls into scripts (docs/plans/2026-12-20-script-call-stack-guard.md,
 * section 5). litestl's foreign::call refuses below the host's stack floor; coredcc also
 * keeps a reserve above it, so that the script's own error handling has room.
 */

#include "coredcc/base/status.h"

#include "litestl/binding/binding.h"

#include <cstddef>

namespace coredcc::script {

/** V8 won't compile a function it hasn't run within about 42 KB above its limit, and about
 * 11 KB of JS runs under a call site: 64 KB leaves coredcc's error the one a script sees. */
inline constexpr size_t kScriptStackReserve = 64 * 1024;

enum class StackVerdict {
  /** Enough stack: make the call. */
  Call,
  /** Too little: don't call, and return the error. */
  Refuse,
  /** A cleanup slot, below the floor where litestl would refuse: don't call, and return
   * ok with the slot's neutral result (see cleanupResult). */
  Skip
};

/**
 * What to do about the stack for slot `m` of `iface`, called from a frame at `frame`.
 * `floor` is litestl's stack floor, null for none (then always Call). An ordinary slot is
 * refused below `floor + kScriptStackReserve`. A cleanup slot (see isCleanupSlot) gets no
 * reserve and is called down to the floor.
 */
StackVerdict checkScriptStack(const void *frame,
                              const void *floor,
                              const litestl::binding::types::_StructBase *iface,
                              const litestl::binding::types::Method *m);

/**
 * Slots whose failure the caller can't act on, because what they follow already took
 * effect: Command::discard and byteSize (the history's upkeep after a run),
 * Tool::deactivate (the tool goes anyway), Modal::end (the gesture is over),
 * StrokeBrush::byteSize, and ObjectModel::release (a block's destructor).
 */
bool isCleanupSlot(const litestl::binding::types::_StructBase *iface,
                   const litestl::binding::types::Method *m);

/** Constructs the result of a skipped cleanup slot in `ret` (0 for byteSize). */
void cleanupResult(const litestl::binding::types::Method *m, void *ret);

/** OutOfRange: "too little stack left to call into a script (N calls deep)". */
Status stackRefusal(int depth);

} // namespace coredcc::script
