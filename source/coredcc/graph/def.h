#pragma once

/** \file
 * GraphDef: a graph's nodes, links and interface.
 */

#include "coredcc/base/block_id.h"
#include "coredcc/base/runtime.h"
#include "coredcc/base/status.h"
#include "coredcc/graph/node_type.h"
#include "coredcc/graph/socket_key.h"
#include "coredcc/graph/socket_type.h"
#include "coredcc/lib/block.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/props/value.h"

#include "litestl/util/map.h"
#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <compare>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace coredcc {

class GraphDef;
class Library;
struct GraphTopology;
struct GraphReach;

/** Ids of nodes and links are random, 1 to 2^52-1 (so they fit a JS number), and unique
 * in their def. They never change, through undo, save and load. */
struct NodeId {
  int64_t value = 0;
  bool isNull() const
  {
    return value == 0;
  }
  explicit operator bool() const
  {
    return value != 0;
  }
  auto operator<=>(const NodeId &) const = default;
  uint64_t computeHash() const
  {
    return uint64_t(value) * 0x9E3779B97F4A7C15ull;
  }
};
struct LinkId {
  int64_t value = 0;
  bool isNull() const
  {
    return value == 0;
  }
  explicit operator bool() const
  {
    return value != 0;
  }
  auto operator<=>(const LinkId &) const = default;
  uint64_t computeHash() const
  {
    return uint64_t(value) * 0x9E3779B97F4A7C15ull;
  }
};

/** A socket of a node. The key is the socket's identifier, or `#<id>` for a socket that
 * comes from an interface (on group, input and output nodes). */
struct SocketRef {
  NodeId node;
  std::string_view key;
};

/** A link to make: see GraphDef::linkAll. */
struct LinkSpec {
  SocketRef from;
  SocketRef to;
};

enum class SocketSide : uint8_t { Input, Output };

class GraphDef;

/** A socket of a def's interface. */
struct InterfaceSocket {
  GraphDef *def = nullptr;
  /** In the same id space as nodes and links; random too, so it is unique across defs. */
  int64_t id = 0;
  litestl::util::string name;
  litestl::util::string typeName;
  /** An input's value when nothing feeds it; Undefined for the socket type's default. */
  PropValue defaultValue;
  /** Moves when defaultValue does. */
  uint64_t defaultVersion = 0;

  /** The key of its sockets on nodes. */
  litestl::util::string key() const;
};

/** `#<id>`. */
litestl::util::string interfaceKey(int64_t id);
/** Whether an interface socket may have that name: it isn't empty, and doesn't look like
 * a socket key (`#<id>`, or an interior one). */
bool isInterfaceName(std::string_view name);

/** A value set on a node: a param or a literal. */
struct NodeValue {
  litestl::util::string name;
  PropValue value;
  /** Moves when the value does. */
  uint64_t version = 0;
  /** A literal that is kept but not in use (GraphDef::useLiteral). */
  bool off = false;
};

using NodeValues = litestl::util::Vector<NodeValue, 1>;

/** A block a node's Pointer param refers to. */
struct NodeBlockRef {
  litestl::util::string name;
  RefCell cell;
};

/** What else a node carries. See GraphDef::setExtra. */
using NodeExtras = litestl::util::Vector<BlockEntry, 1>;

class GraphNode;

/** A link between two nodes' sockets. */
struct GraphLink {
  LinkId id;
  GraphNode *from = nullptr;
  litestl::util::string fromKey;
  GraphNode *to = nullptr;
  litestl::util::string toKey;
  /** Its index in the nodes' linksOut and linksIn. */
  int outSlot = 0;
  int inSlot = 0;
};

/** An input of a group or output node, for datapaths. Stays while its node does. */
struct GraphSocketAddress {
  GraphNode *node = nullptr;
  litestl::util::string key;
};

/** A node. Read it here, change it through its GraphDef. Its address is stable while it
 * exists. */
