/* FlatGraph::structureKey (graph/flat.h): bytes that can't collide. Each test builds two
 * views by hand whose keys would be equal if a length, a count or a tag were missing. */
#include "flat_key_fixture.h"

#include <cstring>
#include <span>
#include <string>

using namespace flat_fixture;

test_init;

namespace {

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

/* A type name has its length first. A pair of views whose names and the bytes after them
 * coincide without it can't be built: the bytes after a name are versions and counts,
 * whose zeros no name can hold (names stop at a NUL), and the tags of the records after
 * them don't line up again. So this reads the length where it is written. */
void testNameLength()
{
  World w;
  const Bytes none = flatten(*w.net("e").def, {}).structureKey();
  for (const char *name : {"t", "shader.mix", "ab"}) {
    FlatGraph f = oneNode(w);
    f.nodes[0].typeName = name;
    const Bytes k = f.structureKey();
    /* The node is where the empty view's count of loose errors was: its tag, then the
     * name's length and the name. */
    const int at = int(none.size()) - 4;
    const uint32_t n = uint32_t(strlen(name));
    test_assert(int(k.size()) > at + 5 + int(n) && k[at] == 'N');
    if (int(k.size()) <= at + 5 + int(n)) {
      return;
    }
    const uint32_t len = uint32_t(k[at + 1]) | uint32_t(k[at + 2]) << 8 |
                         uint32_t(k[at + 3]) << 16 | uint32_t(k[at + 4]) << 24;
    test_assert(len == n && memcmp(&k[at + 5], name, n) == 0);
  }
}

} // namespace

int main()
{
  testInjective();
  testNameLength();
  return test_end();
}
