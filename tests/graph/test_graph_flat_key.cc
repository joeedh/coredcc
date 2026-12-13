/* FlatGraph::structureKey, structureHash and values (graph/flat.h): what changes the key
 * and what only the values, what the key leaves out, that its bytes can't collide, and
 * hashes written down, so they can't drift between builds or platforms. */
#include "flat_key_fixture.h"

#include "coredcc/lib/duplicate.h"

#include <functional>
#include <string>
#include <vector>

using namespace flat_fixture;

test_init;

namespace {

/* ramp (a, image) -> out.surface, from its `value` output. The things are the World's,
 * made by the first net. */
struct Net {
  Graph g;
  NodeId ramp, out;
  BlockId thing, other;
};

Net makeNet(World &w, const char *name)
{
  Net n;
  BlockHandle thing, other;
  w.lib.forEach([&](BlockHandle h, const Datablock &b) {
    thing = strcmp(b.name().c_str(), "thing") == 0 ? h : thing;
    other = strcmp(b.name().c_str(), "other") == 0 ? h : other;
  });
  n.g = w.net(name);
  GraphDef &d = *n.g.def;
  n.ramp = add(d, "shader.ramp");
  n.out = add(d, "shader.out");
  connect(d, n.ramp, "value", n.out, "surface");
  n.thing = idOf(w.lib, thing ? thing : newThing(w.lib, "thing", 1));
  n.other = idOf(w.lib, other ? other : newThing(w.lib, "other", 2));
  must(d.setParam(n.ramp, "image", pointerTo(n.thing, kThingStruct)));
  must(d.setLiteral(n.ramp, "a", PropValue::ofFloat(1)));
  return n;
}

FlatGraph view(const Net &n)
{
  return flatten(*n.g.def, {n.out});
}

bool sameKey(const FlatGraph &a, const FlatGraph &b)
{
  const bool same = sameBytes(a.structureKey(), b.structureKey());
  test_assert(same == (a.structureHash() == b.structureHash()));
  return same;
}

/* ---- the flags ---- */

Status none(NodeExecContext &)
{
  return Status();
}

void testFlags()
{
  World w;
  addRamp(w);
  Net n = makeNet(w, "net");
  const FlatGraph f = view(n);
  const FlatNode &r = nodeOf(f, n.ramp);
  test_assert(r.params.size() == 5);
  const char *names[] = {"mode", "factor", "stops", "attr", "image"};
  const bool structural[] = {true, false, false, true, false};
  for (int i = 0; i < 5; i++) {
    test_assert(strcmp(r.params[i].name.c_str(), names[i]) == 0 &&
                r.params[i].structural == structural[i] &&
                r.params[i].pointer == (i == 4));
  }
  /* A pointer is neither. */
  NodeTypeRegistry &reg = w.rt.ext<NodeTypeRegistry>();
  NodeTypeDef bad("shader.bad");
  bad.kind(kShader).valueParam(PropertyDef::pointerProp("image", kThingStruct));
  test_assert(hasCode(reg.checkDef(bad), StatusCode::InvalidArgument));
  test_assert(hasCode(reg.add(std::move(bad)), StatusCode::InvalidArgument));
  /* A replacement keeps which params are values. */
  NodeTypeDef v("t.valued");
  v.input(PropertyDef::floatProp("a"))
      .valueParam(PropertyDef::floatProp("k"))
      .output("value", "float");
  const NodeTypeDef copy = v.copy();
  addType<none>(w.rt, v, "t.valued");
  test_assert(reg.checkReplace(copy).ok());
  NodeTypeDef asParam("t.valued");
  asParam.input(PropertyDef::floatProp("a"))
      .param(PropertyDef::floatProp("k"))
      .output("value", "float");
  test_assert(hasCode(reg.checkReplace(asParam), StatusCode::FailedPrecondition));
  /* An unknown type's stored params are all structural; its pointers are pointers. */
  NodeState gone;
  gone.id = NodeId{n.g.def->newId()};
  gone.typeName = "shader.gone";
  gone.outputs.append(SocketInfo{"y", "y", "float"});
  gone.params.append(NodeValue{"k", PropValue::ofFloat(1)});
  gone.refs.append(NodeState::Ref{"mid", n.thing});
  must(n.g.def->insertNode(gone));
  const FlatGraph u = flatten(*n.g.def, {gone.id});
  const FlatNode &un = nodeOf(u, gone.id);
  test_assert(un.params.size() == 2 && un.params[0].structural && !un.params[0].pointer);
  test_assert(un.params[1].pointer && !un.params[1].structural);
}

/* ---- the same key, other values ---- */

void testValuesOnly()
{
  World w;
  addRamp(w);
  const Net base = makeNet(w, "base");
  const FlatGraph b = view(base);
  const std::string bv = describeValues(b);
  test_assert(b.values().size() ==
              4); /* a, factor, stops, image; out's surface is linked */
  std::vector<std::function<void(Net &)>> edits = {
      [&](Net &n) { must(n.g.def->setLiteral(n.ramp, "a", PropValue::ofFloat(3))); },
      [&](Net &n) { must(n.g.def->setParam(n.ramp, "factor", PropValue::ofFloat(0.9))); },
      [&](Net &n) {
        must(n.g.def->setParam(n.ramp, "image", pointerTo(n.other, kThingStruct)));
      },
      /* A list's length isn't in the key. */
      [&](Net &n) { must(n.g.def->setParam(n.ramp, "stops", floats({0, 0.5, 1}))); },
  };
  for (size_t i = 0; i < edits.size(); i++) {
    Net n = makeNet(w, ("n" + std::to_string(i)).c_str());
    edits[i](n);
    const FlatGraph f = view(n);
    test_assert(sameKey(b, f) && sameShape(b, f));
    if (describeValues(f) == bv) {
      printf("edit %d: the same values\n%s", int(i), bv.c_str());
    }
    test_assert(describeValues(f) != bv);
  }
  /* Values are in the view's order: the inputs, then the params, per node. */
  const litestl::util::Vector<FlatValue> v = b.values();
  if (v.size() != 4) {
    return;
  }
  test_assert(v[0].kind == FlatValue::Kind::Input && v[0].node == 0 && v[0].index == 0 &&
              v[0].value.asFloat() == 1);
  test_assert(v[1].kind == FlatValue::Kind::ValueParam && v[1].index == 1 &&
              v[1].param == PropValue::ofFloat(0.5));
  test_assert(v[2].kind == FlatValue::Kind::ValueParam && v[2].index == 2);
  test_assert(v[3].kind == FlatValue::Kind::Pointer && v[3].index == 4 &&
              v[3].target == base.thing);
}

/* ---- other keys ---- */

void testKeysDiffer()
{
  World w;
  addRamp(w);
  must(w.rt.ext<GraphKindRegistry>().add("test.other"));
  const Net base = makeNet(w, "base");
  const FlatGraph b = view(base);
  int made = 0;
  auto differs = [&](const char *what, const FlatGraph &f) {
    if (sameKey(b, f)) {
      printf("%s: the same key\n", what);
    }
    test_assert(!sameKey(b, f));
  };
  auto edited = [&](const char *what, std::function<void(Net &)> edit) {
    Net n = makeNet(w, ("n" + std::to_string(made++)).c_str());
    edit(n);
    differs(what, view(n));
  };
  edited("a structural enum",
         [](Net &n) { must(n.g.def->setParam(n.ramp, "mode", PropValue::ofEnum(1))); });
  edited("a structural string", [](Net &n) {
    must(n.g.def->setParam(n.ramp, "attr", PropValue::ofString("uv")));
  });
  edited("the other output",
         [](Net &n) { connect(*n.g.def, n.ramp, "other", n.out, "surface"); });
  edited("an input linked", [&](Net &n) {
    const NodeId mix = add(*n.g.def, "shader.mix");
    connect(*n.g.def, mix, "value", n.ramp, "a");
  });
  edited("no pointer",
         [](Net &n) { must(n.g.def->setParam(n.ramp, "image", PropValue())); });
  edited("a pointer to nothing there", [](Net &n) {
    must(n.g.def->restoreRef(n.ramp, "image", BlockId{ClientId{}, LocalId{7, 7}}));
  });

  /* A chain: through a group whose interface socket is a float, or a color. */
  auto grouped = [&](const char *type) {
    Graph G = w.net(("G" + std::to_string(made++)).c_str());
    const int64_t x = addSocket(*G.def, SocketSide::Input, "x", type);
    const int64_t v = addSocket(*G.def, SocketSide::Output, "v", "float");
    connect(
        *G.def, add(*G.def, "graph.input"), key(x), add(*G.def, "graph.output"), key(v));
    Net n = makeNet(w, ("n" + std::to_string(made++)).c_str());
    const NodeId mix = add(*n.g.def, "shader.mix"), g = add(*n.g.def, "graph.group");
    must(n.g.def->setGroup(g, G.id));
    connect(*n.g.def, mix, "value", g, key(x));
    connect(*n.g.def, g, key(v), n.ramp, "a");
    return view(n);
  };
  const FlatGraph viaFloat = grouped("float"), viaColor = grouped("color");
  test_assert(!sameKey(viaFloat, viaColor));
  test_assert(sameKey(viaFloat, grouped("float")));

  /* The kind, with nothing in the net. */
  Result<BlockHandle> h = newGraph(w.lib, "empty", "test.other");
  must(h.status());
  const FlatGraph e1 = flatten(*graphDefOf(w.lib, *h), {}),
                  e2 = flatten(*w.net("empty2").def, {});
  test_assert(!sameKey(e1, e2));

  /* The roots' order, of two roots that differ. */
  Net two = makeNet(w, "two");
  const NodeId out2 = add(*two.g.def, "shader.out");
  const FlatGraph r12 = flatten(*two.g.def, {two.out, out2}),
                  r21 = flatten(*two.g.def, {out2, two.out});
  test_assert(!sameKey(r12, r21));
  /* Two roots that are alike: their order changes nothing. */
  const NodeId out3 = add(*two.g.def, "shader.out");
  test_assert(
      sameKey(flatten(*two.g.def, {out2, out3}), flatten(*two.g.def, {out3, out2})));
}

/* ---- the same key, made otherwise ---- */

void testSameStructure()
{
  World w;
  addRamp(w);
  /* Set to the default, and never set. */
  const Net base = makeNet(w, "base");
  Net set = makeNet(w, "set");
  must(set.g.def->setParam(set.ramp, "mode", PropValue::ofEnum(0)));
  must(set.g.def->setParam(set.ramp, "attr", PropValue::ofString("")));
  must(set.g.def->setParam(set.ramp, "factor", PropValue::ofFloat(0.5)));
  test_assert(nodeOf(view(set), set.ramp).params[0].isSet);
  test_assert(sameKey(view(base), view(set)));
  test_assert(describeValues(view(base)) == describeValues(view(set)));

  /* mix (a = 0.5) -> out, directly; and mix inside a group whose interface converts:
   * mix.a gets the group's color literal, a gray of 0.5, as a float. */
  Graph direct = w.net("direct");
  const NodeId m = add(*direct.def, "shader.mix"), o = add(*direct.def, "shader.out");
  must(direct.def->setLiteral(m, "a", PropValue::ofFloat(0.5)));
  connect(*direct.def, m, "value", o, "surface");

  Graph G = w.net("G");
  const int64_t x = addSocket(*G.def, SocketSide::Input, "x", "color");
  const int64_t v = addSocket(*G.def, SocketSide::Output, "v", "float");
  const NodeId in = add(*G.def, "graph.input"), out = add(*G.def, "graph.output"),
               gm = add(*G.def, "shader.mix");
  connect(*G.def, in, key(x), gm, "a");
  connect(*G.def, gm, "value", out, key(v));
  Graph R = w.net("R");
  const NodeId g = add(*R.def, "graph.group"), ro = add(*R.def, "shader.out");
  must(R.def->setGroup(g, G.id));
  must(R.def->setLiteral(g, key(x), PropValue::ofVec3(0.5, 0.5, 0.5)));
  connect(*R.def, g, key(v), ro, "surface");

  const FlatGraph a = flatten(*direct.def, {o}), b = flatten(*R.def, {ro});
  const FlatInput &ba = nodeOf(b, gm, {g}).inputs[0];
  test_assert(ba.state == State::Value && ba.luminance && ba.value.asFloat() == 0.5);
  test_assert(sameKey(a, b) && sameShape(a, b));
  /* The same numbers: only the luminance flag tells how the constant was made. */
  const litestl::util::Vector<FlatValue> va = a.values(), vb = b.values();
  test_assert(va[0].value == vb[0].value && !va[0].luminance && vb[0].luminance);

  /* Moved into a group, with the same chains: the literal set inside it. */
  Graph H = w.net("H");
  const int64_t hv = addSocket(*H.def, SocketSide::Output, "v", "float");
  const NodeId hm = add(*H.def, "shader.mix"), hout = add(*H.def, "graph.output");
  must(H.def->setLiteral(hm, "a", PropValue::ofFloat(0.5)));
  connect(*H.def, hm, "value", hout, key(hv));
  Graph S = w.net("S");
  const NodeId sg = add(*S.def, "graph.group"), so = add(*S.def, "shader.out");
  must(S.def->setGroup(sg, H.id));
  connect(*S.def, sg, key(hv), so, "surface");
  const FlatGraph c = flatten(*S.def, {so});
  test_assert(sameKey(a, c) && describeValues(a) == describeValues(c));

  /* Duplicated (other block ids), and in another Runtime whose enum items have other
   * numbers: files write enums by name, and so does the key. */
  Net n = makeNet(w, "dup");
  must(n.g.def->setParam(n.ramp, "mode", PropValue::ofEnum(1)));
  must(n.g.def->setParam(n.ramp, "attr", PropValue::ofString("uv")));
  const BlockHandle one[] = {n.g.h};
  Result<IdMap> ids = duplicateBlocks(w.lib, one);
  must(ids.status());
  GraphDef *copy = graphDefOf(w.lib, w.lib.find(ids->find(n.g.id)));
  test_assert(copy && copy != n.g.def);
  test_assert(sameKey(view(n), flatten(*copy, {n.out})));
  World w2;
  addRamp(w2, 40);
  Net n2 = makeNet(w2, "dup");
  must(n2.g.def->setParam(n2.ramp, "mode", PropValue::ofEnum(41)));
  must(n2.g.def->setParam(n2.ramp, "attr", PropValue::ofString("uv")));
  test_assert(sameKey(view(n), view(n2)));
  must(n2.g.def->setParam(n2.ramp, "mode", PropValue::ofEnum(40)));
  test_assert(!sameKey(view(n), view(n2)));
}

/* ---- marks, cycles, the budget ---- */

void testMarks()
{
  World w;
  GraphDef &d = *w.net("net").def;
  const NodeId out = add(d, "shader.out");
  NodeState s;
  s.id = NodeId{d.newId()};
  s.typeName = "shader.late";
  s.inputs.append(SocketInfo{"a", "a", "float"});
  s.outputs.append(SocketInfo{"value", "value", "float"});
  must(d.insertNode(s));
  connect(d, s.id, "value", out, "surface");
  const FlatGraph before = flatten(d, {out});
  test_assert(nodeOf(before, s.id).unknownType && before.current(d));
  /* The kit registers late: the fallback program is replaced. */
  NodeTypeDef late("shader.late");
  late.kind(kShader).input(PropertyDef::floatProp("a")).output("value", "float");
  must(w.rt.ext<NodeTypeRegistry>().add(std::move(late)).status());
  test_assert(!before.current(d));
  const FlatGraph after = flatten(d, {out});
  test_assert(!nodeOf(after, s.id).unknownType && !sameKey(before, after));
  test_assert(after.current(d));

  /* Another kind's node; a cycle; each differs from the net without. */
  GraphDef &k = *w.net("kinds").def;
  const NodeId ko = add(k, "shader.out");
  NodeState sum;
  sum.id = NodeId{k.newId()};
  sum.typeName = "t.sum";
  must(k.restoreNode(sum));
  must(k.insertLink(LinkState{LinkId{k.newId()}, sum.id, "value", ko, "surface"}));
  const FlatGraph other = flatten(k, {ko});
  test_assert(nodeOf(other, sum.id).otherKind);
  FlatGraph unmarked = other;
  unmarked.nodes[0].otherKind = false;
  test_assert(!sameKey(other, unmarked));

  GraphDef &c = *w.net("cycle").def;
  const NodeId c1 = add(c, "shader.mix"), c2 = add(c, "shader.mix"),
               co = add(c, "shader.out");
  connect(c, c1, "value", co, "surface");
  connect(c, c2, "value", c1, "a");
  must(c.insertLink(LinkState{LinkId{c.newId()}, c1, "value", c2, "b"}));
  const FlatGraph cyc = flatten(c, {co});
  test_assert(cyc.errors.size() == 1 && nodeOf(cyc, c1).cycle == 0);
  FlatGraph uncycled = cyc;
  for (FlatNode &n : uncycled.nodes) {
    n.cycle = -1;
  }
  test_assert(!sameKey(cyc, uncycled));

  /* Over the budget, every view is the one error: one key. */
  const NodeId g = add(c, "graph.group");
  Graph G = w.net("G");
  must(c.setGroup(g, G.id));
  const int64_t v = addSocket(*G.def, SocketSide::Output, "v", "float");
  connect(
      *G.def, add(*G.def, "shader.mix"), "value", add(*G.def, "graph.output"), key(v));
  connect(c, g, key(v), c2, "b");
  Result<FlatGraph> over = flattenGraph(c, std::vector<NodeId>{co}, 0);
  must(over.status());
  test_assert(over->errors.size() == 1 && over->nodes.size() == 0);
  test_assert(over->maxFrames == 0 && !sameKey(cyc, *over) && over->current(c));
  GraphDef &o2 = *w.net("over2").def;
  const NodeId g2 = add(o2, "graph.group"), o2o = add(o2, "shader.out");
  must(o2.setGroup(g2, G.id));
  connect(o2, g2, key(v), o2o, "surface");
  Result<FlatGraph> over2 = flattenGraph(o2, std::vector<NodeId>{o2o}, 0);
  must(over2.status());
  /* o2's group is a reference, which moved the Library's epoch. */
  test_assert(sameKey(*over, *over2) && !over->current(c));
  FlatGraph empty = *over;
  empty.errors.clear();
  test_assert(!sameKey(*over, empty));
}

/* ---- what the key holds, field by field ---- */

/*
 * Every record kind: R holds a group of G (x and v colors, v read by a float), a ramp with
 * each sort of param, a closure left unlinked, an input of the root's interface, a node
 * of another kind, an unknown node, an unregistered socket type on a chain, a group whose
 * def was deleted, and a cycle.
 */
struct Everything {
  Graph R;
  NodeId out, mat;
};

Everything everything(World &w)
{
  Graph G = w.net("G");
  const int64_t x = addSocket(*G.def, SocketSide::Input, "x", "color");
  const int64_t v = addSocket(*G.def, SocketSide::Output, "v", "color");
  const NodeId gi = add(*G.def, "graph.input"), go = add(*G.def, "graph.output"),
               tint = add(*G.def, "shader.tint");
  connect(*G.def, gi, key(x), tint, "c");
  connect(*G.def, tint, "c", go, key(v));
  InterfaceSocket odd;
  odd.id = G.def->newId();
  odd.name = "odd";
  odd.typeName = "nope.type";
  must(G.def->restoreInterface(SocketSide::Output, odd, 1));
  must(G.def->insertLink(LinkState{LinkId{G.def->newId()}, tint, "c", go, key(odd.id)}));

  Graph R = w.net("R");
  GraphDef &d = *R.def;
  const int64_t rough = addSocket(d, SocketSide::Input, "rough", "float");
  must(d.setInterfaceDefault(rough, PropValue::ofFloat(0.25)));
  const NodeId in = add(d, "graph.input"), g = add(d, "graph.group"),
               ramp = add(d, "shader.ramp"), add3 = add(d, "shader.add3"),
               mat = add(d, "shader.material"), out = add(d, "shader.out"),
               mix = add(d, "shader.mix"), c1 = add(d, "shader.mix"),
               c2 = add(d, "shader.mix");
  must(d.setGroup(g, G.id));
  must(d.setLiteral(g, key(x), PropValue::ofVec3(0.5, 0.25, 1)));
  connect(d, g, key(v), ramp, "a"); /* color, float */
  must(d.setParam(ramp, "mode", PropValue::ofEnum(1)));
  must(d.setParam(ramp, "attr", PropValue::ofString("uv")));
  must(d.setParam(ramp, "stops", floats({0, 1})));
  const BlockId thing = idOf(w.lib, newThing(w.lib, "thing", 1));
  must(d.setParam(ramp, "image", pointerTo(thing, kThingStruct)));
  connect(d, ramp, "value", add3, "a");
  connect(d, in, key(rough), add3, "b");
  must(d.insertLink(LinkState{LinkId{d.newId()}, g, key(odd.id), mix, "a"}));
  connect(d, mix, "value", mat, "alpha");
  connect(d, add3, "value", out, "surface");
  NodeState sum;
  sum.id = NodeId{d.newId()};
  sum.typeName = "t.sum";
  must(d.restoreNode(sum));
  must(d.insertLink(LinkState{LinkId{d.newId()}, sum.id, "value", mix, "b"}));
  /* A group whose def was deleted: an error that isn't a cycle. */
  Graph X = w.net("X");
  const int64_t xv = addSocket(*X.def, SocketSide::Output, "v", "float");
  connect(
      *X.def, add(*X.def, "shader.mix"), "value", add(*X.def, "graph.output"), key(xv));
  const NodeId gx = add(d, "graph.group");
  must(d.setGroup(gx, X.id));
  must(d.insertLink(LinkState{LinkId{d.newId()}, gx, key(xv).c_str(), sum.id, "b"}));
  d.sockets(*d.node(gx), SocketSide::Output); /* known before it goes */
  must(w.lib.markDeleted(X.h));
  NodeState gone;
  gone.id = NodeId{d.newId()};
  gone.typeName = "shader.gone";
  gone.inputs.append(SocketInfo{"p", "p", "float"});
  gone.outputs.append(SocketInfo{"q", "q", "float"});
  gone.params.append(NodeValue{"k", PropValue::ofInt(3)});
  must(d.insertNode(gone));
  must(d.insertLink(LinkState{LinkId{d.newId()}, gone.id, "q", add3, "c"}));
  connect(d, c1, "value", sum.id, "a");
  connect(d, c2, "value", c1, "a");
  must(d.insertLink(LinkState{LinkId{d.newId()}, c1, "value", c2, "a"}));
  must(d.setLabel(ramp, "a label"));
  return Everything{R, out, mat};
}

/* `out` is the second root, so that the roots' list has two entries. */
FlatGraph everythingView(const Everything &e)
{
  return flatten(*e.R.def, {e.mat, e.out});
}

/* Each state, record and mark is there, so each field below is one the key could miss. */
void checkEverything(const FlatGraph &f)
{
  int states[6] = {}, params[3] = {};
  bool other = false, unknown = false, cycle = false, unregistered = false;
  for (const FlatNode &n : f.nodes) {
    other = other || n.otherKind;
    unknown = unknown || n.unknownType;
    cycle = cycle || n.cycle >= 0;
    for (const FlatInput &in : n.inputs) {
      states[int(in.state)]++;
      for (const SocketType *t : in.chain) {
        unregistered = unregistered || !t;
      }
    }
    for (const FlatParam &p : n.params) {
      params[p.pointer ? 2 : p.structural ? 0 : 1]++;
    }
  }
  for (int i = 0; i < 6; i++) {
    if (states[i] == 0) {
      printf("no input of state %d\n", i);
    }
    test_assert(states[i] > 0);
  }
  test_assert(params[0] > 0 && params[1] > 0 && params[2] > 0);
  test_assert(other && unknown && cycle && unregistered && f.roots.size() == 2);
}

void testFields()
{
  World w;
  addRamp(w);
  Everything e = everything(w);
  const FlatGraph f = everythingView(e);
  checkEverything(f);
  /* Each kind of value, the root's interface default among them. */
  int kinds[4] = {};
  for (const FlatValue &v : f.values()) {
    kinds[int(v.kind)]++;
    if (v.kind == FlatValue::Kind::RootInterface) {
      test_assert(v.interfaceIndex == 0 && v.value.asFloat() == 0.25 &&
                  f.nodes[v.node].inputs[v.index].state == State::RootInterface);
    }
  }
  test_assert(kinds[0] == 2 && kinds[1] > 0 && kinds[2] == 1 && kinds[3] == 1);
  const Bytes key = f.structureKey();
  auto firstOf = [&](FlatInput::State s) -> std::pair<int, int> {
    for (int n = 0; n < int(f.nodes.size()); n++) {
      for (int i = 0; i < int(f.nodes[n].inputs.size()); i++) {
        if (f.nodes[n].inputs[i].state == s) {
          return {n, i};
        }
      }
    }
    return {-1, -1};
  };
  auto paramOf = [&](bool pointer, bool structural) -> std::pair<int, int> {
    for (int n = 0; n < int(f.nodes.size()); n++) {
      for (int i = 0; i < int(f.nodes[n].params.size()); i++) {
        const FlatParam &p = f.nodes[n].params[i];
        if (p.pointer == pointer && p.structural == structural) {
          return {n, i};
        }
      }
    }
    return {-1, -1};
  };
  const auto linked = firstOf(State::Linked), value = firstOf(State::Value),
             iface = firstOf(State::RootInterface), nothing = firstOf(State::Nothing);
  /* An error that isn't a cycle, so that its kind is all that names it. */
  std::pair<int, int> error{-1, -1}, cycleAt{-1, -1};
  for (int n = 0; n < int(f.nodes.size()); n++) {
    for (int i = 0; i < int(f.nodes[n].inputs.size()); i++) {
      const FlatInput &x = f.nodes[n].inputs[i];
      if (x.state == State::Error) {
        (f.errors[x.error].kind == FlatError::Kind::Cycle ? cycleAt : error) = {n, i};
      }
    }
  }
  test_assert(error.first >= 0 && cycleAt.first >= 0);
  const auto structural = paramOf(false, true), valued = paramOf(false, false),
             pointer = paramOf(true, false);
  using Edit = std::function<void(FlatGraph &)>;
  auto in = [](FlatGraph &g, std::pair<int, int> at) -> FlatInput & {
    return g.nodes[at.first].inputs[at.second];
  };
  auto pa = [](FlatGraph &g, std::pair<int, int> at) -> FlatParam & {
    return g.nodes[at.first].params[at.second];
  };
  const SocketType *vec2 = w.type("vec2");
  const std::vector<std::pair<const char *, Edit>> inKey = {
      {"kind", [](FlatGraph &g) { g.kind = "other"; }},
      {"a root", [](FlatGraph &g) { g.roots[0] = g.roots[1]; }},
      {"the roots' count", [](FlatGraph &g) { g.roots.append(0); }},
      {"a type name", [](FlatGraph &g) { g.nodes[0].typeName = "shader.mixx"; }},
      {"a stored version", [](FlatGraph &g) { g.nodes[0].typeVersion++; }},
      {"a registered version",
       [&](FlatGraph &g) {
         for (FlatNode &n : g.nodes) {
           n.type = n.type ? nullptr : n.type;
         }
       }},
      {"unknown", [](FlatGraph &g) { g.nodes[0].unknownType = !g.nodes[0].unknownType; }},
      {"role", [](FlatGraph &g) { g.nodes[0].role = NodeRole::Foreach; }},
      {"an input key", [&](FlatGraph &g) { in(g, linked).key = "zz"; }},
      {"an input type", [&](FlatGraph &g) { in(g, value).type = vec2; }},
      {"a state", [&](FlatGraph &g) { in(g, value).state = State::Nothing; }},
      {"a linked node", [&](FlatGraph &g) { in(g, linked).node++; }},
      {"a linked output", [&](FlatGraph &g) { in(g, linked).output++; }},
      {"a chain step", [&](FlatGraph &g) { in(g, linked).chain.append(vec2); }},
      {"a chain type", [&](FlatGraph &g) { in(g, linked).chain[0] = vec2; }},
      {"a chain's unregistered type",
       [&](FlatGraph &g) { in(g, linked).chain[0] = nullptr; }},
      {"an interface index", [&](FlatGraph &g) { in(g, iface).interfaceIndex++; }},
      {"an interface chain", [&](FlatGraph &g) { in(g, iface).chain.append(vec2); }},
      {"an error's kind",
       [&](FlatGraph &g) {
         g.errors[in(g, error).error].kind = FlatError::Kind::Conversion;
       }},
      {"an output key", [](FlatGraph &g) { g.nodes[0].outputs[0].key = "zz"; }},
      {"an output type", [&](FlatGraph &g) { g.nodes[0].outputs[0].type = vec2; }},
      {"an output count", [](FlatGraph &g) { g.nodes[0].outputs.clear(); }},
      {"a param name", [&](FlatGraph &g) { pa(g, structural).name = "zz"; }},
      {"a structural value",
       [&](FlatGraph &g) { pa(g, structural).value = PropValue(); }},
      {"structural or not", [&](FlatGraph &g) { pa(g, structural).structural = false; }},
      {"a value param's type",
       [&](FlatGraph &g) { pa(g, valued).value = PropValue::ofString("x"); }},
      {"a pointer's presence", [&](FlatGraph &g) { pa(g, pointer).target = BlockId(); }},
      {"a pointer's type", [&](FlatGraph &g) { pa(g, pointer).targetType = TypeId(); }},
      {"a node", [](FlatGraph &g) { g.nodes.remove_at(0); }},
  };
  for (const auto &[what, edit] : inKey) {
    FlatGraph g = f;
    edit(g);
    if (sameBytes(key, g.structureKey())) {
      printf("not in the key: %s\n", what);
    }
    test_assert(!sameBytes(key, g.structureKey()));
  }
  NodePath elsewhere;
  elsewhere.node = NodeId{999};
  const std::vector<std::pair<const char *, Edit>> notInKey = {
      {"a path", [&](FlatGraph &g) { g.nodes[0].at = elsewhere; }},
      {"a value", [&](FlatGraph &g) { in(g, value).value = GraphValue::ofFloat(123); }},
      {"from", [&](FlatGraph &g) { in(g, value).from = From::TypeDefault; }},
      {"origin", [&](FlatGraph &g) { in(g, value).origin = elsewhere; }},
      {"an interface id", [&](FlatGraph &g) { in(g, iface).interfaceId = 5; }},
      {"an interface default",
       [&](FlatGraph &g) { in(g, iface).value = GraphValue::ofFloat(9); }},
      {"a value's chain", [&](FlatGraph &g) { in(g, value).chain.append(vec2); }},
      {"luminance",
       [&](FlatGraph &g) { in(g, value).luminance = !in(g, value).luminance; }},
      {"nothing's value", [&](FlatGraph &g) { in(g, nothing).value = GraphValue(); }},
      {"a value param's value",
       [&](FlatGraph &g) { pa(g, valued).value = PropValue::ofFloat(0.125); }},
      {"isSet",
       [&](FlatGraph &g) { pa(g, structural).isSet = !pa(g, structural).isSet; }},
      {"a pointer's block",
       [&](FlatGraph &g) { pa(g, pointer).target = BlockId{ClientId{}, LocalId{1, 2}}; }},
      {"an error's text", [&](FlatGraph &g) { g.errors[0].status = Status(); }},
      {"an error's place", [&](FlatGraph &g) { g.errors[0].at = elsewhere; }},
      {"warnings", [](FlatGraph &g) { g.warnings.clear(); }},
      {"what it was made from",
       [](FlatGraph &g) {
         g.sources.clear();
         g.nodeTypes = g.socketTypes = g.kinds = g.epoch = 0;
         g.groups = 0;
         g.maxFrames = 1;
       }},
  };
  for (const auto &[what, edit] : notInKey) {
    FlatGraph g = f;
    edit(g);
    if (!sameBytes(key, g.structureKey())) {
      printf("in the key: %s\n", what);
    }
    test_assert(sameBytes(key, g.structureKey()));
  }
}

/* ---- bytes that can't collide ---- */

/* A view of one node, of a type no one registered, whose params are set below. */
FlatGraph oneNode(World &w)
{
  FlatGraph f = flatten(*w.net("x").def, {});
  f.nodes.append(FlatNode());
  f.nodes[0].typeName = "t";
  f.nodes[0].unknownType = true;
  return f;
}

FlatParam structuralParam(const char *name, PropValue v)
{
  FlatParam p;
  p.name = name;
  p.value = std::move(v);
  return p;
}

void testInjective()
{
  World w;
  /* Names that are prefixes: "ab" = "" and "a" = "b". */
  FlatGraph a = oneNode(w), b = oneNode(w);
  a.nodes[0].params.append(structuralParam("ab", PropValue::ofString("")));
  b.nodes[0].params.append(structuralParam("a", PropValue::ofString("b")));
  test_assert(!sameBytes(a.structureKey(), b.structureKey()));
  /* A value whose bytes are those of the next record: one param, or two. */
  auto bytes = [](std::string text) {
    return PropValue::ofBytes(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t *>(text.data()), text.size()));
  };
  FlatGraph two = oneNode(w);
  two.nodes[0].params.append(structuralParam("p", bytes("x")));
  two.nodes[0].params.append(structuralParam("q", bytes("y")));
  const Bytes k2 = two.structureKey();
  /* The second record's bytes: oneNode's key ends with the count of params and the count
   * of loose errors, and a record goes between them. */
  FlatGraph probe = oneNode(w);
  probe.nodes[0].params.append(structuralParam("q", bytes("y")));
  const Bytes kp = probe.structureKey(), k0 = oneNode(w).structureKey();
  const std::string tail(reinterpret_cast<const char *>(kp.data()) + k0.size() - 4,
                         size_t(kp.size() - k0.size()));
  FlatGraph one = oneNode(w);
  one.nodes[0].params.append(structuralParam("p", bytes("x" + tail)));
  test_assert(!sameBytes(k2, one.structureKey()));
  /* As long, and the same bytes but for the counts: of params, and of p's bytes. */
  test_assert(k2.size() == one.structureKey().size() && tail.size() > 8);
  /* Struct names and list items alike. */
  FlatGraph l1 = oneNode(w), l2 = oneNode(w);
  l1.nodes[0].params.append(structuralParam("l", floats({1, 2})));
  l2.nodes[0].params.append(structuralParam("l", floats({1})));
  l2.nodes[0].params.append(structuralParam("l", floats({2})));
  test_assert(!sameBytes(l1.structureKey(), l2.structureKey()));
  /* An empty chain, a chain with an unregistered type, a chain of one: all others. */
  FlatGraph c[3] = {oneNode(w), oneNode(w), oneNode(w)};
  for (FlatGraph &g : c) {
    FlatInput in;
    in.key = "i";
    in.state = State::Linked;
    in.node = 0;
    in.output = 0;
    g.nodes[0].inputs.append(in);
  }
  c[1].nodes[0].inputs[0].chain.append(nullptr);
  c[2].nodes[0].inputs[0].chain.append(w.type("float"));
  test_assert(!sameBytes(c[0].structureKey(), c[1].structureKey()) &&
              !sameBytes(c[1].structureKey(), c[2].structureKey()) &&
              !sameBytes(c[0].structureKey(), c[2].structureKey()));
  /* A type that isn't registered and one that is, of one name. */
  FlatGraph o1 = oneNode(w), o2 = oneNode(w);
  o1.nodes[0].outputs.append(FlatOutput{"o", "float", nullptr});
  o2.nodes[0].outputs.append(FlatOutput{"o", "float", w.type("float")});
  test_assert(!sameBytes(o1.structureKey(), o2.structureKey()));
  /* A node's inputs, or the next node: counts come first. */
  FlatGraph n1 = oneNode(w), n2 = oneNode(w);
  n1.nodes.append(n1.nodes[0]);
  FlatInput lone;
  lone.key = "N";
  lone.state = State::NotFollowed;
  n2.nodes[0].inputs.append(lone);
  test_assert(!sameBytes(n1.structureKey(), n2.structureKey()));
}

