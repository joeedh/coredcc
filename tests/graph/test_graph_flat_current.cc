/* FlatGraph::current (graph/flat.h) after each sort of edit, in the def, in a group's
 * def, of the Library and of the registries: never true when a fresh view would differ.
 */
#include "flat_key_fixture.h"

#include "coredcc/api/change_bus.h"

#include <functional>
#include <string>
#include <vector>

using namespace flat_fixture;

test_init;

namespace {

/* Everything but the stamps: what a fresh view must give again while current() is true.
 */
std::string describe(const FlatGraph &f)
{
  std::string s = "roots";
  for (int r : f.roots) {
    s += " " + std::to_string(r);
  }
  s += "; groups " + std::to_string(f.groups) + "\n";
  for (const FlatNode &n : f.nodes) {
    s += std::string(n.at.toString().c_str()) + " " + n.typeName.c_str() + " v" +
         std::to_string(n.typeVersion) + " r" + std::to_string(int(n.role)) +
         (n.unknownType ? " unknown" : "") + (n.otherKind ? " other" : "") + " c" +
         std::to_string(n.cycle) + "\n";
    for (const FlatInput &in : n.inputs) {
      s += std::string("  ") + in.key.c_str() + ":" + in.typeName.c_str() + " s" +
           std::to_string(int(in.state)) + " " + std::to_string(in.node) + "." +
           std::to_string(in.output) + " [";
      for (const SocketType *t : in.chain) {
        s += std::string(t ? t->name.c_str() : "?") + " ";
      }
      s += "] " + text(in.value) + " f" + std::to_string(int(in.from)) + " " +
           in.origin.toString().c_str() + " i" + std::to_string(in.interfaceIndex) + "/" +
           std::to_string(in.interfaceId) + " e" + std::to_string(in.error) +
           (in.luminance ? " lum" : "") + "\n";
    }
    for (const FlatOutput &o : n.outputs) {
      s += std::string("  > ") + o.key.c_str() + ":" + o.typeName.c_str() + "\n";
    }
    for (const FlatParam &p : n.params) {
      s += std::string("  p ") + p.name.c_str() + " " + p.value.toString().c_str() +
           (p.isSet ? " set" : "") + (p.structural ? " s" : "") + " " +
           std::to_string(p.target.local.lo) + " " + std::to_string(p.targetType.value) +
           "\n";
    }
  }
  for (const FlatError &e : f.errors) {
    s += "error " + std::to_string(int(e.kind)) + " " + e.status.toString().c_str() +
         " " + e.at.toString().c_str() + "." + e.socket.c_str() + "\n";
  }
  for (const FlatWarning &wn : f.warnings) {
    s += "warning " + std::to_string(int(wn.kind)) + " " + wn.text.c_str() + " " +
         wn.at.toString().c_str() + "." + wn.socket.c_str() + "\n";
  }
  for (const FlatSource &src : f.sources) {
    s += "source " + std::to_string(src.serial) + " " +
         std::to_string(src.contentVersion) + "\n";
  }
  return s;
}

/*
 * R: ramp (a from g.v, image a thing) -> add3.a -> out.surface; g, a group of G (x, a
 * color -> tint -> v, a float; y, a color, passed to w, a float, so g's literal on y
 * reaches add3.c grey); the root's interface input `rough` -> add3.b; u, a group of U
 * that nothing reads.
 */
struct Scene {
  World w;
  Graph R, G, U;
  NodeId ramp, out, g, gTint, add3, u;
  int64_t x = 0, v = 0, y = 0, wv = 0, rough = 0;
  BlockId thing, other;

