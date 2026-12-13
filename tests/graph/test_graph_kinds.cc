/* Kinds of graph (graph/kind.h): compiled node types, what a def of a kind refuses, what
 * the paths that check nothing let in, and kinds in files. */
#include "../drive/drive_doc.h"

#include "coredcc/api/library_io.h"
#include "coredcc/base/kit.h"
#include "coredcc/drive/commands.h"
#include "coredcc/graph/def_io.h"
#include "coredcc/graph/instance.h"
#include "coredcc/graph/kind.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/duplicate.h"

#include <cstring>
#include <span>
#include <string>
#include <string_view>

using namespace drive_test;

test_init;

namespace {

constexpr const char *kShader = "test.shader";

bool hasCode(const Status &s, StatusCode code, const char *part = nullptr)
{
  const bool ok = s.code() == code && (!part || strstr(s.message(), part));
  if (!ok) {
    printf("expected %d%s%s, got %s\n",
           int(code),
           part ? " with " : "",
           part ? part : "",
           s.toString().c_str());
  }
  return ok;
}
template <class T>
bool hasCode(const Result<T> &r, StatusCode code, const char *part = nullptr)
{
  return hasCode(r.status(), code, part);
}

Status sumKernel(NodeExecContext &ctx)
{
  return ctx.setOutput(
      0, GraphValue::ofFloat(ctx.input("a")->asFloat() + ctx.input("b")->asFloat()));
}

/* Registers a kind while the graph evaluates. */
Status addKindKernel(NodeExecContext &ctx)
{
  CDCC_TRY(ctx.runtime().ext<GraphKindRegistry>().add("test.late"));
  return ctx.setOutput(0, GraphValue::ofFloat(1));
}

template <Status (*Fn)(NodeExecContext &)>
Owned<GraphKernel> kernelOf(Runtime &rt, const char *name)
{
  Result<Owned<GraphKernel>> k =
      makeKernel<FnKernel<Fn>>(rt, std::string(name) + "#kernel");
  must(k.status());
  return std::move(k).value();
}

/* `shader.mix` (a and b, to value) and `shader.out` (surface, and no outputs). */
NodeTypeDef mixDef()
{
  NodeTypeDef t("shader.mix");
  t.kind(kShader)
      .input(PropertyDef::floatProp("a"))
      .input(PropertyDef::floatProp("b"))
      .output("value", "float");
  return t;
}

void addKinds(Runtime &rt)
{
  must(rt.ext<GraphKindRegistry>().add(kShader));
  NodeTypeRegistry &types = rt.ext<NodeTypeRegistry>();
  must(types.add(mixDef()).status());
  NodeTypeDef out("shader.out");
  out.kind(kShader).input(PropertyDef::floatProp("surface"));
  must(types.add(std::move(out)).status());
  NodeTypeDef busy("t.addkind");
  busy.output("value", "float").kernel(kernelOf<addKindKernel>(rt, "t.addkind"));
  must(types.add(std::move(busy)).status());
}

struct World {
  Runtime rt;
  Library lib;
  Context ctx;
  World() : lib(&rt), ctx(&rt, &lib, PointerRef())
  {
    must(registerGraphBlocks(rt));
    addKinds(rt);
  }
  ~World()
  {
    check();
  }
  void check()
  {
    const Status s = rt.validateAll();
    if (!s.ok()) {
      printf("validateAll: %s\n", s.toString().c_str());
    }
    test_assert(s.ok() && lib.validate().ok());
  }
  BlockHandle graph(const char *name, const char *kind = "")
  {
    Result<BlockHandle> h = newGraph(lib, name, kind);
    must(h.status());
    return *h;
  }
  GraphDef &def(BlockHandle h)
  {
    return *graphDefOf(lib, h);
  }
  BlockId id(BlockHandle h)
  {
    return lib.get(h)->id();
  }
  BlockHandle byName(const char *name)
  {
    BlockHandle found;
    lib.forEach([&](BlockHandle h, const Datablock &b) {
      if (strcmp(b.name().c_str(), name) == 0 && b.state() == BlockState::Live) {
        found = h;
      }
    });
    return found;
  }
};

NodeId node(GraphDef &d, const char *type)
{
  Result<NodeId> n = d.addNode(type);
  must(n.status());
  return *n;
}

void link(GraphDef &d, NodeId from, std::string_view out, NodeId to, std::string_view in)
{
  must(d.link({from, out}, {to, in}).status());
}

std::string key(int64_t id)
{
  return interfaceKey(id).c_str();
}

/* A def with the output `out`, fed by `math.float` (a + 2), whose `a` is `fed`'s. */
struct Evaluated {
  NodeId out, math;
  explicit Evaluated(GraphDef &d)
  {
    Result<int64_t> o = d.addInterface(SocketSide::Output, "out", "float");
    must(o.status());
    out = node(d, "graph.output");
    math = node(d, "math.float");
    must(d.setLiteral(math, "b", PropValue::ofFloat(2)));
    link(d, math, "value", out, key(*o));
  }
};

Status evaluate(World &w, BlockHandle h, const char *output = "out")
{
  GraphInstance inst(&w.rt, &w.lib, w.id(h));
  return inst.evaluate(SocketPath::output(output));
}

/* ---- the registry ---- */

void testRegistry()
{
  World w;
  GraphKindRegistry &kinds = w.rt.ext<GraphKindRegistry>();
  test_assert(kinds.has("") && kinds.has(kShader) && !kinds.has("test"));
  test_assert(kinds.size() == 1 && strcmp(kinds.at(0).c_str(), kShader) == 0);
  test_assert(hasCode(kinds.add(kShader), StatusCode::AlreadyExists));
  for (const char *bad : {"", "Bad name", "a..b", ".a", "a.", "1a"}) {
    test_assert(hasCode(kinds.add(bad), StatusCode::InvalidArgument));
  }
  test_assert(kinds.unknown("test.shadr").suggestions().size() > 0);
  test_assert(kinds.unknown("test.shadr").code() == StatusCode::NotFound);
  {
    EvaluationScope scope(w.rt);
    test_assert(hasCode(kinds.add("test.other"), StatusCode::Busy));
  }
  const uint64_t stamp = kinds.stamp();
  must(kinds.add("test.other"));
  test_assert(kinds.stamp() > stamp && kinds.size() == 2);

  /* A kit owns the kinds it registers. */
  KitDef def("test.kinds");
  def.registerFn(
      [](Runtime &rt) { return rt.ext<GraphKindRegistry>().add("test.kitted"); });
  Result<const Kit *> kit = w.rt.kits().add(std::move(def));
  must(kit.status());
  test_assert(w.rt.kits().ownerOf<GraphKindRegistry>("test.kitted") == *kit);
  test_assert(w.rt.kits().ownerOf<GraphKindRegistry>(kShader) == nullptr);

  /* Registered while a graph evaluates: Busy, and nothing registered. */
  const BlockHandle g = w.graph("g");
  GraphDef &d = w.def(g);
  const int64_t o = *d.addInterface(SocketSide::Output, "out", "float");
  link(d, node(d, "t.addkind"), "value", node(d, "graph.output"), key(o));
  test_assert(hasCode(evaluate(w, g), StatusCode::Busy));
  test_assert(!kinds.has("test.late"));
}

/* ---- node types ---- */

void testNodeTypes()
{
  World w;
  NodeTypeRegistry &types = w.rt.ext<NodeTypeRegistry>();
  const NodeType *mix = types.find("shader.mix");
  const NodeType *out = types.find("shader.out");
  test_assert(mix && out && strcmp(mix->kind.c_str(), kShader) == 0 && !mix->kernel);
  test_assert(out->outputs.size() == 0 && out->role == NodeRole::Kernel);
  test_assert(types.find("math.float")->kind.size() == 0);

  /* Which kinds the built-in types belong to. */
  for (const char *every : {kGraphInputType, kGraphOutputType, kGraphGroupType}) {
    test_assert(types.find(every)->belongsTo(kShader) &&
                types.find(every)->belongsTo(""));
    test_assert(types.find(every)->belongsTo("not.registered"));
  }
  test_assert(!types.find(kGraphForeachType)->belongsTo(kShader));
  test_assert(types.find(kGraphForeachType)->belongsTo(""));
  test_assert(!types.find("math.float")->belongsTo(kShader));
  test_assert(!mix->belongsTo("") && mix->belongsTo(kShader));

  /* A compiled type has no kernel; an evaluated one has one, and an output. */
  NodeTypeDef kernelled("shader.k");
  kernelled.kind(kShader).output("value", "float").kernel(kernelOf<sumKernel>(w.rt, "k"));
  test_assert(
      hasCode(types.add(std::move(kernelled)), StatusCode::InvalidArgument, "kernel"));
  NodeTypeDef bare("t.bare");
  bare.output("value", "float");
  test_assert(
      hasCode(types.add(std::move(bare)), StatusCode::InvalidArgument, "no kernel"));
  NodeTypeDef silent("t.silent");
  silent.input(PropertyDef::floatProp("a")).kernel(kernelOf<sumKernel>(w.rt, "s"));
  test_assert(
      hasCode(types.add(std::move(silent)), StatusCode::InvalidArgument, "no outputs"));
  /* Of a kind that isn't registered. */
  NodeTypeDef typo("shader.typo");
  typo.kind("test.shadr").output("value", "float");
  const Status unknown = types.checkDef(typo);
  test_assert(hasCode(unknown, StatusCode::NotFound, "test.shadr"));
  test_assert(unknown.suggestions().size() > 0);
  test_assert(hasCode(types.add(std::move(typo)), StatusCode::NotFound));
  test_assert(!types.find("shader.k") && !types.find("t.bare") &&
              !types.find("shader.typo"));

  /* A copy keeps the kind. A compiled type has no kernel to replace. */
  NodeTypeDef copy = mixDef().copy();
  test_assert(strcmp(copy.kindName().c_str(), kShader) == 0);
  test_assert(
      hasCode(types.checkReplace(copy), StatusCode::FailedPrecondition, "compiled"));
  copy.kernel(kernelOf<sumKernel>(w.rt, "shader.mix"));
  const uint64_t stamp = mix->kernelStamp;
  test_assert(
      hasCode(types.replaceKernel(std::move(copy)), StatusCode::FailedPrecondition));
  /* The same type as evaluated: still refused, the kind is another. */
  NodeTypeDef asEvaluated("shader.mix");
  asEvaluated.input(PropertyDef::floatProp("a"))
      .input(PropertyDef::floatProp("b"))
      .output("value", "float")
      .kernel(kernelOf<sumKernel>(w.rt, "shader.mix"));
  test_assert(hasCode(types.replaceKernel(std::move(asEvaluated)),
                      StatusCode::FailedPrecondition));
  test_assert(!mix->kernel && mix->kernelStamp == stamp);
  test_assert(types.validate().ok());
}

/* ---- what a def refuses ---- */

void testRefusals()
{
  World w;
  const BlockHandle sh = w.graph("sh", kShader), ev = w.graph("ev");
  GraphDef &s = w.def(sh), &e = w.def(ev);
  test_assert(strcmp(s.kind().c_str(), kShader) == 0 && e.kind().size() == 0);
  Result<BlockHandle> typo = newGraph(w.lib, "typo", "test.shadr");
  test_assert(hasCode(typo, StatusCode::NotFound, "test.shadr"));
  test_assert(typo.status().suggestions().size() > 0 && !w.byName("typo"));

  /* addNode */
  test_assert(
      hasCode(s.addNode("math.float"), StatusCode::InvalidArgument, "evaluated kind"));
  test_assert(hasCode(s.addNode("math.float"), StatusCode::InvalidArgument, kShader));
  test_assert(hasCode(s.addNode(kGraphForeachType), StatusCode::InvalidArgument));
  test_assert(hasCode(e.addNode("shader.mix"), StatusCode::InvalidArgument, kShader));
  test_assert(s.nodeCount() == 0 && e.nodeCount() == 0);
  const NodeId mix = node(s, "shader.mix"), out = node(s, "shader.out");
  node(s, kGraphInputType);
  node(s, kGraphGroupType);
  node(s, kGraphOutputType);

  /* A type with no outputs is the target of links. */
  link(s, mix, "value", out, "surface");
  const NodeId second = node(s, "shader.mix");
  link(s, second, "value", mix, "a");
  test_assert(s.diagnostics().size() == 0 && s.topology() != nullptr);

  /* insertNode: of a type of another kind, refused; of an unknown type, inserted. */
  NodeState state;
  state.id = NodeId{e.newId()};
  state.typeName = "shader.mix";
  test_assert(hasCode(e.insertNode(state), StatusCode::InvalidArgument, kShader));
  state.typeName = "math.float";
  test_assert(
      hasCode(s.insertNode(state), StatusCode::InvalidArgument, "evaluated kind"));
  state.typeName = "late.unknown";
  must(s.insertNode(state));
  test_assert(!s.node(state.id)->type());

  /* setGroup, and a group pasted, to a def of another kind. */
  const NodeId eg = node(e, kGraphGroupType), sg = node(s, kGraphGroupType);
  const BlockHandle sh2 = w.graph("sh2", kShader);
  test_assert(hasCode(e.setGroup(eg, w.id(sh)), StatusCode::InvalidArgument, kShader));
  test_assert(
      hasCode(s.setGroup(sg, w.id(ev)), StatusCode::InvalidArgument, "evaluated kind"));
  test_assert(e.node(eg)->group().target.isNull() && s.node(sg)->group().target.isNull());
  {
    /* While a graph evaluates, an edit of the wrong kind is Busy, as every edit is. */
    EvaluationScope scope(w.rt);
    state.typeName = "shader.mix";
    test_assert(hasCode(e.insertNode(state), StatusCode::Busy));
    test_assert(hasCode(e.addNode("shader.mix"), StatusCode::Busy));
    test_assert(hasCode(e.setGroup(eg, w.id(sh)), StatusCode::Busy));
  }
  must(s.setGroup(sg, w.id(sh2)));
  NodeState pasted;
  pasted.id = NodeId{e.newId()};
  pasted.typeName = kGraphGroupType;
  pasted.group = w.id(sh);
  test_assert(hasCode(e.insertNode(pasted), StatusCode::InvalidArgument, kShader));
  pasted.group = w.id(w.graph("ev2"));
  must(e.insertNode(pasted));
  w.check();

  /* A def of a kind that isn't registered takes the three of every kind, and no more. */
  GraphDef other(&w.rt, &w.lib, BlockId(), "other.kind");
  test_assert(
      hasCode(other.addNode("shader.mix"), StatusCode::InvalidArgument, "other.kind"));
  test_assert(hasCode(other.addNode("math.float"), StatusCode::InvalidArgument));
  node(other, kGraphInputType);
  node(other, kGraphOutputType);
  node(other, kGraphGroupType);
  test_assert(other.nodeCount() == 3 && other.validate().ok());
}

/* ---- the paths that check nothing ---- */

void testUnchecked()
{
  World w;
  const BlockHandle sh = w.graph("sh", kShader);
  GraphDef &s = w.def(sh);
  const int64_t so = *s.addInterface(SocketSide::Output, "out", "float");
  link(s, node(s, "shader.mix"), "value", node(s, kGraphOutputType), key(so));

  /* restoreNode: a compiled node in an evaluated def. */
  {
    const BlockHandle g = w.graph("restored");
    GraphDef &d = w.def(g);
    Evaluated ev(d);
    NodeState state;
    state.id = NodeId{d.newId()};
    state.typeName = "shader.mix";
    must(d.restoreNode(state));
    link(d, state.id, "value", ev.math, "a");
    test_assert(hasCode(
        evaluate(w, g), StatusCode::FailedPrecondition, "compiled, not evaluated"));
    test_assert(d.validate().ok());
    w.check();
  }
  /* restoreRef: a group of an evaluated def that evaluates a compiled def. */
  {
    const BlockHandle g = w.graph("grouped");
    GraphDef &d = w.def(g);
    Evaluated ev(d);
    const NodeId group = node(d, kGraphGroupType);
    must(d.restoreRef(group, "", w.id(sh)));
    link(d, group, key(so), ev.math, "a");
    test_assert(hasCode(
        evaluate(w, g), StatusCode::FailedPrecondition, "compiled, not evaluated"));
    test_assert(d.validate().ok());
    w.check();
  }
  /* A type registered after its node was pasted. */
  {
    const BlockHandle g = w.graph("late");
    GraphDef &d = w.def(g);
    Evaluated ev(d);
    NodeState state;
    state.id = NodeId{d.newId()};
    state.typeName = "shader.late";
    state.outputs.append(SocketInfo{"value", "Value", "float"});
    must(d.insertNode(state));
    must(d.insertLink(LinkState{LinkId{d.newId()}, state.id, "value", ev.math, "a"}));
    test_assert(hasCode(evaluate(w, g), StatusCode::NotFound, "shader.late"));
    NodeTypeDef late("shader.late");
    late.kind(kShader).output("value", "float");
    must(w.rt.ext<NodeTypeRegistry>().add(std::move(late)).status());
    test_assert(d.node(state.id)->type() && !d.node(state.id)->type()->kernel);
    test_assert(hasCode(
        evaluate(w, g), StatusCode::FailedPrecondition, "compiled, not evaluated"));
    test_assert(d.validate().ok());
    w.check();
  }
}

/* relinkRef on a placeholder's references: an evaluated graph read later with a group of
 * a compiled def. */
void testRelink()
{
  litestl::util::Vector<uint8_t> bytes;
  {
    World w;
    const BlockHandle sh = w.graph("sh", kShader), inner = w.graph("inner");
    /* Both outputs have the id 77, so the group's link holds after the relink. */
    GraphDef &s = w.def(sh);
    must(s.addInterface(SocketSide::Output, "out", "float", -1, 77).status());
    link(s, node(s, "shader.mix"), "value", node(s, kGraphOutputType), key(77));
    GraphDef &in = w.def(inner);
    must(in.addInterface(SocketSide::Output, "out", "float", -1, 77).status());
    const NodeId v = node(in, "value.float");
    must(in.setParam(v, "value", PropValue::ofFloat(3)));
    link(in, v, "value", node(in, kGraphOutputType), key(77));
    const BlockHandle g = w.graph("g");
    GraphDef &d = w.def(g);
    Evaluated ev(d);
    const NodeId group = node(d, kGraphGroupType);
    must(d.setGroup(group, w.id(inner)));
    link(d, group, key(77), ev.math, "a");
    test_assert(evaluate(w, g).ok());
    w.lib.setFlag(g, BlockFlags::Root, true);
    w.lib.setFlag(sh, BlockFlags::Root, true);
    Result<litestl::util::Vector<uint8_t>> saved = saveLibrary(w.lib);
    must(saved.status());
    bytes = *saved;
  }
  Runtime rt;
  Library lib(&rt);
  Context ctx(&rt, &lib, PointerRef());
  Result<LoadReport> r =
      loadLibrary(ctx, std::span<const uint8_t>(bytes.data(), size_t(bytes.size())));
  must(r.status());
  BlockHandle g, sh;
  lib.forEach([&](BlockHandle h, const Datablock &b) {
    if (strcmp(b.name().c_str(), "g") == 0) {
      g = h;
    } else if (strcmp(b.name().c_str(), "sh") == 0) {
      sh = h;
    }
  });
  test_assert(g && sh && lib.get(g)->state() == BlockState::Placeholder);
  const litestl::util::Vector<RefCell> *table = lib.refTable(g);
  test_assert(table && table->size() == 1);
  must(lib.relinkRef(g, 0, lib.get(sh)->id()));
  must(registerGraphBlocks(rt));
  addKinds(rt);
  must(resolvePlaceholders(ctx).status());
  GraphDef *d = graphDefOf(lib, g);
  test_assert(d && graphDefOf(lib, sh) &&
              strcmp(graphDefOf(lib, sh)->kind().c_str(), kShader) == 0);
  GraphInstance inst(&rt, &lib, lib.get(g)->id());
  test_assert(hasCode(inst.evaluate(SocketPath::output("out")),
                      StatusCode::FailedPrecondition,
                      "compiled, not evaluated"));
  test_assert(d->validate().ok() && rt.validateAll().ok() && lib.validate().ok());
}

/* ---- GraphInstance ---- */

void testInstance()
{
  World w;
  const BlockHandle sh = w.graph("sh", kShader);
  GraphDef &s = w.def(sh);
  const int64_t so = *s.addInterface(SocketSide::Output, "out", "float");
  link(s, node(s, "shader.mix"), "value", node(s, kGraphOutputType), key(so));
  GraphInstance inst(&w.rt, &w.lib, w.id(sh));
  const SocketPath out = SocketPath::output("out");
  test_assert(hasCode(
      inst.prepare(out), StatusCode::FailedPrecondition, "compiled, not evaluated"));
  test_assert(hasCode(inst.evaluate(out),
                      StatusCode::FailedPrecondition,
                      "a graph of kind 'test.shader' is compiled, not evaluated"));
  /* A standalone def too. */
  GraphDef standalone(&w.rt, &w.lib, BlockId(), kShader);
  GraphInstance alone(&w.rt, &w.lib, GraphSource(&standalone));
  test_assert(hasCode(alone.evaluate(out), StatusCode::FailedPrecondition, "compiled"));
}

/* ---- in files ---- */

/* What writeGraphDef wrote at payload version 1, before kinds: inputs `x` (11, a float of
 * 0.5) and `y` (12); `graph.input` 21, `graph.output` 22, and `math.float` 23 with the
 * literal b = 2; x to a (link 31) and value to y (32). */
const uint8_t kVersion1[] = {
    1,   0,   0,   0,   11,  0,   0,   0,   0,   0,   0,   0,   1,   0,   0,   0,   120,
    5,   0,   0,   0,   102, 108, 111, 97,  116, 1,   0,   0,   0,   0,   0,   0,   0,
    3,   0,   0,   0,   0,   8,   0,   0,   0,   0,   0,   0,   0,   0,   0,   224, 63,
    1,   0,   0,   0,   12,  0,   0,   0,   0,   0,   0,   0,   1,   0,   0,   0,   121,
    5,   0,   0,   0,   102, 108, 111, 97,  116, 3,   0,   0,   0,   21,  0,   0,   0,
    0,   0,   0,   0,   11,  0,   0,   0,   103, 114, 97,  112, 104, 46,  105, 110, 112,
    117, 116, 1,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   1,   0,   0,   0,   3,
    0,   0,   0,   35,  49,  49,  1,   0,   0,   0,   120, 5,   0,   0,   0,   102, 108,
    111, 97,  116, 22,  0,   0,   0,   0,   0,   0,   0,   12,  0,   0,   0,   103, 114,
    97,  112, 104, 46,  111, 117, 116, 112, 117, 116, 1,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   1,
    0,   0,   0,   3,   0,   0,   0,   35,  49,  50,  1,   0,   0,   0,   121, 5,   0,
    0,   0,   102, 108, 111, 97,  116, 0,   0,   0,   0,   23,  0,   0,   0,   0,   0,
    0,   0,   10,  0,   0,   0,   109, 97,  116, 104, 46,  102, 108, 111, 97,  116, 1,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   1,   0,   0,   0,   1,   0,   0,
    0,   98,  3,   0,   0,   0,   0,   8,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   64,  0,   0,   0,   0,   0,   0,   0,   0,   0,   2,   0,   0,   0,   1,   0,
    0,   0,   97,  1,   0,   0,   0,   65,  5,   0,   0,   0,   102, 108, 111, 97,  116,
    1,   0,   0,   0,   98,  1,   0,   0,   0,   66,  5,   0,   0,   0,   102, 108, 111,
    97,  116, 1,   0,   0,   0,   5,   0,   0,   0,   118, 97,  108, 117, 101, 5,   0,
    0,   0,   86,  97,  108, 117, 101, 5,   0,   0,   0,   102, 108, 111, 97,  116, 2,
    0,   0,   0,   32,  0,   0,   0,   0,   0,   0,   0,   23,  0,   0,   0,   0,   0,
    0,   0,   5,   0,   0,   0,   118, 97,  108, 117, 101, 22,  0,   0,   0,   0,   0,
    0,   0,   3,   0,   0,   0,   35,  49,  50,  31,  0,   0,   0,   0,   0,   0,   0,
    21,  0,   0,   0,   0,   0,   0,   0,   3,   0,   0,   0,   35,  49,  49,  23,  0,
    0,   0,   0,   0,   0,   0,   1,   0,   0,   0,   97,
};

/* The version 1 bytes behind a kind's name, as version 2 has them. */
BlockPayload payload(uint32_t version, const char *kind = nullptr)
{
  BlockPayload p;
  p.version = version;
  if (kind) {
    const uint32_t n = uint32_t(strlen(kind));
    for (int i = 0; i < 4; i++) {
      p.bytes.append(uint8_t(n >> (8 * i)));
    }
    for (uint32_t i = 0; i < n; i++) {
      p.bytes.append(uint8_t(kind[i]));
    }
  }
  for (uint8_t b : kVersion1) {
    p.bytes.append(b);
  }
  return p;
}

bool sameBytes(const litestl::util::Vector<uint8_t> &a,
               const litestl::util::Vector<uint8_t> &b)
{
  return a.size() == b.size() && memcmp(a.data(), b.data(), size_t(a.size())) == 0;
}

/* A block read from `p`. */
Result<BlockHandle> readInto(World &w, const char *name, const BlockPayload &p)
{
  const BlockId id{ClientId::of(kCoredccClient), w.rt.newLocalId()};
  Result<BlockHandle> h =
      w.lib.createWithId(TypeId::of(kGraphDefType), id, name, nullptr);
  must(h.status());
  CDCC_TRY(readPayload(w.lib, *h, p));
  return h;
}

void testVersion1()
{
  World w;
  test_assert(kGraphDefPayload == 2);
  Result<BlockHandle> h = readInto(w, "v1", payload(1));
  must(h.status());
  GraphDef &d = w.def(*h);
  test_assert(d.kind().size() == 0 && d.nodeCount() == 3 && d.linkCount() == 2);
  GraphInstance inst(&w.rt, &w.lib, w.id(*h));
  const SocketPath y = SocketPath::output("y");
  must(inst.evaluate(y));
  test_assert(inst.value(y)->asFloat() == 2.5);
  /* Written again: version 2, the empty kind first. */
  Result<BlockPayload> again = writePayload(w.lib, *h);
  must(again.status());
  test_assert(again->version == 2 && sameBytes(again->bytes, payload(2, "").bytes));
  /* A version 2 payload without the kind is refused. */
  test_assert(!readInto(w, "short", payload(2)).ok());
}

void testUnknownKind()
{
  World w;
  const BlockPayload p = payload(2, "other.kind");
  Result<BlockHandle> h = readInto(w, "other", p);
  must(h.status());
  GraphDef &d = w.def(*h);
  test_assert(strcmp(d.kind().c_str(), "other.kind") == 0 && d.nodeCount() == 3);
  GraphInstance inst(&w.rt, &w.lib, w.id(*h));
  test_assert(hasCode(inst.evaluate(SocketPath::output("y")),
                      StatusCode::FailedPrecondition,
                      "isn't registered"));
  test_assert(
      hasCode(d.addNode("math.float"), StatusCode::InvalidArgument, "other.kind"));
  test_assert(
      hasCode(d.addNode("shader.mix"), StatusCode::InvalidArgument, "other.kind"));
  Result<BlockPayload> again = writePayload(w.lib, *h);
  must(again.status());
  test_assert(again->version == 2 && sameBytes(again->bytes, p.bytes));
  /* A kind that can't be a name is refused. */
  test_assert(!readInto(w, "bad", payload(2, "not a name")).ok());
}

/* A version 2 payload whose kind's length field says `claimed`, followed by `kind`. */
BlockPayload hostileKind(std::string_view kind, uint32_t claimed, bool rest = true)
{
  BlockPayload p;
  p.version = 2;
  for (int i = 0; i < 4; i++) {
    p.bytes.append(uint8_t(claimed >> (8 * i)));
  }
  for (char c : kind) {
    p.bytes.append(uint8_t(c));
  }
  for (uint8_t b :
       rest ? std::span<const uint8_t>(kVersion1) : std::span<const uint8_t>())
  {
    p.bytes.append(b);
  }
  return p;
}

void testHostileKind()
{
  World w;
  const BlockHandle ev = w.graph("ev");
  node(w.def(ev), "math.float");
  const uint64_t version = w.def(ev).contentVersion();
  using namespace std::string_view_literals;
  const BlockPayload bad[] = {
      hostileKind("test", 100000, false), /* truncated */
      hostileKind("test", 100000),
      hostileKind("a\0b"sv, 3),
      hostileKind("test.shader\0"sv, 12),
      hostileKind("not a name", 10),
      hostileKind("a..b", 4),
      hostileKind(".", 1),
  };
  for (const BlockPayload &p : bad) {
    const Status s = assignPayload(w.lib, ev, p);
    if (s.ok()) {
      printf("a hostile kind assigned\n");
    }
    test_assert(!s.ok());
    test_assert(w.def(ev).nodeCount() == 1 && w.def(ev).kind().size() == 0 &&
                w.def(ev).contentVersion() == version);
    test_assert(!readInto(w, "hostile", p).ok());
  }
  w.check();
}

/* A compiled def of only graph.input -> graph.output, behind the group of an evaluated
 * def: the group itself refuses it, as no node in it would. */
void testPassThrough()
{
  World w;
  const BlockHandle sh = w.graph("pass", kShader);
  GraphDef &s = w.def(sh);
  const int64_t in = *s.addInterface(SocketSide::Input, "in", "float");
  const int64_t out = *s.addInterface(SocketSide::Output, "out", "float");
  link(s, node(s, kGraphInputType), key(in), node(s, kGraphOutputType), key(out));

  /* The same def, of a kind that isn't registered. */
  Result<BlockPayload> written = writePayload(w.lib, sh);
  must(written.status());
  BlockPayload other = hostileKind("other.kind", 10, false);
  for (int i = 4 + int(strlen(kShader)); i < int(written->bytes.size()); i++) {
    other.bytes.append(written->bytes[i]);
  }
  Result<BlockHandle> unregistered = readInto(w, "other", other);
  must(unregistered.status());
  test_assert(strcmp(w.def(*unregistered).kind().c_str(), "other.kind") == 0);

  struct Case {
    BlockHandle target;
    const char *text;
  } cases[] = {{sh, "a graph of kind 'test.shader' is compiled"},
               {*unregistered, "a graph of kind 'other.kind' can't be evaluated"}};
  for (const Case &c : cases) {
    const BlockHandle g = w.graph("outer");
    GraphDef &d = w.def(g);
    Evaluated ev(d);
    const NodeId group = node(d, kGraphGroupType);
    must(d.restoreRef(group, "", w.id(c.target)));
    link(d, group, key(out), ev.math, "a");
    test_assert(hasCode(evaluate(w, g), StatusCode::FailedPrecondition, c.text));
    test_assert(d.validate().ok());
    w.check();
  }
}

void testSavedAndDuplicated()
{
  litestl::util::Vector<uint8_t> bytes;
  World w;
  const BlockHandle sh = w.graph("sh", kShader);
  {
    GraphDef &s = w.def(sh);
    link(s, node(s, "shader.mix"), "value", node(s, "shader.out"), "surface");
    w.lib.setFlag(sh, BlockFlags::Root, true);
    Result<litestl::util::Vector<uint8_t>> saved = saveLibrary(w.lib);
    must(saved.status());
    bytes = *saved;
  }
  {
    Library lib(&w.rt);
    Context ctx(&w.rt, &lib, PointerRef());
    must(loadLibrary(ctx, std::span<const uint8_t>(bytes.data(), size_t(bytes.size())))
             .status());
    GraphDef *read = nullptr;
    lib.forEach([&](BlockHandle h, const Datablock &) { read = graphDefOf(lib, h); });
    test_assert(read && strcmp(read->kind().c_str(), kShader) == 0 &&
                read->nodeCount() == 2 && read->linkCount() == 1);
    test_assert(lib.validate().ok());
  }
  const BlockHandle both[] = {sh};
  Result<IdMap> ids = duplicateBlocks(w.lib, both);
  must(ids.status());
  GraphDef *copy = graphDefOf(w.lib, w.lib.find(ids->find(w.id(sh))));
  test_assert(copy && copy != &w.def(sh) && strcmp(copy->kind().c_str(), kShader) == 0);
  test_assert(copy->nodeCount() == 2);

  /* A payload of another kind isn't assigned: nothing changes. */
  const BlockHandle ev = w.graph("ev");
  node(w.def(ev), "math.float");
  Result<BlockPayload> shader = writePayload(w.lib, sh);
  must(shader.status());
  const uint64_t version = w.def(ev).contentVersion();
  test_assert(hasCode(
      assignPayload(w.lib, ev, *shader), StatusCode::FailedPrecondition, kShader));
  test_assert(w.def(ev).nodeCount() == 1 && w.def(ev).kind().size() == 0 &&
              w.def(ev).contentVersion() == version);
  Result<BlockPayload> own = writePayload(w.lib, ev);
  must(own.status());
  must(assignPayload(w.lib, ev, *own));
}

/* ---- drive/ ---- */

void testDrivers()
{
  DriveDoc d;
  must(d.rt.ext<GraphKindRegistry>().add(kShader));
  Result<BlockHandle> made = newGraph(*d.lib, "sh", kShader);
  must(made.status());
  const BlockHandle sh = *made;
  test_assert(hasCode(d.fails(kAddDriverCommand, {{"graph", d.ptr(sh)}}),
                      StatusCode::InvalidArgument,
                      "compiled"));
  test_assert(DriverList::find(*d.lib).isNull());

  /* A def of a kind that isn't registered. */
  BlockPayload p = payload(2, "other.kind");
  const BlockId id{ClientId::of(kCoredccClient), d.rt.newLocalId()};
  Result<BlockHandle> other =
      d.lib->createWithId(TypeId::of(kGraphDefType), id, "other", nullptr);
  must(other.status());
  must(readPayload(*d.lib, *other, p));
  test_assert(hasCode(d.fails(kAddDriverCommand, {{"graph", d.ptr(*other)}}),
                      StatusCode::InvalidArgument,
                      "isn't registered"));

  /* A list that names them anyway, as a file can: reported, and the rest drives. */
  const BlockHandle a = d.object("a");
  d.driveLocation(d.graph("g"), a, 4);
  must(d.list().insert(*d.lib, d.listBlock(), d.idOf(sh)));
  must(d.list().insert(*d.lib, d.listBlock(), d.idOf(*other)));
  d.evaluate();
  test_assert(d.evaluatedAt(a, 4));
  test_assert(d.hasDiagnostic("compiled, not evaluated") &&
              d.hasDiagnostic("isn't registered"));
  Reloaded r(d);
  must(r.evaluate());
  bool compiled = false, unknown = false;
  for (const DriverDiagnostic &dg : r.drivers->diagnostics()) {
    compiled |= strstr(dg.message.c_str(), "compiled, not evaluated") != nullptr;
    unknown |= strstr(dg.message.c_str(), "isn't registered") != nullptr;
  }
  test_assert(compiled && unknown);
  ObjectEval e;
  test_assert(r.evaluated("a", e) && at(e.state)[0] == 4);
  test_assert(d.rt.validateAll().ok());
}

} // namespace

int main()
{
  testRegistry();
  testNodeTypes();
  testRefusals();
  testUnchecked();
  testRelink();
  testInstance();
  testVersion1();
  testUnknownKind();
  testHostileKind();
  testPassThrough();
  testSavedAndDuplicated();
  testDrivers();
  return test_end();
}
