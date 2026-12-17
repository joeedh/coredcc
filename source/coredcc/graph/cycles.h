#pragma once

/** \file
 * The cycles of a def, found without evaluating or flattening it.
 */

#include "coredcc/graph/def.h"

namespace coredcc {

/** An input of a def that is on a cycle. */
struct GraphCycleInput {
  NodeId node;
  /** The input's key; an interior key (graph/interior.h) for a group node's interior
   * input. */
  litestl::util::string socket;
  /** The link into it. An input depends on nothing but its link, so an input on a cycle
   * always has one. */
  LinkId link;
  /** Which cycle of the def it is on, from 0. Inputs with one number depend on each
   * other. The cycles are numbered in the order of their first input in the list. */
  int cycle = 0;
};

/**
 * The inputs of `def` that depend on themselves, sorted by node id, then by key as bytes.
 * The order follows ids, so it doesn't change when a link is removed and made again, by
 * undo or by a save and load.
 *
 * These are the cycles that `GraphDef::linkAll` refuses, found by the same code: `def` as
 * a root, its groups followed through their defs' reach tables (graphReach), nothing of
 * it replaced from outside. It doesn't evaluate, flatten or expand groups, and isn't
 * cached: it costs a pass over the def's inputs and nodes, and the reach tables of its
 * groups.
 *
 * **Where it lists more than the evaluator and flattenGraph report.** A Cycle error of
 * flattenGraph(def, ...) at a node of `def` (an `at` with no groups) names an input that
 * is listed. The other way round doesn't hold:
 * - **A def that uses this one can cut its cycle.** If def T has a cycle through the
 *   input `a` of node `k`, a group node on T in def R whose interior input `@k.a` is
 *   linked replaces what `k.a` reads. R may evaluate with no error while T's list isn't
 *   empty. A reader that refuses R because a def it uses has cycles refuses a graph that
 *   works.
 * - **A node of unknown type** depends on all its inputs here. The evaluator fails the
 *   node, and doesn't follow them.
 * - **A group whose def is of another kind, or nested deeper than the evaluator's limit
 *   of 64,** is followed here. The evaluator and flattenGraph fail it (GroupKind,
 *   GroupTooDeep) and report no cycle through it.
 * - **A cycle that nothing reads** is listed. flattenGraph sees only what its roots
 *   reach.
 * - **A group whose def contains itself** adds what its reach table gives, which depends
 *   on where the table's walk started. Check for recursion first (docs/embedding.md,
 *   "Checking a graph without evaluating or flattening it", has the code).
 *
 * Main thread only, as `GraphDef::topology` and graphReach are. It takes a const def but
 * fills caches: the topology of `def`, and the topologies and reach tables of the defs
 * its groups reach. Call it between evaluations: it edits nothing, and the evaluator
 * reads no reach tables, but a call from a kernel while a graph evaluates isn't tested.
 */
litestl::util::Vector<GraphCycleInput> graphCycles(const GraphDef &def);

} // namespace coredcc
