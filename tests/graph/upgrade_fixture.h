#pragma once

/* Two versions of a program with graphs of the kind `test.proc`: the old one makes a
 * file, and the new one, whose node types are others, upgrades it (graph/upgrade.h). */

#include "edit_fixture.h"

#include "coredcc/api/library_io.h"
#include "coredcc/graph/upgrade.h"
#include "coredcc/lib/block_io.h"

#include <cstdio>
#include <cstring>
#include <functional>
#include <span>
#include <string>

namespace fixture {

inline constexpr const char *kProc = "test.proc";
inline constexpr const char *kCompare = "test.compare";
using Bytes = litestl::util::Vector<uint8_t>;

/* What the new program's upgrade function runs, and how often it was called. */
inline std::function<void(GraphUpgrade &)> g_upgrade;
inline int g_calls = 0;

inline void callUpgrade(GraphUpgrade &u)
{
  g_calls++;
  if (g_upgrade) {
    g_upgrade(u);
  }
}

enum class Program { Old, New, NewWithoutFunction };

inline NodeTypeDef procType(const char *name, uint32_t version, const char *input)
{
  NodeTypeDef t(name);
  t.kind(kProc).version(version).input(PropertyDef::floatProp(input));
  return t;
}

/* `t.sweep` 2 has `path` for `curve`, and `t.cap` does part of its work. `t.grid` 2 has
 * the pointer `terrain` for `heights`. `t.gone` is removed. The item `less` is
 * `less_than`. */
inline void addProgram(Runtime &rt, Program program)
{
  const bool old = program == Program::Old;
  const auto must = [](const Status &s) {
    if (!s.ok()) {
      printf("%s\n", s.toString().c_str());
    }
    test_assert(s.ok());
  };
  must(rt.ext<GraphKindRegistry>().add(kProc,
                                       program == Program::New ? callUpgrade : nullptr));
  must(rt.ext<SocketTypeRegistry>()
           .addEnumType(kCompare,
                        PropertyDef::enumProp("item")
                            .item(old ? "less" : "less_than", 0)
                            .item("more", 1))
           .status());
  NodeTypeRegistry &types = rt.ext<NodeTypeRegistry>();
  const StructId graph = StructId::of(kGraphDefType);
  NodeTypeDef num = procType("t.num", 1, "a");
  num.output("value", "float");
  must(types.add(std::move(num)).status());
  NodeTypeDef sweep = procType("t.sweep", old ? 1 : 2, old ? "curve" : "path");
  sweep.input(PropertyDef::floatProp("scale")).output("shape", "float");
  must(types.add(std::move(sweep)).status());
  NodeTypeDef grid = procType("t.grid", old ? 1 : 2, "a");
  grid.param(PropertyDef::pointerProp(old ? "heights" : "terrain", graph))
      .param(PropertyDef::pointerProp("near", graph), true)
      .param(PropertyDef::floatProp("size"))
      .output("value", "float");
  must(types.add(std::move(grid)).status());
  NodeTypeDef other = procType(old ? "t.gone" : "t.cap", 1, old ? "a" : "shape");
  other.output("shape", "float");
  must(types.add(std::move(other)).status());
}

inline bool eq(const litestl::util::string &text, const char *expected)
{
  return strcmp(text.c_str(), expected) == 0;
}

inline bool isType(const GraphNode &n, const char *type)
{
  return eq(n.typeName(), type);
}

inline litestl::util::Vector<NodeId> nodeIds(const GraphDef &d)
{
  litestl::util::Vector<NodeId> ids;
  d.forEachNode([&](const GraphNode &n) { ids.append(n.id()); });
  return ids;
}

/* The steps of the new program. */
inline void upgradeProc(GraphUpgrade &u)
{
  const PropValue less = PropValue::ofString("less"),
                  lessThan = PropValue::ofString("less_than");
  for (const InterfaceSocket &s : u.def().interfaceSockets(SocketSide::Input)) {
    if (eq(s.typeName, kCompare) && s.defaultValue == less) {
      test_assert(u.setInterfaceDefault(s.id, lessThan).ok());
    }
  }
  for (const NodeId id : nodeIds(u.def())) {
    const GraphNode &n = *u.def().node(id);
    const bool first = n.typeVersion() == 1;
    GraphNodeChange c = std::move(u.changeOf(id)).value();
    if (isType(n, "t.gone")) {
      u.fail(id, "t.gone was removed");
      continue;
    } else if (isType(n, "t.sweep") && first) {
      c.node.typeVersion = 2;
      for (NodeValue &v : c.node.literals) {
        if (eq(v.name, "curve")) {
          v.name = "path";
        }
      }
      NodeState cap;
      cap.id = NodeId{u.freeId(uint64_t(id.value) + 1000, c)};
      cap.typeName = "t.cap";
      c.added.append(cap);
      for (LinkState &l : c.links) {
        if (l.to == id && eq(l.toKey, "curve")) {
          l.toKey = "path";
        } else if (l.from == id) {
          l.from = cap.id;
        }
      }
      const LinkId between{u.freeId(uint64_t(id.value) + 2000, c)};
      c.links.append(LinkState{between, id, "shape", cap.id, "shape"});
    } else if (isType(n, "t.grid") && first) {
      c.node.typeVersion = 2;
      for (NodeState::Ref &r : c.node.refs) {
        if (eq(r.name, "heights")) {
          r.name = "terrain";
        }
      }
    } else if (isType(n, kGraphGroupType) && c.node.literals.size() == 1 &&
               c.node.literals[0].value == less)
    {
      c.node.literals[0].value = lessThan;
    } else {
      continue;
    }
    const Status s = u.replace(c);
    if (!s.ok()) {
      printf("replace: %s\n", s.toString().c_str());
    }
    test_assert(s.ok());
  }
}

inline Graph procGraph(Library &lib, const char *name)
{
  Result<BlockHandle> h = newGraph(lib, name, kProc);
  test_assert(h.ok());
  return Graph{*h, idOf(lib, *h), graphDefOf(lib, *h)};
}

struct ProcDoc : Doc {
  explicit ProcDoc(Program program)
  {
    addProgram(rt, program);
  }
  Graph named(const char *name)
  {
    Graph g;
    lib.forEach([&](BlockHandle h, const Datablock &b) {
      if (eq(b.name(), name) && b.state() == BlockState::Live) {
        g = Graph{h, b.id(), graphDefOf(lib, h)};
      }
    });
    return g;
  }
  Bytes save()
  {
    Result<Bytes> b = saveLibrary(lib);
    test_assert(b.ok());
    return *b;
  }
  void load(const Bytes &bytes)
  {
    Result<LoadReport> r =
        loadLibrary(ctx, std::span(bytes.data(), size_t(bytes.size())));
    test_assert(r.ok() && r->issues.total == 0);
    test_assert(lib.auditRelations().ok());
  }
  BlockPayload payload(BlockHandle h)
  {
    Result<BlockPayload> p = writePayload(lib, h);
    test_assert(p.ok());
    return std::move(p).value();
  }
};

inline bool same(const Bytes &a, const Bytes &b)
{
  return a.size() == b.size() && memcmp(a.data(), b.data(), size_t(a.size())) == 0;
}

/* The old program's document. `main` is its root. It uses `inner` as a group, and points
 * at `hills` (strongly, and nothing else does) and at `pond` (weakly). */
struct OldContent {
  Graph main, inner, hills, pond;
  NodeId num, sweep, grid, gone, group, innerSweep;
  LinkId numSweep, sweepGrid, sweepGone;
  int64_t mode = 0, x = 0, y = 0;

