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
 *   was set (a literal) or is a default. A host passes it as a uniform, or folds it into
 *   the code. A folded value isn't in the structure key, so a host that folds adds the
 *   folded values to its own hash (FlatGraph). A string is in the key already.
 * - **RootInterface:** fed by the root def's own `graph.input` node, which a network
 *   has no caller to fill. `value` is what the evaluator would use with nothing given:
 *   the interface socket's default, or its type's, of `chain[0]`, not yet converted.
 *   A host uses it, or makes the socket a parameter of the material, and applies the
 *   chain.
 * - **Nothing:** an unlinked input whose type has no literal (a payload: a closure,
 *   say). The view has no constant to give, so `value` holds the type's default (a null
 *   payload).
 * - **Error:** the evaluator would fail here, and `error` gives the index in `errors`.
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
 *
 * **Code and values.** A program depends on the structure key (FlatGraph::structureKey,
 * structureHash), and is filled from FlatGraph::values(): the numbers that may change
 * without a compile. FlatGraph::current() says whether the view is out of date. See
 * FlatGraph for what equal keys promise.
 */

#include "coredcc/base/sip_hash.h"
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
  /** Whether its value picks the program (NodeTypeDef::param): it is in the structure
   * key. False for a value param (NodeTypeDef::valueParam), which is in `values()`, and
   * for a pointer, which is neither. Every stored param of a node of unknown type is
   * structural. */
  bool structural = true;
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
     * OutOfRange that names the group node where the budget ran out, `at`). The view
     * fails the same way. This status is then its only error (it has no nodes, roots or
     * warnings). */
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

/**
 * Something a host fills in a compiled program without compiling it again: an entry of
 * FlatGraph::values(). Each names its place by the index of a node of the view and of an
 * input or param of that node, never by an id.
 */
struct FlatValue {
  enum class Kind : uint8_t {
    /** A value param (NodeTypeDef::valueParam): `param` is its effective value. */
    ValueParam,
    /** A Value input: `value` is what it gets, converted along its chain already. Not
     * when that is a string, which is in the key instead. */
    Input,
    /** A RootInterface input: `value` is the interface socket's default, not yet
     * converted (the host applies the chain, or makes the socket a parameter of the
     * material). Not when the default is a string, which is in the key instead. */
    RootInterface,
    /** A pointer param: `target` is the block it names, null if none. Which block it is
     * isn't in the key; whether it has one, and that block's type, are. */
    Pointer,
  };
  Kind kind = Kind::Input;
  /** The index in FlatGraph::nodes. */
  int node = -1;
  /** The index in that node's `params` (ValueParam, Pointer) or `inputs` (Input,
   * RootInterface). */
  int index = -1;
  /** RootInterface: the index in the root def's interface inputs. */
  int interfaceIndex = -1;
  /** Input and RootInterface. */
  GraphValue value;
  /** ValueParam. */
  PropValue param;
  /** Pointer. */
  BlockId target;
  /** Input and RootInterface: the chain has a step from `color` to `float` or `int`, so
   * the luminance weights (SocketTypeRegistry::setLuminanceWeights) change the number.
   * For an Input, `value` has them applied already; for a RootInterface, the host applies
   * them along with the chain. */
  bool luminance = false;
};