class GraphNode {
public:
  ~GraphNode();
  GraphDef &def() const
  {
    return *def_;
  }
  NodeId id() const
  {
    return id_;
  }
  const litestl::util::string &typeName() const
  {
    return typeName_;
  }
  /** The registered type; null while there is none of that name. */
  const NodeType *type() const
  {
    return type_;
  }
  /** The NodeType::version its values and links were made with. */
  uint32_t typeVersion() const
  {
    return typeVersion_;
  }
  const litestl::util::string &label() const
  {
    return label_;
  }
  double x() const
  {
    return pos_[0];
  }
  double y() const
  {
    return pos_[1];
  }
  /** Params that were set, pointers excepted. An unset param has its def's default. An
   * enum may be stored as the key of its item: in a node that was read from a file, or
   * whose type was replaced or removed. GraphDef::paramValue gives the item's number. */
  const NodeValues &params() const
  {
    return params_;
  }
  /**
   * Literals that were set, by socket key. A key has at most one of each value type, of
   * which the one of the socket's value type counts. The others are ignored while the
   * socket's type is another, and count again once it is back.
   *
   * `string` and every enum type share one value type, so an input has one text for all
   * of them. If the text isn't a key of the enum that the socket has now, the input has
   * its default, and GraphDef::checkLiteral says why. A value that is set then replaces
   * the text, so only undo brings the old one back, not a change of the socket's type.
   */
  const NodeValues &literals() const
  {
    return literals_;
  }
  /** Pointer params. */
  const litestl::util::Vector<NodeBlockRef, 1> &blockRefs() const
  {
    return refs_;
  }
  /** What a Pointer param refers to; null if it isn't set. */
  BlockId blockTarget(std::string_view param) const;
  /** By name. Those of a type this build doesn't know are kept. */
  const NodeExtras &extras() const
  {
    return extras_;
  }
  /** Group nodes: the def's block. */
  const RefCell &group() const
  {
    return group_;
  }
  /** Moves when a param or the group does. */
  uint64_t paramVersion() const
  {
    return paramVersion_;
  }
  /** Links into this node, at most one per input. In no particular order, as linksOut. */
  const litestl::util::Vector<GraphLink *, 2> &linksIn() const
  {
    return in_;
  }
  const litestl::util::Vector<GraphLink *, 2> &linksOut() const
  {
    return out_;
  }
  /** The link into input `key`, or null. */
  const GraphLink *linkInto(std::string_view key) const;
  /** The literal in use at input `key` of that type, or null. */
  const NodeValue *literal(std::string_view key, const SocketType &type) const;
  /** The literal stored at input `key` that a new one of that type replaces: the one of
   * its value type, in use or not. An enum type may not hold it. Null for none. */
  const NodeValue *storedLiteral(std::string_view key, const SocketType &type) const;
  const NodeValue *param(std::string_view name) const;
  /** The interface version that a group node's sockets, as last known, are from. */
  uint64_t socketsVersion() const
  {
    return socketsVersion_;
  }
  const GraphSocketAddress *addressOf(std::string_view key);
  /** The node before it in node order, or null. */
  const GraphNode *previous() const
  {
    return prev_;
  }

private:
  friend class GraphDef;
  friend class GraphDefReader;
  friend class GraphUpgrade;

  GraphDef *def_ = nullptr;
  NodeId id_;
  litestl::util::string typeName_;
  const NodeType *type_ = nullptr;
  uint32_t typeVersion_ = 1;
  litestl::util::string label_;
  double pos_[2] = {0, 0};
  NodeValues params_;
  NodeValues literals_;
  litestl::util::Vector<NodeBlockRef, 1> refs_;
  NodeExtras extras_;
  RefCell group_{RefKind::OptStrong};
  uint64_t paramVersion_ = 0;
  litestl::util::Vector<GraphLink *, 2> in_;
  litestl::util::Vector<GraphLink *, 2> out_;
  /** `in_` by key, once there are more than kScan. */
  static constexpr int kScan = 8;
  std::unique_ptr<litestl::util::Map<detail::SocketKey, GraphLink *>> inByKey_;
  /** How many of its links use interior keys of it. */
  int interiorLinks_ = 0;
  /** The sockets when they were last known, unless the type says; not undoable. */
  mutable SocketInfos inputs_;
  mutable SocketInfos outputs_;
  /** The interface version the sockets are from. */
  mutable uint64_t socketsVersion_ = 0;
  /** Their indices by key, where they are an interface's and there are more than kScan.
   */
  mutable std::unique_ptr<litestl::util::Map<detail::SocketKey, int>> inputIndex_;
  mutable std::unique_ptr<litestl::util::Map<detail::SocketKey, int>> outputIndex_;
  /** Node order. */
  GraphNode *prev_ = nullptr;
  GraphNode *next_ = nullptr;
  /** Made when asked for. Owned. */
  litestl::util::Vector<GraphSocketAddress *, 1> addresses_;
};

