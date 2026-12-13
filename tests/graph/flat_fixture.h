#pragma once

/* The world of the flattenGraph tests (test_graph_flat, test_graph_flat_errors): a
 * compiled kind with a few shader-like types, an evaluated `t.sum`, and helpers. */

#include "graph_fixture.h"

#include "coredcc/graph/flat.h"
#include "coredcc/graph/kind.h"
#include "coredcc/graph/socket_type.h"

#include <string>
#include <vector>

namespace flat_fixture {

using namespace fixture;

inline constexpr const char *kShader = "test.shader";

struct Closure {
  int n = 0;
};

} // namespace flat_fixture

template <> struct coredcc::PayloadTraits<flat_fixture::Closure> {
  static constexpr const char *name = "test.Closure";
};

namespace flat_fixture {

using State = FlatInput::State;
using From = FlatInput::From;

inline Status sumKernel(NodeExecContext &ctx)
{
  return ctx.setOutput(
      0, GraphValue::ofFloat(ctx.input("a")->asFloat() + ctx.input("b")->asFloat()));
}

inline void must(const Status &s)
{
  if (!s.ok()) {
    printf("%s\n", s.toString().c_str());
  }
  test_assert(s.ok());
}

inline void remove(GraphDef &d, NodeId id)
{
  must(d.removeNode(id));
}

inline PropValue pointerTo(BlockId id, StructId type)
{
  StableRef r;
  r.owner = OwnerKey::ofBlock(id);
  r.type = type;
  return PropValue::ofPointer(r);
}

inline NodePath pathOf(NodeId id)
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
    NodeTypeDef add3("shader.add3");
    add3.kind(kShader)
        .input(PropertyDef::floatProp("a"))
        .input(PropertyDef::floatProp("b"))
        .input(PropertyDef::floatProp("c"))
        .output("value", "float");
    must(types.add(std::move(add3)).status());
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

inline FlatGraph flatten(const GraphDef &d, std::vector<NodeId> roots)
{
  Result<FlatGraph> f = flattenGraph(d, roots);
  must(f.status());
  return std::move(f).value();
}

inline const FlatNode &
nodeOf(const FlatGraph &f, NodeId id, std::vector<NodeId> groups = {})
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

inline bool chainIs(World &w, const FlatInput &in, std::vector<const char *> names)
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

inline bool hasError(const FlatGraph &f, FlatError::Kind kind, StatusCode code)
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

} // namespace flat_fixture
