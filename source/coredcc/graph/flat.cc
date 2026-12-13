/*
 * flattenGraph. It walks the def as the evaluator does (graph/evaluator.cc: `walk`,
 * `follow`, `feed`, `computeInput`; graph/frame.cc: `child`, `checkGroup`,
 * `setReplaced`), over the same GraphTopology, with no values but constants: each rule
 * here has its twin there, and test_graph_flat_random holds the two together.
 */
#include "coredcc/graph/flat.h"

#include "coredcc/graph/evaluator.h"
#include "coredcc/graph/kind.h"
#include "coredcc/graph/socket_type.h"
#include "coredcc/graph/topology.h"
#include "coredcc/lib/library.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace coredcc {

using litestl::util::string;
using litestl::util::Vector;

int FlatGraph::find(const NodePath &at) const
{
  for (int i = 0; i < int(nodes.size()); i++) {
    if (nodes[i].at == at) {
      return i;
    }
  }
  return -1;
}

namespace {

struct Vertex {
  int frame = -1;
  int index = 0;
  bool kernel = false;
  bool valid() const
  {
    return frame >= 0;
  }
  bool operator==(const Vertex &) const = default;
};

/* What reaches an input vertex, as computeInput finds it. */
struct Reached {
  enum class Kind : uint8_t { Kernel, Constant, Interface, Error };
  Kind kind = Kind::Error;
  Vertex from;
  int output = 0;
  Vector<const SocketType *, 2> chain;
  GraphValue value;
  FlatInput::From source = FlatInput::From::None;
  NodePath origin;
  int64_t interfaceId = 0;
  int interfaceIndex = -1;
  int error = -1;
};

struct WalkState {
  int number = 0;
  int low = 0;
  bool visited = false;
  bool onStack = false;
};

struct InputState {
  WalkState walk;
  /* What follow found: the vertex that feeds it, or a group's error. */
  Vertex source;
  int sourceOutput = 0;
  bool replaced = false;
  int error = -1;
  Reached reached;
};

struct KernelState {
  WalkState walk;
  int view = -1;
  bool linksChecked = false;
};

struct Replacing {
  const InteriorKey *key = nullptr;
  int depth = 0;
  Vertex by;
};

struct Frame {
  const GraphDef *def = nullptr;
  std::shared_ptr<const GraphTopology> topo;
  int parent = -1;
  int groupIndex = -1;
  int depth = 0;
  /* litestl's Vector: a debug std::vector allocates even empty, and there may be 262,144
   * frames. */
  Vector<NodeId, 2> groups;
  Vector<InputState, 1> inputs;
  Vector<KernelState, 1> kernels;
  /* By index in topo->groups: -2 until asked, -1 for an error, else the frame. */
  Vector<int, 2> children;
  Vector<int, 2> childErrors;
  Vector<Replacing, 1> replacing;
  Vector<std::pair<int, Vertex>, 1> replaced;

  const Vertex *replacedBy(int input) const
  {
    for (const auto &r : replaced) {
      if (r.first == input) {
        return &r.second;
      }
    }
    return nullptr;
  }
  NodePath pathOf(NodeId node) const
  {
    NodePath p;
    p.groups = groups;
    p.node = node;
    return p;
  }
};

class Flattener {
public:
  Flattener(const GraphDef &root, int maxFrames)
      : root_(root), rt_(root.runtime()), types_(rt_.ext<SocketTypeRegistry>()),
        maxFrames_(maxFrames)
  {
  }