/* ---- hashes written down ----
 * Written from the first run, on Windows (clang-cl). The wasm gate runs this test too, so
 * the key's bytes and the hash are the same on both. A change of the key's format changes
 * them: raise kKeyFormat in flat_key.cc, and write the new ones here. */

void expectHash(const char *what, const FlatGraph &f, const char *expected)
{
  const std::string got = hex(f.structureHash());
  if (got != expected) {
    printf("%s: the hash is %s, not %s\n", what, got.c_str(), expected);
  }
  test_assert(got == expected);
}

void testConstants()
{
  World w;
  addRamp(w);
  /* mix (a = 3) -> out. */
  GraphDef &d = *w.net("fixed").def;
  const NodeId mix = add(d, "shader.mix"), out = add(d, "shader.out");
  must(d.setLiteral(mix, "a", PropValue::ofFloat(3)));
  connect(d, mix, "value", out, "surface");
  expectHash("a fixed net", flatten(d, {out}), "35d5bf517eccfdaac171f2adf7f72f35");
  Everything e = everything(w);
  const FlatGraph f = everythingView(e);
  checkEverything(f);
  expectHash("every record", f, "77a14b207e7a8a4ce635edb8655e15cf");
  Result<FlatGraph> over = flattenGraph(*e.R.def, std::vector<NodeId>{e.out}, 0);
  must(over.status());
  expectHash("over the budget", *over, "6ce2214c639065ef2f75c7371ff86f0e");
}

} // namespace

int main()
{
  testFlags();
  testValuesOnly();
  testKeysDiffer();
  testSameStructure();
  testMarks();
  testFields();
  testInjective();
  testConstants();
  return test_end();
}
