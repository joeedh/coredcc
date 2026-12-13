/*
 * flattenGraph against the evaluator. The random worlds of test_graph_random
 * (random_world.h, random_edits.h), with interior links, links to missing sockets,
 * pass-through groups and groups without an output node added, are flattened from every
 * node of a def; an interpreter over the view, which runs the same kernels and converts
 * along each chain, must give what a GraphInstance gives at every socket of every node of
 * the view.
 */
#include "random_edits.h"

#include "coredcc/graph/evaluator.h"
#include "coredcc/graph/flat.h"
#include "coredcc/graph/interior.h"
#include "coredcc/graph/ops.h"

#include <algorithm>

test_init;

using namespace random_graph;

namespace {

/* ---- the interpreter over the view ---- */

/* What useBlock gives a kernel: the Library's handle, and its data. */
class Blocks final : public ExecBlocks {
public:
  explicit Blocks(Library &lib) : lib_(lib)
  {
  }
  BlockUse useBlock(BlockId id, ChangeAspects) override
  {
    const BlockHandle h = lib_.find(id);
    return BlockUse{h, lib_.data(h)};
  }
  IfaceRef queryBlock(BlockHandle, InterfaceId) override
  {
    return IfaceRef();
  }

private:
  Library &lib_;
};

/* A value, or why there is none: the status, and the node and input it names when the
 * view knows them (`where`). */
struct Got {
  bool failed = false;
  StatusCode code = StatusCode::Ok;
  std::string message;
  bool where = false;
  /* A cycle's: the evaluator's origin is the first in the message. */
  bool cycle = false;
  NodePath origin;
  std::string socket;
  GraphValue value;

  static Got
  error(const Status &s, bool where, NodePath origin = {}, std::string socket = "")
  {
    Got g;
    g.failed = true;
    g.code = s.code();
    g.message = s.message();
    g.where = where;
    g.origin = std::move(origin);
    g.socket = std::move(socket);
    return g;
  }
};

class Interpreter {
public:
  Interpreter(World &w, const FlatGraph &flat)
      : w_(w), flat_(flat), done_(flat.nodes.size())
  {
  }

  struct Node {
    Got error; /* `failed` if it fails */
    litestl::util::Vector<GraphValue> outputs;
  };

  /* Steps converted, for the totals. */
  uint64_t steps = 0;

  const Node &node(int i)
  {
    if (done_[size_t(i)]) {
      return nodes_[i];
    }
    Node out = run(flat_.nodes[i]);
    nodes_[i] = std::move(out);
    done_[size_t(i)] = true;
    return nodes_[i];
  }

  Got input(const FlatInput &in)
  {
    Got g;
    switch (in.state) {
    case FlatInput::State::Linked: {
      const Node &from = node(in.node);
      if (from.error.failed) {
        return from.error;
      }
      g.value = from.outputs[in.output];
      return along(in, g);
    }
    case FlatInput::State::RootInterface:
      g.value = in.value;
      return along(in, g);
    case FlatInput::State::Value:
    case FlatInput::State::Nothing:
      g.value = in.value;
      return g;
    case FlatInput::State::Error:
      return fromView(flat_.errors[in.error]);
    case FlatInput::State::NotFollowed:
      break;
    }
    return Got::error(Status::error(StatusCode::Internal, "not followed"), false);
  }

private:
  /* A cycle's `at` is the walk's first input on it; the evaluator's origin is the first
   * by path, which the message names first. */
  Got fromView(const FlatError &e)
  {
    const bool cycle = e.kind == FlatError::Kind::Cycle;
    Got g = Got::error(e.status, !cycle, e.at, e.socket.c_str());
    g.cycle = cycle;
    return g;
  }

  /* Each step of the chain in turn. Which hop fails, the view doesn't say. */
  Got along(const FlatInput &in, Got g)
  {
    for (int i = 0; i < int(in.chain.size()); i++) {
      if (!in.chain[i]) {
        return Got::error(graph::unknownType(), false);
      }
    }
    for (int i = 0; i + 1 < int(in.chain.size()); i++) {
      GraphValue out;
      const Status s = w_.rt.ext<SocketTypeRegistry>().convert(
          *in.chain[i], *in.chain[i + 1], g.value, out);
      steps++;
      if (!s.ok()) {
        return Got::error(s, false);
      }
      g.value = std::move(out);
    }
    return g;
  }

