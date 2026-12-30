#pragma once

/** \file
 * A GraphDef as a block payload (files, duplicating).
 */

#include "coredcc/graph/def.h"
#include "coredcc/lib/block_io.h"

namespace coredcc {

/** The payload version writeGraphDef writes. 2 put the def's kind first; a payload of
 * version 1 is read as the evaluated kind. */
inline constexpr uint32_t kGraphDefPayload = 2;

/**
 * Writes the kind (graph/kind.h), then nodes, links and the interface, with their ids.
 * Versions aren't written.
 *
 * Nodes also have their sockets as they are now, and values their types, so a build that
 * doesn't know a node's type reads and writes it without loss. So is a kind it doesn't
 * know kept by name.
 */
void writeGraphDef(const GraphDef &def, BlockWriter &out);

/**
 * A new def, the data of the block `self`; null when `in` has failed.
 *
 * What GraphDef's edits always keep is checked: ids, at most one link per input, links
 * between nodes that are there, at most one `graph.output`, unique names. Cycles and
 * recursions aren't: the evaluator reports them. A value of a type this build doesn't
 * know is Unsupported, and a type name with the id of another name is InvalidArgument.
 * Kinds aren't either: a kind that isn't registered is kept, and nodes of another kind
 * than the def's are read. To check a def that was read without evaluating it, see
 * graphCycles (graph/cycles.h) and docs/embedding.md, "Checking a graph without
 * evaluating or flattening it".
 *
 * Last, the upgrade function of the def's kind runs, if the kind has one
 * (graph/upgrade.h): the def has nodes that it changed, and its upgradeReport().
 */
GraphDef *readGraphDef(BlockReader &in, BlockId self);

/**
 * BlockProvider::assign for a graph: what writeGraphDef wrote replaces `def`'s nodes,
 * links and interface, under readGraphDef's checks. `def` keeps its address, its serial
 * and its block; GraphNode, GraphLink and GraphSocketAddress pointers don't survive, and
 * neither do its topology, reach and diagnostics. Every version moves, and the block's
 * owner is notified with a structural epoch bump, as after a structural edit. Busy while
 * a graph evaluates. The payload is upgraded as readGraphDef does, and `def` gets the
 * report of that. A payload of another kind than `def`'s is FailedPrecondition: a
 * def's kind doesn't change. On an error nothing has changed.
 */
Status assignGraphDef(GraphDef &def, BlockReader &in);

} // namespace coredcc
