#pragma once

/** \file
 * flattenGraph: a graph as a compiler reads it, with its groups expanded.
 *
 * A host whose graphs are compiled and never evaluated (a shading network, of a compiled
 * kind: graph/kind.h) walks a FlatGraph and emits code. The view says what the evaluator
 * would use, case by case: what feeds each input, through how many group boundaries and
 * conversions, what an unlinked input's value is, and what fails. It works for any def,
 * evaluated ones too, which is how the tests hold it to the evaluator.
 *
 * **Writing a compiler from it.** Walk `nodes` in their order: a node comes after every
 * node it reads, so each can be emitted once its inputs are. (Nodes on a cycle, marked by
 * `cycle`, are the exception: their inputs on the cycle are Errors.) For each input:
 * - **Linked:** read output `output` of node `node`, and apply each step of `chain`
 *   in turn: `chain[0]` to `chain[1]`, then `chain[1]` to `chain[2]`, and so on. The
 *   first type is the output's, the last the input's; those between are group
 *   interface sockets the value crossed, each of which converts it. A `color` that
 *   crosses a `float` interface socket into a `color` input has the chain `color,
 *   float, color`: it arrives grey.
 * - **Value:** a constant, already converted along its chain. `from` says whether it
 *   was set (a literal) or is a default; a host passes it as a uniform, or folds it.
 * - **RootInterface:** fed by the root def's own `graph.input` node, which a network
 *   has no caller to fill. `value` is what the evaluator would use with nothing given:
 *   the interface socket's default, or its type's, of `chain[0]`, not yet converted.
 *   A host uses it, or makes the socket a parameter of the material, and applies the
 *   chain.
 * - **Nothing:** an unlinked input whose type has no literal (a payload: a closure,
 *   say). There is nothing to put there; `value` is the type's default (a null
 *   payload).
 * - **Error:** the evaluator would fail here: `error` is the index in `errors`.
 * - **NotFollowed:** an input of a node of unknown type. The evaluator doesn't look at
 *   them, as the node fails anyway, so nothing they read is in the view.
 *
 * **A node of unknown type** (its kit isn't loaded) is in the view with `unknownType` and
 * its sockets as last known. **A node of another kind** than the def's (put in by a path
 * that checks no kinds) is there with `otherKind`. A compiler falls back and reports;
 * neither is an error of the view.
 *
 * **Not here:** group nodes and their sockets, `graph.input` nodes, and `graph.output`
 * nodes inside groups. A value passes through them, and they add steps to chains.
 */

#include "coredcc/graph/instance.h"
#include "coredcc/graph/node_type.h"
#include "coredcc/graph/value.h"

#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <span>

namespace coredcc {

class GraphDef;
struct SocketType;

/** An input of a node of the view. */
struct FlatInput {
  enum class State : uint8_t {
    /** Read output `output` of view node `node`, converted along `chain`. */
    Linked,
    /** `value`, converted already. */
    Value,
    /** Interface input `interfaceIndex` of the root def; `value` is its default. */
    RootInterface,
    /** No literal for its type, and no link: nothing to put there. */
    Nothing,
    /** The evaluator would fail: `errors[error]`. */
    Error,
    /** An input of a node of unknown type, which nothing follows. */
    NotFollowed,
  };
  /** Where the value of a Value, a Nothing or a RootInterface comes from. For a
   * RootInterface, InterfaceDefault or TypeDefault, with no `origin`. */
  enum class From : uint8_t {
    None,
    /** A literal set on the node at `origin`: this node, or a group node it sits under
     * whose input feeds this one. */
    Literal,
    /** The default of the node type's input: the node at `origin`'s. */
    NodeDefault,
    /** The default of interface input `interfaceId` of the def of the group node at
     * `origin`. */
    InterfaceDefault,
    /** The default of the socket type `chain[0]`. */
    TypeDefault,
  };

  litestl::util::string key;
  /** As the node has it: its type's, or as last known. `type` is null while that isn't
   * registered. */
  litestl::util::string typeName;
  const SocketType *type = nullptr;
  State state = State::Nothing;