  Scene()
  {
    addRamp(w);
    G = w.net("G");
    x = addSocket(*G.def, SocketSide::Input, "x", "color");
    v = addSocket(*G.def, SocketSide::Output, "v", "float");
    const NodeId gi = add(*G.def, "graph.input"), go = add(*G.def, "graph.output");
    gTint = add(*G.def, "shader.tint");
    connect(*G.def, gi, key(x), gTint, "c");
    connect(*G.def, gTint, "c", go, key(v));
    y = addSocket(*G.def, SocketSide::Input, "y", "color");
    wv = addSocket(*G.def, SocketSide::Output, "w", "float");
    connect(*G.def, gi, key(y), go, key(wv));
    U = w.net("U");
    R = w.net("R");
    GraphDef &d = *R.def;
    rough = addSocket(d, SocketSide::Input, "rough", "float");
    ramp = add(d, "shader.ramp");
    out = add(d, "shader.out");
    g = add(d, "graph.group");
    add3 = add(d, "shader.add3");
    u = add(d, "graph.group");
    must(d.setGroup(g, G.id));
    must(d.setGroup(u, U.id));
    connect(d, g, key(v), ramp, "a");
    connect(d, ramp, "value", add3, "a");
    connect(d, add(d, "graph.input"), key(rough), add3, "b");
    connect(d, add3, "value", out, "surface");
    connect(d, g, key(wv), add3, "c");
    must(d.setLiteral(g, key(y), PropValue::ofVec3(0.2, 0.4, 0.6)));
    thing = idOf(w.lib, newThing(w.lib, "thing", 1));
    other = idOf(w.lib, newThing(w.lib, "other", 2));
    must(d.setParam(ramp, "image", pointerTo(thing, kThingStruct)));
  }
  FlatGraph view()
  {
    return flatten(*R.def, {out});
  }
};

/* What an edit does to a view made before it. */
enum class Expect {
  /* current() stays true, and a fresh view is the same. */
  Same,
  /* current() is false, and a fresh view has the same key. */
  Values,
  /* current() is false, and the key differs. */
  Structure,
};

int g_checked = 0;

void check(const char *what, Expect expect, std::function<void(Scene &)> edit)
{
  Scene s;
  const FlatGraph before = s.view();
  test_assert(before.current(*s.R.def));
  edit(s);
  const FlatGraph after = s.view();
  const bool current = before.current(*s.R.def);
  const bool same = describe(before) == describe(after);
  const bool sameKey = sameBytes(before.structureKey(), after.structureKey());
  const bool ok = expect == Expect::Same     ? current && same
                  : expect == Expect::Values ? !current && sameKey
                                             : !current && !sameKey;
  if (!ok || (current && !same)) {
    printf("%s: current %d, the same view %d, the same key %d\n",
           what,
           int(current),
           int(same),
           int(sameKey));
    if (!same) {
      printf(
          "before:\n%s\nafter:\n%s\n", describe(before).c_str(), describe(after).c_str());
    }
  }
  test_assert(ok && !(current && !same));
  test_assert(after.current(*s.R.def));
  g_checked++;
}

void testRootEdits()
{
  check("a literal", Expect::Values, [](Scene &s) {
    must(s.R.def->setLiteral(s.g, key(s.y), PropValue::ofVec3(1, 0, 0)));
  });
  check("a structural param", Expect::Structure, [](Scene &s) {
    must(s.R.def->setParam(s.ramp, "mode", PropValue::ofEnum(1)));
  });
  check("a value param", Expect::Values, [](Scene &s) {
    must(s.R.def->setParam(s.ramp, "factor", PropValue::ofFloat(0.25)));
  });
  check("a pointer's block", Expect::Values, [](Scene &s) {
    must(s.R.def->setParam(s.ramp, "image", pointerTo(s.other, kThingStruct)));
  });
  check("a pointer unset", Expect::Structure, [](Scene &s) {
    must(s.R.def->setParam(s.ramp, "image", PropValue()));
  });
  check("the root's interface default", Expect::Values, [](Scene &s) {
    must(s.R.def->setInterfaceDefault(s.rough, PropValue::ofFloat(0.75)));
  });
  check("a link", Expect::Structure, [](Scene &s) {
    connect(*s.R.def, s.ramp, "other", s.add3, "c");
  });
  check("an unlink", Expect::Structure, [](Scene &s) {
    must(s.R.def->unlink(s.R.def->node(s.add3)->linkInto("a")->id));
  });
  check("a node nothing reads", Expect::Values, [](Scene &s) {
    add(*s.R.def, "shader.mix");
  });
  check("the group pointed at another def", Expect::Structure, [](Scene &s) {
    must(s.R.def->setGroup(s.g, s.U.id));
  });
  /* No version moves for these: they change nothing the evaluator reads. */
  check("a position", Expect::Same, [](Scene &s) {
    must(s.R.def->setPosition(s.ramp, 10, 20));
  });
  check("a label", Expect::Same, [](Scene &s) { must(s.R.def->setLabel(s.ramp, "x")); });
  check("an extra", Expect::Same, [](Scene &s) {
    must(s.R.def->setExtra(s.ramp, "ui.color", PropValue::ofInt(3)));
  });
}

void testGroupEdits()
{
  check("a literal in the group", Expect::Values, [](Scene &s) {
    must(s.G.def->setLiteral(s.gTint, "c", PropValue::ofVec3(1, 1, 1)));
  });
  check("the group's interface default", Expect::Values, [](Scene &s) {
    must(s.G.def->setInterfaceDefault(s.x, PropValue::ofVec3(0, 1, 0)));
  });
  check("the group's interface type", Expect::Structure, [](Scene &s) {
    must(s.G.def->setInterfaceType(s.v, "vec3"));
  });
  check("a node in the group", Expect::Values, [](Scene &s) {
    add(*s.G.def, "shader.mix");
  });
  /* U: a group that nothing reads, so it isn't expanded; but a link names its socket. */
  check("an interface output of a group nothing reads", Expect::Values, [](Scene &s) {
    const int64_t uv = addSocket(*s.U.def, SocketSide::Output, "uv", "float");
    connect(*s.R.def, s.u, key(uv), s.add3, "c");
    must(s.U.def->removeInterface(uv)); /* the link stays, ignored */
    const FlatGraph before = s.view();
    test_assert(nodeOf(before, s.add3).inputs[2].state == State::Value);
    test_assert(before.current(*s.R.def));
    InterfaceSocket back;
    back.id = uv;
    back.name = "uv";
    back.typeName = "float";
    must(s.U.def->restoreInterface(SocketSide::Output, back, 0));
    test_assert(!before.current(*s.R.def));
  });
  check("a node an interior key names", Expect::Structure, [](Scene &s) {
    const NodeId later{s.U.def->newId()};
    must(s.R.def->unlink(s.R.def->node(s.add3)->linkInto("c")->id));
    must(s.R.def->insertLink(
        LinkState{LinkId{s.R.def->newId()},
                  s.u,
                  ("@" + std::to_string(later.value) + ".value").c_str(),
                  s.add3,
                  "c"}));
    const FlatGraph before = s.view();
    test_assert(nodeOf(before, s.add3).inputs[2].state == State::Value);
    NodeState n;
    n.id = later;
    n.typeName = "shader.mix";
    must(s.U.def->insertNode(n));
    test_assert(!before.current(*s.R.def));
  });
}

void testLibraryEdits()
{
  check("a block renamed", Expect::Values, [](Scene &s) {
    must(s.w.lib.rename(s.R.h, "renamed"));
  });
  check("a pointer's block deleted", Expect::Values, [](Scene &s) {
    must(s.w.lib.markDeleted(s.w.lib.find(s.thing)));
  });
  check("the group's def deleted", Expect::Structure, [](Scene &s) {
    must(s.w.lib.markDeleted(s.G.h));
  });
  check("the group's def deleted and restored", Expect::Values, [](Scene &s) {
    must(s.w.lib.markDeleted(s.G.h));
    must(s.w.lib.restoreFromHistory(s.G.h));
  });
  check("a thing changed", Expect::Same, [](Scene &s) {
    s.w.rt.ext<ChangeBus>().notify(OwnerKey::ofBlock(s.thing));
  });
  check("the runtime touched", Expect::Same, [](Scene &s) { s.w.rt.touch(); });
}

void testRegistries()
{
  check("a node type", Expect::Values, [](Scene &s) {
    NodeTypeDef t("shader.new");
    t.kind(kShader).input(PropertyDef::floatProp("a"));
    must(s.w.rt.ext<NodeTypeRegistry>().add(std::move(t)).status());
  });
  check("a kind", Expect::Values, [](Scene &s) {
    must(s.w.rt.ext<GraphKindRegistry>().add("test.another"));
  });
  /* The weights: the color literal crosses into a float, so its value changes. */
  check("the luminance weights", Expect::Values, [](Scene &s) {
    const FlatGraph before = s.view();
    must(s.w.rt.ext<SocketTypeRegistry>().setLuminanceWeights(1, 1, 1));
    const FlatGraph after = s.view();
    test_assert(describeValues(before) != describeValues(after));
    bool any = false;
    for (const FlatValue &v : after.values()) {
      any = any || v.luminance;
    }
    test_assert(any);
  });
}

} // namespace

int main()
{
  testRootEdits();
  testGroupEdits();
  testLibraryEdits();
  testRegistries();
  printf("%d edits checked\n", g_checked);
  return test_end();
}
