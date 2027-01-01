#pragma once

/** \file
 * Node types: a node's sockets and params, and the kernel that evaluates it.
 */

#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/base/runtime.h"
#include "coredcc/graph/exec_context.h"
#include "coredcc/graph/socket_type.h"
#include "coredcc/props/def.h"

#include "litestl/util/map.h"
#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <string_view>

namespace coredcc {

/**
 * The code of a node type, native or foreign. One per type, with no per-node state: what
 * it computes depends only on its NodeExecContext. An error it returns fails the node.
 */
struct GraphKernel : IfaceRef {
  Status evaluate(NodeExecContext &ctx) const
  {
    return CDCC_CALL(evaluate, ctx);
  }

  CDCC_INTERFACE(GraphKernel, "coredcc::GraphKernel")
  {
    BIND_STRUCT_METHOD(st, evaluate, MARGS("ctx"));
  }
};

/** Registers Impl under `implName` if it isn't yet, and makes one to be a node type's
 * kernel. Node types may share an Impl. */
template <class Impl>
Result<Owned<GraphKernel>> makeKernel(Runtime &rt, std::string_view implName)
{
  const litestl::binding::types::_StructBase *known =
      rt.ifaces().cachedImplDesc(TypeId::of(implName));
  if (!known || known->typeKey != litestl::binding::types::typeKeyOf<Impl>() ||
      !rt.ifaces().find(TypeId::of(implName), InterfaceId::of(GraphKernel::ifaceName)))
  {
    CDCC_TRY((registerImpl<GraphKernel, Impl>(rt, implName)));
  }
  return own<GraphKernel>(
      rt, implName, litestl::alloc::New<Impl>("coredcc::GraphKernel"));
}

/** A kernel that is one function. */
template <Status (*Fn)(NodeExecContext &)> struct FnKernel {
  Status evaluate(NodeExecContext &ctx) const
  {
    return Fn(ctx);
  }
  static litestl::binding::types::Struct<FnKernel> *defineBindings()
  {
    auto *st = new litestl::binding::types::Struct<FnKernel>("coredcc::FnKernel",
                                                             sizeof(FnKernel));
    BIND_STRUCT_METHOD(st, evaluate, MARGS("ctx"));
    return st;
  }
};

class GraphDef;

/** What a node of a type does. */
enum class NodeRole : uint8_t {
  /** Runs the type's kernel. */
  Kernel,
  /** `graph.input`: its outputs are the def's interface inputs. */
  Input,
  /** `graph.output`: its inputs are the def's interface outputs. */
  Output,
  /** `graph.group`: evaluates another def, whose interface gives its sockets. */
  Group,
  /** `graph.foreach`: evaluates another def for each element of a table
   * (graph/foreach.h). */
  Foreach,
};

/** Whether nodes of a role have a def that they evaluate. */
inline bool hasGroup(NodeRole r)
{
  return r == NodeRole::Group || r == NodeRole::Foreach;
}
/** Whether a node of a role needs all its inputs to give any output. */
inline bool isOneStep(NodeRole r)
{
  return r == NodeRole::Kernel || r == NodeRole::Foreach;
}

/** A socket as a node has it. */
struct SocketInfo {
  /** Its identifier, or `#<id>` for a socket of an interface. */
  litestl::util::string key;
  /** For display. */
  litestl::util::string name;
  litestl::util::string typeName;
};
using SocketInfos = litestl::util::Vector<SocketInfo, 1>;

/** An input of a node type. */
struct NodeInputDef {
  litestl::util::string name;
  litestl::util::string uiName;
  const SocketType *type = nullptr;
  /** The literal's def; null for a payload, which has no literal. Index into
   * NodeType::literalDefs, so payload inputs need no PropertyDef. */
  int literalDef = -1;
  /** An unlinked input's value while its literal isn't set. */
  GraphValue defaultValue;
};

/** An output of a node type. */
struct NodeOutputDef {
  litestl::util::string name;
  litestl::util::string uiName;
  const SocketType *type = nullptr;
};

struct NodeParamDef {
  PropertyDef def;
  /** Pointer params: the reference doesn't keep the block alive. */
  bool weak = false;
  /** NodeTypeDef::valueParam: a change of it changes no compiled program, only a number
   * in it (graph/flat.h). */
  bool value = false;
};

enum class NodeTypeFlags : uint32_t {
  None = 0,
  /** Its nodes write to something outside the graph, which a program that evaluates it
   * does from their outputs (GraphDef::forEachNode(flags) finds them). */
  OutputAdapter = 1 << 0,
  /**
   * This flag says the kernel is safe on any thread, including while other kernels (or
   * other runs of the same kernel) execute. Nothing
   * does so yet: kernels run one at a time on the main thread, and one without the flag
   * always will. A kernel that has it
   * - keeps no state of its own, or guards it;
   * - reads `userData` only, and only what nothing writes during an evaluation;
   * - doesn't use `library()`, `runtime()`, payloads that alias blocks, or scripts;
   * - calls useBlock, paramBlock, queryBlock and alias only before it does anything long,
   * as those may wait for the main thread.
   */
  ThreadSafe = 1 << 1,
  /** Its nodes read something from outside the graph, which a program that evaluates it
   * links into them (the scene's objects and time, for drive/). */
  InputAdapter = 1 << 2,
};
constexpr NodeTypeFlags operator|(NodeTypeFlags a, NodeTypeFlags b)
{
  return NodeTypeFlags(uint32_t(a) | uint32_t(b));
}
constexpr NodeTypeFlags operator~(NodeTypeFlags a)
{
  return NodeTypeFlags(~uint32_t(a));
}
constexpr NodeTypeFlags operator&(NodeTypeFlags a, NodeTypeFlags b)
{
  return NodeTypeFlags(uint32_t(a) & uint32_t(b));
}

/** A registered node type. Lives as long as the Runtime, at a stable address, also after
 * it was replaced or removed (NodeTypeRegistry::replace, remove): then no node has it. */
struct NodeType {
  litestl::util::string name;
  litestl::util::string uiName;
  NodeRole role = NodeRole::Kernel;
  NodeTypeFlags flags = NodeTypeFlags::None;
  uint32_t version = 1;
  /** Its kind (graph/kind.h): empty for the evaluated kind. A type of a compiled kind has
   * no kernel. `graph.input`, `graph.output` and `graph.group` have the empty kind, and
   * belong to every kind all the same: see belongsTo. */
  litestl::util::string kind;
  /** Empty for roles other than Kernel, whose sockets come from interfaces. */
  litestl::util::Vector<NodeInputDef> inputs;
  litestl::util::Vector<NodeOutputDef> outputs;
  litestl::util::Vector<NodeParamDef> params;
  litestl::util::Vector<PropertyDef> literalDefs;
  /** `inputs` and `outputs` in the form GraphDef::sockets gives. */
  SocketInfos inputInfos;
  SocketInfos outputInfos;
  Owned<GraphKernel> kernel;
  /** Identifies this registration. */
  uint64_t stamp = 0;
  /** Moves when the kernel is replaced. */
  uint64_t kernelStamp = 0;

