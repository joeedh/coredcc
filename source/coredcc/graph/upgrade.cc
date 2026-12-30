#include "coredcc/graph/upgrade.h"

#include "coredcc/base/text.h"
#include "coredcc/graph/interior.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <utility>

namespace coredcc {

using litestl::util::string;
using litestl::util::Vector;

namespace {

/* Ids are 1 to this. */
constexpr int64_t kLastId = (int64_t(1) << 52) - 1;

Status invalid(const std::string &message)
{
  return Status::error(StatusCode::InvalidArgument, message.c_str());
}

std::string quoted(const string &s)
{
  return "'" + std::string(s.c_str()) + "'";
}

bool isType(const string &name, const char *type)
{
  return strcmp(name.c_str(), type) == 0;
}

bool touches(const GraphLink &l, NodeId node)
{
  return l.from->id() == node || l.to->id() == node;
}

/* One value for each name, or with `byType` for each name and type of value. */
Status checkValues(const NodeValues &values, const char *what, bool byType)
{
  std::set<std::pair<std::string, PropValue::Type>> seen;
  for (const NodeValue &v : values) {
    if (v.value.isUndefined() || v.value.holdsPointer()) {
      return invalid(std::string(what) + " " + quoted(v.name) +
                     (v.value.isUndefined() ? " has no value" : " holds a pointer"));
    }
    const PropValue::Type type = byType ? v.value.type() : PropValue::Type::Undefined;
    if (!seen.insert({v.name.c_str(), type}).second) {
      return invalid(std::string(what) + " " + quoted(v.name) + " is there twice");
    }
  }
  return Status();
}

template <class List> Status checkNames(const List &list, const char *what)
{
  std::set<std::string> seen;
  for (const auto &item : list) {
    if (!seen.insert(item.name.c_str()).second) {
      return invalid(std::string(what) + " " + quoted(item.name) + " is there twice");
    }
  }
  return Status();
}

} // namespace

void GraphUpgrade::run(GraphUpgradeFn fn)
{
  fn(*this);
  def_.upgradeReport_.nodes = int(replaced_.size());
  def_.upgradeReport_.defaults = int(defaults_.size());
  def_.dropCaches(); /* the function may have asked for the topology */
}

Result<GraphNodeChange> GraphUpgrade::changeOf(NodeId id) const
{
  Result<GraphNode *> found = def_.find(id, "GraphUpgrade");
  if (!found.ok()) {
    return found.status();
  }
  const GraphNode &n = **found;
  GraphNodeChange out;
  out.node = def_.stateOf(n);
  /* Reading gave the node an empty reference for each of its registered type, also where
   * the file's version has another name for it. makeNode adds those again. */
  out.node.refs.clear();
  for (const NodeBlockRef &r : n.blockRefs()) {
    if (!r.cell.isNull()) {
      out.node.refs.append(
          NodeState::Ref{r.name, r.cell.target, r.cell.kind == RefKind::Weak});
    }
  }
  for (const GraphLink *l : n.linksIn()) {
    out.links.append(GraphDef::stateOf(*l));
  }
  for (const GraphLink *l : n.linksOut()) {
    if (l->to != &n) { /* a link to itself is among those above */
      out.links.append(GraphDef::stateOf(*l));
    }
  }
  std::sort(out.links.begin(),
            out.links.end(),
            [](const LinkState &a, const LinkState &b) { return a.id < b.id; });
  return out;
}

int64_t GraphUpgrade::freeId(uint64_t seed, const GraphNodeChange &change) const
{
  std::set<int64_t> used{change.node.id.value};
  for (const NodeState &n : change.added) {
    used.insert(n.id.value);
  }
  for (const LinkState &l : change.links) {
    used.insert(l.id.value);
  }
  int64_t id = int64_t(seed % uint64_t(kLastId)) + 1;
  while (def_.idTaken(id) || used.count(id)) {
    id = id % kLastId + 1;
  }
  return id;
}

Status GraphUpgrade::checkNode(const NodeState &node) const
{
  if (node.typeName.size() == 0) {
    return invalid("a node without a type");
  }
  const NodeType *type =
      def_.runtime().ext<NodeTypeRegistry>().find(node.typeName.c_str());
  const GraphNode *old = def_.node(node.id);
  if (type && !type->belongsTo(def_.kind().c_str()) &&
      !(old && old->typeName() == node.typeName))
  {
    return invalid("node type " + quoted(node.typeName) + " is of " +
                   GraphKindRegistry::describe(type->kind.c_str()) +
                   ", and the graph is of " +
                   GraphKindRegistry::describe(def_.kind().c_str()));
  }
  CDCC_TRY(checkValues(node.params, "param", false));
  CDCC_TRY(checkValues(node.literals, "the value of input", true));
  CDCC_TRY(checkNames(node.refs, "the reference"));
  CDCC_TRY(checkNames(node.extras, "the extra"));
  for (const BlockEntry &e : node.extras) {
    if (e.name.size() == 0) {
      return invalid("an extra without a name");
    }
  }
  return Status();
}

Status GraphUpgrade::checkLinks(const GraphNodeChange &change,
                                std::set<int64_t> &ids) const
{
  const NodeId self = change.node.id;
  /* A node of the change has no other links, so they count from none. */
  std::set<int64_t> own{self.value};
  for (const NodeState &n : change.added) {
    own.insert(n.id.value);
  }
  std::set<std::pair<int64_t, std::string>> linked;
  /* How many links with interior keys each node outside the change gets or loses. */
  std::map<int64_t, int> interior;
  const auto count =
      [&](NodeId from, const string &fromKey, NodeId to, const string &toKey, int by) {
        if (isInteriorKey(fromKey.c_str())) {
          interior[from.value] += by;
        }
        if (isInteriorKey(toKey.c_str())) {
          interior[to.value] += by;
        }
      };
  for (const LinkState &l : change.links) {
    const GraphLink *old = def_.link(l.id);
    if (l.id.value <= 0 || l.id.value > kLastId ||
        (def_.idTaken(l.id.value) && !(old && touches(*old, self))) ||
        !ids.insert(l.id.value).second)
    {
      return invalid("a link can't have the id " + std::to_string(l.id.value));
    }
    for (const NodeId end : {l.from, l.to}) {
      if (!own.count(end.value) && !def_.node(end)) {
        return invalid("a link to node " + std::to_string(end.value) +
                       ", which isn't there");
      }
    }
    const GraphNode *to = own.count(l.to.value) ? nullptr : def_.node(l.to);
    const GraphLink *there = to ? to->linkInto(l.toKey.c_str()) : nullptr;
    if ((there && !touches(*there, self)) ||
        !linked.insert({l.to.value, l.toKey.c_str()}).second)
    {
      return invalid("two links into input " + quoted(l.toKey) + " of node " +
                     std::to_string(l.to.value));
    }
    count(l.from, l.fromKey, l.to, l.toKey, 1);
  }
  const auto removed = [&](const GraphLink &l) {
    count(l.from->id(), l.fromKey, l.to->id(), l.toKey, -1);
  };
  const GraphNode &node = *def_.node(self);
  for (const GraphLink *l : node.linksIn()) {
    removed(*l);
  }
  for (const GraphLink *l : node.linksOut()) {
    if (l->to != &node) {
      removed(*l);
    }
  }
  for (const auto &[id, by] : interior) {
    const GraphNode *n = def_.node(NodeId{id});
    if (by > 0 && (n ? n->interiorLinks_ : 0) + by > GraphDef::kMaxInteriorLinks) {
      return invalid("too many links to sockets inside group node " + std::to_string(id));
    }
  }
  return Status();
}

Status GraphUpgrade::check(const GraphNodeChange &change) const
{
  Result<GraphNode *> old = def_.find(change.node.id, "GraphUpgrade");
  if (!old.ok()) {
    return old.status();
  }
  CDCC_TRY(checkNode(change.node));
  std::set<int64_t> ids{change.node.id.value};
  int outputs = isType(change.node.typeName, kGraphOutputType);
  for (const NodeState &n : change.added) {
    if (n.id.value <= 0 || n.id.value > kLastId || def_.idTaken(n.id.value) ||
        !ids.insert(n.id.value).second)
    {
      return invalid("a new node can't have the id " + std::to_string(n.id.value));
    }
    CDCC_TRY(checkNode(n));
    outputs += isType(n.typeName, kGraphOutputType);
  }
  if (outputs > 0 && !isType((*old)->typeName(), kGraphOutputType)) {
    def_.forEachNode(
        [&](const GraphNode &n) { outputs += isType(n.typeName(), kGraphOutputType); });
  }
  if (outputs > 1) {
    return invalid("a graph has at most one graph.output node");
  }
  return checkLinks(change, ids);
}

/* As reading does: the library takes no writes while it loads, and looks at all the
 * references of the block once it has its data. */
void GraphUpgrade::setTargets(GraphNode *n, const NodeState &state)
{
  for (int i = 0; i < int(state.refs.size()); i++) {
    n->refs_[i].cell.target = state.refs[i].target;
  }
  if (isType(n->typeName_, kGraphGroupType) || isType(n->typeName_, kGraphForeachType)) {
    n->group_.target = state.group;
  }
  GraphDef::setVersions(n, def_.contentVersion_);
}

Status GraphUpgrade::replace(const GraphNodeChange &change)
{
  CDCC_TRY(check(change));
  GraphNode *old = *def_.byId_.lookup_ptr(change.node.id.value);
  while (old->in_.size() > 0) {
    def_.detachLink(old->in_.last());
  }
  while (old->out_.size() > 0) {
    def_.detachLink(old->out_.last());
  }
  GraphNode *last = old->prev_;
  def_.detachNode(old);
  litestl::alloc::Delete(old);

  last = def_.makeNode(change.node, last);
  setTargets(last, change.node);
  for (const NodeState &n : change.added) {
    last = def_.makeNode(n, last);
    setTargets(last, n);
    added_.insert(n.id.value);
  }
  for (const LinkState &l : change.links) {
    def_.attachLink(
        l, *def_.byId_.lookup_ptr(l.from.value), *def_.byId_.lookup_ptr(l.to.value));
  }
  def_.dropCaches();
  if (!added_.count(change.node.id.value)) {
    replaced_.insert(change.node.id.value);
  }
  return Status();
}

Status GraphUpgrade::setInterfaceDefault(int64_t id, const PropValue &value)
{
  SocketSide side = SocketSide::Output;
  InterfaceSocket *s = def_.findInterface(id, &side);
  if (!s || side != SocketSide::Input) {
    return Status::error(StatusCode::NotFound,
                         ("no interface input #" + std::to_string(id)).c_str());
  }
  if (value.holdsPointer()) {
    return Status::error(StatusCode::Unsupported, "a default can't hold a pointer");
  }
  s->defaultValue = value;
  defaults_.insert(id);
  return Status();
}

void GraphUpgrade::warn(NodeId node, std::string_view text)
{
  def_.upgradeReport_.notes.append(
      GraphUpgradeNote{GraphUpgradeNote::Kind::Warning, node, lsString(text)});
}

void GraphUpgrade::fail(NodeId node, std::string_view text)
{
  def_.upgradeReport_.notes.append(
      GraphUpgradeNote{GraphUpgradeNote::Kind::Failed, node, lsString(text)});
}

} // namespace coredcc