/** One of the node's params as a file and an undo record keep it: enums by the keys of
 * their items, inside a List or Struct too, since a number means nothing without the
 * type. The value itself if the node has no registered type, or that has no such param.
 */
PropValue storedParam(const GraphNode &node, const NodeValue &value);

/** Everything a removed node needs to come back: undo, and reading files. */
struct NodeState {
  struct Ref {
    litestl::util::string name;
    BlockId target;
    bool weak = false;
  };
  NodeId id;
  litestl::util::string typeName;
  /** 0: the registered type's, or 1. */
  uint32_t typeVersion = 0;
  /** The node it comes after in node order; null to be the first. Last when not given, or
   * when there is no such node. */
  std::optional<NodeId> after;
  litestl::util::string label;
  double pos[2] = {0, 0};
  /** Versions are ignored: an inserted node is stamped anew. */
  NodeValues params;
  NodeValues literals;
  litestl::util::Vector<Ref> refs;
  NodeExtras extras;
  BlockId group;
  /** Its sockets when last known, for a type or a group that isn't there. */
  SocketInfos inputs;
  SocketInfos outputs;
};

struct LinkState {
  LinkId id;
  NodeId from;
  litestl::util::string fromKey;
  NodeId to;
  litestl::util::string toKey;
};

/** Something the upgrade function of a graph's kind has to say of a node it read. */
struct GraphUpgradeNote {
  enum class Kind : uint8_t {
    /** The node was changed, and somebody should know what became of it: a value was
     * dropped, say. */
    Warning,
    /** The node couldn't be changed, and is as it was saved. */
    Failed,
  };
  Kind kind = Kind::Warning;
  /** Null for a note about the graph. The node may have been removed since. */
  NodeId node;
  litestl::util::string text;
};

/** What upgrading a graph did when it was read (graph/upgrade.h). Not saved. */
struct GraphUpgradeReport {
  /** Nodes of the file that were changed. Those that were added aren't counted. */
  int nodes = 0;
  /** Interface inputs whose default was changed. */
  int defaults = 0;
  litestl::util::Vector<GraphUpgradeNote> notes;
};

/** A link that is ignored, or whose types don't convert. */
struct LinkDiagnostic {
  LinkId link;
  Status status;
  /** Whether an end is an interior socket (graph/interior.h): such links go stale when a
   * node inside goes, so a program that makes them removes them. */
  bool interior = false;
};

/** What a cached answer about a document depends on. */
struct GraphPassKey {
  uint64_t edit = 0;
  uint64_t epoch = 0;
  uint64_t clients = 0;
  int ifaceTables = 0;
  bool operator==(const GraphPassKey &) const = default;
  static GraphPassKey of(Runtime &rt, const Library *lib);
};

/** A weak reference to `lib`, which may be null. */
inline LibraryRef libraryRef(Library *lib)
{
  return lib ? lib->ref() : LibraryRef();
}

/**
 * A graph: nodes, links, and an interface of typed sockets.
 *
 * **Its home.** A def is usually the data of a block of type `coredcc.GraphDef`
 * (graph/provider.h), and is made with its Library and BlockId. A standalone def has no
 * block. It may have a Library, which group nodes and Pointer params need; its references
 * don't keep blocks alive, because no block reports them. Edits of a block's def notify
 * the ChangeBus.
 *
 * **Links** name sockets by key. A link to a socket that doesn't exist (an interface
 * input was removed, say) is kept and ignored, and listed in diagnostics(). An input has
 * at most one link. To make many, use linkAll, which checks for cycles once. A program
 * that makes graphs it knows are right may use insertLink, which checks nothing:
 * instances check for cycles too, so a wrong graph gives errors and no more. To list a
 * def's cycles without evaluating it, use graphCycles (graph/cycles.h).
 *
 * **Edits** are Busy while a graph evaluates. They stamp versions, which is how instances
 * see them; nothing is pushed to instances. Several defs may use each other through group
 * nodes; a def can't reach itself.
 */
class GraphDef {
public:
  /** Sockets a side of the interface may have. */
  static constexpr int kMaxInterface = 4096;
  /** Links a group node may have that use interior keys. */
  static constexpr int kMaxInteriorLinks = 8192;