  /** These return -1 when there is none. */
  int inputIndex(std::string_view inputName) const;
  int outputIndex(std::string_view outputName) const;
  int paramIndex(std::string_view paramName) const;
  /** Whether a def of `defKind` may have nodes of this type: its kind is that one, or it
   * is of every kind. */
  bool belongsTo(std::string_view defKind) const;
  /** Whether it is `graph.input`, `graph.output` or `graph.group` (by role), which belong
   * to every kind whatever `kind` says. */
  bool ofEveryKind() const;
  /** The def of input `i`'s literal, or null for a payload. */
  const PropertyDef *literal(int i) const
  {
    const int d = inputs[i].literalDef;
    return d >= 0 ? &literalDefs[d] : nullptr;
  }
};

/**
 * Describes a node type, for NodeTypeRegistry::add.
 *
 *     NodeTypeDef("my.scale").uiName("Scale")
 *         .input(PropertyDef::floatProp("factor").range(0, 10))
 *         .enumInput("side", "my.side", "LEFT")
 *         .payloadInput("mesh", "my.Mesh")
 *         .output("out", "my.Mesh")
 *         .param(PropertyDef::enumProp("mode").item("FAST", 0).item("EXACT", 1))
 *         .kernel(std::move(kernel));
 *
 * An input's PropertyDef gives its socket type and describes its literal. An Enum def
 * can't be given to `input`, since it doesn't say which enum type it is: use `enumInput`,
 * which names one (SocketTypeRegistry::addEnumType), or make it a param. Flags aren't a
 * socket type, so they can only be a param. Without a `uiName`, sockets are shown by one
 * that is derived from their name, as properties are.
 */
class NodeTypeDef {
public:
  /** `name` is dotted identifiers, e.g. "my.scale". */
  explicit NodeTypeDef(std::string_view name);
  NodeTypeDef &uiName(std::string_view s);
  NodeTypeDef &flags(NodeTypeFlags f);
  /** 1, unless set. Raise it when nodes of the type in files need a migration: a socket
   * or param that has another name or meaning now. Nodes keep the version they were made
   * with (GraphNode::typeVersion), in files too. */
  NodeTypeDef &version(uint32_t v);
  /** The type's kind (graph/kind.h), which must be registered; the evaluated kind unless
   * set. A type of a compiled kind has no kernel, and may have no outputs. */
  NodeTypeDef &kind(std::string_view name);
  NodeTypeDef &input(PropertyDef def);
  /** An input of an enum type, which has to be registered before this is. The type gives
   * the items. `defaultKey` is the key of the item that is the input's default; empty for
   * the type's own. Registering is NotFound for a type or a key that isn't there, and
   * InvalidArgument for a type that isn't an enum. */
  NodeTypeDef &enumInput(std::string_view name,
                         std::string_view socketType,
                         std::string_view defaultKey = {},
                         std::string_view uiName = {});
  NodeTypeDef &payloadInput(std::string_view name,
                            std::string_view socketType,
                            std::string_view uiName = {});
  NodeTypeDef &output(std::string_view name,
                      std::string_view socketType,
                      std::string_view uiName = {});
  /** A Pointer param refers to a block. With `weak`, it doesn't keep the block alive.
   * Registering makes a Pointer param Optional: a param nobody set has no block, and its
   * member reads empty once the block is deleted. */
  NodeTypeDef &param(PropertyDef def, bool weak = false);
  /**
   * A param whose value a compiled program takes as a number (a uniform), as a color or a
   * factor: a change of it doesn't change the program. A param from `param` is
   * structural: its value picks the program, as an enum mode or an attribute's name does.
   * It matters only to graphs that are compiled (FlatGraph::structureKey and values());
   * an evaluator treats both alike. A Pointer param can't be one (InvalidArgument when
   * registered): a pointer is neither, its target type in the key and its block in the
   * values. A list that sizes a buffer is structural, or the host fixes a largest length.
   *
   * The key trusts this declaration whatever the param's type. So a param that a program
   * can't take as a number, such as a string or an enum that selects code, belongs in
   * `param`. And the key fixes neither the fields of a struct value param nor the length
   * of a list value param: `b` may have others.
   */
  NodeTypeDef &valueParam(PropertyDef def);
  NodeTypeDef &kernel(Owned<GraphKernel> kernel);

