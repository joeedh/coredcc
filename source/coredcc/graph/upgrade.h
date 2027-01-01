#pragma once

/** \file
 * Bringing the nodes of an old graph up to date while it is read.
 */

#include "coredcc/graph/def.h"
#include "coredcc/graph/kind.h"

#include <cstdint>
#include <set>
#include <string_view>

namespace coredcc {

/** What GraphUpgrade::replace puts in the place of a node. */
struct GraphNodeChange {
  /** The node as it becomes. Its id says which node it replaces, and `after` is ignored:
   * it stays where it is in node order. */
  NodeState node;
  /** New nodes. They come right after it, in this order, and `after` is ignored. */
  litestl::util::Vector<NodeState> added;
  /** Every link that `node` and `added` have after the upgrade. The upgrade removes a
   * link that the node has now and this list leaves out. A listed link that already
   * exists keeps its id, and may get other ends. */
  litestl::util::Vector<LinkState> links;
};

/**
 * What the upgrade function of a graph kind (GraphKindRegistry::add) gets: a graph that
 * was just read, and the only edits that are safe then.
 *
 * - **When it runs:** at the end of readGraphDef, so when a graph is loaded, appended,
 *   duplicated, or restored from a payload (BlockSnapshot undo). It does not run when a
 *   kind or node type is registered later, or for a node that insertNode or undo puts in.
 * - **Nothing else refers to the graph yet.** The library hasn't stored it in its block
 *   yet (or it replaces the block's data with it afterwards), so these edits stamp
 *   nothing, notify nobody and make no undo step.
 * - **What the function may do:** read `def()`, look things up in the Runtime's
 *   registries, and call what is here.
 * - **What it may not do:**
 *   - Change the Library or another block, or look at one. The library is loading, and
 *     the blocks that the graph refers to may not be there yet. A node's reference is a
 *     BlockId to be passed on.
 *   - Register types, run commands, or evaluate.
 *   - Keep a pointer to the GraphUpgrade, the def, or a node. A node that is replaced is
 *     another object afterwards.
 *   - Depend on anything but the graph and what is registered. Random ids, for example,
 *     would make every load of a file give another graph: see freeId.
 * - **It must do nothing to a graph that is up to date,** since graphs are read far more
 *   often than files are.
 * - **It can't fail a load.** What it can't change it leaves alone and calls `fail`.
 *
 * What it did is GraphDef::upgradeReport().
 */
class GraphUpgrade {
public:
  GraphUpgrade(const GraphUpgrade &) = delete;
  GraphUpgrade &operator=(const GraphUpgrade &) = delete;

  /** The graph as it is now. While going through its nodes (GraphDef::forEachNode), don't
   * replace any: take the ids first. */
  const GraphDef &def() const
  {
    return def_;
  }

  /** The node as it is, with its links in the order of their ids: a change that changes
   * nothing. References to no block are left out, since the node also has those of its
   * registered type, which may be newer than the node. NotFound if there is no such
   * node. */
  Result<GraphNodeChange> changeOf(NodeId id) const;

  /**
   * An id for a new node or link of `change`: the first one, counting up from one that
   * `seed` gives, that neither the graph nor `change` has. The same graph, change and
   * seed give the same id. Put what gets it into `change` before asking for the next.
   */
  int64_t freeId(uint64_t seed, const GraphNodeChange &change) const;

  /**
   * Replaces a node, all of it or, on an error, nothing. Its references to blocks and
   * those of the new nodes are kept as the change has them.
   *
   * What a graph must have to be read again is checked: ids that are free, one value for
   * each param, literal, reference and extra, one link for each input, links between
   * nodes that are there, at most one `graph.output`. A node of a type of another kind
   * than the graph's is refused too, unless the node was of that type before.
   *
   * Not checked, as for a file: whether types, params and sockets of these names exist,
   * whether values fit, cycles, and groups that contain themselves.
   */
  Status replace(const GraphNodeChange &change);

  /** Sets the default of an interface input, as it is stored: an enum's is the key of its
   * item. Undefined for the socket type's. NotFound if there is no such input, and
   * Unsupported for a pointer. */
  Status setInterfaceDefault(int64_t id, const PropValue &value);

  /** Notes for GraphDef::upgradeReport(), in the order they are made. A null id is the
   * graph. `fail` doesn't undo anything: call it for a node that wasn't replaced. */
  void warn(NodeId node, std::string_view text);
  void fail(NodeId node, std::string_view text);

private:
  friend class GraphDefReader;

  explicit GraphUpgrade(GraphDef &def) : def_(def)
  {
  }
  void run(GraphUpgradeFn fn);
  Status check(const GraphNodeChange &change) const;
  Status checkNode(const NodeState &node) const;
  Status checkLinks(const GraphNodeChange &change, std::set<int64_t> &ids) const;
  void setTargets(GraphNode *n, const NodeState &state);

  GraphDef &def_;
  /** The nodes of the file that were replaced, the nodes that were added, and the
   * interface inputs with another default. */
  std::set<int64_t> replaced_, added_, defaults_;
};

} // namespace coredcc
