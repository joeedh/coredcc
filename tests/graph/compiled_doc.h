#pragma once

/* A compiled def with what a reader of compiled defs meets, in the world of the
 * flattenGraph tests: for test_graph_kind_topology and test_graph_check. */

#include "flat_fixture.h"

namespace flat_fixture {

/* `@<node>.<key>`, a key of a node inside a group's def. */
inline std::string interiorKey(NodeId node, std::string_view key)
{
  return "@" + std::to_string(node.value) + "." + std::string(key);
}

/*
 * A compiled def, `root`, of the nodes in this order:
 * - `input` (graph.input, the interface input x) into `mix1.a`;
 * - `mix1` into `out.surface` (shader.out: no outputs) and into the group's input `i`;
 * - `group`, on the compiled def `inner`: i into `innerMix.a`, `innerMix` into o;
 * - `mix2.a` reads the group's o; `mix3.a` reads `@innerMix.value`, an interior output;
 * - `image` (shader.image, with the param `mode`), linked to nothing.
 * `root` has no graph.output; `inner` has one.
 */
struct CompiledDoc {
  Graph root, inner;
  int64_t x = 0, i = 0, o = 0;
  NodeId innerIn, innerMix, innerOut;
  NodeId input, mix1, out, group, mix2, mix3, image;

  explicit CompiledDoc(World &w) : root(w.net("root")), inner(w.net("inner"))
  {
    GraphDef &g = *inner.def;
    i = addSocket(g, SocketSide::Input, "i", "float");
    o = addSocket(g, SocketSide::Output, "o", "float");
    innerIn = add(g, kGraphInputType);
    innerMix = add(g, "shader.mix");
    innerOut = add(g, kGraphOutputType);
    connect(g, innerIn, key(i), innerMix, "a");
    connect(g, innerMix, "value", innerOut, key(o));

    GraphDef &d = *root.def;
    x = addSocket(d, SocketSide::Input, "x", "float");
    input = add(d, kGraphInputType);
    mix1 = add(d, "shader.mix");
    out = add(d, "shader.out");
    group = add(d, kGraphGroupType);
    must(d.setGroup(group, inner.id));
    mix2 = add(d, "shader.mix");
    mix3 = add(d, "shader.mix");
    image = add(d, "shader.image");
    connect(d, input, key(x), mix1, "a");
    connect(d, mix1, "value", out, "surface");
    connect(d, mix1, "value", group, key(i));
    connect(d, group, key(o), mix2, "a");
    connect(d, group, interiorKey(innerMix, "value"), mix3, "a");
  }
};

} // namespace flat_fixture