  const litestl::util::string &name() const
  {
    return name_;
  }
  /** What `kind` set; empty for the evaluated kind. */
  const litestl::util::string &kindName() const
  {
    return kind_;
  }
  /** What was given to `input` or `param` under that name, to change it; null if none
   * was, as for an input from `enumInput` or `payloadInput`. */
  PropertyDef *inputDef(std::string_view name);
  PropertyDef *paramDef(std::string_view name);
  /** Sets the uiName of a socket; false if there is none of that name. */
  bool setSocketUiName(bool output, std::string_view name, std::string_view uiName);
  /** A copy without the kernel, of the same kind. */
  NodeTypeDef copy() const;
  /** Bound without members: scripts use bind/'s facades. */
  static const litestl::binding::types::Struct<NodeTypeDef> *defineBindings();

private:
  friend class NodeTypeRegistry;
  struct Input {
    litestl::util::string name;
    litestl::util::string uiName;
    /** The socket type of an enum or a payload; else `literalDef` gives it. */
    litestl::util::string socketType;
    /** Index in literalDefs_, or -1. */
    int literalDef = -1;
    bool isEnum = false;
    /** An enum input's; empty for the type's. */
    litestl::util::string defaultKey;
  };
  struct Output {
    litestl::util::string name;
    litestl::util::string uiName;
    litestl::util::string socketType;
  };
  litestl::util::string name_;
  litestl::util::string uiName_;
  NodeTypeFlags flags_ = NodeTypeFlags::None;
  uint32_t version_ = 1;
  litestl::util::string kind_;
  litestl::util::Vector<Input> inputs_;
  litestl::util::Vector<Output> outputs_;
  litestl::util::Vector<PropertyDef> literalDefs_;
  litestl::util::Vector<NodeParamDef> params_;
  Owned<GraphKernel> kernel_;
};

inline constexpr const char *kGraphInputType = "graph.input";
inline constexpr const char *kGraphOutputType = "graph.output";
inline constexpr const char *kGraphGroupType = "graph.group";
inline constexpr const char *kGraphForeachType = "graph.foreach";

/**
 * Node types by name. A Runtime extension, created with the built-in ones: `graph.input`,
 * `graph.output`, `graph.group` and `graph.foreach`, `value.<socket type>` (a constant,
 * in its `value` param), `math.float`, `vec.combine`, `vec.separate` and `mat4.multiply`,
 * and those for tables (graph/foreach.h):
 * - `elements.range`: `count` elements, with the columns `index` and `factor` (0 to 1);
 * - `elements.count`;
 * - `elements.value.<socket type>`: the value of a column at an index;
 * - `elements.rename`: renames a column;
 * - `elements.combine`: a's rows, with b's columns.
 *
 * Registering is Busy while a graph evaluates, and counts as an edit, so nodes waiting
 * for the type evaluate again.
 *
 * What can change later goes by the type's kind:
 * - An evaluated type can't be removed, and only its kernel replaced (replaceKernel),
 * since instances keep state for each kernel.
 * - A type of a compiled kind can be replaced and removed (`replace`, `remove`).
 */
class NodeTypeRegistry {
public:
  static constexpr const char *kExtName = "coredcc.NodeTypeRegistry";