  Node run(const FlatNode &n)
  {
    Node out;
    auto fail = [&out](Got g) {
      out.error = std::move(g);
      return out;
    };
    if (n.cycle >= 0) {
      return fail(fromView(flat_.errors[n.cycle]));
    }
    if (n.unknownType) {
      return fail(Got::error(
          w_.rt.ext<NodeTypeRegistry>().unknown(n.typeName.c_str()), true, n.at));
    }
    std::vector<Got> got;
    for (const FlatInput &in : n.inputs) {
      got.push_back(input(in));
      if (got.back().failed) {
        return fail(got.back());
      }
    }
    if (n.role != NodeRole::Kernel || !n.type->kernel) {
      return fail(
          Got::error(Status::error(StatusCode::FailedPrecondition,
                                   ("node type '" + std::string(n.typeName.c_str()) +
                                    "' is of kind '" + n.type->kind.c_str() +
                                    "', which is compiled, not evaluated")
                                       .c_str()),
                     true,
                     n.at));
    }
    litestl::util::Vector<NodeExecContext::Input> inputs;
    for (size_t i = 0; i < got.size(); i++) {
      inputs.append(NodeExecContext::Input{
          &got[i].value, n.inputs[int(i)].state != FlatInput::State::Value});
    }
    litestl::util::Vector<PropValue> params;
    litestl::util::Vector<BlockId> blocks;
    for (const FlatParam &p : n.params) {
      params.append(p.value);
      blocks.append(p.target);
    }
    Blocks reader(w_.lib);
    NodeExecContext::Setup setup;
    setup.rt = &w_.rt;
    setup.type = n.type;
    setup.inputs = {inputs.data(), size_t(inputs.size())};
    setup.params = {params.data(), size_t(params.size())};
    setup.paramBlocks = {blocks.data(), size_t(blocks.size())};
    setup.library = &w_.lib;
    setup.blocks = &reader;
    NodeExecContext ctx(setup);
    Status s = n.type->kernel.get().evaluate(ctx);
    if (s.ok()) {
      s = ctx.checkOutputs();
    }
    if (!s.ok()) {
      return fail(Got::error(s, true, n.at));
    }
    out.outputs = ctx.outputs();
    return out;
  }

