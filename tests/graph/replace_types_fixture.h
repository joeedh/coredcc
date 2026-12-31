#pragma once

/* A document with a graph of the compiled kind `test.shader` and two versions of a node
 * type of it, for the tests of replacing and removing node types. */

#include "edit_fixture.h"
#include "graph_text.h"

#include "coredcc/api/library_io.h"
#include "coredcc/graph/kind.h"

#include <initializer_list>
#include <string>
#include <utility>

namespace fixture {

inline constexpr const char *kShaderKind = "test.shader";
inline constexpr const char *kMat = "mat.brick";

/* What the params `image` and `hint` point at: a graph, since those can be saved. */
inline const StructId kImage = StructId::of(kGraphDefType);

inline PropValue num(double v)
{
  return PropValue::ofFloat(v);
}
inline PropValue str(const char *s)
{
  return PropValue::ofString(s);
}

/* The item def of `stops`: a position, and an enum with these numbers. */
inline PropertyDef stopDef(int64_t keep, int64_t negate)
{
  litestl::util::Vector<PropertyDef> stop;
  stop.append(PropertyDef::floatProp("position"));
  stop.append(PropertyDef::enumProp("op").item("KEEP", keep).item("NEGATE", negate));
  return PropertyDef::structProp("stop", std::move(stop));
}

inline NodeTypeDef brickV1()
{
  NodeTypeDef t(kMat);
  t.kind(kShaderKind)
      .uiName("Brick")
      .input(PropertyDef::floatProp("a").defaultValue(num(1)))
      .input(PropertyDef::floatProp("old"))
      .output("value", "float")
      .output("gone", "float")
      .param(PropertyDef::enumProp("mode").item("ROW", 1).item("CROSS", 2))
      .param(PropertyDef::intProp("count").range(0, 8).defaultValue(PropValue::ofInt(2)))
      .param(PropertyDef::vecProp("size", 3))
      .param(PropertyDef::listProp("stops", stopDef(1, 2))
                 .defaultValue(PropValue::ofList({})))
      .param(PropertyDef::pointerProp("image", kImage))
      .param(PropertyDef::pointerProp("hint", kImage), true);
  return t;
}

/* The enums' items have other numbers and another order; `old`, `gone`, `count` and
 * `image` are gone; `b` and `extra` are new. */
inline NodeTypeDef brickV2()
{
  NodeTypeDef t(kMat);
  t.kind(kShaderKind)
      .uiName("Brick 2")
      .version(2)
      .input(PropertyDef::floatProp("b").defaultValue(num(5)))
      .input(PropertyDef::floatProp("a").defaultValue(num(9)))
      .output("value", "float")
      .param(PropertyDef::floatProp("extra").defaultValue(num(3)))
      .param(PropertyDef::enumProp("mode").item("CROSS", 1).item("NEW", 2).item("ROW", 7))
      .param(PropertyDef::vecProp("size", 3))
      .param(PropertyDef::listProp("stops", stopDef(4, 1))
                 .defaultValue(PropValue::ofList({})))
      .param(PropertyDef::pointerProp("hint", kImage), true);
  return t;
}

inline PropValue stopOf(double position, const char *op)
{
  litestl::util::Vector<PropValue::Field> f;
  f.append({litestl::util::string("position"), PropValue::ofFloat(position)});
  f.append({litestl::util::string("op"), PropValue::ofString(op)});
  return PropValue::ofStruct(std::move(f));
}
inline PropValue stopsOf(std::initializer_list<PropValue> items)
{
  litestl::util::Vector<PropValue> v;
  for (const PropValue &i : items) {
    v.append(i);
  }
  return PropValue::ofList(std::move(v));
}

using FileBytes = litestl::util::Vector<uint8_t>;

/* `brick` has version 1; `sum` is a type without params, which stays. */
struct MatDoc : Doc {
  Graph g;
  NodeId n, sum;

  explicit MatDoc(bool withBrick = true)
  {
    test_assert(rt.ext<GraphKindRegistry>().add(kShaderKind).ok());
    NodeTypeDef add2("mat.sum");
    add2.kind(kShaderKind)
        .input(PropertyDef::floatProp("a"))
        .input(PropertyDef::floatProp("b"))
        .output("value", "float");
    test_assert(types().add(std::move(add2)).ok());
    if (withBrick) {
      test_assert(types().add(brickV1()).ok());
    }
  }
  NodeTypeRegistry &types()
  {
    return rt.ext<NodeTypeRegistry>();
  }
  /* The graph `g` with a brick node `n`, and a node `sum`. */
  void makeNodes()
  {
    Result<BlockHandle> h = newGraph(lib, "g", kShaderKind);
    test_assert(h.ok());
    g = Graph{*h, idOf(lib, *h), graphDefOf(lib, *h)};
    lib.setFlag(g.h, BlockFlags::Root, true);
    n = add(*g.def, kMat);
    sum = add(*g.def, "mat.sum");
  }
  void replaceBrick(NodeTypeDef def)
  {
    const Result<const NodeType *> t = types().replace(std::move(def));
    if (!t.ok()) {
      printf("replace: %s\n", t.status().toString().c_str());
    }
    test_assert(t.ok() && types().find(kMat) == *t);
  }
  void removeBrick()
  {
    const Status s = types().remove(kMat);
    if (!s.ok()) {
      printf("remove: %s\n", s.toString().c_str());
    }
    test_assert(s.ok() && !types().find(kMat));
  }
  const GraphNode &node() const
  {
    return *g.def->node(n);
  }
  std::string path(const char *rest, NodeId at = {})
  {
    return "graphs[\"g\"].nodes[#" + std::to_string((at ? at : n).value) + "]." + rest;
  }
  void write(const char *rest, const PropValue &v)
  {
    const Status s = set(path(rest), v);
    if (!s.ok()) {
      printf("%s: %s\n", rest, s.toString().c_str());
    }
    test_assert(s.ok());
  }
  /* What the node stores for a param or an input, in any form. */
  PropValue stored(bool param, const char *name)
  {
    const NodeValues v = GraphDef::valuesOf(node(), param, name);
    return v.size() == 1 ? v[0].value : PropValue();
  }
  std::string text() const
  {
    return describe(*g.def, true);
  }
  FileBytes save() const
  {
    Result<FileBytes> b = saveLibrary(lib);
    if (!b.ok()) {
      printf("save: %s\n", b.status().toString().c_str());
    }
    test_assert(b.ok());
    return *b;
  }
  /* Loads a file with the graph that makeNodes made. */
  void load(const FileBytes &bytes, NodeId brick, NodeId other)
  {
    const Result<LoadReport> r =
        loadLibrary(ctx, std::span<const uint8_t>(bytes.data(), size_t(bytes.size())));
    test_assert(r.ok() && r->issues.total == 0);
    lib.forEach([&](BlockHandle h, const Datablock &b) {
      if (strcmp(b.name().c_str(), "g") == 0) {
        g = Graph{h, b.id(), graphDefOf(lib, h)};
      }
    });
    test_assert(g.def);
    n = brick;
    sum = other;
  }
};

inline BlockHandle newImage(Library &lib, const char *name, bool root = true)
{
  const BlockHandle h = makeGraph(lib, name).h;
  lib.setFlag(h, BlockFlags::Root, root);
  return h;
}

inline bool sameBytes(const FileBytes &a, const FileBytes &b)
{
  return a.size() == b.size() && memcmp(a.data(), b.data(), size_t(a.size())) == 0;
}

} // namespace fixture
