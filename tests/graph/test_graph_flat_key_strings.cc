/* A string on a socket is structure (graph/flat.h): a program can't take one as a
 * uniform. A Value input's string and a RootInterface's string default are in the key and
 * not in values(); a constant converted to a string is keyed by the string it became, and
 * a string converted to a number is a value. An enum socket's value is a string too, the
 * key of its item. */
#include "flat_key_fixture.h"

#include <cstdlib>
#include <string>

using namespace flat_fixture;

test_init;

namespace {

/* `shader.attr`: reads the attribute named by its string input. */
void addAttr(World &w)
{
  NodeTypeDef a("shader.attr");
  a.kind(kShader)
      .input(PropertyDef::stringProp("name").defaultValue(PropValue::ofString("uv")))
      .output("value", "float");
  must(w.rt.ext<NodeTypeRegistry>().add(std::move(a)).status());
}

Status floatToString(const GraphValue &in, GraphValue &out)
{
  char s[32];
  snprintf(s, sizeof(s), "%g", in.asFloat());
  out = GraphValue::ofString(s);
  return Status();
}

Status stringToFloat(const GraphValue &in, GraphValue &out)
{
  out = GraphValue::ofFloat(atof(in.asString().c_str()));
  return Status();
}

bool sameKey(const FlatGraph &a, const FlatGraph &b)
{
  const bool same = sameBytes(a.structureKey(), b.structureKey());
  test_assert(same == (a.structureHash() == b.structureHash()));
  return same;
}

bool hasString(const FlatGraph &f)
{
  for (const FlatValue &v : f.values()) {
    if (v.value.type() == GraphValue::Type::String) {
      return true;
    }
  }
  return false;
}

/* attr (name = `name`, or never set) -> out. */
FlatGraph direct(World &w, const char *name)
{
  Graph g = w.net("direct");
  const NodeId a = add(*g.def, "shader.attr"), o = add(*g.def, "shader.out");
  if (name) {
    must(g.def->setLiteral(a, "name", PropValue::ofString(name)));
  }
  connect(*g.def, a, "value", o, "surface");
  return flatten(*g.def, {o});
}

void testLiteral()
{
  World w;
  addAttr(w);
  const FlatGraph uv = direct(w, "uv"), col = direct(w, "Col");
  test_assert(!sameKey(uv, col));
  test_assert(uv.values().size() == 0 && col.values().size() == 0);
  /* Set to the default, and never set. */
  const FlatGraph unset = direct(w, nullptr);
  test_assert(sameKey(uv, unset) && uv.values().size() == 0);
  test_assert(sameKey(uv, direct(w, "uv")));
}

/* The root's interface input `s`, a string whose default is `def`, -> attr -> out. */
FlatGraph rootDefault(World &w, const char *def)
{
  Graph g = w.net("root");
  const int64_t s = addSocket(*g.def, SocketSide::Input, "s", "string");
  must(g.def->setInterfaceDefault(s, PropValue::ofString(def)));
  const NodeId in = add(*g.def, "graph.input"), a = add(*g.def, "shader.attr"),
               o = add(*g.def, "shader.out");
  connect(*g.def, in, key(s), a, "name");
  connect(*g.def, a, "value", o, "surface");
  const FlatGraph f = flatten(*g.def, {o});
  test_assert(nodeOf(f, a).inputs[0].state == State::RootInterface);
  return f;
}

void testRootDefault()
{
  World w;
  addAttr(w);
  const FlatGraph a = rootDefault(w, "a"), b = rootDefault(w, "b");
  test_assert(!sameKey(a, b) && sameKey(a, rootDefault(w, "a")));
  test_assert(a.values().size() == 0 && !hasString(a));
}

/* A group whose interface input `x`, of type `from`, feeds `node`'s input `input`; the
 * group node's literal for x is `literal`, and the group's output v goes to out. */
FlatGraph throughGroup(World &w,
                       const char *from,
                       const char *node,
                       const char *input,
                       const PropValue &literal)
{
  Graph G = w.net("G");
  const int64_t x = addSocket(*G.def, SocketSide::Input, "x", from);
  const int64_t v = addSocket(*G.def, SocketSide::Output, "v", "float");
  const NodeId gi = add(*G.def, "graph.input"), n = add(*G.def, node),
               go = add(*G.def, "graph.output");
  connect(*G.def, gi, key(x), n, input);
  connect(*G.def, n, "value", go, key(v));
  Graph R = w.net("R");
  const NodeId g = add(*R.def, "graph.group"), o = add(*R.def, "shader.out");
  must(R.def->setGroup(g, G.id));
  must(R.def->setLiteral(g, key(x), literal));
  connect(*R.def, g, key(v), o, "surface");
  const FlatGraph f = flatten(*R.def, {o});
  test_assert(nodeOf(f, n, {g}).inputs[0].state == State::Value);
  return f;
}

void testChain()
{
  World w;
  addAttr(w);
  SocketTypeRegistry &sockets = w.rt.ext<SocketTypeRegistry>();
  must(sockets.addConversion("float", "string", floatToString));
  must(sockets.addConversion("string", "float", stringToFloat));
  /* A float made a string: keyed by the string, as if the string had been given. */
  const FlatGraph one = throughGroup(
                      w, "float", "shader.attr", "name", PropValue::ofFloat(1)),
                  two = throughGroup(
                      w, "float", "shader.attr", "name", PropValue::ofFloat(2));
  test_assert(!sameKey(one, two) && one.values().size() == 0);
  test_assert(sameKey(one, direct(w, "1")) && !sameKey(one, direct(w, "uv")));
  /* A string made a float: a value. */
  const FlatGraph three = throughGroup(
                      w, "string", "shader.mix", "a", PropValue::ofString("3")),
                  four = throughGroup(
                      w, "string", "shader.mix", "a", PropValue::ofString("4"));
  test_assert(sameKey(three, four) && sameShape(three, four));
  const litestl::util::Vector<FlatValue> v3 = three.values(), v4 = four.values();
  test_assert(v3.size() == 2 && v3[0].value.asFloat() == 3 && v4[0].value.asFloat() == 4);
}

/* `shader.side`, whose input has an enum type. The items' order and numbers are the
 * caller's; the default is LEFT. */
struct Sides : World {
  explicit Sides(bool reversed)
  {
    PropertyDef items = PropertyDef::enumProp("item");
    if (reversed) {
      items.item("BOTH", 9).item("RIGHT", 0).item("LEFT", 5);
    } else {
      items.item("LEFT", 0).item("RIGHT", 1).item("BOTH", 2);
    }
    items.defaultValue(PropValue::ofEnum(reversed ? 5 : 0));
    must(rt.ext<SocketTypeRegistry>().addEnumType("t.side", items).status());
    NodeTypeDef s("shader.side");
    s.kind(kShader).enumInput("side", "t.side").output("value", "float");
    must(rt.ext<NodeTypeRegistry>().add(std::move(s)).status());
  }
};

/* side (a literal, or never set) -> out. */
FlatGraph sideLiteral(World &w, const PropValue &side)
{
  Graph g = w.net("side");
  const NodeId s = add(*g.def, "shader.side"), o = add(*g.def, "shader.out");
  if (!side.isUndefined()) {
    must(g.def->setLiteral(s, "side", side));
  }
  connect(*g.def, s, "value", o, "surface");
  return flatten(*g.def, {o});
}

void testEnums()
{
  Sides w(false), reversed(true);
  const PropValue left = PropValue::ofString("LEFT"),
                  right = PropValue::ofString("RIGHT"),
                  both = PropValue::ofString("BOTH");
  const FlatGraph l = sideLiteral(w, left), r = sideLiteral(w, right);
  /* It differs by item, and holds the item and not how it was given. */
  test_assert(!sameKey(l, r) && !sameKey(l, sideLiteral(w, both)));
  test_assert(sameKey(l, sideLiteral(w, PropValue())));
  test_assert(sameKey(r, sideLiteral(w, PropValue::ofEnum(1))));
  test_assert(l.values().size() == 0 && r.values().size() == 0);
  /* Another order and other numbers of the items give the same keys. */
  test_assert(sameKey(l, sideLiteral(reversed, left)));
  test_assert(sameKey(l, sideLiteral(reversed, PropValue())));
  test_assert(sameKey(r, sideLiteral(reversed, PropValue::ofEnum(0))));
  test_assert(!sameKey(l, sideLiteral(reversed, both)));
  /* Through a group's input. */
  const FlatGraph a = throughGroup(w, "t.side", "shader.side", "side", left),
                  b = throughGroup(w, "t.side", "shader.side", "side", right);
  test_assert(sameKey(a, l) && sameKey(b, r));
  test_assert(sameKey(b, throughGroup(reversed, "t.side", "shader.side", "side", right)));
}

} // namespace

int main()
{
  testLiteral();
  testRootDefault();
  testChain();
  testEnums();
  return test_end();
}