/** A graph with its groups expanded, as a compiler reads it. A value: it points at
 * nothing in any def.
 *
 * **Recompiling only when the program would differ.** structureKey() holds everything a
 * compiler reads but numbers it can pass as uniforms; values() holds those numbers. The
 * promise, for two views `a` and `b`, of any defs, on any machine, in any session:
 * - `a.structureKey() == b.structureKey()` means `a.values()` and `b.values()` have the
 *   same length, and their entries match pairwise in `kind`, `node`, `index`,
 *   `interfaceIndex` and the type of their value (`value.type()` or `param.type()`); a
 *   RootInterface's `luminance` too. Everything else a compiler reads from the view is in
 *   the key: so a program compiled for `a`, filled from `b.values()`, is the program for
 *   `b`. (An Input's `luminance` may differ: it says how the constant was made, which the
 *   program doesn't see.)
 * - Equal hashes (structureHash()) mean equal keys, but for a collision of SipHash-128.
 * - What isn't in the key: ids, paths, labels, positions, `from`, `origin`, and
 *   `isDefault()`; warnings, errors' texts, `sources` and the stamps; and the values (a
 *   Value input's, a value param's, a RootInterface's default, a pointer's block).
 * - **A string is structure, not a value:** a program can't take one as a uniform. A
 *   Value input's string (and a RootInterface's string default) is in the key and not in
 *   values(). Every other literal (bool, int, float, vectors, color, mat4, quat) is a
 *   value. A value param is whatever its kit declared (NodeTypeDef::valueParam).
 * - **A host that folds a value into its code** (a constant multiplied out, a branch on a
 *   bool removed) has a program that depends on that value, which the key leaves out. It
 *   adds the folded values to its own hash, or it doesn't fold.
 * - **The luminance weights aren't in the key** either. A Value input that crosses a
 *   `color` to a number has them applied (`luminance`); a Linked or RootInterface input
 *   with such a step is converted by the program, so a host that bakes the weights into
 *   its code adds them to its own hash, as it adds its compiler's version.
 * - **A list's length isn't fixed by the key:** a value param that is a list may have
 *   another length in `b`. A host that sizes a buffer by it (a ramp's stops) makes that
 *   param structural, or fixes a largest length.
 * - **Set or left at the default** gives one key: a structural param is in the key by
 *   its effective value, and a Value input by its type alone (a string by its value).
 *
 * **Knowing that it changed:** current() says, cheaply, whether flattenGraph would give
 * this view again. When it is false, flatten again and compare the hash with the
 * program's: recompile if it differs, else refill from values().
 */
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

  /** What it was made from: the root def first, then each def that a group expanded or
   * whose interface or nodes the groups' sockets were found in (a group that nothing
   * reads, an interior key), once each; the stamps of the node type, socket type and kind
   * registries; the Library's epoch (0 without one). The Runtime, which structureKey()
   * needs. The group budget it was made with. */
  litestl::util::string kind;
  litestl::util::Vector<FlatSource, 2> sources;
  uint64_t nodeTypes = 0;
  uint64_t socketTypes = 0;
  uint64_t kinds = 0;
  uint64_t epoch = 0;
  Runtime *runtime = nullptr;
  int maxFrames = 0;
  /** How many group nodes were expanded: one per path, so a def that two group nodes use
   * counts twice. */
  int groups = 0;

  /** The index in `nodes` of the node at `at`, or -1. Linear in the nodes: a caller that
   * looks up many builds its own map. */
  int find(const NodePath &at) const;

  /**
   * Bytes that are equal for two views a compiler makes one program of (see above), and
   * differ otherwise. The same on every platform and in every build that writes format 1
   * (the first byte). Computed on each call, in time linear in the view.
   *
   * In the view's order: the format; the root def's kind; the roots, by index; then per
   * node its type name, its stored and its registered type version, the marks
   * `unknownType` and `otherKind`, its role, and which cycle it is on (by order among the
   * view's cycles); per input its key, socket type and state, with a Linked's node,
   * output and chain, a RootInterface's index and chain, an Error's kind (and cycle), and
   * for a Value or RootInterface whether its value is a string, and the string; per
   * output its key and socket type; per param its name, and a structural param's
   * effective value as files write it (props/value_io.h), a value param's type, a
   * pointer's presence and its target's block type. Last, the kinds of the errors that
   * belong to no node (TooManyGroups). Strings and lists have their length first, numbers
   * are little-endian, each record has a tag byte, and an unregistered socket type is a
   * mark of its own: so no two structures give the same bytes.
   */
  litestl::util::Vector<uint8_t> structureKey() const;
  /** SipHash-128 of structureKey(), with a fixed key. A host that adds its own inputs
   * (its compiler's version, values it folds) hashes them with this. It builds the whole
   * key first, about 117 bytes a node: 34 ms for 100,000 nodes in a release build. */
  Hash128 structureHash() const;
  /** Everything two views with equal keys may differ in, in the view's order: per node,
   * its Value and RootInterface inputs in order, then its value and pointer params in
   * order. Not Nothing inputs (nothing to fill), nor strings (in the key), nor structural
   * params. */
  litestl::util::Vector<FlatValue> values() const;

  /**
   * Whether flattenGraph(root, the same roots, maxFrames) would give this view again,
   * exactly; `root` is the def it was made from. It compares what the view was made from:
   * the root's serial and contentVersion, each other source's (found by its block, which
   * must be a Live graph), the three registries' stamps and the Library's epoch. Never
   * true when a fresh view would differ; may be false when nothing a compiler reads
   * changed (a block renamed, a node's param set to what it was): the hash settles that.
   *
   * A block a pointer param names can change without the network changing; a host hears
   * that on the ChangeBus, as it hears any block's change.
   */
  bool current(const GraphDef &root) const;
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