  Result<FlatGraph> run(std::span<const NodeId> roots)
  {
    newFrame(root_, -1, -1);
    Vector<Vertex> starts;
    for (NodeId id : roots) {
      const int at = frames_[0]->topo->find(id);
      if (at < 0) {
        return Status::error(StatusCode::InvalidArgument,
                             ("flattenGraph: node " + std::to_string(id.value) +
                              " isn't a node of the graph")
                                 .c_str());
      }
      const NodeRole role = frames_[0]->topo->nodes[at].role;
      if (role == NodeRole::Group || role == NodeRole::Input) {
        return Status::error(StatusCode::InvalidArgument,
                             ("flattenGraph: node " + std::to_string(id.value) +
                              " is a group or input node, which can't be a root")
                                 .c_str());
      }
      starts.append(Vertex{0, at, true});
    }
    out_.kind = root_.kind();
    out_.nodeTypes = rt_.ext<NodeTypeRegistry>().stamp();
    out_.socketTypes = types_.stamp();
    out_.kinds = rt_.ext<GraphKindRegistry>().stamp();
    out_.runtime = &rt_;
    out_.maxFrames = maxFrames_;
    for (int i = 0; i < int(starts.size()) && !overBudget_; i++) {
      walk(starts[i]);
      out_.roots.append(frames_[0]->kernels[starts[i].index].view);
    }
    out_.groups = int(frames_.size()) - 1;
    /* After the walk: resolving references may renormalize ids, which moves it. */
    out_.epoch = root_.library() ? root_.library()->epoch() : 0;
    if (overBudget_) { /* Evaluator::endCall: the whole call fails */
      out_.nodes.clear();
      out_.roots.clear();
      out_.errors.clear();
      out_.warnings.clear();
      addError(FlatError::Kind::TooManyGroups,
               Status::error(StatusCode::OutOfRange,
                             ("the graph needs more than " + std::to_string(maxFrames_) +
                              " groups, at node " + overBudgetAt_.toString())
                                 .c_str()),
               overBudgetAt_,
               "");
    }
    return std::move(out_);
  }

private:
  /* ---- frames (frame.cc) ---- */

  int newFrame(const GraphDef &def, int parent, int groupIndex)
  {
    auto f = std::make_unique<Frame>();
    f->def = &def;
    f->topo = def.topology();
    f->parent = parent;
    f->groupIndex = groupIndex;
    if (parent >= 0) {
      const Frame &p = *frames_[parent];
      f->depth = p.depth + 1;
      f->groups = p.groups;
      f->groups.append(p.topo->nodes[groupIndex].id);
    }
    f->inputs.resize(size_t(f->topo->inputs.size()));
    f->kernels.resize(size_t(f->topo->nodes.size()));
    for (int i = 0; i < int(f->topo->groups.size()); i++) {
      f->children.append(-2);
      f->childErrors.append(-1);
    }
    addSource(def);
    if (consulted_.insert(def.serial()).second) {
      addConsulted(def, *f->topo);
    }
    frames_.push_back(std::move(f));
    return int(frames_.size()) - 1;
  }

  void addSource(const GraphDef &def)
  {
    if (sourced_.insert(def.serial()).second) {
      out_.sources.append(FlatSource{def.self(), def.serial(), def.contentVersion()});
    }
  }

  /* The topology of `def` took its group nodes' sockets from their defs, and found
   * interior keys in them and in theirs; a def that is never expanded (a group that
   * nothing reads) still decides whether a link works. So current() compares them too. */
  void addConsulted(const GraphDef &def, const GraphTopology &topo)
  {
    for (const GraphTopology::Group &g : topo.groups) {
      const GraphDef *target = def.groupTarget(*g.node);
      if (!target) {
        continue; /* not Live: a change of that moves the Library's epoch */
      }
      addSource(*target);
      for (const GraphTopology::Interior &i : g.interior) {
        const GraphDef *d = target;
        for (int k = 0; d && k < int(i.key.groups.size()); k++) {
          const GraphNode *n = d->node(i.key.groups[k]);
          d = n ? d->groupTarget(*n) : nullptr;
          if (d) {
            addSource(*d);
          }
        }
      }
    }
  }

  int addError(FlatError::Kind kind, Status status, NodePath at, std::string_view socket)
  {
    FlatError e;
    e.kind = kind;
    e.status = std::move(status);
    e.at = std::move(at);
    e.socket = std::string(socket).c_str();
    out_.errors.append(std::move(e));
    return int(out_.errors.size()) - 1;
  }