  World &w_;
  const FlatGraph &flat_;
  std::vector<bool> done_;
  std::map<int, Node> nodes_;
};

/* ---- what the comparison met ---- */

struct Totals {
  uint64_t graphs = 0, nodes = 0, expansions = 0, sockets = 0, failures = 0, steps = 0;
  /* Failures whose node and input the view can't name: see Got::where. */
  uint64_t messageOnly = 0;
  uint64_t longChains = 0, passThroughs = 0, missingSockets = 0, noOutput = 0;
  uint64_t interior = 0, replaced = 0, cycles = 0, groupErrors = 0, unknown = 0;
  uint64_t rootInterface = 0;
};
Totals g_totals;

const GraphDef *defAt(const GraphDef &root, const NodePath &at)
{
  const GraphDef *d = &root;
  for (NodeId id : at.groups) {
    d = d->groupTarget(*d->node(id));
  }
  return d;
}

bool under(const NodePath &inner, const litestl::util::Vector<NodeId, 2> &prefix)
{
  return inner.groups.size() >= prefix.size() &&
         std::equal(prefix.begin(), prefix.end(), inner.groups.begin());
}

/* Whether a group node around the input has a link into it, by an interior key. The
 * caller counts only inputs the view resolved. */
bool replaced(const GraphDef &root, const NodePath &at, const std::string &key)
{
  for (int i = 0; i < int(at.groups.size()); i++) {
    NodePath outer;
    for (int j = 0; j < i; j++) {
      outer.groups.append(at.groups[j]);
    }
    std::string k = "@";
    for (int j = i + 1; j < int(at.groups.size()); j++) {
      k += std::to_string(at.groups[j].value) + "/";
    }
    k += std::to_string(at.node.value) + "." + key;
    if (defAt(root, outer)->node(at.groups[i])->linkInto(k)) {
      return true;
    }
  }
  return false;
}

/* What the view met, for the totals: chains, groups that pass a value through. */
void count(const GraphDef &root, const FlatGraph &flat)
{
  g_totals.graphs++;
  g_totals.nodes += uint64_t(flat.nodes.size());
  g_totals.expansions += uint64_t(flat.groups);
  for (const FlatWarning &w : flat.warnings) {
    g_totals.missingSockets += w.kind == FlatWarning::Kind::MissingSocket;
    g_totals.noOutput += w.kind == FlatWarning::Kind::NoOutputNode;
  }
  for (const FlatError &e : flat.errors) {
    g_totals.cycles += e.kind == FlatError::Kind::Cycle;
    g_totals.groupErrors += e.kind != FlatError::Kind::Cycle;
  }
  for (const FlatNode &n : flat.nodes) {
    g_totals.unknown += n.unknownType;
    const GraphDef &d = *defAt(root, n.at);
    const GraphNode &g = *d.node(n.at.node);
    for (const FlatInput &in : n.inputs) {
      g_totals.longChains += in.chain.size() >= 3;
      const bool resolved = in.state != FlatInput::State::Error &&
                            in.state != FlatInput::State::NotFollowed;
      g_totals.replaced += resolved && replaced(root, n.at, in.key.c_str());
      g_totals.rootInterface += in.state == FlatInput::State::RootInterface;
      const GraphLink *l = g.linkInto(in.key.c_str());
      if (!l || !l->from->type() || l->from->type()->role != NodeRole::Group) {
        continue;
      }
      /* Through a group, from outside it. */
      litestl::util::Vector<NodeId, 2> inside = n.at.groups;
      inside.append(l->from->id());
      /* An interior output read: the value comes from inside the group. */
      const bool inner =
          (in.state == FlatInput::State::Linked &&
           under(flat.nodes[in.node].at, inside)) ||
          (in.state == FlatInput::State::Value && under(in.origin, inside));
      g_totals.interior += isInteriorKey(l->fromKey.c_str()) && inner;
      if (in.state == FlatInput::State::Linked && !isInteriorKey(l->fromKey.c_str()) &&
          !under(flat.nodes[in.node].at, inside))
      {
        g_totals.passThroughs++;
      }
    }
  }
}

/* ---- the comparison ---- */

std::string text(const Got &g, const std::string &type)
{
  if (g.failed) {
    return std::string("error ") + statusCodeName(g.code) + " '" + g.message + "' at " +
           g.origin.toString().c_str() + "." + g.socket;
  }
  const Value v = toValue(g.value, type);
  std::string s = v.type + " " + v.text;
  for (double d : v.numbers) {
    s += " " + std::to_string(d);
  }
  return s;
}

/* `mine` from the view, `theirs` from the evaluator. */
bool same(const Got &mine, const Got &theirs, const std::string &type)
{
  const Got &a = mine, &b = theirs;
  if (a.failed || b.failed) {
    const std::string first =
        "a cycle through " + std::string(b.origin.toString().c_str()) + "." + b.socket;
    return a.failed == b.failed && a.code == b.code && a.message == b.message &&
           (!a.where || (a.origin == b.origin && a.socket == b.socket)) &&
           (!a.cycle || a.message == first || a.message.rfind(first + ",", 0) == 0);
  }
  return sameAs(toValue(a.value, type), toValue(b.value, type));
}

/* Flattens `def` from all its nodes that can be roots, and compares. */
bool compare(World &w, const Graph &g)
{
  if (!w.live(g)) {
    return true;
  }
  std::vector<NodeId> roots;
  g.def->forEachNode([&](const GraphNode &n) {
    const NodeRole role = n.type() ? n.type()->role : NodeRole::Kernel;
    if (role != NodeRole::Group && role != NodeRole::Input) {
      roots.push_back(n.id());
    }
  });
  Result<FlatGraph> flat = flattenGraph(*g.def, roots);
  test_assert(flat.ok());
  count(*g.def, *flat);
  Interpreter interp(w, *flat);
  GraphInstance inst(&w.rt, &w.lib, g.id);
  auto engine = [&](const SocketPath &p) {
    Got e;
    const Status s = inst.evaluate(p);
    if (s.ok()) {
      e.value = *inst.value(p);
    } else if (const GraphError *err = inst.error(p)) {
      e = Got::error(err->status, true, err->origin, err->socket.c_str());
    } else {
      e = Got::error(s, false);
    }
    return e;
  };
  bool good = true;
  auto check = [&](const SocketPath &p, const Got &mine, const std::string &type) {
    const Got theirs = engine(p);
    g_totals.sockets++;
    g_totals.failures += theirs.failed;
    g_totals.messageOnly += theirs.failed && mine.failed && !mine.where && !mine.cycle;
    if (!same(mine, theirs, type)) {
      printf("seed %llu, batch %d: %s %s.%s: the view gives %s, the evaluator %s\n",
             (unsigned long long)g_seed,
             g_batch,
             p.side == SocketSide::Input ? "input" : "output",
             p.node.toString().c_str(),
             p.key.c_str(),
             text(mine, type).c_str(),
             text(theirs, type).c_str());
      good = false;
    }
  };
  for (int i = 0; i < int(flat->nodes.size()) && good; i++) {
    const FlatNode &n = flat->nodes[i];
    for (const FlatInput &in : n.inputs) {
      if (in.state != FlatInput::State::NotFollowed) {
        check(SocketPath::of(n.at, in.key.c_str(), SocketSide::Input),
              interp.input(in),
              in.typeName.c_str());
      }
    }
    const Interpreter::Node &out = interp.node(i);
    for (int o = 0; o < int(n.outputs.size()); o++) {
      Got mine = out.error;
      if (!out.error.failed) {
        mine.value = out.outputs[o];
      }
      check(SocketPath::of(n.at, n.outputs[o].key.c_str()),
            mine,
            n.outputs[o].typeName.c_str());
    }
  }
  g_totals.steps += interp.steps;
  /* The roots, each where it was asked for. */
  for (size_t i = 0; i < roots.size(); i++) {
    test_assert(flat->nodes[flat->roots[int(i)]].at.node == roots[i]);
  }
  return good;
}

/* ---- edits the random worlds don't make ---- */

class Extra {
public:
  Extra(World &w, SplitMix64 &rng) : w_(w), rng_(rng)
  {
  }