  /** Linked. */
  int node = -1;
  int output = -1;
  /** The socket types the value crosses, from where it starts to this input, with equal
   * neighbours merged: one entry when nothing converts. For Linked, Value, RootInterface
   * and Nothing. An entry is null for a type that isn't registered (the evaluator fails
   * there, after any failure of the node it reads). */
  litestl::util::Vector<const SocketType *, 2> chain;
  /** Whether a step of `chain` is from `color` to `float` or `int`, which depends on the
   * luminance weights (SocketTypeRegistry::setLuminanceWeights). */
  bool luminance = false;

  /** Value and Nothing: what the input gets. RootInterface: the default of the socket,
   * before the chain. */
  GraphValue value;
  From from = From::None;
  /** Literal, NodeDefault and InterfaceDefault: the node it is of. */
  NodePath origin;
  /** InterfaceDefault and RootInterface: the interface input's id; RootInterface: also
   * its index in the root def's interface. */
  int64_t interfaceId = 0;
  int interfaceIndex = -1;
  /** Error: the index in FlatGraph::errors. */
  int error = -1;

  /** Whether `value` is a default (of the node type, a group's interface, or the socket
   * type) rather than a literal set on the way. False for Linked, Error and NotFollowed,
   * which have no value. For a RootInterface always true: `value` is the interface's
   * default, which stands for what the host gives that input. */
  bool isDefault() const
  {
    const bool valued =
        state == State::Value || state == State::Nothing || state == State::RootInterface;
    return valued && from != From::Literal;
  }
};

/** An output of a node of the view. */
struct FlatOutput {
  litestl::util::string key;
  litestl::util::string typeName;
  /** Null while it isn't registered. */
  const SocketType *type = nullptr;
};

/** A parameter, with its effective value. */
struct FlatParam {
  litestl::util::string name;
  /** The value set, or the param's default. Undefined for a pointer. */
  PropValue value;
  /** Whether a value (or a pointer's target) is set on the node. */
  bool isSet = false;
  bool pointer = false;
  /** A pointer's target, null if it has none; and the type of that block, null if the
   * Library has no such block. */
  BlockId target;
  TypeId targetType;
};

/** A node of the view: a kernel node of some def the roots reach, or a root
 * `graph.output` node. */
struct FlatNode {
  /** Its path: the ids of the group nodes it sits under, outermost first, and its own. */
  NodePath at;
  litestl::util::string typeName;
  /** The NodeType::version its values were made with (GraphNode::typeVersion). */
  uint32_t typeVersion = 0;
  /** Null for an unknown type. A registered type lives as long as the Runtime. */
  const NodeType *type = nullptr;
  /** Kernel (a node of unknown type is one), Output for a root `graph.output`, or
   * Foreach. */
  NodeRole role = NodeRole::Kernel;
  bool unknownType = false;
  /** Its type isn't of the root def's kind. */
  bool otherKind = false;
  /** On a cycle: the index in FlatGraph::errors. */
  int cycle = -1;
  /** In the type's order (or as last known). */
  litestl::util::Vector<FlatInput, 2> inputs;
  litestl::util::Vector<FlatOutput, 1> outputs;
  /** In the type's order. For an unknown type, what is stored (the params set, and the
   * pointers), sorted by name: the def keeps them in the order they were set. */
  litestl::util::Vector<FlatParam, 1> params;
};

/** What the evaluator would fail on. */
struct FlatError {
  enum class Kind : uint8_t {
    /** Nodes and inputs that depend on themselves, through links that `insertLink` or a
     * file made. */
    Cycle,
    /** A group node with no def, or whose def isn't there. */
    GroupMissing,
    /** A group whose def is of another kind than the root's. */
    GroupKind,
    /** A group whose def contains itself (through references that nothing checked). */
    GroupRecursive,
    /** Groups nested deeper than graph::Evaluator::kMaxGraphDepth. */
    GroupTooDeep,
    /** A `graph.foreach` node: the view doesn't expand one. */
    Foreach,
    /** A socket's type isn't registered, where a value is converted. */
    UnknownType,
    /** A value's conversion failed. */
    Conversion,
    /** The roots need more group frames than the evaluator allows (`maxFrames`). The
     * evaluator fails the whole call, every socket asked for, with this status (an
     * OutOfRange that names the group node where the budget ran out, `at`). So does the
     * view: this is its only error, and it has no nodes, roots or warnings. */
    TooManyGroups,
  };
  Kind kind = Kind::Cycle;
  /** The evaluator's status. */
  Status status;
  /** The node: a group node for the group kinds and TooManyGroups; for a cycle, the node
   * of the cycle's input that the walk met first (the status's list is sorted by path,
   * as the evaluator's is). */
  NodePath at;
  /** The input, where there is one. */
  litestl::util::string socket;
};

/** What the evaluator does something about without failing. */
struct FlatWarning {
  enum class Kind : uint8_t {
    /** A link names a socket that isn't there; it is ignored, and its input unlinked. */
    MissingSocket,
    /** An output of a group whose def has no `graph.output` node: the output type's
     * default. */
    NoOutputNode,
    /** An interior key of a group node (graph/interior.h) names nothing: the output
     * type's default, or for an input, nothing replaced. Not met through the API: the
     * topology lists only the keys findInterior finds, in the defs the frames use, and a
     * link by another is a MissingSocket. It mirrors the evaluator's fallback. */
    InteriorKeyNamesNothing,
    /** A step of a chain that no conversion makes, or of a type that isn't registered:
     * the evaluator fails there when a value comes. */
    NoConversion,
  };
  Kind kind = Kind::MissingSocket;
  NodePath at;
  litestl::util::string socket;
  litestl::util::string text;
};

/** A def the view was made from, at the version it had. */
struct FlatSource {
  BlockId block;
  /** GraphDef::serial. */
  uint64_t serial = 0;
  uint64_t contentVersion = 0;
};

/** A graph with its groups expanded, as a compiler reads it. A value: it points at
 * nothing in any def. */
struct FlatGraph {
  /** Depth first from the roots, a node after everything it reads; each node once. */
  litestl::util::Vector<FlatNode> nodes;
  /** The index in `nodes` of each root, in the order given. A root given twice is there
   * twice. */
  litestl::util::Vector<int> roots;
  /** In the order the walk met them. */
  litestl::util::Vector<FlatError> errors;
  /** In the order the walk met them, once per node path, socket and kind. The links into
   * one node that name a missing socket are in the order of their input keys. */
  litestl::util::Vector<FlatWarning> warnings;