  void warn(FlatWarning::Kind kind,
            int frame,
            NodeId node,
            std::string_view socket,
            const std::string &text)
  {
    if (!warned_.insert({int(kind), frame, node.value, std::string(socket)}).second) {
      return;
    }
    FlatWarning w;
    w.kind = kind;
    w.at = frames_[frame]->pathOf(node);
    w.socket = std::string(socket).c_str();
    w.text = text.c_str();
    out_.warnings.append(std::move(w));
  }

  /* The messages are the evaluator's; test_graph_flat_random compares them. */
  Status checkGroup(int fi,
                    const GraphNode &node,
                    const GraphDef *def,
                    FlatError::Kind &kind) const
  {
    kind = FlatError::Kind::GroupMissing;
    if (!def) {
      return Status::error(StatusCode::NotFound,
                           node.group().isNull() ? "the group has no graph"
                                                 : "the group's graph isn't there");
    }
    kind = FlatError::Kind::GroupKind;
    if (def->kind() != root_.kind()) {
      if (root_.kind().size() == 0) {
        return rt_.ext<GraphKindRegistry>().notEvaluated(def->kind().c_str());
      }
      return Status::error(StatusCode::FailedPrecondition,
                           ("the group's graph is of kind '" +
                            std::string(def->kind().c_str()) + "', not '" +
                            root_.kind().c_str() + "'")
                               .c_str());
    }
    kind = FlatError::Kind::GroupRecursive;
    for (int a = fi; a >= 0; a = frames_[a]->parent) {
      if (frames_[a]->def == def) {
        return Status::error(StatusCode::FailedPrecondition, "the graph contains itself");
      }
    }
    kind = FlatError::Kind::GroupTooDeep;
    if (frames_[fi]->depth + 1 > graph::Evaluator::kMaxGraphDepth) {
      return Status::error(StatusCode::OutOfRange,
                           ("graphs are nested deeper than " +
                            std::to_string(graph::Evaluator::kMaxGraphDepth))
                               .c_str());
    }
    return Status();
  }

  /* The frame of group `group` of frame `fi`, or -1 with `error` set, or -1 over the
   * budget (frame.cc's `child`: the root's frame doesn't count). */
  int child(int fi, int group, int &error)
  {
    if (frames_[fi]->children[group] != -2) {
      error = frames_[fi]->childErrors[group];
      return frames_[fi]->children[group];
    }
    const GraphTopology::Group &g = frames_[fi]->topo->groups[group];
    const GraphDef *def = frames_[fi]->def->groupTarget(*g.node);
    FlatError::Kind kind;
    Status status = checkGroup(fi, *g.node, def, kind);
    if (!status.ok()) {
      error = addError(kind, std::move(status), frames_[fi]->pathOf(g.node->id()), "");
      frames_[fi]->children[group] = -1;
      frames_[fi]->childErrors[group] = error;
      return -1;
    }
    if (int(frames_.size()) - 1 >= maxFrames_) {
      overBudget_ = true;
      overBudgetAt_ = frames_[fi]->pathOf(g.node->id());
      error = -1;
      return -1;
    }
    const int c = newFrame(*def, fi, g.index);
    frames_[fi]->children[group] = c;
    setReplaced(fi, group, c);
    return c;
  }