  /** `graphKind` (graph/kind.h) is the def's for good. It isn't checked: a def read from
   * a file keeps a kind that isn't registered. */
  explicit GraphDef(Runtime *rt,
                    Library *lib = nullptr,
                    BlockId self = {},
                    std::string_view graphKind = {});
  ~GraphDef();
  GraphDef(const GraphDef &) = delete;
  GraphDef &operator=(const GraphDef &) = delete;

  Runtime &runtime() const
  {
    return rt_;
  }
  /** Null also once the Library is being destroyed. */
  Library *library() const
  {
    return lib_.get();
  }
  /** The block this is the data of; null for a standalone def. */
  BlockId self() const
  {
    return self_;
  }
  /** Its kind: empty for the evaluated kind. It takes nodes of that kind only, besides
   * `graph.input`, `graph.output` and `graph.group` (NodeType::belongsTo). */
  const litestl::util::string &kind() const
  {
    return kind_;
  }
  /** Unique per GraphDef object. */
  uint64_t serial() const
  {
    return serial_;
  }
  /** Moves when nodes, links, groups or the interface change. */
  uint64_t structureVersion() const
  {
    return structureVersion_;
  }
  /** Moves with every edit except labels and positions. */
  uint64_t contentVersion() const
  {
    return contentVersion_;
  }
  uint64_t interfaceVersion() const
  {
    return interfaceVersion_;
  }
  /** Moves when an edit of the def may have changed what its group nodes and Pointer
   * params refer to, or which nodes have some. A Library may write the references too (a
   * block was replaced): that moves Library::epoch only. */
  uint64_t refsVersion() const
  {
    return refsVersion_;
  }

  /* ---- reading ---- */

  int nodeCount() const
  {
    return int(byId_.size());
  }
  int linkCount() const
  {
    return int(links_.size());
  }
  const GraphNode *node(NodeId id) const;
  const GraphLink *link(LinkId id) const;
  /** The node at `index`, 0 to nodeCount() - 1, in node order: the order nodes were added
   * in, with those that undo brought back where they were. */
  const GraphNode *nodeAt(int index) const;
  /** Calls fn(const GraphNode &), in node order. */
  template <class Fn> void forEachNode(Fn &&fn) const
  {
    for (GraphNode *n = first_; n; n = n->next_) {
      fn(static_cast<const GraphNode &>(*n));
    }
  }
  /** The same, for the nodes whose type has all of `flags`, at the cost of those whose
   * type has any. Not of nodes in groups: their defs have their own. `fn` can't edit the
   * def. */
  template <class Fn> void forEachNode(NodeTypeFlags flags, Fn &&fn) const
  {
    if (flags == NodeTypeFlags::None) {
      return forEachNode(fn);
    }
    for (const GraphNode *n : flaggedNodes()) {
      if ((n->type()->flags & flags) == flags) {
        fn(*n);
      }
    }
  }
  /** The link at `index`, 0 to linkCount() - 1, in the order of their ids: the same in
   * every session. Cheap while no links come or go. */
  const GraphLink *linkAt(int index) const;
  /** Calls fn(const GraphLink &), in no particular order. */
  template <class Fn> void forEachLink(Fn &&fn) const
  {
    for (auto &pair : links_) {
      fn(static_cast<const GraphLink &>(*pair.value));
    }
  }
  const litestl::util::Vector<InterfaceSocket> &interfaceSockets(SocketSide side) const
  {
    return side == SocketSide::Input ? ifaceIn_ : ifaceOut_;
  }
  /** Null if there is none. */
  const InterfaceSocket *interfaceSocket(int64_t id) const;
  /** The first of that name; null if there is none. */
  const InterfaceSocket *interfaceSocket(SocketSide side, std::string_view name) const;
  /** A node's sockets: its type's, the interface's, or the last known ones when the type
   * or the group isn't there. */
  const SocketInfos &sockets(const GraphNode &node, SocketSide side) const;
  /** A node's socket by key, interior ones (graph/interior.h) included. */
  std::optional<SocketInfo>
  findSocket(const GraphNode &node, SocketSide side, std::string_view key) const;
  /** The def a group node evaluates; null if it has none or its block isn't Live. */
  GraphDef *groupTarget(const GraphNode &node) const;
  /** The effective value of a param: the one set, or the default. Undefined for a pointer
   * or an unknown param. */
  PropValue paramValue(const GraphNode &node, std::string_view name) const;
  /** The error of a param whose stored value its def doesn't accept, for which paramValue
   * gives the default. OK for any other, also an unset or unknown one. */
  Status checkParam(const GraphNode &node, std::string_view name) const;
  /** The value input `key`, of that type, has while it isn't linked: the literal in use,
   * or the default of the node's type or its group's interface. */
  GraphValue
  literalValue(const GraphNode &node, std::string_view key, const SocketType &type) const;
  /** Whether a literal is in use there. False for one that the input's type doesn't hold
   * (checkLiteral). */
  bool usesLiteral(const GraphNode &node, std::string_view key) const;
  /** The error of the literal stored at input `key` if the input's type, an enum, doesn't
   * hold it: SocketType::checkValue's. literalValue gives the default for such an input.
   * OK for any other, also one that has no literal, one that is out of use, one of
   * another value type, and an input that isn't there or whose type isn't registered. It
   * doesn't matter whether the input is linked. */
  Status checkLiteral(const GraphNode &node, std::string_view key) const;
  /** The same for an interface input's stored default. */
  Status checkInterfaceDefault(int64_t id) const;
  /** Links that don't work, in the order of their ids. Valid until the next edit of
   * anything; kept while nothing that they depend on changes. */
  const litestl::util::Vector<LinkDiagnostic> &diagnostics() const;
  /** The diagnostic of a link, or null if it works. */
  const LinkDiagnostic *diagnostic(LinkId link) const;