  void edit()
  {
    Graph &g = w_.defs[rng_.below(kDefs)];
    if (!w_.live(g)) {
      return;
    }
    switch (rng_.below(6)) {
    case 0:
    case 1:
      return interiorLink(*g.def);
    case 2:
      return missingLink(*g.def);
    case 3:
      return passThrough(*g.def);
    case 4:
      return dropOutputNode(*g.def);
    default:
      return groupOf(*g.def);
    }
  }

private:
  const GraphNode *randomNode(const GraphDef &d)
  {
    return d.nodeCount() ? d.nodeAt(int(rng_.below(uint32_t(d.nodeCount())))) : nullptr;
  }
  bool randomKey(const GraphDef &d, const GraphNode &n, SocketSide side, std::string &out)
  {
    const auto &list = d.sockets(n, side);
    if (list.size() == 0) {
      return false;
    }
    out = list[int(rng_.below(uint32_t(list.size())))].key.c_str();
    return true;
  }
  /* An interior key of group node `n`, through up to two groups. */
  bool
  interiorKey(const GraphDef &d, const GraphNode &n, SocketSide side, std::string &out)
  {
    const GraphDef *in =
        n.type() && n.type()->role == NodeRole::Group ? d.groupTarget(n) : nullptr;
    std::string path = "@";
    for (int depth = 0; in && depth < 3; depth++) {
      const GraphNode *m = randomNode(*in);
      if (!m) {
        return false;
      }
      path += std::to_string(m->id().value);
      const GraphDef *next =
          m->type() && m->type()->role == NodeRole::Group ? in->groupTarget(*m) : nullptr;
      if (next && depth < 2 && rng_.below(2)) {
        path += "/";
        in = next;
        continue;
      }
      std::string key;
      if (!randomKey(*in, *m, side, key)) {
        return false;
      }
      out = path + "." + key;
      return true;
    }
    return false;
  }
  void insert(GraphDef &d,
              NodeId from,
              const std::string &fromKey,
              NodeId to,
              const std::string &toKey)
  {
    if (const GraphLink *old = d.node(to)->linkInto(toKey)) {
      test_assert(d.unlink(old->id).ok());
    }
    LinkState l;
    l.id = LinkId{d.newId()};
    l.from = from;
    l.fromKey = fromKey.c_str();
    l.to = to;
    l.toKey = toKey.c_str();
    test_assert(d.insertLink(l).ok());
  }
  /* From an interior output, or into an interior input; checked or not. */
  void interiorLink(GraphDef &d)
  {
    std::vector<const GraphNode *> groups;
    d.forEachNode([&](const GraphNode &n) {
      if (d.groupTarget(n)) {
        groups.push_back(&n);
      }
    });
    if (groups.empty()) {
      return;
    }
    const GraphNode *g = groups[rng_.below(uint32_t(groups.size()))];
    const bool out = rng_.below(2);
    const GraphNode *a = out ? g : randomNode(d), *b = out ? randomNode(d) : g;
    std::string from, to;
    if (out ? !interiorKey(d, *a, SocketSide::Output, from) ||
                  !randomKey(d, *b, SocketSide::Input, to)
            : !randomKey(d, *a, SocketSide::Output, from) ||
                  !interiorKey(d, *b, SocketSide::Input, to))
    {
      return;
    }
    if (rng_.below(3)) {
      d.link({a->id(), from}, {b->id(), to}).status().ignore();
    } else {
      insert(d, a->id(), from, b->id(), to);
    }
  }
  /* A link that names a socket nobody has. */
  void missingLink(GraphDef &d)
  {
    const GraphNode *a = randomNode(d), *b = randomNode(d);
    std::string from, to;
    if (!a || !b || !randomKey(d, *a, SocketSide::Output, from) ||
        !randomKey(d, *b, SocketSide::Input, to))
    {
      return;
    }
    if (rng_.below(2)) {
      from = "nothing";
    } else {
      to = rng_.below(2) ? "nothing" : "@1.nothing";
    }
    insert(d, a->id(), from, b->id(), to);
  }
  /* graph.input straight into graph.output: a group of this def passes a value through,
   * converted to the interface's types. */
  void passThrough(GraphDef &d)
  {
    NodeId in, out;
    d.forEachNode([&](const GraphNode &n) {
      const std::string t = n.typeName().c_str();
      in = t == "graph.input" ? n.id() : in;
      out = t == "graph.output" ? n.id() : out;
    });
    if (!in) {
      in = d.addNode("graph.input").value();
    }
    if (!out) {
      Result<NodeId> o = d.addNode("graph.output");
      if (!o.ok()) {
        return;
      }
      out = *o;
    }
    const auto &ins = d.interfaceSockets(SocketSide::Input);
    const auto &outs = d.interfaceSockets(SocketSide::Output);
    if (ins.size() == 0 || outs.size() == 0) {
      return;
    }
    const std::string from = ins[int(rng_.below(uint32_t(ins.size())))].key().c_str();
    const std::string to = outs[int(rng_.below(uint32_t(outs.size())))].key().c_str();
    d.link({in, from}, {out, to}).status().ignore(); /* refused without a conversion */
  }
  void dropOutputNode(GraphDef &d)
  {
    NodeId out;
    d.forEachNode([&](const GraphNode &n) {
      out = strcmp(n.typeName().c_str(), "graph.output") == 0 ? n.id() : out;
    });
    if (out && rng_.below(2)) {
      test_assert(d.removeNode(out).ok());
    }
  }
  /* A group node of another def, linked in at both ends. */
  void groupOf(GraphDef &d)
  {
    if (d.nodeCount() > 14) {
      return;
    }
    Result<NodeId> id = d.addNode("graph.group");
    test_assert(id.ok());
    d.setGroup(*id, w_.defs[rng_.below(kDefs)].id).ignore(); /* a recursion is refused */
    const GraphNode *a = randomNode(d), *b = randomNode(d);
    std::string from, to;
    if (a && randomKey(d, *a, SocketSide::Output, from) &&
        randomKey(d, *d.node(*id), SocketSide::Input, to))
    {
      d.link({a->id(), from}, {*id, to}).status().ignore();
    }
    if (b && randomKey(d, *d.node(*id), SocketSide::Output, from) &&
        randomKey(d, *b, SocketSide::Input, to))
    {
      d.link({*id, from}, {b->id(), to}).status().ignore();
    }
  }

