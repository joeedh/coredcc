#pragma once

/** \file
 * The UberTopo spike's adapter (P6b step 7): coredcc commands that delegate undo to
 * UberTopo's Editor<double> journal, on UberTopo's API as it is at the pin.
 *
 * - The block type `ubertopo.Complex` is coredcc's: its data (a Complex, its Journal and
 *   an Editor over both) never moves.
 * - Each command labels its transaction with a unique token and records the journal
 *   position it landed at. A commit that pushed nothing (an empty one, a drag that didn't
 *   move) leaves the command without a transaction: its undo and redo do nothing.
 * - Before an undo the journal's top must have the command's token and position; a
 *   barrier (whose label is UberTopo's) is checked by position alone. A refused undo sets
 *   a sticky error and changes nothing, so LinearHistory drops the command and what came
 *   after it.
 * - A redo can't be checked before it runs (`undone_` is private): it is checked after,
 *   and undone again if it isn't the command's.
 */

#include "coredcc/base/runtime.h"
#include "coredcc/command/executor.h"
#include "coredcc/lib/library.h"

#include "ubertopo/topo/complex.h"
#include "ubertopo/topo/edit/editor.h"
#include "ubertopo/topo/edit/journal.h"

#include <cstdint>
#include <string>

namespace ubertopo_spike {

using namespace coredcc;
namespace ut = ubertopo::topo;

inline constexpr const char *kComplexType = "ubertopo.Complex";
inline constexpr const char *kVertexNew = "ubertopo.vertex.new";
inline constexpr const char *kVertexMove = "ubertopo.vertex.move";
inline constexpr const char *kRegionsRebuild = "ubertopo.regions.rebuild";

/** The data of a `ubertopo.Complex` block. */
struct ComplexData {
  ut::Complex<double> k;
  ut::Journal<double> j;
  ut::Editor<double> ed{k, &j};
  /** The last token a command labelled its transaction with. */
  uint64_t tokens = 0;
};

/** The block type and the three commands. */
Status registerUberTopo(Runtime &rt);

/** A new, empty complex: a Root block, not undoable. */
Result<BlockHandle> newComplex(Library &lib, std::string_view name);

ComplexData *complexOf(Library &lib, BlockHandle h);

/** A live edit of the open ubertopo.vertex.move: the vertex to (x, y, z). */
Status updateMove(CommandExecutor &ex, Context &ctx, double x, double y, double z);

/** What `byteSize` estimates for transaction `i` of the journal: its log, its ops and its
 * snapshot, from the Txn's public fields. */
uint64_t txnBytes(const ut::Journal<double> &j, uint32_t i);

} // namespace ubertopo_spike