  /** A node's state, for insertNode. It doesn't say where the node is in node order. Its
   * params are as storedParam gives them, so they mean the same after the node's type was
   * replaced or removed. */
  NodeState stateOf(const GraphNode &node) const;
  /** What is stored for a param or (not `param`) a literal, for restoreValues: nothing if
   * it was never set. A param's is as storedParam gives it. */
  static NodeValues valuesOf(const GraphNode &node, bool param, std::string_view name);
  static LinkState stateOf(const GraphLink &link);

  /** An id that nothing in the def has, for insertNode, insertLink and addInterface: to
   * paste what was copied, with its links. */
  int64_t newId();

  /* ---- nodes ---- */

  /** A new node. NotFound (with suggestions) for an unknown type; AlreadyExists for a
   * second `graph.output`. */
  Result<NodeId> addNode(std::string_view type);
  /** A node with a given id and content, whether or not its type is registered.
   * AlreadyExists if the id is taken. Refused if its group would make the def recursive.
   */
  Status insertNode(const NodeState &state);
  /** Removes a node and its links. */
  Status removeNode(NodeId id);
  /** Labels and positions don't affect evaluation. */
  Status setLabel(NodeId id, std::string_view label);
  Status setPosition(NodeId id, double x, double y);
  /**
   * Sets an extra: a named value that a client keeps on a node, such as its color or size
   * in an editor. It is saved and copied with the node, and doesn't affect evaluation.
   * Use dotted names (`editor.color`), so that clients don't collide. Undefined removes
   * it. Unsupported for a pointer, and InvalidArgument for an empty name.
   */
  Status setExtra(NodeId id, std::string_view name, const PropValue &value);
  /** Sets a param, coerced to its def. Undefined resets it to its default. A Pointer
   * param takes a pointer to a block, other than this def's own. */
  Status setParam(NodeId id, std::string_view name, const PropValue &value);
  /** Sets the value an input has while it isn't linked, coerced to the socket's type. An
   * enum's takes the key or the number of an item, and is stored as the key. Undefined
   * resets it. Payload inputs have no literal (Unsupported). */
  Status setLiteral(NodeId id, std::string_view input, const PropValue &value);
  /** Puts a literal in or out of use, keeping its value while it isn't. One that was
   * never set starts with the value the input has. One that the input's type doesn't hold
   * (checkLiteral) can't be put in use: FailedPrecondition. */
  Status useLiteral(NodeId id, std::string_view input, bool on);
  /** Sets the def a group node evaluates; null for none. InvalidArgument if the def would
   * reach itself. */
  Status setGroup(NodeId id, BlockId def);

  /* ---- links ---- */