  World &w_;
  SplitMix64 &rng_;
};

bool runWorld(uint64_t seed, int batches)
{
  g_seed = seed;
  World w(seed, false);
  SplitMix64 rng(seed);
  std::vector<Client> clients(1);
  clients[0].def = 0;
  clients[0].inst = std::make_unique<GraphInstance>(&w.rt, &w.lib, w.defs[0].id);
  clients[0].batch = std::make_unique<GraphInstance>(&w.rt, &w.lib, w.defs[0].id);
  Editor editor(w, rng, clients);
  Extra extra(w, rng);
  for (int i = 0; i < 150; i++) {
    rng.below(3) ? editor.edit() : extra.edit();
  }
  for (g_batch = 0; g_batch < batches; g_batch++) {
    for (int i = int(rng.below(5)); i >= 0; i--) {
      rng.below(3) ? editor.edit() : extra.edit();
    }
    for (int d = 0; d < 2; d++) {
      if (!compare(w, w.defs[size_t(d)])) {
        return false;
      }
    }
  }
  return true;
}

} // namespace

int main(int argc, char **argv)
{
  const int scale = coredcc_test::testScale();
  const uint64_t first = argc > 1 ? uint64_t(atoll(argv[1])) : 1;
  const int worlds = argc > 2 ? atoi(argv[2]) : 40 * scale;
  for (int i = 0; i < worlds && !retval; i++) {
    test_assert(runWorld(first + uint64_t(i), 100));
  }
  const Totals &t = g_totals;
  printf("seeds %llu to %llu: %llu graphs flattened, %llu view nodes, %llu group "
         "expansions, %llu sockets compared (%llu failed in both: status and message, "
         "and the node and input but for %llu), %llu chain steps converted\n",
         (unsigned long long)first,
         (unsigned long long)(first + uint64_t(worlds) - 1),
         (unsigned long long)t.graphs,
         (unsigned long long)t.nodes,
         (unsigned long long)t.expansions,
         (unsigned long long)t.sockets,
         (unsigned long long)t.failures,
         (unsigned long long)t.messageOnly,
         (unsigned long long)t.steps);
  printf("met: %llu chains of three or more types, %llu pass-throughs, %llu links to a "
         "missing socket, %llu outputs of a group with no output node, %llu interior "
         "outputs read, %llu inputs replaced by interior links, %llu cycles, %llu group "
         "errors, %llu unknown nodes, %llu root "
         "interface inputs\n",
         (unsigned long long)t.longChains,
         (unsigned long long)t.passThroughs,
         (unsigned long long)t.missingSockets,
         (unsigned long long)t.noOutput,
         (unsigned long long)t.interior,
         (unsigned long long)t.replaced,
         (unsigned long long)t.cycles,
         (unsigned long long)t.groupErrors,
         (unsigned long long)t.unknown,
         (unsigned long long)t.rootInterface);
  if (argc <= 2 && !retval) { /* the default run must meet each */
    test_assert(t.longChains > 0 && t.passThroughs > 0 && t.missingSockets > 0 &&
                t.noOutput > 0 && t.interior > 0 && t.replaced > 0);
  }
  return test_end();
}
