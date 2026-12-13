/* flattenGraph (graph/flat.h): each kind of error and warning, as directed cases, and the
 * group budget; where an evaluated def can show it, against the evaluator. */
#include "flat_fixture.h"

#include <chrono>
#include <string>
#include <vector>

using namespace flat_fixture;

test_init;

namespace {

/* What the evaluator gives at input `key` of root node `node`: its error, or null. */
const GraphError *evaluatorError(GraphInstance &inst, NodeId node, const char *key)
{
  const SocketPath p = SocketPath::of(node, key, SocketSide::Input);
  inst.evaluate(p).ignore();
  return inst.error(p);
}

/* The view's error and the evaluator's are the same: status, node and input. */
bool sameError(const FlatError &mine, const GraphError *theirs)
{
  const bool same = theirs && mine.status.code() == theirs->status.code() &&
                    strcmp(mine.status.message(), theirs->status.message()) == 0 &&
                    mine.at == theirs->origin &&
                    strcmp(mine.socket.c_str(), theirs->socket.c_str()) == 0;
  if (!same) {
    printf("the view: %s at %s.%s\n",
           mine.status.toString().c_str(),
           mine.at.toString().c_str(),
           mine.socket.c_str());
    if (theirs) {
      printf("the evaluator: %s at %s.%s\n",
             theirs->status.toString().c_str(),
             theirs->origin.toString().c_str(),
             theirs->socket.c_str());
    }
  }
  return same;
}

/* ---- errors ---- */

void testCycle()
{
  World w;
  GraphDef &d = *w.net("net").def;
  const NodeId m1 = add(d, "shader.mix"), m2 = add(d, "shader.mix"),
               out = add(d, "shader.out");
  must(d.insertLink(LinkState{LinkId{d.newId()}, m1, "value", m2, "a"}));
  must(d.insertLink(LinkState{LinkId{d.newId()}, m2, "value", m1, "a"}));
  connect(d, m2, "value", out, "surface");
  const FlatGraph f = flatten(d, {out});
  test_assert(f.errors.size() == 1 &&
              hasError(f, FlatError::Kind::Cycle, StatusCode::FailedPrecondition));
  const FlatNode &a = nodeOf(f, m1), &b = nodeOf(f, m2), &o = nodeOf(f, out);
  test_assert(a.cycle == 0 && b.cycle == 0 && o.cycle < 0);
  test_assert(a.inputs[0].state == State::Error && a.inputs[0].error == 0 &&
              !a.inputs[0].isDefault());
  test_assert(a.inputs[1].state == State::Value); /* not on the cycle */
  test_assert(o.inputs[0].state == State::Linked && &f.nodes[o.inputs[0].node] == &b);
  /* `at` is the input the walk met first, whatever the ids: from out, m2's; from a root
   * that reads m1, m1's. The text lists them sorted, as the evaluator's does. */
  test_assert(f.errors[0].at.node == m2 && strcmp(f.errors[0].socket.c_str(), "a") == 0);
  const NodeId out2 = add(d, "shader.out");
  connect(d, m1, "value", out2, "surface");
  const FlatGraph g = flatten(d, {out2});
  test_assert(g.errors.size() == 1 && g.errors[0].at.node == m1 &&
              strcmp(g.errors[0].socket.c_str(), "a") == 0);
  test_assert(strcmp(f.errors[0].status.message(), g.errors[0].status.message()) == 0);
}

void testGroupErrors()
{
  World w;
  /* G: v out of a mix. E: evaluated, with the same interface. */
  Graph G = w.net("G");
  const int64_t v = addSocket(*G.def, SocketSide::Output, "v", "float");
  const NodeId gOut = add(*G.def, "graph.output"), gMix = add(*G.def, "shader.mix");
  connect(*G.def, gMix, "value", gOut, key(v));
  Graph E = makeGraph(w.lib, "E"), G2 = w.net("G2");
  /* The same socket id, so that the links stay. */
  must(E.def->addInterface(SocketSide::Output, "v", "float", -1, v).status());
  must(G2.def->addInterface(SocketSide::Output, "v", "float", -1, v).status());

  Graph N = w.net("net");
  GraphDef &d = *N.def;
  const NodeId none = add(d, "graph.group"), gone = add(d, "graph.group"),
               kind = add(d, "graph.group");
  std::vector<NodeId> roots;
  for (NodeId g : {none, gone, kind}) {
    must(d.setGroup(g, G.id));
    const NodeId out = add(d, "shader.out");
    connect(d, g, key(v), out, "surface");
    roots.push_back(out);
  }
  must(d.setGroup(none, BlockId()));
  must(d.restoreRef(kind, "", E.id)); /* checks no kinds */
  must(d.setGroup(gone, G2.id));
  must(w.lib.markDeleted(G2.h));
  /* A group of A in B, and of B in A, by a path that checks nothing. */
  Graph A = w.net("A"), B = w.net("B");
  const int64_t av = addSocket(*A.def, SocketSide::Output, "v", "float");
  const int64_t bv = addSocket(*B.def, SocketSide::Output, "v", "float");
  const NodeId ga = add(*A.def, "graph.group"), aOut = add(*A.def, "graph.output");
  const NodeId gb = add(*B.def, "graph.group"), bOut = add(*B.def, "graph.output");
  must(A.def->setGroup(ga, B.id));
  connect(*A.def, ga, key(bv), aOut, key(av));
  must(B.def->restoreRef(gb, "", A.id));
  must(B.def->insertLink(LinkState{LinkId{B.def->newId()}, gb, key(av), bOut, key(bv)}));
  const NodeId rec = add(d, "graph.group");
  must(d.setGroup(rec, A.id));
  const NodeId recOut = add(d, "shader.out");
  connect(d, rec, key(av), recOut, "surface");
  roots.push_back(recOut);

  const FlatGraph f = flatten(d, roots);
  test_assert(hasError(f, FlatError::Kind::GroupMissing, StatusCode::NotFound));
  test_assert(hasError(f, FlatError::Kind::GroupKind, StatusCode::FailedPrecondition));
  test_assert(
      hasError(f, FlatError::Kind::GroupRecursive, StatusCode::FailedPrecondition));
  test_assert(f.errors.size() == 4);
  int missing = 0;
  for (const FlatError &e : f.errors) {
    missing += e.kind == FlatError::Kind::GroupMissing;
    if (e.kind == FlatError::Kind::GroupRecursive) {
      test_assert(e.at.groups.size() == 2 && e.at.groups[0] == rec &&
                  e.at.groups[1] == ga && e.at.node == gb);
    }
  }
  test_assert(missing == 2);
  for (NodeId out : roots) {
    const FlatInput &in = nodeOf(f, out).inputs[0];
    test_assert(in.state == State::Error && in.error >= 0);
  }

  /* A foreach node, in an evaluated def. */
  Graph F = makeGraph(w.lib, "F");
  const NodeId fe = add(*F.def, kGraphForeachType);
  const FlatGraph ff = flatten(*F.def, {fe});
  test_assert(ff.nodes.size() == 1 && ff.nodes[0].role == NodeRole::Foreach);
  test_assert(hasError(ff, FlatError::Kind::Foreach, StatusCode::Unsupported));
}

void testWarnings()
{
  World w;
  Graph G = w.net("G"); /* no output node */
  const int64_t v = addSocket(*G.def, SocketSide::Output, "v", "color");
  GraphDef &d = *w.net("net").def;
  const NodeId mix = add(d, "shader.mix"), out = add(d, "shader.out"),
               g = add(d, "graph.group");
  must(d.setGroup(g, G.id));
  must(d.insertLink(LinkState{LinkId{d.newId()}, mix, "value", out, "nope"}));
  must(d.insertLink(LinkState{LinkId{d.newId()}, mix, "nope", out, "surface"}));
  connect(d, g, key(v), mix, "a");
  const FlatGraph f = flatten(d, {out, mix});
  test_assert(f.warnings.size() == 3 && f.errors.size() == 0);
  test_assert(f.warnings[0].kind == FlatWarning::Kind::MissingSocket);
  test_assert(f.warnings[1].kind == FlatWarning::Kind::MissingSocket);
  test_assert(strcmp(f.warnings[0].socket.c_str(), "nope") == 0 &&
              strcmp(f.warnings[1].socket.c_str(), "surface") == 0);
  test_assert(f.warnings[2].kind == FlatWarning::Kind::NoOutputNode &&
              f.warnings[2].at.node == g);
  /* What the evaluator makes of them: unlinked, and the type's default. */
  test_assert(nodeOf(f, out).inputs[0].state == State::Value);
  const FlatInput &a = nodeOf(f, mix).inputs[0];
  test_assert(a.state == State::Value && a.from == From::TypeDefault &&
              chainIs(w, a, {"color", "float"}) && a.value.asFloat() == 0);
}

/* L0: a t.sum out; Li: a group of L(i-1) out. R(n): a group of L(n-1) into a t.sum, so
 * groups nest n deep. 64 is the evaluator's limit. */
void testTooDeep()
{
  World w;
  std::vector<Graph> L;
  std::vector<int64_t> v;
  for (int i = 0; i <= 64; i++) {
    L.push_back(makeGraph(w.lib, ("L" + std::to_string(i)).c_str()));
    GraphDef &d = *L.back().def;
    v.push_back(addSocket(d, SocketSide::Output, "v", "float"));
    const NodeId out = add(d, "graph.output");
    if (i == 0) {
      connect(d, add(d, "t.sum"), "value", out, key(v[0]));
      continue;
    }
    const NodeId g = add(d, "graph.group");
    must(d.setGroup(g, L[size_t(i - 1)].id));
    connect(d, g, key(v[size_t(i - 1)]), out, key(v[size_t(i)]));
  }
  for (int n : {64, 65}) {
    Graph R = makeGraph(w.lib, ("R" + std::to_string(n)).c_str());
    const NodeId g = add(*R.def, "graph.group"), top = add(*R.def, "t.sum");
    must(R.def->setGroup(g, L[size_t(n - 1)].id));
    connect(*R.def, g, key(v[size_t(n - 1)]), top, "a");
    const FlatGraph f = flatten(*R.def, {top});
    GraphInstance inst(&w.rt, &w.lib, R.id);
    const GraphError *theirs = evaluatorError(inst, top, "a");
    if (n == 64) {
      test_assert(f.errors.size() == 0 && f.groups == 64 && f.nodes.size() == 2);
      test_assert(f.nodes[0].at.groups.size() == 64 && !theirs);
      test_assert(nodeOf(f, top).inputs[0].state == State::Linked);
      continue;
    }
    test_assert(f.errors.size() == 1 &&
                hasError(f, FlatError::Kind::GroupTooDeep, StatusCode::OutOfRange));
    test_assert(f.errors[0].at.groups.size() == 64 && sameError(f.errors[0], theirs));
    const FlatInput &a = nodeOf(f, top).inputs[0];
    test_assert(a.state == State::Error && a.error == 0);
  }
}

/* A closure into a float: linked, as the evaluator links it; it fails when a value
 * comes, which a compiler reports. */
void testNoConversion()
{
  World w;
  GraphDef &d = *w.net("net").def;
  const NodeId bsdf = add(d, "shader.bsdf"), out = add(d, "shader.out");
  must(d.insertLink(LinkState{LinkId{d.newId()}, bsdf, "bsdf", out, "surface"}));
  const FlatGraph f = flatten(d, {out});
  test_assert(f.errors.size() == 0 && f.warnings.size() == 1);
  const FlatWarning &wn = f.warnings[0];
  test_assert(wn.kind == FlatWarning::Kind::NoConversion && wn.at.node == out &&
              strcmp(wn.socket.c_str(), "surface") == 0);
  const FlatInput &in = nodeOf(f, out).inputs[0];
  test_assert(in.state == State::Linked && &f.nodes[in.node] == &nodeOf(f, bsdf));
  test_assert(chainIs(w, in, {"test.Closure", "float"}));
}

/* A group's closure output with no output node is a constant, a null closure, and
 * converting that into a float fails where it is read. */
void testConversion()
{
  World w;
  Graph G = w.net("G");
  const int64_t v = addSocket(*G.def, SocketSide::Output, "v", "test.Closure");
  GraphDef &d = *w.net("net").def;
  const NodeId g = add(d, "graph.group"), out = add(d, "shader.out");
  must(d.setGroup(g, G.id));
  must(d.insertLink(LinkState{LinkId{d.newId()}, g, key(v), out, "surface"}));
  const FlatGraph f = flatten(d, {out});
  test_assert(f.errors.size() == 1 && f.errors[0].kind == FlatError::Kind::Conversion);
  test_assert(f.errors[0].at.node == out && f.errors[0].at.groups.size() == 0 &&
              strcmp(f.errors[0].socket.c_str(), "surface") == 0);
  test_assert(f.warnings.size() == 1 &&
              f.warnings[0].kind == FlatWarning::Kind::NoOutputNode);
  const FlatInput &in = nodeOf(f, out).inputs[0];
  test_assert(in.state == State::Error && in.error == 0);
}

/* G's input x is of a type nobody registered; G passes it to v. Unlinked, x has no value
 * to start from: the error is at the group node's input, and what reads v gets it. */
void testUnknownType()
{
  World w;
  Graph G = makeGraph(w.lib, "G");
  InterfaceSocket x;
  x.id = G.def->newId();
  x.name = "x";
  x.typeName = "nope.type";
  must(G.def->restoreInterface(SocketSide::Input, x, 0));
  const int64_t v = addSocket(*G.def, SocketSide::Output, "v", "float");
  const NodeId in = add(*G.def, "graph.input"), out = add(*G.def, "graph.output");
  must(G.def->insertLink(LinkState{LinkId{G.def->newId()}, in, key(x.id), out, key(v)}));
  Graph R = makeGraph(w.lib, "R");
  const NodeId g = add(*R.def, "graph.group"), top = add(*R.def, "t.sum");
  must(R.def->setGroup(g, G.id));
  connect(*R.def, g, key(v), top, "a");
  const FlatGraph f = flatten(*R.def, {top});
  test_assert(f.errors.size() == 1 &&
              hasError(f, FlatError::Kind::UnknownType, StatusCode::NotFound));
  test_assert(f.errors[0].at.node == g && key(x.id) == f.errors[0].socket.c_str());
  test_assert(nodeOf(f, top).inputs[0].state == State::Error);
  GraphInstance inst(&w.rt, &w.lib, R.id);
  test_assert(sameError(f.errors[0], evaluatorError(inst, top, "a")));
}

/* ---- the group budget ---- */

/*
 * D0 passes x to v; Dk holds two groups of D(k-1), x through the one and then the other
 * to v. A root with two groups of Dn needs 2^(n+2) - 2 group frames: 262,142 for n = 16,
 * under the evaluator's budget of 262,144, and 524,286 for n = 17, over it. Each frame
 * has its own path, so this is the most a def can expand to.
 */
void testBudget()
{
  World w;
  std::vector<Graph> D;
  std::vector<int64_t> xs, vs;
  for (int k = 0; k <= 17; k++) {
    D.push_back(makeGraph(w.lib, ("D" + std::to_string(k)).c_str()));
    GraphDef &d = *D.back().def;
    xs.push_back(addSocket(d, SocketSide::Input, "x", "float"));
    vs.push_back(addSocket(d, SocketSide::Output, "v", "float"));
    const NodeId in = add(d, "graph.input"), out = add(d, "graph.output");
    if (k == 0) {
      connect(d, in, key(xs[0]), out, key(vs[0]));
      continue;
    }
    const NodeId g1 = add(d, "graph.group"), g2 = add(d, "graph.group");
    must(d.setGroup(g1, D[size_t(k - 1)].id));
    must(d.setGroup(g2, D[size_t(k - 1)].id));
    connect(d, in, key(xs[size_t(k)]), g1, key(xs[size_t(k - 1)]));
    connect(d, g1, key(vs[size_t(k - 1)]), g2, key(xs[size_t(k - 1)]));
    connect(d, g2, key(vs[size_t(k - 1)]), out, key(vs[size_t(k)]));
  }
  for (int n : {16, 17}) {
    Graph R = makeGraph(w.lib, ("R" + std::to_string(n)).c_str());
    GraphDef &d = *R.def;
    const NodeId g1 = add(d, "graph.group"), g2 = add(d, "graph.group"),
                 top = add(d, "t.sum");
    must(d.setGroup(g1, D[size_t(n)].id));
    must(d.setGroup(g2, D[size_t(n)].id));
    must(d.setLiteral(g1, key(xs[size_t(n)]), PropValue::ofFloat(1.5)));
    connect(d, g1, key(vs[size_t(n)]), g2, key(xs[size_t(n)]));
    connect(d, g2, key(vs[size_t(n)]), top, "a");
    auto start = std::chrono::steady_clock::now();
    const FlatGraph f = flatten(d, {top});
    const double flat =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    start = std::chrono::steady_clock::now();
    GraphInstance inst(&w.rt, &w.lib, R.id);
    const SocketPath p = SocketPath::of(top, "a", SocketSide::Input);
    const Status s = inst.evaluate(p);
    const double eval =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    printf("%d levels: flattened in %.2f s, evaluated in %.2f s\n", n + 1, flat, eval);
    test_assert(flat < 10 && eval < 10); /* 0.3 s in release, about 1 s in debug */
    if (n == 16) {
      test_assert(s.ok() && f.errors.size() == 0 && f.groups == 262142);
      const FlatInput &a = nodeOf(f, top).inputs[0];
      test_assert(f.nodes.size() == 1 && a.state == State::Value &&
                  a.from == From::Literal);
      test_assert(a.value.asFloat() == 1.5f && inst.value(p)->asFloat() == 1.5f);
      continue;
    }
    /* The whole call fails, and the view is that one error. */
    test_assert(hasCode(s, StatusCode::OutOfRange) && !inst.error(p));
    test_assert(f.errors.size() == 1 && f.nodes.size() == 0 && f.roots.size() == 0 &&
                f.warnings.size() == 0);
    if (f.errors.size() != 1) {
      continue;
    }
    const FlatError &e = f.errors[0];
    test_assert(e.kind == FlatError::Kind::TooManyGroups &&
                e.status.code() == StatusCode::OutOfRange);
    if (strcmp(e.status.message(), s.message()) != 0) {
      printf("the view: %s\nthe evaluator: %s\n", e.status.message(), s.message());
    }
    test_assert(strcmp(e.status.message(), s.message()) == 0 && e.at.groups.size() > 0);
  }
  /* A budget passed as an instance's (GraphInstance::setMaxFrames): a group of D4 takes
   * 31 frames. */
  for (int budget : {30, 31}) {
    Graph R = makeGraph(w.lib, ("S" + std::to_string(budget)).c_str());
    const NodeId g = add(*R.def, "graph.group"), sum = add(*R.def, "t.sum");
    must(R.def->setGroup(g, D[4].id));
    connect(*R.def, g, key(vs[4]), sum, "a");
    Result<FlatGraph> f = flattenGraph(*R.def, std::vector<NodeId>{sum}, budget);
    must(f.status());
    GraphInstance inst(&w.rt, &w.lib, R.id);
    inst.setMaxFrames(budget);
    const Status s = inst.evaluate(SocketPath::of(sum, "value"));
    test_assert(budget == 31
                    ? s.ok() && f->errors.size() == 0 && f->groups == 31
                    : f->errors.size() == 1 && s.code() == StatusCode::OutOfRange &&
                          strcmp(f->errors[0].status.message(), s.message()) == 0);
  }
}

} // namespace

int main()
{
  testCycle();
  testGroupErrors();
  testWarnings();
  testTooDeep();
  testNoConversion();
  testConversion();
  testUnknownType();
  testBudget();
  return test_end();
}
