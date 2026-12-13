/* flattenGraph (graph/flat.h): what the comparison with the evaluator can't see, as
 * directed cases, and the order of the view. */
#include "graph_fixture.h"

#include "coredcc/graph/flat.h"
#include "coredcc/graph/kind.h"
#include "coredcc/graph/socket_type.h"

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

using namespace fixture;

test_init;

namespace {

constexpr const char *kShader = "test.shader";

struct Closure {
  int n = 0;
};

} // namespace

template <> struct coredcc::PayloadTraits<Closure> {
  static constexpr const char *name = "test.Closure";
};

namespace {

using State = FlatInput::State;
using From = FlatInput::From;

Status sumKernel(NodeExecContext &ctx)
{
  return ctx.setOutput(
      0, GraphValue::ofFloat(ctx.input("a")->asFloat() + ctx.input("b")->asFloat()));
}

void must(const Status &s)
{
  if (!s.ok()) {
    printf("%s\n", s.toString().c_str());
  }
  test_assert(s.ok());
}

void remove(GraphDef &d, NodeId id)
{
  must(d.removeNode(id));
}

PropValue pointerTo(BlockId id, StructId type)
{
  StableRef r;
  r.owner = OwnerKey::ofBlock(id);
  r.type = type;
  return PropValue::ofPointer(r);
}

NodePath pathOf(NodeId id)
{
  NodePath p;
  p.node = id;
  return p;
}

/* A compiled kind with a few shader-like types, and an evaluated `t.sum`. */
struct World {
  Runtime rt;
  Library lib;
  World() : lib(&rt)
  {
    must(registerGraphBlocks(rt));
    addThings(rt);
    must(rt.ext<GraphKindRegistry>().add(kShader));
    must(rt.ext<SocketTypeRegistry>().addPayloadType<Closure>().status());
    NodeTypeRegistry &types = rt.ext<NodeTypeRegistry>();
    NodeTypeDef mix("shader.mix");
    mix.kind(kShader)
        .input(PropertyDef::floatProp("a"))
        .input(PropertyDef::floatProp("b").defaultValue(PropValue::ofFloat(2)))
        .output("value", "float");
    must(types.add(std::move(mix)).status());
    NodeTypeDef tint("shader.tint");
    tint.kind(kShader)
        .input(PropertyDef::vecProp("c", 3)
                   .subtype(PropSubtype::Color)
                   .defaultValue(PropValue::ofVec3(1, 0.5, 0)))
        .output("c", "color");
    must(types.add(std::move(tint)).status());
    NodeTypeDef out("shader.out");
    out.kind(kShader).input(PropertyDef::floatProp("surface"));
    must(types.add(std::move(out)).status());
    NodeTypeDef bsdf("shader.bsdf");
    bsdf.kind(kShader)
        .input(PropertyDef::floatProp("roughness"))
        .output("bsdf", "test.Closure");
    must(types.add(std::move(bsdf)).status());
    NodeTypeDef material("shader.material");
    material.kind(kShader)
        .payloadInput("surface", "test.Closure")
        .input(PropertyDef::floatProp("alpha"));
    must(types.add(std::move(material)).status());
    NodeTypeDef image("shader.image");
    image.kind(kShader)
        .param(PropertyDef::pointerProp("image", kThingStruct))
        .param(PropertyDef::intProp("mode").defaultValue(PropValue::ofInt(1)))
        .output("c", "color");
    must(types.add(std::move(image)).status());
    NodeTypeDef sum("t.sum");
    sum.input(PropertyDef::floatProp("a"))
        .input(PropertyDef::floatProp("b"))
        .output("value", "float");
    addType<sumKernel>(rt, sum, "t.sum");
  }
  Graph net(const char *name)
  {
    Result<BlockHandle> h = newGraph(lib, name, kShader);
    must(h.status());
    return Graph{*h, idOf(lib, *h), graphDefOf(lib, *h)};
  }
  const SocketType *type(const char *name)
  {
    return rt.ext<SocketTypeRegistry>().find(name);
  }
};

FlatGraph flatten(const GraphDef &d, std::vector<NodeId> roots)
{
  Result<FlatGraph> f = flattenGraph(d, roots);
  must(f.status());
  return std::move(f).value();
}

const FlatNode &nodeOf(const FlatGraph &f, NodeId id, std::vector<NodeId> groups = {})
{
  NodePath p;
  for (NodeId g : groups) {
    p.groups.append(g);
  }
  p.node = id;
  const int i = f.find(p);
  if (i < 0) {
    printf("no node %s in the view\n", p.toString().c_str());
  }
  test_assert(i >= 0);
  return f.nodes[i];
}

bool chainIs(World &w, const FlatInput &in, std::vector<const char *> names)
{
  bool ok = int(in.chain.size()) == int(names.size());
  for (size_t i = 0; ok && i < names.size(); i++) {
    ok = in.chain[int(i)] == w.type(names[i]);
  }
  if (!ok) {
    printf("chain:");
    for (const SocketType *t : in.chain) {
      printf(" %s", t ? t->name.c_str() : "?");
    }
    printf("\n");
  }
  return ok;
}

bool hasError(const FlatGraph &f, FlatError::Kind kind, StatusCode code)
{
  for (const FlatError &e : f.errors) {
    if (e.kind == kind && e.status.code() == code) {
      return true;
    }
  }
  printf("no error of kind %d; %d errors\n", int(kind), int(f.errors.size()));
  for (const FlatError &e : f.errors) {
    printf("  %d %s\n", int(e.kind), e.status.toString().c_str());
  }
  return false;
}

/* ---- a network ---- */

void testCompiledRoot()
{
  World w;
  Graph g = w.net("net");
  GraphDef &d = *g.def;
  const NodeId mix = add(d, "shader.mix"), out = add(d, "shader.out");
  connect(d, mix, "value", out, "surface");
  must(d.setLiteral(mix, "a", PropValue::ofFloat(3)));
  const FlatGraph f = flatten(d, {out});
  test_assert(f.nodes.size() == 2 && f.roots.size() == 1 && f.roots[0] == 1);
  test_assert(f.errors.size() == 0 && f.warnings.size() == 0 && f.groups == 0);
  const FlatNode &o = f.nodes[1], &m = f.nodes[0];
  test_assert(o.at.node == out && o.at.groups.size() == 0 && o.outputs.size() == 0);
  test_assert(m.at.node == mix && strcmp(m.typeName.c_str(), "shader.mix") == 0);
  test_assert(!m.unknownType && !m.otherKind && m.cycle < 0 && m.type);
  test_assert(o.inputs.size() == 1 && o.inputs[0].state == State::Linked);
  test_assert(o.inputs[0].node == 0 && o.inputs[0].output == 0);
  test_assert(chainIs(w, o.inputs[0], {"float"}) && !o.inputs[0].luminance);
  const FlatInput &a = m.inputs[0], &b = m.inputs[1];
  test_assert(a.state == State::Value && a.value.asFloat() == 3);
  test_assert(a.from == From::Literal && !a.isDefault() && a.origin.node == mix);
  test_assert(b.state == State::Value && b.value.asFloat() == 2);
  test_assert(b.from == From::NodeDefault && b.isDefault());
  test_assert(m.outputs.size() == 1 && m.outputs[0].type == w.type("float"));
  /* What it was made from. */
  test_assert(strcmp(f.kind.c_str(), kShader) == 0 && f.sources.size() == 1);
  test_assert(f.sources[0].block == g.id &&
              f.sources[0].contentVersion == d.contentVersion());
  test_assert(f.nodeTypes == w.rt.ext<NodeTypeRegistry>().stamp() &&
              f.socketTypes == w.rt.ext<SocketTypeRegistry>().stamp() &&
              f.kinds == w.rt.ext<GraphKindRegistry>().stamp() &&
              f.epoch == w.lib.epoch());
}

void testClosure()
{
  World w;
  GraphDef &d = *w.net("net").def;
  const NodeId bsdf = add(d, "shader.bsdf"), m1 = add(d, "shader.material"),
               m2 = add(d, "shader.material");
  connect(d, bsdf, "bsdf", m1, "surface");
  const FlatGraph f = flatten(d, {m1, m2});
  test_assert(f.nodes.size() == 3);
  const FlatNode &a = nodeOf(f, m1), &b = nodeOf(f, m2);
  test_assert(a.inputs[0].state == State::Linked &&
              chainIs(w, a.inputs[0], {"test.Closure"}));
  /* Unlinked, a closure is nothing; alpha has a value. */
  test_assert(b.inputs[0].state == State::Nothing && b.inputs[0].isDefault());
  test_assert(b.inputs[0].value.type() == GraphValue::Type::Payload);
  test_assert(b.inputs[1].state == State::Value && b.inputs[1].value.asFloat() == 0);
  test_assert(nodeOf(f, bsdf).inputs[0].state == State::Value);
}

void testRootInterface()
{
  World w;
  GraphDef &d = *w.net("net").def;
  const int64_t rough = addSocket(d, SocketSide::Input, "rough", "float");
  const int64_t tint = addSocket(d, SocketSide::Input, "tint", "color");
  must(d.setInterfaceDefault(rough, PropValue::ofFloat(0.25)));
  must(d.setInterfaceDefault(tint, PropValue::ofVec3(1, 1, 1)));
  const NodeId in = add(d, "graph.input"), mix = add(d, "shader.mix");
  connect(d, in, key(rough), mix, "a");
  connect(d, in, key(tint), mix, "b");
  const FlatGraph f = flatten(d, {mix});
  const FlatInput &a = f.nodes[0].inputs[0], &b = f.nodes[0].inputs[1];
  test_assert(a.state == State::RootInterface && a.interfaceIndex == 0 &&
              a.interfaceId == rough && a.value.asFloat() == 0.25);
  test_assert(a.from == From::InterfaceDefault && chainIs(w, a, {"float"}));
  /* Not converted yet: the host applies the chain, through the luminance. */
  test_assert(b.state == State::RootInterface && b.interfaceIndex == 1 &&
              b.value.type() == GraphValue::Type::Vec3);
  test_assert(chainIs(w, b, {"color", "float"}) && b.luminance);
  /* An input node can't be a root, nor a node of another def. */
  test_assert(
      hasCode(flattenGraph(d, std::vector<NodeId>{in}), StatusCode::InvalidArgument));
  test_assert(hasCode(flattenGraph(d, std::vector<NodeId>{NodeId{12345}}),
                      StatusCode::InvalidArgument));
}

void testPointer()
{
  World w;
  GraphDef &d = *w.net("net").def;
  const BlockId thing = idOf(w.lib, newThing(w.lib, "thing", 1));
  const NodeId set = add(d, "shader.image"), unset = add(d, "shader.image");
  must(d.setParam(set, "image", pointerTo(thing, kThingStruct)));
  must(d.setParam(set, "mode", PropValue::ofInt(2)));
  const FlatGraph f = flatten(d, {set, unset});
  const FlatNode &a = nodeOf(f, set), &b = nodeOf(f, unset);
  test_assert(a.params.size() == 2 && b.params.size() == 2);
  test_assert(a.params[0].pointer && a.params[0].isSet && a.params[0].target == thing &&
              a.params[0].targetType == kThing);
  test_assert(a.params[1].isSet && a.params[1].value.asInt() == 2);
  test_assert(b.params[0].pointer && !b.params[0].isSet && b.params[0].target.isNull() &&
              b.params[0].targetType == TypeId());
  test_assert(!b.params[1].isSet && b.params[1].value.asInt() == 1);
}

/* O: mix2(g1a.c, g1b.c) -> out. g1a and g1b are groups of M: y -> g2 (a group of I: x ->
 * mix -> v) -> c, a color. */
void testNestedPaths()
{
  World w;
  GraphDef &I = *w.net("I").def, &M = *w.net("M").def, &O = *w.net("O").def;
  const int64_t x = addSocket(I, SocketSide::Input, "x", "float");
  const int64_t v = addSocket(I, SocketSide::Output, "v", "float");
  must(I.setInterfaceDefault(x, PropValue::ofFloat(0.75)));
  const NodeId iIn = add(I, "graph.input"), iOut = add(I, "graph.output"),
               mix = add(I, "shader.mix");
  connect(I, iIn, key(x), mix, "a");
  connect(I, mix, "value", iOut, key(v));

  const int64_t y = addSocket(M, SocketSide::Input, "y", "float");
  const int64_t c = addSocket(M, SocketSide::Output, "c", "color");
  must(M.setInterfaceDefault(y, PropValue::ofFloat(0.125)));
  const NodeId mIn = add(M, "graph.input"), mOut = add(M, "graph.output"),
               g2 = add(M, "graph.group");
  must(M.setGroup(g2, I.self()));
  connect(M, mIn, key(y), g2, key(x));
  connect(M, g2, key(v), mOut, key(c));

  const NodeId g1a = add(O, "graph.group"), g1b = add(O, "graph.group"),
               mix2 = add(O, "shader.mix"), out = add(O, "shader.out");
  must(O.setGroup(g1a, M.self()));
  must(O.setGroup(g1b, M.self()));
  must(O.setLiteral(g1a, key(y), PropValue::ofFloat(5)));
  connect(O, g1a, key(c), mix2, "a");
  connect(O, g1b, key(c), mix2, "b");
  connect(O, mix2, "value", out, "surface");

  const FlatGraph f = flatten(O, {out});
  test_assert(f.nodes.size() == 4 && f.groups == 4 && f.errors.size() == 0);
  test_assert(f.sources.size() == 3 && f.sources[0].serial == O.serial());
  /* One def, two groups: two nodes, each with its path. */
  const FlatNode &a = nodeOf(f, mix, {g1a, g2}), &b = nodeOf(f, mix, {g1b, g2});
  test_assert(&a != &b);
  test_assert(a.inputs[0].state == State::Value && a.inputs[0].value.asFloat() == 5);
  test_assert(a.inputs[0].from == From::Literal && a.inputs[0].origin.node == g1a &&
              a.inputs[0].origin.groups.size() == 0);
  test_assert(b.inputs[0].state == State::Value && b.inputs[0].value.asFloat() == 0.125);
  test_assert(b.inputs[0].from == From::InterfaceDefault && b.inputs[0].isDefault() &&
              b.inputs[0].origin.node == g1b && b.inputs[0].interfaceId == y);
  /* Each boundary converts: float out, a color socket, a float input. */
  const FlatNode &m2 = nodeOf(f, mix2);
  test_assert(m2.inputs[0].state == State::Linked && &f.nodes[m2.inputs[0].node] == &a);
  test_assert(chainIs(w, m2.inputs[0], {"float", "color", "float"}) &&
              m2.inputs[0].luminance);
  test_assert(&f.nodes[m2.inputs[1].node] == &b);
  /* Each node after what it reads. */
  test_assert(f.roots[0] == 3 && m2.inputs[0].node < 2 && m2.inputs[1].node < 2);
}

/* ---- what isn't right ---- */

void testUnknownAndOtherKind()
{
  World w;
  GraphDef &d = *w.net("net").def;
  const NodeId out = add(d, "shader.out"), out2 = add(d, "shader.out"),
               mix = add(d, "shader.mix");
  NodeState gone;
  gone.id = NodeId{d.newId()};
  gone.typeName = "shader.gone";
  gone.inputs.append(SocketInfo{"x", "x", "float"});
  gone.outputs.append(SocketInfo{"y", "y", "color"});
  must(d.insertNode(gone));
  must(d.insertLink(LinkState{LinkId{d.newId()}, gone.id, "y", out, "surface"}));
  must(d.insertLink(LinkState{LinkId{d.newId()}, mix, "value", gone.id, "x"}));
  NodeState other;
  other.id = NodeId{d.newId()};
  other.typeName = "t.sum";
  must(d.restoreNode(other)); /* checks no kinds */
  must(d.insertLink(LinkState{LinkId{d.newId()}, other.id, "value", out2, "surface"}));

  const FlatGraph f = flatten(d, {out, out2});
  test_assert(f.errors.size() == 0);
  const FlatNode &u = nodeOf(f, gone.id);
  test_assert(u.unknownType && !u.type && u.role == NodeRole::Kernel);
  test_assert(u.inputs.size() == 1 && u.inputs[0].state == State::NotFollowed &&
              strcmp(u.inputs[0].typeName.c_str(), "float") == 0);
  test_assert(u.outputs.size() == 1 &&
              strcmp(u.outputs[0].typeName.c_str(), "color") == 0);
  test_assert(f.find(pathOf(mix)) < 0); /* nothing follows an unknown node */
  const FlatInput &s = nodeOf(f, out).inputs[0];
  test_assert(s.state == State::Linked && chainIs(w, s, {"color", "float"}));
  const FlatNode &o = nodeOf(f, other.id);
  test_assert(o.otherKind && !o.unknownType && o.type && o.inputs.size() == 2);
}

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
  test_assert(a.inputs[0].state == State::Error && a.inputs[0].error == 0);
  test_assert(a.inputs[1].state == State::Value); /* not on the cycle */
  test_assert(o.inputs[0].state == State::Linked && &f.nodes[o.inputs[0].node] == &b);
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

void testRoots()
{
  World w;
  GraphDef &d = *w.net("net").def;
  const NodeId mix = add(d, "shader.mix"), o1 = add(d, "shader.out"),
               o2 = add(d, "shader.out"), g = add(d, "graph.group");
  connect(d, mix, "value", o1, "surface");
  connect(d, mix, "value", o2, "surface");
  const FlatGraph f = flatten(d, {o1, o2, o1});
  test_assert(f.nodes.size() == 3 && f.roots.size() == 3);
  test_assert(f.roots[0] == 1 && f.roots[1] == 2 && f.roots[2] == 1);
  test_assert(f.nodes[0].at.node == mix);
  const FlatGraph r = flatten(d, {o2, o1});
  test_assert(r.nodes[1].at.node == o2 && r.nodes[2].at.node == o1);
  test_assert(
      hasCode(flattenGraph(d, std::vector<NodeId>{g}), StatusCode::InvalidArgument));
  const FlatGraph none = flatten(d, {});
  test_assert(none.nodes.size() == 0 && none.roots.size() == 0);
}

/* ---- the order ---- */

std::string text(const GraphValue &v)
{
  std::string s = graphValueTypeName(v.type());
  for (int i = 0; i < v.componentCount(); i++) {
    s += " " + std::to_string(v.components()[i]);
  }
  if (v.type() == GraphValue::Type::Bool || v.type() == GraphValue::Type::Int) {
    s += " " + std::to_string(v.asInt());
  }
  return s;
}

/* Everything but ids and paths. */
std::string describe(const FlatGraph &f)
{
  std::string s = "roots";
  for (int r : f.roots) {
    s += " " + std::to_string(r);
  }
  s += "; groups " + std::to_string(f.groups) + "\n";
  for (const FlatNode &n : f.nodes) {
    s += std::string(n.typeName.c_str()) + " v" + std::to_string(n.typeVersion) + " r" +
         std::to_string(int(n.role)) + (n.unknownType ? " unknown" : "") +
         (n.otherKind ? " other" : "") + " c" + std::to_string(n.cycle) + "\n";
    for (const FlatInput &in : n.inputs) {
      s += std::string("  ") + in.key.c_str() + ":" + in.typeName.c_str() + " s" +
           std::to_string(int(in.state)) + " " + std::to_string(in.node) + "." +
           std::to_string(in.output) + " [";
      for (const SocketType *t : in.chain) {
        s += std::string(t ? t->name.c_str() : "?") + " ";
      }
      s += "] " + text(in.value) + " f" + std::to_string(int(in.from)) + " i" +
           std::to_string(in.interfaceIndex) + " e" + std::to_string(in.error) +
           (in.luminance ? " lum" : "") + "\n";
    }
    for (const FlatOutput &o : n.outputs) {
      s += std::string("  > ") + o.key.c_str() + ":" + o.typeName.c_str() + "\n";
    }
    for (const FlatParam &p : n.params) {
      s += std::string("  p ") + p.name.c_str() + " " + p.value.toString().c_str() +
           (p.isSet ? " set" : "") + "\n";
    }
  }
  for (const FlatError &e : f.errors) {
    s += "error " + std::to_string(int(e.kind)) + " " + e.socket.c_str() + "\n";
  }
  for (const FlatWarning &wn : f.warnings) {
    s += "warning " + std::to_string(int(wn.kind)) + "\n";
  }
  return s;
}

/*
 * One structure. G: x -> mixI.a; mixI.value -> tint.c (a color) -> v. T: m1 (a = 4) ->
 * m2.a and m3.b; m4 -> g.x; g.v -> m2.b; g's interior output @mixI.value -> m3.a; m2 ->
 * o1, m3 -> o2, and a link to a missing socket. `reverse` builds it in another order of
 * nodes, edits and links, with other ids.
 */
FlatGraph build(World &w, bool reverse)
{
  Graph G = w.net(reverse ? "G2" : "G1");
  GraphDef &gd = *G.def;
  if (reverse) {
    remove(gd, add(gd, "shader.tint"));
  }
  int64_t x = 0, v = 0;
  NodeId in, out, mixI, tint;
  auto iface = [&]() {
    x = addSocket(gd, SocketSide::Input, "x", "float");
    v = addSocket(gd, SocketSide::Output, "v", "color");
  };
  auto nodes = [&]() {
    if (reverse) {
      tint = add(gd, "shader.tint");
      mixI = add(gd, "shader.mix");
      out = add(gd, "graph.output");
      in = add(gd, "graph.input");
    } else {
      in = add(gd, "graph.input");
      out = add(gd, "graph.output");
      mixI = add(gd, "shader.mix");
      tint = add(gd, "shader.tint");
    }
  };
  reverse ? (nodes(), iface()) : (iface(), nodes());
  auto innerLinks = [&](bool back) {
    for (int i = 0; i < 3; i++) {
      switch (back ? 2 - i : i) {
      case 0:
        connect(gd, in, key(x), mixI, "a");
        break;
      case 1:
        connect(gd, mixI, "value", tint, "c");
        break;
      default:
        connect(gd, tint, "c", out, key(v));
      }
    }
  };
  innerLinks(reverse);

  GraphDef &d = *w.net(reverse ? "T2" : "T1").def;
  NodeId o1, o2, m1, m2, m3, m4, g;
  if (reverse) {
    remove(d, add(d, "shader.mix"));
    g = add(d, "graph.group");
    m4 = add(d, "shader.mix");
    m3 = add(d, "shader.mix");
    m2 = add(d, "shader.mix");
    m1 = add(d, "shader.mix");
    o2 = add(d, "shader.out");
    o1 = add(d, "shader.out");
  } else {
    o1 = add(d, "shader.out");
    o2 = add(d, "shader.out");
    m1 = add(d, "shader.mix");
    m2 = add(d, "shader.mix");
    m3 = add(d, "shader.mix");
    g = add(d, "graph.group");
    m4 = add(d, "shader.mix");
  }
  must(d.setGroup(g, G.id));
  must(d.setLiteral(m1, "a", PropValue::ofFloat(4)));
  const std::string interior = "@" + std::to_string(mixI.value) + ".value";
  std::vector<std::function<void()>> links = {
      [&] { connect(d, m1, "value", m2, "a"); },
      [&] { connect(d, g, key(v), m2, "b"); },
      [&] { connect(d, m1, "value", m3, "b"); },
      [&] { connect(d, g, interior, m3, "a"); },
      [&] { connect(d, m4, "value", g, key(x)); },
      [&] { connect(d, m2, "value", o1, "surface"); },
      [&] { connect(d, m3, "value", o2, "surface"); },
      [&] { must(d.insertLink(LinkState{LinkId{d.newId()}, m1, "nope", m3, "nope"})); }};
  if (reverse) {
    std::reverse(links.begin(), links.end());
  }
  for (auto &l : links) {
    l();
  }
  return flatten(d, {o1, o2});
}

void testOrder()
{
  World w;
  const FlatGraph a = build(w, false), b = build(w, true);
  const std::string da = describe(a), db = describe(b);
  if (da != db) {
    printf("one order:\n%s\nthe other:\n%s\n", da.c_str(), db.c_str());
  }
  test_assert(da == db);
  test_assert(a.nodes.size() == 8 && a.groups == 1 && a.warnings.size() == 1);
  /* The interior output reads the mix inside, which is in the view once. */
  const FlatInput &m3a = a.nodes[a.roots[1] - 1].inputs[0];
  test_assert(m3a.state == State::Linked && a.nodes[m3a.node].at.groups.size() == 1);
}

} // namespace

int main()
{
  testCompiledRoot();
  testClosure();
  testRootInterface();
  testPointer();
  testNestedPaths();
  testUnknownAndOtherKind();
  testCycle();
  testGroupErrors();
  testWarnings();
  testRoots();
  testOrder();
  return test_end();
}