  /** Links an output to an input, replacing the input's link. The keys of a group node
   * may be interior ones (graph/interior.h). NotFound if a socket doesn't exist,
   * TypeMismatch without a conversion, InvalidArgument if it would make a cycle,
   * OutOfRange for too many interior ones. The cost is that of looking for a cycle; with
   * interior keys, that of finding out what depends on what in the group's def, for every
   * link. */
  Result<LinkId> link(SocketRef from, SocketRef to);
  /** Makes all links, or none. The checks are those of `link`, but the graph is searched
   * for cycles once. InvalidArgument too if two go to one input. `ids` gets the new
   * links'. */
  Status linkAll(std::span<const LinkSpec> links, litestl::util::Vector<LinkId> &ids);
  /** A link with a given id. The nodes must exist and the input must be free. Sockets,
   * types and cycles aren't checked: the evaluator reports them. */
  Status insertLink(const LinkState &state);
  Status unlink(LinkId id);

  /* ---- interface ---- */

  /** A new interface socket, at `index` (-1: last), and its id. Pass `id` only to bring a
   * removed one back. Names are unique per side. OutOfRange past kMaxInterface. */
  Result<int64_t> addInterface(SocketSide side,
                               std::string_view name,
                               std::string_view socketType,
                               int index = -1,
                               int64_t id = 0);
  /** Links to it stay, and are ignored. */
  Status removeInterface(int64_t id);
  /** Moves it to `index` on its side. */
  Status moveInterface(int64_t id, int index);
  /** Also resets a default that isn't of the new type. */
  Status setInterfaceType(int64_t id, std::string_view socketType);
  Status setInterfaceName(int64_t id, std::string_view name);
  /** Sets an interface input's default, coerced to its type; Undefined resets it. An
   * enum's is stored as the key of its item. */
  Status setInterfaceDefault(int64_t id, const PropValue &value);

  /* ---- for undo: states that were there before, put back without checks ---- */

  /** insertNode, without the check for recursion. */
  Status restoreNode(const NodeState &state);
  /** Replaces what is stored for a param or (not `param`) a literal. Versions are
   * ignored. */
  Status
  restoreValues(NodeId id, bool param, std::string_view name, const NodeValues &values);
  /** Replaces the extra of a name, by at most one. */
  Status restoreExtra(NodeId id, std::string_view name, const NodeExtras &values);
  /** Sets the target of a Pointer param, or of the group (an empty name). */
  Status restoreRef(NodeId id, std::string_view param, BlockId target);
  Status restoreInterface(SocketSide side, const InterfaceSocket &socket, int index);
  /** The type with the default it had. */
  Status restoreInterfaceType(int64_t id, const InterfaceSocket &was);
  Status restoreInterfaceDefault(int64_t id, const PropValue &value);

  /* ---- references and evaluation ---- */

  /** Every block reference: group defs and Pointer params. */
  void forEachRef(RefVisitor &visitor);
  /** The compiled form, rebuilt when it is out of date. */
  std::shared_ptr<const GraphTopology> topology() const;

  /** Checks that nodes, links and indices agree. */
  Status validate() const;

  /** What upgrading did when the graph was last read: loaded, appended, duplicated, or
   * restored by assignGraphDef. Empty for one that was never read, and when there was
   * nothing to do. Edits and their undo leave it as it is, so skip a note whose node
   * isn't there. */
  const GraphUpgradeReport &upgradeReport() const
  {
    return upgradeReport_;
  }

private:
  friend class GraphNode;
  friend class GraphDefReader;
  friend class GraphReachBuilder;
  friend class GraphUpgrade;
  friend class NodeTypeRegistry;