  void setReplaced(int fi, int group, int ci)
  {
    const Frame &f = *frames_[fi];
    Frame &c = *frames_[ci];
    const GraphTopology::Group &g = f.topo->groups[group];
    auto add = [&](const InteriorKey &key, int depth, const Vertex &by) {
      if (depth < int(key.groups.size())) {
        c.replacing.append(Replacing{&key, depth, by});
        return;
      }
      const int at = c.topo->find(key.node);
      const int input =
          at >= 0 ? c.topo->inputIndex(c.topo->nodes[at], key.key.c_str()) : -1;
      if (input < 0) {
        warn(FlatWarning::Kind::InteriorKeyNamesNothing,
             fi,
             g.node->id(),
             key.toString(),
             "an interior input names no input; it replaces nothing");
        return;
      }
      const int index = c.topo->nodes[at].inBegin + input;
      for (auto &r : c.replaced) {
        if (r.first == index) {
          r.second = by;
          return;
        }
      }
      c.replaced.append({index, by});
    };
    for (const GraphTopology::Interior &i : g.interior) {
      if (i.side == SocketSide::Input && i.index >= 0) {
        add(i.key, 0, Vertex{fi, f.topo->nodes[g.index].inBegin + i.index, false});
      }
    }
    /* After the group's own, so that the outermost counts. */
    for (const Replacing &r : f.replacing) {
      if (r.key->groups[r.depth] == g.node->id()) {
        add(*r.key, r.depth + 1, r.by);
      }
    }
  }

