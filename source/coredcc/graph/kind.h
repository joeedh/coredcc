#pragma once

/** \file
 * Kinds of graph: what a graph is for.
 */

#include "coredcc/base/runtime.h"
#include "coredcc/base/status.h"

#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <string>
#include <string_view>

namespace coredcc {

class GraphUpgrade;

/** Brings the nodes of a graph that was just read up to date (graph/upgrade.h). */
using GraphUpgradeFn = void (*)(GraphUpgrade &upgrade);

/**
 * The kinds of graph. A Runtime extension.
 *
 * - **The evaluated kind** is built in, and its name is empty. A GraphInstance evaluates
 *   graphs of it, and drive/ drives them. Node types are of it unless they say otherwise
 *   (NodeTypeDef::kind).
 * - **A compiled kind** is one `add` registers, such as `forge.shader`: a host compiles
 *   graphs of it into something of its own, and nothing in coredcc evaluates them.
 *   Its node types have no kernel.
 * - **Each GraphDef and each node type has one kind,** and a def takes only nodes of its
 *   own kind, besides `graph.input`, `graph.output` and `graph.group`, which belong to
 *   every kind.
 * - **A def whose kind isn't registered** (a file from a host with more kits) keeps the
 *   kind's name, and counts as compiled.
 *
 * Kinds can't be removed. Registering is Busy while a graph evaluates. A kit owns what it
 * registers, as it owns node types.
 */
class GraphKindRegistry {
public:
  static constexpr const char *kExtName = "coredcc.GraphKindRegistry";

  explicit GraphKindRegistry(Runtime *rt);
  GraphKindRegistry(const GraphKindRegistry &) = delete;
  GraphKindRegistry &operator=(const GraphKindRegistry &) = delete;

  /** Registers a compiled kind. `name` is dotted identifiers (`forge.shader`).
   * InvalidArgument for another name, AlreadyExists for one that is registered.
   * `upgrade`, if there is one, is called for every graph of the kind that is read:
   * see graph/upgrade.h. */
  Status add(std::string_view name, GraphUpgradeFn upgrade = nullptr);
  /** The kind's upgrade function; null for none, for the evaluated kind and for one that
   * isn't registered. */
  GraphUpgradeFn upgradeOf(std::string_view name) const;
  /** Whether the kind is registered; true for the evaluated kind, "". */
  bool has(std::string_view name) const;
  /** The NotFound error for `name`, with suggestions. */
  Status unknown(std::string_view name) const;
  /** The compiled kinds, in the order they were registered. */
  int size() const
  {
    return int(kinds_.size());
  }
  const litestl::util::string &at(int i) const
  {
    return kinds_[i].name;
  }
  /** Moves with every registration. */
  uint64_t stamp() const
  {
    return stamp_;
  }
  Status validate() const;

  /** Whether `name` may name a kind: empty, or dotted identifiers. */
  static bool isKindName(std::string_view name);
  /** `the evaluated kind`, or `kind 'forge.shader'`, for messages. */
  static std::string describe(std::string_view kind);
  /** The FailedPrecondition error for evaluating a graph of a kind that isn't the
   * evaluated one: "a graph of kind 'forge.shader' is compiled, not evaluated", or that
   * its kind isn't registered. */
  Status notEvaluated(std::string_view kind) const;

private:
  struct Kind {
    litestl::util::string name;
    GraphUpgradeFn upgrade = nullptr;
  };

  Runtime &rt_;
  uint64_t stamp_ = 0;
  litestl::util::Vector<Kind> kinds_;
};

} // namespace coredcc