  Status busy(const char *what) const;
  Result<GraphNode *> find(NodeId id, const char *what) const;
  /** Stamps an edit of a param or literal; `announce` follows once the data is changed.
   */
  uint64_t stampNode(NodeId node);
  /** Stamps an edit of anything else. `links`: see GraphEditNote::Kind::Links. */
  uint64_t stamp(bool structural, bool links = false);
  /** Tells the ChangeBus about an edit of a block's def. */
  void announce(bool structural);
  const litestl::util::Vector<const GraphNode *> &flaggedNodes() const;
  bool idTaken(int64_t id) const;
  /** Puts the node after `after`, or first. */
  void attachNode(GraphNode *n, GraphNode *after);
  void detachNode(GraphNode *n);
  /** A node made from `state` and attached after `after`, checking nothing. Its
   * references are null still, and its values have no version. */
  GraphNode *makeNode(const NodeState &state, GraphNode *after);
  /** Gives the node's params and literals the version. */
  static void setVersions(GraphNode *n, uint64_t version);
  /** Forgets everything that is computed from nodes and links and kept. */
  void dropCaches();
  /** Makes the node's references those of its type's Pointer params: of the strength the
   * type says, with null ones for those it hasn't. Unchanged while there is no type. */
  void matchParamRefs(GraphNode *n);
  /** After a type was registered. */
  void typeAdded(const NodeType &type);
  /** Before a type is replaced or removed: its nodes keep what only the type knew (their
   * sockets, the keys of enum params), and have no type from then on. */
  void typeRemoved(const NodeType &type);
  GraphLink *attachLink(const LinkState &state, GraphNode *from, GraphNode *to);
  void detachLink(GraphLink *link);
  void refreshSockets(const GraphNode &node) const;
  bool topologyCurrent() const;
  Status setParamRef(GraphNode *n, const NodeParamDef &param, const PropValue &value);
  void insertInterface(litestl::util::Vector<InterfaceSocket> &list,
                       InterfaceSocket socket,
                       int index);
  Status writeParamRef(GraphNode *n, std::string_view name, bool weak, BlockId target);
  /** The block whose forEachRef reports this def's cells, for reporting a change of
   * them: the record of self_, if this def is its data. Null for a standalone def, or one
   * whose block is gone (a Doomed record's data): no indexed block reports its cells. */
  BlockHandle refOwner(const Library &lib) const;
  /** The type of an input that has literals. */
  Result<const SocketType *>
  literalType(const GraphNode &n, std::string_view input, int &index) const;
  InterfaceSocket *findInterface(int64_t id, SocketSide *side = nullptr);
  Status checkInterfaceName(SocketSide side, std::string_view name, int64_t except) const;

  /** Everything `link` checks but cycles. */
  Status checkLink(const SocketRef &from,
                   const SocketRef &to,
                   GraphNode *&a,
                   GraphNode *&b) const;
  /** Whether a link would be more than kMaxInteriorLinks. */
  static Status checkInterior(const GraphNode &from,
                              std::string_view fromKey,
                              const GraphNode &to,
                              std::string_view toKey);

  /* cycles.cc */
  /** The index of one that is on a cycle, or -1. */
  int findCycle(const litestl::util::Vector<GraphLink *> &links) const;
  bool wouldCycle(const GraphNode &from,
                  std::string_view fromKey,
                  const GraphNode &to,
                  std::string_view toKey) const;
  Status checkRecursion(BlockId def) const;

  Runtime &rt_;
  LibraryRef lib_;
  BlockId self_;
  litestl::util::string kind_;
  uint64_t serial_;
  uint64_t structureVersion_;
  uint64_t contentVersion_;
  uint64_t interfaceVersion_;
  uint64_t refsVersion_;
  /** Node order. */
  GraphNode *first_ = nullptr;
  GraphNode *last_ = nullptr;
  /** The nodes in order, for nodeAt; empty when out of date. */
  mutable litestl::util::Vector<const GraphNode *> index_;
  litestl::util::Map<int64_t, GraphNode *> byId_;
  /** Nodes whose type isn't registered. */
  int untyped_ = 0;
  /** The registry's list of defs. */
  GraphDef *prevDef_ = nullptr;
  GraphDef *nextDef_ = nullptr;
  litestl::util::Map<int64_t, GraphLink *> links_;
  /** The links by id, for linkAt; empty when out of date. */
  mutable litestl::util::Vector<const GraphLink *> linkIndex_;
  /** Nodes whose type has a flag, as of these versions. */
  mutable litestl::util::Vector<const GraphNode *> flagged_;
  mutable uint64_t flaggedAt_ = 0;
  mutable uint64_t flaggedTypes_ = 0;
  /** As of the topology of that serial. */
  mutable litestl::util::Vector<LinkDiagnostic> diagnostics_;
  mutable uint64_t diagnosedAt_ = 0;
  litestl::util::Vector<InterfaceSocket> ifaceIn_;
  litestl::util::Vector<InterfaceSocket> ifaceOut_;
  mutable std::shared_ptr<const GraphTopology> topo_;
  mutable GraphPassKey topoKey_;
  struct CachedReach {
    std::shared_ptr<const GraphReach> reach;
    GraphPassKey key;
  };
  /** By ReachKeys::toString. */
  mutable litestl::util::Map<litestl::util::string, CachedReach> reach_;
  mutable size_t reachCells_ = 0;
  GraphUpgradeReport upgradeReport_;
};

} // namespace coredcc