  /* Links into the node that name a socket that isn't there. */
  void checkLinks(int fi, int node)
  {
    Frame &f = *frames_[fi];
    if (f.kernels[node].linksChecked) {
      return;
    }
    f.kernels[node].linksChecked = true;
    const GraphTopology &t = *f.topo;
    const GraphTopology::Node &n = t.nodes[node];
    std::vector<std::pair<std::string, std::string>> found;
    for (const GraphLink *l : n.node->linksIn()) {
      const int to = t.inputIndex(n, l->toKey.c_str());
      const int from = t.find(l->from->id());
      const int out = from >= 0 ? t.outputIndex(t.nodes[from], l->fromKey.c_str()) : -1;
      if (to < 0 || out < 0) {
        found.push_back({l->toKey.c_str(),
                         "a link from " + std::to_string(l->from->id().value) + "." +
                             l->fromKey.c_str() + " names a socket that isn't there" +
                             (to < 0 ? " (the input)" : " (the output)")});
      }
    }
    /* Links are in no order; a node has one link into a key. */
    std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b) {
      return a.first < b.first;
    });
    for (const auto &[key, text] : found) {
      warn(FlatWarning::Kind::MissingSocket, fi, n.id, key, text);
    }
  }

  /* ---- the walk (evaluator.cc) ---- */

  struct Feed {
    Vertex vertex;
    int output = 0;
    int error = -1;
  };

  Feed feed(int fi, int node, int output)
  {
    const GraphTopology::Node &n = frames_[fi]->topo->nodes[node];
    Feed out;
    switch (n.role) {
    case NodeRole::Kernel:
    case NodeRole::Foreach:
      out.vertex = Vertex{fi, node, true};
      out.output = output;
      break;
    case NodeRole::Input:
      if (frames_[fi]->parent >= 0) {
        const Frame &p = *frames_[frames_[fi]->parent];
        out.vertex = Vertex{frames_[fi]->parent,
                            p.topo->nodes[frames_[fi]->groupIndex].inBegin + output};
      }
      break;
    case NodeRole::Group: {
      int c = child(fi, n.group, out.error);
      if (c < 0) {
        break;
      }
      if (output < n.interfaceOuts) {
        const GraphTopology &ct = *frames_[c]->topo;
        if (ct.outputNode >= 0) {
          out.vertex = Vertex{c, ct.nodes[ct.outputNode].inBegin + output, false};
        } else {
          warn(FlatWarning::Kind::NoOutputNode,
               fi,
               n.id,
               frames_[fi]->topo->outputs[n.outBegin + output].key.c_str(),
               "the group's graph has no output node: the output type's default");
        }
        break;
      }
      const InteriorKey &key =
          frames_[fi]->topo->groups[n.group].interiorOutput(n, output).key;
      auto nothing = [&]() {
        warn(FlatWarning::Kind::InteriorKeyNamesNothing,
             fi,
             n.id,
             key.toString(),
             "an interior output names nothing: the output type's default");
        return out;
      };
      for (NodeId id : key.groups) {
        const int at = frames_[c]->topo->find(id);
        if (at < 0 || frames_[c]->topo->nodes[at].group < 0) {
          return nothing();
        }
        c = child(c, frames_[c]->topo->nodes[at].group, out.error);
        if (c < 0) {
          return out;
        }
      }
      const GraphTopology &ct = *frames_[c]->topo;
      const int at = ct.find(key.node);
      const int o = at >= 0 ? ct.outputIndex(ct.nodes[at], key.key.c_str()) : -1;
      return o >= 0 ? feed(c, at, o) : nothing();
    }
    case NodeRole::Output:
      break; /* it has no outputs */
    }
    return out;
  }

  /* The vertex an input waits for, if any. */
  std::optional<Vertex> follow(const Vertex &v)
  {
    Frame &f = *frames_[v.frame];
    const GraphTopology::Input &in = f.topo->inputs[v.index];
    checkLinks(v.frame, in.node);
    InputState &s = f.inputs[v.index];
    const Vertex *by = f.replacedBy(v.index);
    s.replaced = by != nullptr;
    if (by) {
      s.source = *by;
    } else if (in.fromNode >= 0) {
      const Feed source = feed(v.frame, in.fromNode, in.fromOutput);
      s.source = source.vertex;
      s.sourceOutput = source.output;
      s.error = source.error;
    }
    return s.source.valid() ? std::optional<Vertex>(s.source) : std::nullopt;
  }

  WalkState &walkState(const Vertex &v)
  {
    Frame &f = *frames_[v.frame];
    return v.kernel ? f.kernels[v.index].walk : f.inputs[v.index].walk;
  }

  void enter(const Vertex &v)
  {
    WalkState &w = walkState(v);
    w.visited = true;
    w.number = w.low = numbers_++;
    w.onStack = true;
    stack_.push_back({v, 0});
    component_.push_back(v);
  }

  /* Tarjan's algorithm on an explicit stack, as Evaluator::walk. */
  void walk(const Vertex &root)
  {
    if (walkState(root).visited) {
      return;
    }
    enter(root);
    while (!stack_.empty()) {
      const Vertex v = stack_.back().first;
      int &next = stack_.back().second;
      std::optional<Vertex> to;
      if (v.kernel) {
        const GraphTopology::Node &n = frames_[v.frame]->topo->nodes[v.index];
        if (n.type && next < n.inCount) {
          to = Vertex{v.frame, n.inBegin + next++, false};
        }
      } else if (next == 0) {
        next = 1;
        to = follow(v);
        if (overBudget_) {
          stack_.clear();
          component_.clear();
          return;
        }
      }
      if (to) {
        const WalkState &w = walkState(*to);
        if (!w.visited) {
          enter(*to);
        } else if (w.onStack) {
          WalkState &mine = walkState(v);
          mine.low = std::min(mine.low, w.number);
        }
        continue;
      }
      const WalkState w = walkState(v);
      stack_.pop_back();
      if (!stack_.empty()) {
        WalkState &above = walkState(stack_.back().first);
        above.low = std::min(above.low, w.low);
      }
      if (w.low != w.number) {
        continue;
      }
      int first = int(component_.size()) - 1;
      while (!(component_[size_t(first)] == v)) {
        first--;
      }
      /* A group's input can lead to itself directly, through an interior output. */
      const bool self = !v.kernel && frames_[v.frame]->inputs[v.index].source == v;
      if (first == int(component_.size()) - 1 && !self) {
        component_.pop_back();
        walkState(v).onStack = false;
        v.kernel ? addNode(v, -1) : resolve(v);
        continue;
      }
      std::vector<Vertex> members(component_.begin() + first, component_.end());
      component_.resize(size_t(first));
      for (const Vertex &m : members) {
        walkState(m).onStack = false;
      }
      failCycle(members);
    }
  }

  void failCycle(const std::vector<Vertex> &members)
  {
    std::vector<std::pair<NodePath, std::string>> list;
    for (const Vertex &v : members) {
      if (!v.kernel) {
        const Frame &f = *frames_[v.frame];
        const GraphTopology::Input &in = f.topo->inputs[v.index];
        list.push_back({f.pathOf(f.topo->nodes[in.node].id), in.key.c_str()});
      }
    }
    /* `at` is the first the walk met; the text lists them as the evaluator does. */
    const auto first = list[0];
    std::sort(list.begin(), list.end(), [](const auto &a, const auto &b) {
      return a.first < b.first || (a.first == b.first && a.second < b.second);
    });
    std::string text = "a cycle through ";
    for (size_t i = 0; i < list.size() && i < 8; i++) {
      text += (i ? ", " : "") + list[i].first.toString() + "." + list[i].second;
    }
    if (list.size() > 8) {
      text += " and " + std::to_string(list.size() - 8) + " more";
    }
    const int error =
        addError(FlatError::Kind::Cycle,
                 Status::error(StatusCode::FailedPrecondition, text.c_str()),
                 first.first,
                 first.second);
    for (const Vertex &v : members) {
      if (!v.kernel) {
        Reached &r = frames_[v.frame]->inputs[v.index].reached;
        r = Reached();
        r.error = error;
      }
    }
    for (const Vertex &v : members) {
      if (v.kernel) {
        addNode(v, error);
      }
    }
  }

  /* ---- inputs (evaluator.cc, computeInput) ---- */

  void unlinked(const Frame &f, int input, Reached &r) const
  {
    const GraphTopology::Input &in = f.topo->inputs[input];
    const GraphTopology::Node &n = f.topo->nodes[in.node];
    const int index = input - n.inBegin;
    r.kind = Reached::Kind::Constant;
    r.origin = f.pathOf(n.id);
    if (const NodeValue *lit = n.node->literal(in.key.c_str(), *in.type)) {
      r.source = FlatInput::From::Literal;
      r.value = GraphValue::fromProp(lit->value).value();
      return;
    }
    if (n.role == NodeRole::Kernel && n.type) {
      r.source = FlatInput::From::NodeDefault;
      r.value = n.type->inputs[index].defaultValue;
      return;
    }
    if (hasGroup(n.role)) {
      const GraphDef *def = f.def->groupTarget(*n.node);
      const int at = n.role == NodeRole::Foreach ? index - 1 : index;
      if (def && at >= 0) {
        if (const InterfaceSocket *s =
                usableInterfaceDefault(*def, at, *in.type, r.value))
        {
          r.source = FlatInput::From::InterfaceDefault;
          r.interfaceId = s->id;
          return;
        }
      }
    }
    r.origin = NodePath();
    r.source = FlatInput::From::TypeDefault;
    r.value = in.type->defaultValue;
  }

  void resolve(const Vertex &v)
  {
    Frame &f = *frames_[v.frame];
    const GraphTopology &t = *f.topo;
    const GraphTopology::Input &in = t.inputs[v.index];
    InputState &s = f.inputs[v.index];
    Reached &r = s.reached;
    const NodeId node = t.nodes[in.node].id;
    auto fail = [&](FlatError::Kind kind, Status status) {
      r = Reached();
      r.error = addError(kind, std::move(status), f.pathOf(node), in.key.c_str());
    };
    if (s.error >= 0) {
      r = Reached();
      r.error = s.error; /* the group it comes from */
      return;
    }
    /* The value at the other end of the link, and the types it crossed. */
    const SocketType *type = in.type; /* a replacing input has it too */
    if (in.fromNode >= 0 && !s.replaced) {
      type = t.outputs[t.nodes[in.fromNode].outBegin + in.fromOutput].type;
    }
    if (s.source.valid() && s.source.kernel) {
      r = Reached();
      r.kind = Reached::Kind::Kernel;
      r.from = s.source;
      r.output = s.sourceOutput;
      r.chain.append(type);
    } else if (s.source.valid()) {
      r = frames_[s.source.frame]->inputs[s.source.index].reached;
      if (r.kind == Reached::Kind::Error) {
        return;
      }
    } else {
      if (!type) {
        return fail(FlatError::Kind::UnknownType, graph::unknownType());
      }
      r = Reached();
      const bool inner = in.fromNode >= 0 && t.nodes[in.fromNode].role == NodeRole::Input;
      if (in.fromNode < 0) {
        unlinked(f, v.index, r);
      } else if (inner) {
        r.kind = Reached::Kind::Interface;
        r.interfaceIndex = in.fromOutput;
        r.interfaceId = root_.interfaceSockets(SocketSide::Input)[in.fromOutput].id;
        if (usableInterfaceDefault(root_, in.fromOutput, *type, r.value)) {
          r.source = FlatInput::From::InterfaceDefault;
        } else {
          r.source = FlatInput::From::TypeDefault;
          r.value = type->defaultValue;
        }
      } else {
        r.kind = Reached::Kind::Constant;
        r.source = FlatInput::From::TypeDefault;
        r.value = type->defaultValue;
      }
      r.chain.append(type);
    }
    if (!type || !in.type) {
      if (r.kind != Reached::Kind::Kernel) {
        return fail(FlatError::Kind::UnknownType, graph::unknownType());
      }
      /* The node it reads may fail first: the evaluator looks at that before. */
      warn(FlatWarning::Kind::NoConversion,
           v.frame,
           node,
           in.key.c_str(),
           "a socket's type on the way isn't registered");
    }
    if (type == in.type) {
      return;
    }
    r.chain.append(in.type);
    if (r.kind == Reached::Kind::Constant) {
      GraphValue converted;
      Status status = types_.convert(*type, *in.type, r.value, converted);
      if (!status.ok()) {
        return fail(FlatError::Kind::Conversion, std::move(status));
      }
      r.value = std::move(converted);
    } else if (type && in.type && !types_.canConvert(*type, *in.type)) {
      warn(FlatWarning::Kind::NoConversion,
           v.frame,
           node,
           in.key.c_str(),
           "no conversion from " + std::string(type->name.c_str()) + " to " +
               in.type->name.c_str());
    }
  }

  /* ---- nodes ---- */

  FlatInput toInput(const Reached &r, const SocketType *type) const
  {
    FlatInput in;
    in.chain = r.chain;
    for (int i = 0; i + 1 < int(r.chain.size()); i++) {
      const SocketType *a = r.chain[i], *b = r.chain[i + 1];
      in.luminance = in.luminance || (a && b && a->subtype == PropSubtype::Color &&
                                      (b->valueType == GraphValue::Type::Float ||
                                       b->valueType == GraphValue::Type::Int));
    }
    switch (r.kind) {
    case Reached::Kind::Kernel:
      in.state = FlatInput::State::Linked;
      in.node = frames_[r.from.frame]->kernels[r.from.index].view;
      in.output = r.output;
      break;
    case Reached::Kind::Constant:
      in.state = type && !type->hasLiteral() ? FlatInput::State::Nothing
                                             : FlatInput::State::Value;
      break;
    case Reached::Kind::Interface:
      in.state = FlatInput::State::RootInterface;
      in.interfaceIndex = r.interfaceIndex;
      break;
    case Reached::Kind::Error:
      in.state = FlatInput::State::Error;
      in.error = r.error;
      in.chain.clear();
      return in;
    }
    if (r.kind != Reached::Kind::Kernel) {
      in.value = r.value;
      in.from = r.source;
      in.origin = r.origin;
      in.interfaceId = r.interfaceId;
    }
    return in;
  }

  void addParams(const Frame &f, const GraphNode &g, FlatNode &out) const
  {
    const Library *lib = f.def->library();
    auto pointer = [&](const char *name, BlockId target) {
      FlatParam p;
      p.name = name;
      p.pointer = true;
      p.structural = false;
      p.target = target;
      p.isSet = !target.isNull();
      if (lib && p.isSet) {
        if (const Datablock *b = lib->get(lib->find(target))) {
          p.targetType = b->type();
        }
      }
      out.params.append(std::move(p));
    };
    if (!g.type()) {
      for (const NodeValue &v : g.params()) {
        FlatParam p;
        p.name = v.name;
        p.value = v.value;
        p.isSet = true;
        out.params.append(std::move(p));
      }
      for (const NodeBlockRef &r : g.blockRefs()) {
        pointer(r.name.c_str(), r.cell.target);
      }
      std::sort(out.params.begin(), out.params.end(), [](const auto &a, const auto &b) {
        return strcmp(a.name.c_str(), b.name.c_str()) < 0;
      });
      return;
    }
    for (const NodeParamDef &d : g.type()->params) {
      const char *name = d.def.apiName().c_str();
      if (d.def.kind() == PropKind::Pointer) {
        pointer(name, g.blockTarget(name));
        continue;
      }
      FlatParam p;
      p.name = name;
      p.value = f.def->paramValue(g, name);
      p.isSet = g.param(name) != nullptr;
      p.structural = !d.value;
      out.params.append(std::move(p));
    }
  }

  void addNode(const Vertex &v, int cycle)
  {
    const Frame &f = *frames_[v.frame];
    const GraphTopology &t = *f.topo;
    const GraphTopology::Node &n = t.nodes[v.index];
    const GraphNode &g = *n.node;
    checkLinks(v.frame, v.index);
    FlatNode out;
    out.at = f.pathOf(n.id);
    out.typeName = g.typeName();
    out.typeVersion = g.typeVersion();
    out.type = n.type;
    out.role = n.role;
    out.unknownType = !n.type;
    out.otherKind = n.type && !n.type->belongsTo(root_.kind().c_str());
    out.cycle = cycle;
    const SocketInfos &ins = f.def->sockets(g, SocketSide::Input);
    const SocketInfos &outs = f.def->sockets(g, SocketSide::Output);
    for (int i = 0; i < n.inCount; i++) {
      const GraphTopology::Input &in = t.inputs[n.inBegin + i];
      FlatInput fi;
      if (n.type) {
        fi = toInput(f.inputs[n.inBegin + i].reached, in.type);
      } else {
        fi.state = FlatInput::State::NotFollowed;
      }
      fi.key = in.key;
      fi.typeName = i < int(ins.size()) ? ins[i].typeName : string();
      fi.type = in.type;
      out.inputs.append(std::move(fi));
    }
    for (int i = 0; i < n.outCount; i++) {
      const GraphTopology::Output &o = t.outputs[n.outBegin + i];
      out.outputs.append(
          FlatOutput{o.key, i < int(outs.size()) ? outs[i].typeName : string(), o.type});
    }
    addParams(f, g, out);
    if (n.role == NodeRole::Foreach) {
      addError(
          FlatError::Kind::Foreach,
          Status::error(StatusCode::Unsupported,
                        "a foreach node can't be flattened: its graph runs per element"),
          out.at,
          "");
    }
    frames_[v.frame]->kernels[v.index].view = int(out_.nodes.size());
    out_.nodes.append(std::move(out));
  }

  const GraphDef &root_;
  Runtime &rt_;
  const SocketTypeRegistry &types_;
  FlatGraph out_;
  std::vector<std::unique_ptr<Frame>> frames_;
  std::set<std::tuple<int, int, int64_t, std::string>> warned_;
  std::set<uint64_t> sourced_, consulted_;
  std::vector<std::pair<Vertex, int>> stack_;
  std::vector<Vertex> component_;
  int numbers_ = 0;
  int maxFrames_;
  bool overBudget_ = false;
  NodePath overBudgetAt_;
};

} // namespace

Result<FlatGraph>
flattenGraph(const GraphDef &def, std::span<const NodeId> roots, int maxFrames)
{
  Flattener f(def, maxFrames);
  return f.run(roots);
}

} // namespace coredcc
