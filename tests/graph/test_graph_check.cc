/* graphCycles (graph/cycles.h), and the example of docs/embedding.md, "Checking a graph
 * without evaluating or flattening it": its functions are copied here as they are there,
 * and run on graphs with each problem. Change one with the other (graph validity plan,
 * T2). */
#include "compiled_doc.h"

#include "coredcc/base/text.h"
#include "coredcc/graph/cycles.h"
#include "coredcc/graph/topology.h"

#include <algorithm>
#include <cstring>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace flat_fixture;

test_init;

namespace {

/* ---- the example, as docs/embedding.md has it ---- */

enum class Problem { UnknownType, OtherKind, GroupMissing, GroupKind, GroupRecursive };

/* Whether `from` is `def`, or contains it through groups. */
bool contains(const GraphDef &from, const GraphDef &def)
{
  std::vector<const GraphDef *> stack{&from};
  std::unordered_set<const GraphDef *> seen{&from};
  while (!stack.empty()) {
    const GraphDef *d = stack.back();
    stack.pop_back();
    if (d == &def) {
      return true;
    }
    for (const GraphTopology::Group &g : d->topology()->groups) {
      const GraphDef *target = d->groupTarget(*g.node);
      if (target && seen.insert(target).second) {
        stack.push_back(target);
      }
    }
  }
  return false;
}

/* A node's first problem, in the order the evaluator checks them. */
std::optional<Problem> problemOf(const GraphDef &def, const GraphNode &node)
{
  const NodeType *type = node.type();
  if (!type) {
    return Problem::UnknownType;
  }
  if (!type->belongsTo(def.kind().c_str())) {
    return Problem::OtherKind; /* a foreach in a compiled def is one */
  }
  if (!hasGroup(type->role)) {
    return std::nullopt;
  }
  const GraphDef *target = def.groupTarget(node);
  if (!target) {
    return Problem::GroupMissing;
  }
  if (strcmp(target->kind().c_str(), def.kind().c_str()) != 0) {
    return Problem::GroupKind;
  }
  if (contains(*target, def)) {
    return Problem::GroupRecursive;
  }
  return std::nullopt;
}

struct NodeProblem {
  const GraphDef *def;
  NodeId node;
  Problem problem;
};

struct Check {
  std::vector<NodeProblem> nodes;
  /* The defs with cycles, and theirs. Not looked for when a def contains itself. */
  std::vector<std::pair<const GraphDef *, litestl::util::Vector<GraphCycleInput>>> cycles;
};

/* The problems of `root` and of every def it reaches. */
Check check(const GraphDef &root)
{
  std::vector<const GraphDef *> defs{&root}, stack{&root};
  std::unordered_set<const GraphDef *> seen{&root};
  while (!stack.empty()) {
    const GraphDef *d = stack.back();
    stack.pop_back();
    for (const GraphTopology::Group &g : d->topology()->groups) {
      const GraphDef *target = d->groupTarget(*g.node);
      if (target && seen.insert(target).second) {
        defs.push_back(target);
        stack.push_back(target);
      }
    }
  }
  Check out;
  bool recursive = false;
  for (const GraphDef *d : defs) {
    d->forEachNode([&](const GraphNode &n) {
      if (const std::optional<Problem> p = problemOf(*d, n)) {
        out.nodes.push_back({d, n.id(), *p});
        recursive = recursive || *p == Problem::GroupRecursive;
      }
    });
  }
  if (recursive) {
    return out; /* fix that first: the cycles depend on where a walk starts */
  }
  for (const GraphDef *d : defs) {
    litestl::util::Vector<GraphCycleInput> cycles = graphCycles(*d);
    if (cycles.size() > 0) {
      out.cycles.emplace_back(d, std::move(cycles));
    }
  }
  return out;
}

/* ---- helpers ---- */

bool listed(const litestl::util::Vector<GraphCycleInput> &list,
            NodeId node,
            std::string_view key)
{
  for (const GraphCycleInput &c : list) {
    if (c.node == node && std::string_view(c.socket.c_str()) == key) {
      return true;
    }
  }
  return false;
}

LinkId
force(GraphDef &d, NodeId from, std::string_view out, NodeId to, std::string_view in)
{
  const LinkId id{d.newId()};
  must(d.insertLink(LinkState{id, from, lsString(out), to, lsString(in)}));
  return id;
}

/* The one problem of `node` in `def` that the check found, or none. */
std::optional<Problem> problemIn(const Check &c, const GraphDef &def, NodeId node)
{
  std::optional<Problem> found;
  for (const NodeProblem &p : c.nodes) {
    if (p.def == &def && p.node == node) {
      test_assert(!found);
      found = p.problem;
    }
  }
  return found;
}

bool clean(const Check &c)
{
  for (const NodeProblem &p : c.nodes) {
    printf("problem %d at %lld\n", int(p.problem), (long long)p.node.value);
  }
  return c.nodes.empty() && c.cycles.empty();
}

int g_agreed = 0;

/* For each link of `d`: linkAll of it alone, in place of it, is refused exactly when
 * graphCycles lists its input once insertLink has forced it in. */
void linkAllAgrees(GraphDef &d)
{
  std::vector<LinkState> links;
  d.forEachLink([&](const GraphLink &l) { links.push_back(GraphDef::stateOf(l)); });
  for (const LinkState &l : links) {
    must(d.unlink(l.id));
    const LinkSpec spec{{l.from, l.fromKey.c_str()}, {l.to, l.toKey.c_str()}};
    litestl::util::Vector<LinkId> ids;
    const Status s = d.linkAll(std::span<const LinkSpec>(&spec, 1), ids);
    if (s.ok()) {
      must(d.unlink(ids[0]));
    }
    must(d.insertLink(l));
    const bool on = listed(graphCycles(d), l.to, l.toKey.c_str());
    test_assert(s.ok() || s.code() == StatusCode::InvalidArgument);
    if (s.ok() == on) {
      printf("linkAll %s, and graphCycles %s it\n",
             s.toString().c_str(),
             on ? "lists" : "doesn't list");
    }
    test_assert(s.ok() != on);
    g_agreed++;
  }
}

/* Every Cycle error of `f` at a node of `d` names an input graphCycles(d) lists. */
int cyclesListed(const GraphDef &d, const FlatGraph &f)
{
  const litestl::util::Vector<GraphCycleInput> list = graphCycles(d);
  int n = 0;
  for (const FlatError &e : f.errors) {
    if (e.kind == FlatError::Kind::Cycle && e.at.groups.size() == 0) {
      test_assert(listed(list, e.at.node, e.socket.c_str()));
      n++;
    }
  }
  return n;
}

int cyclesIn(const FlatGraph &f)
{
  int n = 0;
  for (const FlatError &e : f.errors) {
    n += e.kind == FlatError::Kind::Cycle;
  }
  return n;
}

/* An evaluated def: a sum into graph.output, through a group of another sum. */
struct EvaluatedDoc {
  Graph root, inner;
  EvaluatedDoc(World &w) : root(makeGraph(w.lib, "ev")), inner(makeGraph(w.lib, "evIn"))
  {
    GraphDef &g = *inner.def;
    const int64_t i = addSocket(g, SocketSide::Input, "i", "float");
    const int64_t o = addSocket(g, SocketSide::Output, "o", "float");
    const NodeId gin = add(g, kGraphInputType), sum = add(g, "t.sum");
    connect(g, gin, key(i), sum, "a");
    connect(g, sum, "value", add(g, kGraphOutputType), key(o));
    GraphDef &d = *root.def;
    const int64_t out = addSocket(d, SocketSide::Output, "out", "float");
    const NodeId group = add(d, kGraphGroupType), sum2 = add(d, "t.sum");
    must(d.setGroup(group, inner.id));
    connect(d, sum2, "value", group, key(i));
    connect(d, group, key(o), add(d, kGraphOutputType), key(out));
  }
};

/* ---- graphCycles ---- */

void testClean()
{
  World w;
  CompiledDoc doc(w);
  test_assert(graphCycles(*doc.root.def).size() == 0 && clean(check(*doc.root.def)));
  EvaluatedDoc ev(w);
  test_assert(graphCycles(*ev.root.def).size() == 0 && clean(check(*ev.root.def)));
  linkAllAgrees(*doc.root.def);
  linkAllAgrees(*ev.root.def);
}

void testTwoKernels()
{
  World w;
  GraphDef &d = *w.net("net").def;
  const NodeId m1 = add(d, "shader.mix"), m2 = add(d, "shader.mix");
  const LinkId l12 = force(d, m1, "value", m2, "a");
  const LinkId l21 = force(d, m2, "value", m1, "b");
  const litestl::util::Vector<GraphCycleInput> c = graphCycles(d);
  test_assert(c.size() == 2);
  test_assert(c.size() < 2 ||
              (c[0].cycle == 0 && c[1].cycle == 0 && c[0].node < c[1].node));
  for (const GraphCycleInput &e : c) {
    const bool first = e.node == m1;
    test_assert(strcmp(e.socket.c_str(), first ? "b" : "a") == 0);
    test_assert(e.link == (first ? l21 : l12));
  }
  /* Two cycles: numbered by their first input in id order. */
  const NodeId m3 = add(d, "shader.mix"), m4 = add(d, "shader.mix");
  force(d, m3, "value", m4, "a");
  force(d, m4, "value", m3, "a");
  const litestl::util::Vector<GraphCycleInput> two = graphCycles(d);
  test_assert(two.size() == 4 && two[0].cycle == 0);
  int seen = 0;
  for (int i = 0; i < int(two.size()); i++) {
    test_assert(i == 0 || two[i - 1].node < two[i].node);
    const bool pair1 = two[i].node == m1 || two[i].node == m2;
    const bool withFirst = pair1 == (two[0].node == m1 || two[0].node == m2);
    test_assert(two[i].cycle == (withFirst ? 0 : 1));
    seen |= 1 << two[i].cycle;
  }
  test_assert(seen == 3);
  linkAllAgrees(d);
}

/* T: interface input i and output o, and a mix whose value is o. R: a group on T, with o
 * into a mix whose value goes back into i. An ordinary link inside T, from i to the mix,
 * then closes a cycle in R that no def's own walk saw. */
void testCycleInGroup()
{
  World w;
  Graph T = w.net("T"), R = w.net("R");
  GraphDef &t = *T.def, &r = *R.def;
  const int64_t i = addSocket(t, SocketSide::Input, "i", "float");
  const int64_t o = addSocket(t, SocketSide::Output, "o", "float");
  const NodeId tin = add(t, kGraphInputType), tmix = add(t, "shader.mix");
  connect(t, tmix, "value", add(t, kGraphOutputType), key(o));
  const NodeId g = add(r, kGraphGroupType), m = add(r, "shader.mix");
  const NodeId out = add(r, "shader.out");
  must(r.setGroup(g, T.id));
  connect(r, g, key(o), m, "a");
  connect(r, m, "value", g, key(i));
  connect(r, m, "value", out, "surface");
  test_assert(graphCycles(r).size() == 0);
  connect(t, tin, key(i), tmix, "a");
  const litestl::util::Vector<GraphCycleInput> c = graphCycles(r);
  test_assert(c.size() == 2 && listed(c, m, "a") && listed(c, g, key(i)));
  test_assert(graphCycles(t).size() == 0);
  const FlatGraph f = flatten(r, {out});
  test_assert(cyclesIn(f) == 1 && cyclesListed(r, f) == 1);
  linkAllAgrees(r);
}

/* A group's interior output that is its own interface input, linked into that input. */
void testCycleOfOne()
{
  World w;
  Graph T = w.net("T"), R = w.net("R");
  GraphDef &t = *T.def, &r = *R.def;
  const int64_t a = addSocket(t, SocketSide::Input, "a", "float");
  const NodeId tin = add(t, kGraphInputType);
  const NodeId g = add(r, kGraphGroupType);
  must(r.setGroup(g, T.id));
  test_assert(hasCode(r.link({g, interiorKey(tin, key(a))}, {g, key(a)}),
                      StatusCode::InvalidArgument));
  const LinkId l = force(r, g, interiorKey(tin, key(a)), g, key(a));
  const litestl::util::Vector<GraphCycleInput> c = graphCycles(r);
  test_assert(c.size() == 1);
  if (c.size() == 1) {
    test_assert(c[0].node == g && c[0].link == l && c[0].cycle == 0);
    test_assert(strcmp(c[0].socket.c_str(), key(a).c_str()) == 0);
  }
  linkAllAgrees(r);
}

/* Two interior inputs of one group on cycles of one; the first link removed and made
 * again moves it last in the topology, and not in the list. */
void testOrder()
{
  World w;
  Graph T = w.net("T"), R = w.net("R");
  GraphDef &t = *T.def, &r = *R.def;
  const NodeId ta = add(t, "shader.mix"), tb = add(t, "shader.mix");
  const NodeId g = add(r, kGraphGroupType);
  must(r.setGroup(g, T.id));
  const LinkId first = force(r, g, interiorKey(ta, "value"), g, interiorKey(ta, "a"));
  force(r, g, interiorKey(tb, "value"), g, interiorKey(tb, "a"));
  const litestl::util::Vector<GraphCycleInput> before = graphCycles(r);
  test_assert(before.size() == 2);
  test_assert(before.size() < 2 ||
              (before[0].cycle == 0 && before[1].cycle == 1 &&
               strcmp(before[0].socket.c_str(), before[1].socket.c_str()) < 0));
  const std::string firstKey = r.topology()->inputs[0].key.c_str();
  const LinkState was = GraphDef::stateOf(*r.link(first));
  must(r.unlink(first));
  must(r.insertLink(was));
  const std::string nowFirst = r.topology()->inputs[0].key.c_str();
  test_assert(firstKey != nowFirst); /* the topology's order did change */
  const litestl::util::Vector<GraphCycleInput> after = graphCycles(r);
  test_assert(after.size() == 2 && before.size() == 2);
  for (int i = 0; i < int(std::min(after.size(), before.size())); i++) {
    test_assert(after[i].node == before[i].node && after[i].link == before[i].link);
    test_assert(strcmp(after[i].socket.c_str(), before[i].socket.c_str()) == 0);
    test_assert(after[i].cycle == before[i].cycle);
  }
  linkAllAgrees(r);
}

/* ---- where graphCycles lists more than flattenGraph reports ---- */

/* T has a cycle k1 -> k2 -> k1; R's group on T replaces what k1.a reads. */
void testCutCycle()
{
  World w;
  Graph T = w.net("T"), R = w.net("R");
  GraphDef &t = *T.def, &r = *R.def;
  const int64_t o = addSocket(t, SocketSide::Output, "o", "float");
  const NodeId k1 = add(t, "shader.mix"), k2 = add(t, "shader.mix");
  force(t, k1, "value", k2, "a");
  force(t, k2, "value", k1, "a");
  connect(t, k2, "value", add(t, kGraphOutputType), key(o));
  const NodeId g = add(r, kGraphGroupType), from = add(r, "shader.mix");
  const NodeId out = add(r, "shader.out");
  must(r.setGroup(g, T.id));
  connect(r, from, "value", g, interiorKey(k1, "a"));
  connect(r, g, key(o), out, "surface");
  test_assert(graphCycles(t).size() == 2 && graphCycles(r).size() == 0);
  const FlatGraph f = flatten(r, {out});
  test_assert(f.errors.size() == 0);
  linkAllAgrees(r);
  linkAllAgrees(t);
}

/* A cycle through a node of unknown type: the evaluator doesn't follow its inputs. */
void testUnknownType()
{
  World w;
  GraphDef &d = *w.net("net").def;
  NodeState state;
  state.id = NodeId{d.newId()};
  state.typeName = "late.unknown";
  state.inputs.append(SocketInfo{"a", "A", "float"});
  state.outputs.append(SocketInfo{"value", "Value", "float"});
  must(d.insertNode(state));
  const NodeId m = add(d, "shader.mix"), out = add(d, "shader.out");
  force(d, m, "value", state.id, "a");
  force(d, state.id, "value", m, "a");
  connect(d, m, "value", out, "surface");
  const litestl::util::Vector<GraphCycleInput> c = graphCycles(d);
  test_assert(c.size() == 2 && listed(c, m, "a") && listed(c, state.id, "a"));
  const FlatGraph f = flatten(d, {out});
  test_assert(cyclesIn(f) == 0);
  linkAllAgrees(d);
}

/* A cycle through 66 nested defs, two past the evaluator's limit. */
void testTooDeep()
{
  World w;
  constexpr int kDepth = 66;
  std::vector<Graph> defs;
  std::vector<int64_t> ins, outs;
  for (int i = 0; i < kDepth; i++) {
    defs.push_back(w.net(("D" + std::to_string(i)).c_str()));
    ins.push_back(addSocket(*defs[i].def, SocketSide::Input, "i", "float"));
    outs.push_back(addSocket(*defs[i].def, SocketSide::Output, "o", "float"));
  }
  for (int i = kDepth - 1; i >= 0; i--) {
    GraphDef &d = *defs[i].def;
    const NodeId in = add(d, kGraphInputType), out = add(d, kGraphOutputType);
    if (i == kDepth - 1) {
      connect(d, in, key(ins[i]), out, key(outs[i]));
      continue;
    }
    const NodeId g = add(d, kGraphGroupType);
    must(d.setGroup(g, defs[i + 1].id));
    connect(d, in, key(ins[i]), g, key(ins[i + 1]));
    connect(d, g, key(outs[i + 1]), out, key(outs[i]));
  }
  GraphDef &r = *w.net("R").def;
  const NodeId g = add(r, kGraphGroupType), m = add(r, "shader.mix");
  const NodeId out = add(r, "shader.out");
  must(r.setGroup(g, defs[0].id));
  connect(r, g, key(outs[0]), m, "a");
  connect(r, m, "value", out, "surface");
  force(r, m, "value", g, key(ins[0]));
  const litestl::util::Vector<GraphCycleInput> c = graphCycles(r);
  test_assert(c.size() == 2 && listed(c, m, "a") && listed(c, g, key(ins[0])));
  const FlatGraph f = flatten(r, {out});
  test_assert(cyclesIn(f) == 0);
  test_assert(f.errors.size() == 1 && f.errors[0].kind == FlatError::Kind::GroupTooDeep);
  linkAllAgrees(r);
}

/* A cycle that the output doesn't read. */
void testUnread()
{
  World w;
  GraphDef &d = *w.net("net").def;
  const int64_t o = addSocket(d, SocketSide::Output, "o", "float");
  const NodeId m1 = add(d, "shader.mix"), m2 = add(d, "shader.mix");
  const NodeId m3 = add(d, "shader.mix"), out = add(d, kGraphOutputType);
  force(d, m1, "value", m2, "a");
  force(d, m2, "value", m1, "a");
  connect(d, m3, "value", out, key(o));
  test_assert(graphCycles(d).size() == 2);
  const FlatGraph f = flatten(d, {out});
  test_assert(f.errors.size() == 0);
  linkAllAgrees(d);
}

/* ---- the example's other checks ---- */

NodeId restored(GraphDef &d, const char *type)
{
  NodeState state;
  state.id = NodeId{d.newId()};
  state.typeName = type;
  must(d.restoreNode(state));
  return state.id;
}

void testTypes()
{
  World w;
  GraphDef &s = *w.net("net").def;
  GraphDef &e = *makeGraph(w.lib, "ev").def;
  const NodeId su = restored(s, "late.unknown"), eu = restored(e, "late.unknown");
  test_assert(problemIn(check(s), s, su) == Problem::UnknownType);
  test_assert(problemIn(check(e), e, eu) == Problem::UnknownType);
  NodeTypeDef late("late.unknown");
  late.kind(kShader).output("value", "float");
  must(w.rt.ext<NodeTypeRegistry>().add(std::move(late)).status());
  test_assert(clean(check(s)));
  test_assert(problemIn(check(e), e, eu) == Problem::OtherKind);

  /* Put back by undo, of another kind. */
  const NodeId math = restored(s, "math.float"), mix = restored(e, "shader.mix");
  const NodeId foreach = restored(s, kGraphForeachType);
  const Check c = check(s);
  test_assert(c.nodes.size() == 2 && problemIn(c, s, math) == Problem::OtherKind);
  test_assert(problemIn(c, s, foreach) == Problem::OtherKind);
  test_assert(problemIn(check(e), e, mix) == Problem::OtherKind);
}

/* The groups of test_graph_flat_errors' testGroupErrors, and a few more. */
void testGroups()
{
  World w;
  Graph G = w.net("G"), G2 = w.net("G2"), E = makeGraph(w.lib, "E");
  Graph N = w.net("net");
  GraphDef &d = *N.def;
  const NodeId none = add(d, kGraphGroupType), gone = add(d, kGraphGroupType);
  const NodeId thing = add(d, kGraphGroupType), kind = add(d, kGraphGroupType);
  const NodeId fine = add(d, kGraphGroupType);
  must(d.setGroup(gone, G2.id));
  must(w.lib.markDeleted(G2.h));
  must(d.restoreRef(thing, "", idOf(w.lib, newThing(w.lib, "thing", 1))));
  must(d.restoreRef(kind, "", E.id));
  must(d.setGroup(fine, G.id));
  test_assert(!d.groupTarget(*d.node(none)) && !d.groupTarget(*d.node(gone)));
  test_assert(!d.groupTarget(*d.node(thing)));
  const Check c = check(d);
  test_assert(problemIn(c, d, none) == Problem::GroupMissing);
  test_assert(problemIn(c, d, gone) == Problem::GroupMissing);
  test_assert(problemIn(c, d, thing) == Problem::GroupMissing);
  test_assert(problemIn(c, d, kind) == Problem::GroupKind);
  test_assert(!problemIn(c, d, fine) && c.nodes.size() == 4 && c.cycles.empty());
  /* Nothing reads them: flattenGraph from every root has no error for them. */
  const NodeId m = add(d, "shader.mix"), out = add(d, "shader.out");
  connect(d, m, "value", out, "surface");
  test_assert(flatten(d, {m, out}).errors.size() == 0);

  /* A <-> B, A -> A, and A -> B -> B, by restoreRef, which checks nothing. */
  {
    Graph A = w.net("A"), B = w.net("B");
    const NodeId ga = add(*A.def, kGraphGroupType), gb = add(*B.def, kGraphGroupType);
    must(A.def->setGroup(ga, B.id));
    must(B.def->restoreRef(gb, "", A.id));
    const Check both = check(*A.def);
    test_assert(problemIn(both, *A.def, ga) == Problem::GroupRecursive);
    test_assert(problemIn(both, *B.def, gb) == Problem::GroupRecursive);
    test_assert(both.nodes.size() == 2 && both.cycles.empty());
    must(B.def->restoreRef(gb, "", B.id));
    const Check self = check(*A.def);
    test_assert(problemIn(self, *B.def, gb) == Problem::GroupRecursive);
    test_assert(!problemIn(self, *A.def, ga) && self.nodes.size() == 1);
    must(A.def->restoreRef(ga, "", A.id));
    test_assert(problemIn(check(*A.def), *A.def, ga) == Problem::GroupRecursive);
  }
  /* A -> B (another kind) -> A: another kind, as the evaluator says. */
  {
    Graph A = makeGraph(w.lib, "A2"), B = w.net("B2");
    const NodeId ga = add(*A.def, kGraphGroupType), gb = add(*B.def, kGraphGroupType);
    must(A.def->restoreRef(ga, "", B.id));
    must(B.def->restoreRef(gb, "", A.id));
    const Check c2 = check(*A.def);
    test_assert(problemIn(c2, *A.def, ga) == Problem::GroupKind);
    test_assert(problemIn(c2, *B.def, gb) == Problem::GroupKind);
  }
}

/* 2,000 nested defs, the last of which contains the tenth from the end. */
void testDeepRecursion()
{
  World w;
  constexpr int kDefs = 2000;
  std::vector<Graph> defs;
  std::vector<NodeId> groups;
  for (int i = 0; i < kDefs; i++) {
    defs.push_back(w.net(("D" + std::to_string(i)).c_str()));
    groups.push_back(add(*defs[i].def, kGraphGroupType));
  }
  for (int i = 0; i + 1 < kDefs; i++) {
    must(defs[i].def->setGroup(groups[i], defs[i + 1].id));
  }
  must(defs[kDefs - 1].def->restoreRef(groups[kDefs - 1], "", defs[kDefs - 10].id));
  const Check c = check(*defs[0].def);
  test_assert(c.nodes.size() == 10 && c.cycles.empty());
  for (int i = kDefs - 10; i < kDefs; i++) {
    test_assert(problemIn(c, *defs[i].def, groups[i]) == Problem::GroupRecursive);
  }
}

} // namespace

int main()
{
  testClean();
  testTwoKernels();
  testCycleInGroup();
  testCycleOfOne();
  testOrder();
  testCutCycle();
  testUnknownType();
  testTooDeep();
  testUnread();
  testTypes();
  testGroups();
  testDeepRecursion();
  printf("linkAll and graphCycles agreed on %d links\n", g_agreed);
  return test_end();
}
