/* Graphs in datapaths: the structs coredcc.GraphDef, GraphNode, GraphLink, GraphSocket
 * and GraphInterface, and those of each node type. */
#include "coredcc/graph/api.h"

#include "coredcc/api/struct.h"
#include "coredcc/base/assert.h"
#include "coredcc/base/text.h"
#include "coredcc/graph/def.h"
#include "coredcc/graph/ops.h"
#include "coredcc/graph/provider.h"
#include "coredcc/graph/set_value.h"
#include "coredcc/lib/library.h"

#include <cstring>
#include <initializer_list>
#include <string>

namespace coredcc {

using litestl::util::Vector;

namespace {

constexpr const char *kLinkStruct = "coredcc.GraphLink";
constexpr const char *kSocketStruct = "coredcc.GraphSocket";
constexpr const char *kInterfaceStruct = "coredcc.GraphInterface";

StructId structOf(const char *prefix, std::string_view type)
{
  return StructId::of(std::string(prefix) + ":" + std::string(type));
}

const SocketType *socketType(GraphDef &def, const litestl::util::string &name)
{
  return def.runtime().ext<SocketTypeRegistry>().find(name.c_str());
}

GraphDef &graphOf(const PointerRef &self)
{
  return *static_cast<GraphDef *>(self.data);
}
GraphNode &nodeOf(const PointerRef &self)
{
  return *static_cast<GraphNode *>(self.data);
}

PointerRef nodeRef(const GraphNode *n)
{
  PointerRef r;
  if (n) {
    r.data = const_cast<GraphNode *>(n);
    r.type = graphNodeStruct(*n);
  }
  return r;
}

/* `self` is a struct inside its owner. */
PointerRef inside(void *data, StructId type)
{
  PointerRef r;
  r.data = data;
  r.type = type;
  return r;
}

ApiStruct &readOnly(ApiStruct &st,
                    PropertyDef def,
                    litestl::util::function<PropValue(const PointerRef &, Context &)> get)
{
  ValueAccessor a;
  a.get = std::move(get);
  st.add(std::move(def), std::move(a));
  return st;
}

/* ---- pointers to blocks ---- */

/* What a pointer member shows for a cell: the block's root, or null when it isn't Live,
 * or is the graph's own block (which only a direct write of the cell can make it). */
PointerRef blockRef(const GraphDef &def, const RefCell &cell)
{
  const Library *lib = def.library();
  const ClientRegistry &clients = def.runtime().ext<ClientRegistry>();
  PointerRef r;
  if (!lib || cell.isNull() ||
      (!def.self().isNull() &&
       clients.canonical(cell.target) == clients.canonical(def.self())))
  {
    return r;
  }
  const BlockHandle h = lib->resolveRef(cell);
  const Datablock *b = lib->get(h);
  const BlockTypeRegistry::Entry *type =
      b ? def.runtime().ext<BlockTypeRegistry>().find(b->type()) : nullptr;
  if (type) {
    r.data = lib->data(h);
    r.type = type->info.dataStruct;
    r.owner = OwnerKey::ofBlock(b->id());
  }
  return r;
}

/* The block `target` is the data of. Null for a null target. */
Result<BlockId> blockOf(const GraphDef &def, const PointerRef &target)
{
  if (target.isNull()) {
    return BlockId();
  }
  const Library *lib = def.library();
  const bool block = lib && target.owner.kind == OwnerKey::Kind::Block;
  if (!block || lib->data(lib->find(target.owner.block)) != target.data) {
    return Status::error(StatusCode::InvalidArgument,
                         "only whole blocks of the graph's Library can be targets");
  }
  return target.owner.block;
}

RefCell *paramCell(GraphNode &n, const std::string &name)
{
  for (const NodeBlockRef &r : n.blockRefs()) {
    if (name == r.name.c_str()) {
      return const_cast<RefCell *>(&r.cell);
    }
  }
  return nullptr;
}

/* The save of a param, or of a literal: what is stored under its name. */
ValueAccessor::Stored saveValues(const GraphNode &n, bool param, const std::string &name)
{
  const NodeValues stored = GraphDef::valuesOf(n, param, name);
  ValueAccessor::Stored out;
  out.bytes = memSizeOf(stored);
  out.restore = [node = n.id(), param, name, stored](const PointerRef &self, Context &) {
    return nodeOf(self).def().restoreValues(node, param, name, stored);
  };
  return out;
}

/* ---- members every struct of a kind has ---- */

CollectionAccessor nodesAccessor()
{
  CollectionAccessor c;
  c.length = [](const PointerRef &self, Context &) {
    return int64_t(graphOf(self).nodeCount());
  };
  c.at = [](const PointerRef &self, Context &, int64_t i) {
    return nodeRef(graphOf(self).nodeAt(int(i)));
  };
  c.lookup = [](const PointerRef &self, Context &, const KeySegment &key) {
    if (key.kind == KeySegment::Kind::Handle) {
      return nodeRef(graphOf(self).node(NodeId{key.handle}));
    }
    const GraphNode *found = nullptr;
    bool unique = true;
    graphOf(self).forEachNode([&](const GraphNode &n) {
      if (strcmp(n.label().c_str(), key.text.c_str()) == 0) {
        unique = !found;
        found = &n;
      }
    });
    return nodeRef(unique ? found : nullptr);
  };
  c.keyOf = [](const PointerRef &, Context &, const PointerRef &item) {
    return KeySegment::ofHandle(nodeOf(item).id().value);
  };
  c.itemStruct = StructId::of(kGraphNodeStruct);
  return c;
}

CollectionAccessor linksAccessor()
{
  CollectionAccessor c;
  const StructId type = StructId::of(kLinkStruct);
  c.length = [](const PointerRef &self, Context &) {
    return int64_t(graphOf(self).linkCount());
  };
  c.at = [type](const PointerRef &self, Context &, int64_t i) {
    return inside(const_cast<GraphLink *>(graphOf(self).linkAt(int(i))), type);
  };
  c.lookup = [type](const PointerRef &self, Context &, const KeySegment &key) {
    const GraphLink *l = key.kind == KeySegment::Kind::Handle
                             ? graphOf(self).link(LinkId{key.handle})
                             : nullptr;
    return inside(const_cast<GraphLink *>(l), type);
  };
  c.keyOf = [](const PointerRef &, Context &, const PointerRef &item) {
    return KeySegment::ofHandle(static_cast<const GraphLink *>(item.data)->id.value);
  };
  c.itemStruct = type;
  return c;
}

PointerRef interfaceRef(const InterfaceSocket *s)
{
  PointerRef r;
  if (s) {
    r.data = const_cast<InterfaceSocket *>(s);
    r.type = structOf(kInterfaceStruct, s->typeName.c_str());
    /* Payload types have no struct of their own. */
    if (!s->def->runtime().ext<ApiRegistry>().find(r.type)) {
      r.type = StructId::of(kInterfaceStruct);
    }
  }
  return r;
}

CollectionAccessor interfaceAccessor(SocketSide side)
{
  CollectionAccessor c;
  c.length = [side](const PointerRef &self, Context &) {
    return int64_t(graphOf(self).interfaceSockets(side).size());
  };
  c.at = [side](const PointerRef &self, Context &, int64_t i) {
    return interfaceRef(&graphOf(self).interfaceSockets(side)[int(i)]);
  };
  c.lookup = [side](const PointerRef &self, Context &, const KeySegment &key) {
    const GraphDef &def = graphOf(self);
    if (key.kind != KeySegment::Kind::Handle) {
      return interfaceRef(def.interfaceSocket(side, key.text.c_str()));
    }
    for (const InterfaceSocket &s : def.interfaceSockets(side)) {
      if (s.id == key.handle) {
        return interfaceRef(&s);
      }
    }
    return PointerRef();
  };
  c.keyOf = [](const PointerRef &, Context &, const PointerRef &item) {
    return KeySegment::ofHandle(static_cast<const InterfaceSocket *>(item.data)->id);
  };
  c.itemStruct = StructId::of(kInterfaceStruct);
  return c;
}

/* ---- sockets of group and output nodes ---- */

const SocketInfo *infoOf(const GraphSocketAddress &a)
{
  for (const SocketInfo &s : a.node->def().sockets(*a.node, SocketSide::Input)) {
    if (strcmp(s.key.c_str(), a.key.c_str()) == 0) {
      return &s;
    }
  }
  return nullptr;
}
const GraphSocketAddress &addressOf(const PointerRef &self)
{
  return *static_cast<const GraphSocketAddress *>(self.data);
}

PointerRef socketRef(GraphNode &n, const SocketInfo &s)
{
  PointerRef r;
  r.data = const_cast<GraphSocketAddress *>(n.addressOf(s.key.c_str()));
  r.type = structOf(kSocketStruct, s.typeName.c_str());
  if (!n.def().runtime().ext<ApiRegistry>().find(r.type)) {
    r.type = StructId::of(kSocketStruct);
  }
  return r;
}

CollectionAccessor socketsAccessor()
{
  CollectionAccessor c;
  c.length = [](const PointerRef &self, Context &) {
    const GraphNode &n = nodeOf(self);
    return int64_t(n.def().sockets(n, SocketSide::Input).size());
  };
  c.at = [](const PointerRef &self, Context &, int64_t i) {
    GraphNode &n = nodeOf(self);
    return socketRef(n, n.def().sockets(n, SocketSide::Input)[int(i)]);
  };
  c.lookup = [](const PointerRef &self, Context &, const KeySegment &key) {
    GraphNode &n = nodeOf(self);
    const bool handle = key.kind == KeySegment::Kind::Handle;
    const std::string want = handle ? interfaceKey(key.handle).c_str() : key.text.c_str();
    const SocketInfos &list = n.def().sockets(n, SocketSide::Input);
    for (const SocketInfo &s : list) {
      if (want == s.key.c_str()) {
        return socketRef(n, s);
      }
    }
    for (int i = 0; !handle && i < int(list.size()); i++) {
      if (want == list[i].name.c_str()) {
        return socketRef(n, list[i]);
      }
    }
    return PointerRef();
  };
  /* A foreach's table has a key of its own, not an interface's. */
  c.keyOf = [](const PointerRef &, Context &, const PointerRef &item) {
    const std::string key = addressOf(item).key.c_str();
    const int64_t id = key[0] == '#' ? std::strtoll(key.c_str() + 1, nullptr, 10) : 0;
    return id > 0 && key == interfaceKey(id).c_str() ? KeySegment::ofHandle(id)
                                                     : KeySegment::stringKey(key);
  };
  c.itemStruct = StructId::of(kSocketStruct);
  return c;
}

/* Whether these are the sockets last seen of a group that isn't there. Which those are
 * isn't undoable, so a write through a path couldn't be undone. */
bool lost(const GraphSocketAddress &a)
{
  const NodeType *type = a.node->type();
  return type && hasGroup(type->role) && !a.node->def().groupTarget(*a.node);
}

PropValue socketValue(const GraphSocketAddress &a, const SocketType &type)
{
  return type.toProp(a.node->def().literalValue(*a.node, a.key.c_str(), type));
}

ValueAccessor::Stored saveSocket(const PointerRef &self, Context &)
{
  const GraphSocketAddress &a = addressOf(self);
  ValueAccessor::Stored out = saveValues(*a.node, false, a.key.c_str());
  out.restore = [restore = out.restore](const PointerRef &to, Context &ctx) {
    return restore(inside(addressOf(to).node, StructId()), ctx);
  };
  return out;
}

} // namespace

Status detail::addSocketStructs(Runtime &rt, const SocketType &type)
{
  ApiRegistry &reg = rt.ext<ApiRegistry>();
  ApiStruct socket(std::string(kSocketStruct) + ":" + type.name.c_str());
  socket.parent(StructId::of(kSocketStruct));
  ValueAccessor value;
  value.get = [](const PointerRef &self, Context &) {
    const GraphSocketAddress &a = addressOf(self);
    const SocketInfo *s = infoOf(a);
    const SocketType *t = s ? socketType(a.node->def(), s->typeName) : nullptr;
    return t ? socketValue(a, *t) : PropValue();
  };
  value.set = [](const PointerRef &self, Context &, const PropValue &v) {
    const GraphSocketAddress &a = addressOf(self);
    return a.node->def().setLiteral(a.node->id(), a.key.c_str(), v);
  };
  value.save = saveSocket;
  socket.add(type.literalDef("value"), std::move(value))
      .dynamic([](PropertyDef &def, const PointerRef &self, Context &) {
        const GraphSocketAddress &a = addressOf(self);
        if (lost(a)) {
          def.access(PropAccess::ReadOnly);
        }
      });
  ValueAccessor isSet;
  isSet.get = [](const PointerRef &self, Context &) {
    const GraphSocketAddress &a = addressOf(self);
    return PropValue::ofBool(a.node->def().usesLiteral(*a.node, a.key.c_str()));
  };
  isSet.set = [](const PointerRef &self, Context &, const PropValue &v) {
    const GraphSocketAddress &a = addressOf(self);
    return a.node->def().useLiteral(a.node->id(), a.key.c_str(), v.asBool());
  };
  isSet.save = saveSocket;
  socket.add(PropertyDef::boolProp("isSet"), std::move(isSet))
      .dynamic([](PropertyDef &def, const PointerRef &self, Context &) {
        if (lost(addressOf(self))) {
          def.access(PropAccess::ReadOnly);
        }
      });
  CDCC_TRY(reg.add(std::move(socket)).status());

  ApiStruct iface(std::string(kInterfaceStruct) + ":" + type.name.c_str());
  iface.parent(StructId::of(kInterfaceStruct));
  ValueAccessor def;
  def.get = [](const PointerRef &self, Context &) {
    const InterfaceSocket &s = *static_cast<const InterfaceSocket *>(self.data);
    const SocketType *t = socketType(*s.def, s.typeName);
    Result<GraphValue> v = GraphValue::fromProp(s.defaultValue);
    return t->toProp(v.ok() && t->holds(*v) ? *v : t->defaultValue);
  };
  def.set = [](const PointerRef &self, Context &, const PropValue &v) {
    const InterfaceSocket &s = *static_cast<const InterfaceSocket *>(self.data);
    return s.def->setInterfaceDefault(s.id, v);
  };
  def.save = [](const PointerRef &self, Context &) {
    const PropValue stored =
        static_cast<const InterfaceSocket *>(self.data)->defaultValue;
    ValueAccessor::Stored out;
    out.restore = [stored](const PointerRef &to, Context &) {
      const InterfaceSocket &s = *static_cast<const InterfaceSocket *>(to.data);
      return s.def->restoreInterfaceDefault(s.id, stored);
    };
    out.bytes = memSizeOf(stored);
    return out;
  };
  iface.add(type.literalDef("default"), std::move(def))
      .dynamic([](PropertyDef &d, const PointerRef &self, Context &) {
        const InterfaceSocket &s = *static_cast<const InterfaceSocket *>(self.data);
        bool input = false;
        for (const InterfaceSocket &i : s.def->interfaceSockets(SocketSide::Input)) {
          input |= i.id == s.id;
        }
        if (!input) {
          d.access(PropAccess::ReadOnly);
        }
      });
  return reg.add(std::move(iface)).status();
}

namespace {

PropValue text(const litestl::util::string &s)
{
  return PropValue::ofString(s.c_str());
}

ApiStruct graphStruct()
{
  ApiStruct st(kGraphDefType);
  st.uiName("Graph");
  ValueAccessor name;
  name.get = [](const PointerRef &self, Context &) {
    const GraphDef &def = graphOf(self);
    const Library *lib = def.library();
    const Datablock *b = lib ? lib->get(lib->find(def.self())) : nullptr;
    return PropValue::ofString(b ? b->name().c_str() : "");
  };
  name.set = [](const PointerRef &self, Context &, const PropValue &v) {
    const GraphDef &def = graphOf(self);
    Library *lib = def.library();
    if (!lib || def.self().isNull()) {
      return Status::error(StatusCode::FailedPrecondition,
                           "a standalone graph has no name");
    }
    return lib->rename(lib->find(def.self()), v.asString().c_str());
  };
  st.add(PropertyDef::stringProp("name"), std::move(name));
  PropertyDef kind = PropertyDef::stringProp("kind");
  kind.description("What the graph is for: empty for an evaluated graph, else the name of "
                   "the kind it is compiled as. Given when the graph is made");
  readOnly(st, std::move(kind), [](const PointerRef &self, Context &) {
    return text(graphOf(self).kind());
  });
  st.addCollection(PropertyDef::collectionProp("nodes", StructId::of(kGraphNodeStruct)),
                   nodesAccessor());
  st.addCollection(PropertyDef::collectionProp("links", StructId::of(kLinkStruct)),
                   linksAccessor());
  st.addCollection(PropertyDef::collectionProp("inputs", StructId::of(kInterfaceStruct)),
                   interfaceAccessor(SocketSide::Input));
  st.addCollection(PropertyDef::collectionProp("outputs", StructId::of(kInterfaceStruct)),
                   interfaceAccessor(SocketSide::Output));
  return st;
}

ApiStruct nodeStruct()
{
  ApiStruct st(kGraphNodeStruct);
  st.uiName("Node");
  readOnly(st, PropertyDef::intProp("id"), [](const PointerRef &self, Context &) {
    return PropValue::ofInt(nodeOf(self).id().value);
  });
  readOnly(st, PropertyDef::stringProp("type"), [](const PointerRef &self, Context &) {
    return text(nodeOf(self).typeName());
  });
  ValueAccessor label;
  label.get = [](const PointerRef &self, Context &) {
    return text(nodeOf(self).label());
  };
  label.set = [](const PointerRef &self, Context &, const PropValue &v) {
    return nodeOf(self).def().setLabel(nodeOf(self).id(), v.asString().c_str());
  };
  st.add(PropertyDef::stringProp("label"), std::move(label));
  ValueAccessor position;
  position.get = [](const PointerRef &self, Context &) {
    const double c[2] = {nodeOf(self).x(), nodeOf(self).y()};
    return PropValue::ofComponents(PropValue::Type::Vec2, c);
  };
  position.set = [](const PointerRef &self, Context &, const PropValue &v) {
    return nodeOf(self).def().setPosition(
        nodeOf(self).id(), v.component(0), v.component(1));
  };
  st.add(PropertyDef::vecProp("position", 2), std::move(position));
  return st;
}

ApiStruct linkStruct()
{
  ApiStruct st(kLinkStruct);
  st.uiName("Link");
  auto link = [](const PointerRef &self) -> const GraphLink & {
    return *static_cast<const GraphLink *>(self.data);
  };
  readOnly(st, PropertyDef::intProp("id"), [link](const PointerRef &self, Context &) {
    return PropValue::ofInt(link(self).id.value);
  });
  readOnly(st, PropertyDef::intProp("from"), [link](const PointerRef &self, Context &) {
    return PropValue::ofInt(link(self).from->id().value);
  });
  readOnly(
      st,
      PropertyDef::stringProp("fromSocket"),
      [link](const PointerRef &self, Context &) { return text(link(self).fromKey); });
  readOnly(st, PropertyDef::intProp("to"), [link](const PointerRef &self, Context &) {
    return PropValue::ofInt(link(self).to->id().value);
  });
  readOnly(st,
           PropertyDef::stringProp("toSocket"),
           [link](const PointerRef &self, Context &) { return text(link(self).toKey); });
  PropertyDef error = PropertyDef::stringProp("error");
  error.description("Why the link doesn't work, or nothing if it does");
  readOnly(st, std::move(error), [link](const PointerRef &self, Context &) {
    const GraphLink &l = link(self);
    const LinkDiagnostic *d = l.to->def().diagnostic(l.id);
    return PropValue::ofString(d ? d->status.message() : "");
  });
  return st;
}

ApiStruct socketStruct()
{
  ApiStruct st(kSocketStruct);
  st.uiName("Socket");
  readOnly(st, PropertyDef::stringProp("name"), [](const PointerRef &self, Context &) {
    const SocketInfo *s = infoOf(addressOf(self));
    return s ? text(s->name) : PropValue::ofString("");
  });
  readOnly(st, PropertyDef::stringProp("type"), [](const PointerRef &self, Context &) {
    const SocketInfo *s = infoOf(addressOf(self));
    return s ? text(s->typeName) : PropValue::ofString("");
  });
  return st;
}

ApiStruct interfaceStruct()
{
  ApiStruct st(kInterfaceStruct);
  st.uiName("Interface Socket");
  auto socket = [](const PointerRef &self) -> const InterfaceSocket & {
    return *static_cast<const InterfaceSocket *>(self.data);
  };
  ValueAccessor name;
  name.get = [socket](const PointerRef &self, Context &) {
    return text(socket(self).name);
  };
  name.set = [socket](const PointerRef &self, Context &, const PropValue &v) {
    return socket(self).def->setInterfaceName(socket(self).id, v.asString().c_str());
  };
  st.add(PropertyDef::stringProp("name"), std::move(name));
  readOnly(
      st, PropertyDef::stringProp("type"), [socket](const PointerRef &self, Context &) {
        return text(socket(self).typeName);
      });
  return st;
}

/* ---- node types ---- */

/* Undo of a write goes by the node's id and the member's name, so that it works after the
 * node's type was replaced or removed (set_value.h). */
SetUndoFn undoValue(bool param, const std::string &name)
{
  return [param, name](Context &ctx,
                       const ResolvedPath &rp,
                       const Path &path,
                       const PropValue &value,
                       uint64_t gestureId) {
    return detail::setNodeValueUndo(ctx, rp, path, param, name, value, gestureId);
  };
}

ApiStruct paramsStruct(const NodeType &type)
{
  ApiStruct st(std::string(kGraphParamsStruct) + ":" + type.name.c_str());
  for (const NodeParamDef &p : type.params) {
    const std::string name = p.def.apiName().c_str();
    if (p.def.kind() == PropKind::Pointer) {
      PointerAccessor a;
      a.get = [name](const PointerRef &self, Context &) {
        const RefCell *cell = paramCell(nodeOf(self), name);
        return cell ? blockRef(nodeOf(self).def(), *cell) : PointerRef();
      };
      a.set = [name](const PointerRef &self, Context &, const PointerRef &target) {
        GraphDef &def = nodeOf(self).def();
        Result<BlockId> block = blockOf(def, target);
        if (!block.ok()) {
          return block.status();
        }
        StableRef ref;
        ref.owner = block->isNull() ? OwnerKey() : OwnerKey::ofBlock(*block);
        ref.type = target.type;
        return def.setParam(nodeOf(self).id(), name, PropValue::ofPointer(ref));
      };
      a.cell = [name](const PointerRef &self, Context &) {
        return paramCell(nodeOf(self), name);
      };
      a.target = p.def.target()->target;
      st.addPointer(p.def, std::move(a)).undoHandler(undoValue(true, name));
      continue;
    }
    ValueAccessor a;
    /* An unset param reads as its default, or as Undefined when it is Optional. */
    a.get = [name](const PointerRef &self, Context &) {
      return nodeOf(self).def().paramValue(nodeOf(self), name);
    };
    a.set = [name](const PointerRef &self, Context &, const PropValue &v) {
      return nodeOf(self).def().setParam(nodeOf(self).id(), name, v);
    };
    a.save = [name](const PointerRef &self, Context &) {
      return saveValues(nodeOf(self), true, name);
    };
    a.checkStored = [name](const PointerRef &self, Context &) {
      return nodeOf(self).def().checkParam(nodeOf(self), name);
    };
    st.add(p.def, std::move(a)).undoHandler(undoValue(true, name));
  }
  return st;
}

ApiStruct inputsStruct(const NodeType &type)
{
  ApiStruct st(std::string(kGraphInputsStruct) + ":" + type.name.c_str());
  for (int i = 0; i < int(type.inputs.size()); i++) {
    const PropertyDef *def = type.literal(i);
    if (!def) {
      continue; /* a payload */
    }
    const std::string name = def->apiName().c_str();
    const SocketType *socket = type.inputs[i].type;
    ValueAccessor a;
    a.get = [name, socket](const PointerRef &self, Context &) {
      const GraphNode &n = nodeOf(self);
      return socket->toProp(n.def().literalValue(n, name, *socket));
    };
    a.set = [name](const PointerRef &self, Context &, const PropValue &v) {
      return nodeOf(self).def().setLiteral(nodeOf(self).id(), name, v);
    };
    a.save = [name](const PointerRef &self, Context &) {
      return saveValues(nodeOf(self), false, name);
    };
    st.add(*def, std::move(a)).undoHandler(undoValue(false, name));
  }
  return st;
}

/* A fixed pointer to another struct over the same node. */
void addPart(ApiStruct &st, const char *name, StructId type)
{
  PointerAccessor a;
  a.get = [type](const PointerRef &self, Context &) { return inside(self.data, type); };
  a.target = type;
  st.addPointer(PropertyDef::pointerProp(name, type), std::move(a));
}

} // namespace

StructId graphNodeStruct(const GraphNode &node)
{
  return node.type() ? structOf(kGraphNodeStruct, node.typeName().c_str())
                     : StructId::of(kGraphNodeStruct);
}

void detail::addGraphStructs(Runtime &rt)
{
  ApiRegistry &reg = rt.ext<ApiRegistry>();
  bool ok = reg.add(graphStruct()).ok() && reg.add(nodeStruct()).ok() &&
            reg.add(linkStruct()).ok() && reg.add(socketStruct()).ok() &&
            reg.add(interfaceStruct()).ok();
  CDCC_CHECK(ok, "registering the graph structs");
  const SocketTypeRegistry &types = rt.ext<SocketTypeRegistry>();
  types.forEachType([&](const SocketType &type) {
    if (type.hasLiteral()) { /* payloads have the parent structs alone */
      ok = ok && addSocketStructs(rt, type).ok();
    }
  });
  CDCC_CHECK(ok, "registering the structs of the graph sockets");
}

/* AlreadyExists if there is a struct `<prefix>:<type>`. */
static Status checkFree(Runtime &rt,
                        std::initializer_list<const char *> prefixes,
                        std::string_view type)
{
  const ApiRegistry &reg = rt.ext<ApiRegistry>();
  for (const char *prefix : prefixes) {
    if (reg.find(structOf(prefix, type))) {
      const std::string name = std::string(prefix) + ":" + std::string(type);
      return Status::error(StatusCode::AlreadyExists,
                           ("the struct '" + name + "' is registered already").c_str());
    }
  }
  return Status();
}

Status detail::checkNodeStructs(Runtime &rt, std::string_view type)
{
  return checkFree(rt, {kGraphNodeStruct, kGraphParamsStruct, kGraphInputsStruct}, type);
}

Status detail::checkSocketStructs(Runtime &rt, std::string_view type)
{
  return checkFree(rt, {kSocketStruct, kInterfaceStruct}, type);
}

namespace {

/* `coredcc.GraphNode:<type>`. */
ApiStruct typedNodeStruct(const NodeType &type)
{
  ApiStruct st(std::string(kGraphNodeStruct) + ":" + type.name.c_str());
  st.uiName(type.uiName.c_str()).parent(StructId::of(kGraphNodeStruct));
  if (type.params.size() > 0 || type.role == NodeRole::Kernel) {
    addPart(st, "params", structOf(kGraphParamsStruct, type.name.c_str()));
  }
  if (type.role == NodeRole::Kernel) {
    addPart(st, "inputs", structOf(kGraphInputsStruct, type.name.c_str()));
  }
  if (hasGroup(type.role)) {
    PointerAccessor a;
    a.get = [](const PointerRef &self, Context &) {
      return blockRef(nodeOf(self).def(), nodeOf(self).group());
    };
    a.set = [](const PointerRef &self, Context &, const PointerRef &target) {
      Result<BlockId> block = blockOf(nodeOf(self).def(), target);
      return block.ok() ? nodeOf(self).def().setGroup(nodeOf(self).id(), *block)
                        : block.status();
    };
    a.cell = [](const PointerRef &self, Context &) {
      return const_cast<RefCell *>(&nodeOf(self).group());
    };
    a.target = StructId::of(kGraphDefType);
    st.addPointer(
        PropertyDef::pointerProp("group", a.target).access(PropAccess::Optional),
        std::move(a));
  }
  if (hasGroup(type.role) || type.role == NodeRole::Output) {
    st.addCollection(PropertyDef::collectionProp("sockets", StructId::of(kSocketStruct)),
                     socketsAccessor());
  }
  return st;
}

} // namespace

Status detail::addNodeStructs(Runtime &rt, const NodeType &type)
{
  ApiRegistry &reg = rt.ext<ApiRegistry>();
  if (type.params.size() > 0 || type.role == NodeRole::Kernel) {
    CDCC_TRY(reg.add(paramsStruct(type)).status());
  }
  if (type.role == NodeRole::Kernel) {
    CDCC_TRY(reg.add(inputsStruct(type)).status());
  }
  return reg.add(typedNodeStruct(type)).status();
}

Status detail::checkReplaceNodeStructs(Runtime &rt, const NodeType &type)
{
  const ApiRegistry &reg = rt.ext<ApiRegistry>();
  CDCC_TRY(reg.checkReplace(paramsStruct(type)));
  CDCC_TRY(reg.checkReplace(inputsStruct(type)));
  return reg.checkReplace(typedNodeStruct(type));
}

void detail::replaceNodeStructs(Runtime &rt, const NodeType &type)
{
  ApiRegistry &reg = rt.ext<ApiRegistry>();
  const bool ok = reg.replace(paramsStruct(type)).ok() &&
                  reg.replace(inputsStruct(type)).ok() &&
                  reg.replace(typedNodeStruct(type)).ok();
  CDCC_CHECK(ok, "replacing the structs of a node type, which were checked");
}

Status detail::checkRemoveNodeStructs(Runtime &rt, std::string_view type)
{
  const ApiRegistry &reg = rt.ext<ApiRegistry>();
  for (const char *prefix : {kGraphNodeStruct, kGraphParamsStruct, kGraphInputsStruct}) {
    CDCC_TRY(reg.checkRemove(structOf(prefix, type)));
  }
  return Status();
}

void detail::removeNodeStructs(Runtime &rt, std::string_view type)
{
  ApiRegistry &reg = rt.ext<ApiRegistry>();
  bool ok = true;
  for (const char *prefix : {kGraphNodeStruct, kGraphParamsStruct, kGraphInputsStruct}) {
    ok = reg.remove(structOf(prefix, type)).ok() && ok;
  }
  CDCC_CHECK(ok, "removing the structs of a node type, which were checked");
}

} // namespace coredcc