  /** What it was made from: the root def first, then each def a group expanded, once
   * each; the stamps of the node type, socket type and kind registries; the Library's
   * epoch (0 without one). */
  litestl::util::string kind;
  litestl::util::Vector<FlatSource, 2> sources;
  uint64_t nodeTypes = 0;
  uint64_t socketTypes = 0;
  uint64_t kinds = 0;
  uint64_t epoch = 0;
  /** How many group nodes were expanded: one per path, so a def that two group nodes use
   * counts twice. */
  int groups = 0;

  /** The index in `nodes` of the node at `at`, or -1. Linear in the nodes: a caller that
   * looks up many builds its own map. */
  int find(const NodePath &at) const;
};

/**
 * The view of what `roots`, nodes of `def`, reach. A root is a kernel node (of any type,
 * or unknown), a foreach node, or the `graph.output` node; another node, or a node that
 * isn't `def`'s, is InvalidArgument. Errors in the graph are in the view, not a failure.
 *
 * Its order depends on the structure alone: the roots' order, and each node's inputs in
 * its type's order. Not on ids, the order of edits or of links, or of a hash map. The
 * same holds for `errors` and `warnings`, but for their texts, which name ids.
 *
 * `maxFrames` is the evaluator's group budget (GraphInstance::setMaxFrames): pass what
 * the instance was given, if not the default. Past it, the view is one TooManyGroups
 * error.
 */
Result<FlatGraph> flattenGraph(const GraphDef &def,
                               std::span<const NodeId> roots,
                               int maxFrames = GraphInstance::kDefaultMaxFrames);

} // namespace coredcc