  explicit OldContent(ProcDoc &d)
      : main(procGraph(d.lib, "main")), inner(procGraph(d.lib, "inner")),
        hills(makeGraph(d.lib, "hills")), pond(makeGraph(d.lib, "pond"))
  {
    d.lib.setFlag(main.h, BlockFlags::Root, true);
    d.lib.setFlag(pond.h, BlockFlags::FakeUser, true);
    GraphDef &in = *inner.def, &m = *main.def;
    const PropValue less = PropValue::ofString("less");
    mode = addSocket(in, SocketSide::Input, "mode", kCompare);
    x = addSocket(in, SocketSide::Input, "x", "float");
    y = addSocket(in, SocketSide::Output, "y", "float");
    test_assert(in.setInterfaceDefault(mode, less).ok());
    innerSweep = add(in, "t.sweep");
    connect(in, add(in, kGraphInputType), key(x), innerSweep, "curve");
    connect(in, innerSweep, "shape", add(in, kGraphOutputType), key(y));

    num = add(m, "t.num");
    sweep = add(m, "t.sweep");
    grid = add(m, "t.grid");
    gone = add(m, "t.gone");
    group = add(m, kGraphGroupType);
    test_assert(m.setLiteral(sweep, "scale", PropValue::ofFloat(3)).ok());
    test_assert(m.setLiteral(sweep, "curve", PropValue::ofFloat(5)).ok());
    test_assert(m.useLiteral(sweep, "curve", false).ok());
    test_assert(m.setLabel(sweep, "a label").ok() && m.setPosition(sweep, 7, -8).ok());
    test_assert(m.setExtra(sweep, "ui.width", PropValue::ofFloat(80)).ok());
    test_assert(m.setParam(grid, "heights", pointerTo(hills)).ok());
    test_assert(m.setParam(grid, "near", pointerTo(pond)).ok());
    test_assert(m.setParam(grid, "size", PropValue::ofFloat(9)).ok());
    test_assert(m.setGroup(group, inner.id).ok());
    test_assert(m.setLiteral(group, key(mode), less).ok());
    numSweep = connect(m, num, "value", sweep, "curve");
    sweepGrid = connect(m, sweep, "shape", grid, "a");
    sweepGone = connect(m, sweep, "shape", gone, "a");
    connect(m, grid, "value", group, key(x));
  }
};

} // namespace fixture