  explicit NodeTypeRegistry(Runtime *rt);
  ~NodeTypeRegistry();
  NodeTypeRegistry(const NodeTypeRegistry &) = delete;
  NodeTypeRegistry &operator=(const NodeTypeRegistry &) = delete;

  /**
   * Registers a type. Everything is checked before anything changes: names are unique
   * identifiers other than `length` and `active`, defs are valid, socket types exist, a
   * Pointer param names its target struct, there are no Collection params, no dynamic
   * defs and no Optional inputs, the version isn't 0, and the kind is registered. A type
   * of the evaluated kind has a kernel and an output; one of a compiled kind has no
   * kernel (one given is InvalidArgument), and may have no outputs.
   */
  Result<const NodeType *> add(NodeTypeDef def);
  /**
   * Replaces the kernel of a registered type by that of `def`, for code that is reloaded.
   * All nodes of the type run again when they are needed. FailedPrecondition unless the
   * rest says the same as the type: the names, types and order of sockets and params,
   * which params are weak or values, the items of enums, the version and the kind. Texts,
   * ranges and defaults aren't compared, and stay the type's. A type of a compiled kind
   * has no kernel to replace (FailedPrecondition).
   */
  Status replaceKernel(NodeTypeDef def);
  /** What replaceKernel would say of `def`, but for its kernel. For `replace`, see
   * checkReplaceType. */
  Status checkReplace(const NodeTypeDef &def) const;
  /** What `add` would say of `def`, but for its kernel. */
  Status checkDef(const NodeTypeDef &def) const;
  /**
   * Puts `def` in the place of the registered type of its name, which is of the same
   * compiled kind. Sockets, params, texts, flags and the version may all differ.
   *
   * Nodes keep all they have: values, links, references and extras. The new type takes
   * over that data by name, as for a graph that was loaded before its type was
   * registered:
   * - a node keeps a value unused if its param or input is gone or no longer accepts it;
   * - an enum param goes by the key of its item, so items may move and change numbers;
   * - a link to a socket that is gone is ignored, with a diagnostic;
   * - a reference of a Pointer param that is gone stays, and keeps its block in use.
   *
   * It isn't an undo step. Undo and redo of older steps go on working
   * (graph/set_value.h).
   *
   * Everything is checked before anything changes:
   * - NotFound for an unknown name, and what `add` says of the def;
   * - FailedPrecondition for a type of the evaluated kind, or of another kind than the
   *   def's, and unless the kit that owns the type has its scope open (with no scope
   * open, only a type that nobody owns can be replaced);
   * - Busy while a graph evaluates, a command runs, or an undo group is open.
   */
  Result<const NodeType *> replace(NodeTypeDef def);
  /** What `replace` would say of `def`. */
  Status checkReplaceType(const NodeTypeDef &def) const;
  /**
   * Removes a type of a compiled kind, with the conditions of `replace`. Its nodes stay,
   * as nodes of an unknown type: they keep their sockets and all they have, are saved and
   * copied with it, and get a type again when one of the name is registered, by any kit.
   */
  Status remove(std::string_view name);
  /** What `remove` would say. */
  Status checkRemove(std::string_view name) const;
  /** The type, or null. */
  const NodeType *find(std::string_view name) const;
  /** The NotFound error for `name`, with suggestions. */
  Status unknown(std::string_view name) const;
  int size() const
  {
    return int(types_.size());
  }
  /** In the order registered. A replaced type keeps its place. */
  const NodeType &at(int i) const
  {
    return *types_[i];
  }
  /** Moves with every type that is registered, replaced or removed. */
  uint64_t stamp() const
  {
    return stamp_;
  }
  Status validate() const;

private:
  /** A type made of `def`, without its kernel. Owned by the caller (alloc::Delete). */
  Result<NodeType *> build(const NodeTypeDef &def, bool replaces = false) const;
  Result<const NodeType *> store(NodeType *type);
  /** The name a type's id is made of. */
  static std::string typeIdName(std::string_view name);
  /** What replace and remove check of the registered type; `what` names the call. */
  Status checkChange(std::string_view name, const char *what) const;
  /** The type of a def that replaces the registered one, checked. Owned by the caller. */
  Result<NodeType *> buildReplacement(const NodeTypeDef &def) const;
  /** Takes the type from its nodes, before it is retired. */
  void takeFromNodes(const NodeType &type);
  /** Moves the stamp and the ChangeBus's epoch, so that what was made from the types is
   * made again. */
  void changed();

  friend class GraphDef;

  Runtime &rt_;
  uint64_t stamp_ = 0;
  /** The Runtime's defs, which are told of new types and of those that go. */
  GraphDef *defs_ = nullptr;
  litestl::util::Vector<NodeType *> types_;
  /** Replaced and removed ones, to which something may still have a pointer. */
  litestl::util::Vector<NodeType *> retired_;
  litestl::util::Map<uint64_t, NodeType *> byId_;
};

} // namespace coredcc
