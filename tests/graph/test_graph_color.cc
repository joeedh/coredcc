/* The socket type `color` (socket_type.h): the type and its literal, node types with a
 * color input, its datapath structs, files, and the luminance weights. */
#include "edit_fixture.h"

#include "coredcc/api/library_io.h"
#include "coredcc/graph/instance.h"
#include "coredcc/lib/duplicate.h"

#include <cmath>
#include <limits>
#include <span>
#include <string>

using namespace fixture;

test_init;

namespace {

using Type = GraphValue::Type;

/* The luminance by the default weights: their weighted mean, measured from r, with the
 * weights divided by their sum (which as doubles is a little under 1). The registry's
 * arithmetic, so that results compare exactly. */
double luma(double r, double g, double b)
{
  const double sum = 0.2126 + 0.7152 + 0.0722;
  return r + 0.7152 / sum * (g - r) + 0.0722 / sum * (b - r);
}

PropertyDef colorProp(const char *name)
{
  PropertyDef p = PropertyDef::vecProp(name, 3).subtype(PropSubtype::Color);
  return p;
}

Status tintKernel(NodeExecContext &ctx)
{
  const double *c = ctx.input(0).components();
  const double *v = ctx.input(1).components();
  return ctx.setOutput(0, GraphValue::ofVec3(c[0] + v[0], c[1] + v[1], c[2] + v[2]));
}

/* `t.tint`: a color `c` (1, 1, 1) and a vec3 `v`, added, to a color. */
void addTint(Runtime &rt)
{
  NodeTypeDef d("t.tint");
  d.input(colorProp("c").defaultValue(PropValue::ofVec3(1, 1, 1)))
      .input(PropertyDef::vecProp("v", 3))
      .output("value", "color");
  addType<tintKernel>(rt, d, "t.tint");
}

/* ---- the type ---- */

void testType()
{
  Runtime rt;
  const SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
  const SocketType *color = reg.find("color"), *vec3 = reg.find("vec3");
  test_assert(color && vec3 && color != vec3);
  test_assert(color->valueType == Type::Vec3 && color->subtype == PropSubtype::Color);
  test_assert(vec3->subtype == PropSubtype::None && color->hasLiteral());
  test_assert(color->holds(GraphValue::ofVec3(1, 2, 3)) &&
              !color->holds(GraphValue::ofVec4(1, 2, 3, 4)));
  test_assert(color->defaultValue == GraphValue::ofVec3(0, 0, 0));
  /* A Vec3 is a vec3 whenever only the value is known. */
  test_assert(reg.builtin(Type::Vec3) == vec3);
  test_assert(reg.typeOf(GraphValue::ofVec3(1, 0, 0)) == vec3);

  const PropertyDef def = color->literalDef("v");
  test_assert(def.validate().ok() && def.kind() == PropKind::Vec3 &&
              def.subtype() == PropSubtype::Color);
  test_assert(*GraphValue::fromProp(def.defaultValue()) == color->defaultValue);
  test_assert(vec3->literalDef("v").subtype() == PropSubtype::None);

  test_assert(reg.literalType(colorProp("c")) == color);
  test_assert(reg.literalType(PropertyDef::vecProp("c", 3)) == vec3);
  test_assert(reg.literalType(
                  PropertyDef::vecProp("c", 3).subtype(PropSubtype::ColorGamma)) == vec3);
  test_assert(reg.literalType(PropertyDef::vecProp("c", 4).subtype(PropSubtype::Color)) ==
              reg.find("vec4"));
  test_assert(reg.literalType(PropertyDef::floatProp("c")) == reg.find("float"));
  test_assert(reg.literalType(PropertyDef::enumProp("c")) == nullptr);

  int types = 0;
  reg.forEachType([&](const SocketType &) { types++; });
  test_assert(types == 10);
  test_assert(rt.validateAll().ok());
}

/* ---- node types ---- */

void testNodeTypes()
{
  Runtime rt;
  Library lib(&rt);
  test_assert(registerGraphBlocks(rt).ok());
  addTint(rt);
  const NodeTypeRegistry &types = rt.ext<NodeTypeRegistry>();
  const SocketType *color = rt.ext<SocketTypeRegistry>().find("color");
  const NodeType *tint = types.find("t.tint");
  test_assert(tint->inputs[0].type == color &&
              tint->literal(0)->subtype() == PropSubtype::Color);
  test_assert(tint->inputs[1].type == rt.ext<SocketTypeRegistry>().find("vec3"));
  test_assert(tint->outputs[0].type == color);
  const NodeType *constant = types.find("value.color");
  test_assert(constant && constant->outputs[0].type == color);
  test_assert(constant->params[0].def.subtype() == PropSubtype::Color);

  /* value.color into tint's c, tint into a float: the luminance of their sum. */
  const Graph g = makeGraph(lib, "g");
  GraphDef &d = *g.def;
  const NodeId v = add(d, "value.color"), t = add(d, "t.tint");
  test_assert(d.setParam(v, "value", PropValue::ofVec3(0.5, 0.25, 1)).ok());
  test_assert(d.setLiteral(t, "v", PropValue::ofVec3(1, 0, 0)).ok());
  connect(d, v, "value", t, "c");
  const int64_t c = addSocket(d, SocketSide::Output, "c", "color");
  const int64_t f = addSocket(d, SocketSide::Output, "f", "float");
  const NodeId out = add(d, "graph.output");
  connect(d, t, "value", out, key(c));
  connect(d, t, "value", out, key(f));
  GraphInstance inst(&rt, &lib, g.id);
  const SocketPath paths[] = {SocketPath::output("c"), SocketPath::output("f")};
  litestl::util::Vector<Status> results;
  test_assert(inst.evaluate(paths, results).ok() && results[0].ok() && results[1].ok());
  test_assert(*inst.value(paths[0]) == GraphValue::ofVec3(1.5, 0.25, 1));
  test_assert(*inst.value(paths[1]) == GraphValue::ofFloat(luma(1.5, 0.25, 1)));
  test_assert(d.validate().ok() && rt.validateAll().ok() && lib.validate().ok());
}

/* ---- the datapath ---- */

std::string nodePath(const char *graph, NodeId n, const char *rest)
{
  return std::string("graphs[\"") + graph + "\"].nodes[#" + std::to_string(n.value) +
         "]" + rest;
}

PropValue rgb(double r, double g, double b)
{
  return PropValue::ofVec3(r, g, b);
}

void testDatapath()
{
  Doc d;
  addTint(d.rt);
  const ApiRegistry &api = d.rt.ext<ApiRegistry>();
  for (const char *st : {"coredcc.GraphSocket:color", "coredcc.GraphInterface:color"}) {
    const bool socket = strstr(st, "Socket") != nullptr;
    const ApiMember *m = api.findMember(StructId::of(st), socket ? "value" : "default");
    test_assert(m && m->def().kind() == PropKind::Vec3 &&
                m->def().subtype() == PropSubtype::Color);
  }
  test_assert(
      api.findMember(StructId::of("coredcc.GraphInputs:t.tint"), "c")->def().subtype() ==
      PropSubtype::Color);

  /* A node's color input. */
  const Graph g = makeGraph(d.lib, "g");
  const NodeId t = add(*g.def, "t.tint");
  const std::string c = nodePath("g", t, ".inputs.c");
  test_assert(d.is(c, rgb(1, 1, 1)) && d.set(c, rgb(0.5, 0.25, 1)).ok());
  test_assert(d.is(c, rgb(0.5, 0.25, 1)) && d.undo().ok() && d.is(c, rgb(1, 1, 1)));
  test_assert(d.redo().ok() && d.is(c, rgb(0.5, 0.25, 1)));

  /* A group's color socket: value, isSet, and the interface's default. */
  const Graph inner = makeGraph(d.lib, "in");
  GraphDef &in = *inner.def;
  const int64_t ic = addSocket(in, SocketSide::Input, "c", "color");
  const int64_t oc = addSocket(in, SocketSide::Output, "o", "color");
  connect(in, add(in, "graph.input"), key(ic), add(in, "graph.output"), key(oc));
  const std::string dflt = "graphs[\"in\"].inputs[\"c\"].default";
  test_assert(d.is("graphs[\"in\"].inputs[\"c\"].type", PropValue::ofString("color")));
  test_assert(d.is(dflt, rgb(0, 0, 0)) && d.set(dflt, rgb(1, 0, 0)).ok());
  const NodeId group = add(*g.def, "graph.group");
  test_assert(g.def->setGroup(group, inner.id).ok());
  const std::string socket = nodePath("g", group, ".sockets[\"c\"]");
  test_assert(d.is(socket + ".type", PropValue::ofString("color")));
  test_assert(d.is(socket + ".value", rgb(1, 0, 0)) &&
              d.is(socket + ".isSet", PropValue::ofBool(false)));
  test_assert(d.set(socket + ".value", rgb(0, 1, 0)).ok() &&
              d.is(socket + ".isSet", PropValue::ofBool(true)));
  GraphInstance inst(&d.rt, &d.lib, g.id);
  const SocketPath o = SocketPath::of(group, key(oc));
  test_assert(inst.evaluate(o).ok() && *inst.value(o) == GraphValue::ofVec3(0, 1, 0));
  test_assert(d.set(socket + ".isSet", PropValue::ofBool(false)).ok());
  test_assert(inst.evaluate(o).ok() && *inst.value(o) == GraphValue::ofVec3(1, 0, 0));
  test_assert(d.undo().ok() && d.is(socket + ".isSet", PropValue::ofBool(true)));

  /* Saved and read, and duplicated: the types, the literals and the default. */
  d.lib.setFlag(g.h, BlockFlags::Root, true);
  Result<litestl::util::Vector<uint8_t>> saved = saveLibrary(d.lib);
  test_assert(saved.ok());
  auto check = [&](const Library &lib, GraphDef &read, GraphDef &readIn) {
    const GraphNode *tn = read.node(t);
    test_assert(tn && read.literalValue(*tn, "c", *tn->type()->inputs[0].type) ==
                          GraphValue::ofVec3(0.5, 0.25, 1));
    test_assert(
        strcmp(read.sockets(*read.node(group), SocketSide::Input)[0].typeName.c_str(),
               "color") == 0);
    const InterfaceSocket &s = readIn.interfaceSockets(SocketSide::Input)[0];
    test_assert(strcmp(s.typeName.c_str(), "color") == 0 &&
                s.defaultValue == rgb(1, 0, 0));
    GraphInstance i(
        &d.rt, const_cast<Library *>(&lib), lib.get(lib.find(read.self()))->id());
    test_assert(i.evaluate(o).ok() && *i.value(o) == GraphValue::ofVec3(0, 1, 0));
  };
  {
    Library lib(&d.rt);
    Context ctx(&d.rt, &lib, PointerRef());
    test_assert(
        loadLibrary(ctx, std::span<const uint8_t>(saved->data(), size_t(saved->size())))
            .ok());
    GraphDef *read = nullptr, *readIn = nullptr;
    lib.forEach([&](BlockHandle h, const Datablock &b) {
      (strcmp(b.name().c_str(), "g") == 0 ? read : readIn) = graphDefOf(lib, h);
    });
    test_assert(read && readIn);
    check(lib, *read, *readIn);
    test_assert(lib.validate().ok());
  }
  const BlockHandle both[] = {g.h, inner.h};
  Result<IdMap> ids = duplicateBlocks(d.lib, both);
  test_assert(ids.ok());
  GraphDef *copy = graphDefOf(d.lib, d.lib.find(ids->find(g.id)));
  GraphDef *copyIn = graphDefOf(d.lib, d.lib.find(ids->find(inner.id)));
  test_assert(copy && copyIn && copy != g.def);
  check(d.lib, *copy, *copyIn);
}

/* ---- a socket type a build doesn't know, as an older build meets `color` ---- */

struct Later {
  int n = 0;
};

} // namespace

template <> struct coredcc::PayloadTraits<Later> {
  static constexpr const char *name = "t.later";
};

namespace {

void testUnknownSocketType()
{
  litestl::util::Vector<uint8_t> bytes;
  {
    Runtime rt;
    Library lib(&rt);
    test_assert(registerGraphBlocks(rt).ok());
    test_assert(rt.ext<SocketTypeRegistry>().addPayloadType<Later>().ok());
    const Graph g = makeGraph(lib, "g");
    const int64_t in = addSocket(*g.def, SocketSide::Input, "x", "t.later");
    const int64_t out = addSocket(*g.def, SocketSide::Output, "y", "t.later");
    connect(*g.def,
            add(*g.def, "graph.input"),
            key(in),
            add(*g.def, "graph.output"),
            key(out));
    lib.setFlag(g.h, BlockFlags::Root, true);
    Result<litestl::util::Vector<uint8_t>> saved = saveLibrary(lib);
    test_assert(saved.ok());
    bytes = *saved;
  }
  Runtime rt;
  Library lib(&rt);
  test_assert(registerGraphBlocks(rt).ok());
  Context ctx(&rt, &lib, PointerRef());
  test_assert(
      loadLibrary(ctx, std::span<const uint8_t>(bytes.data(), size_t(bytes.size())))
          .ok());
  GraphDef *d = nullptr;
  BlockId id;
  lib.forEach([&](BlockHandle h, const Datablock &b) {
    d = graphDefOf(lib, h);
    id = b.id();
  });
  /* Kept by name, with its links; what it feeds fails as an unknown type. */
  test_assert(
      d && d->linkCount() == 1 &&
      strcmp(d->interfaceSockets(SocketSide::Input)[0].typeName.c_str(), "t.later") == 0);
  GraphInstance inst(&rt, &lib, id);
  test_assert(hasCode(inst.evaluate(SocketPath::output("y")), StatusCode::NotFound));
  test_assert(
      strstr(inst.error(SocketPath::output("y"))->status.message(), "isn't registered"));
  Result<litestl::util::Vector<uint8_t>> again = saveLibrary(lib);
  test_assert(again.ok());
  const std::string text(reinterpret_cast<const char *>(again->data()),
                         size_t(again->size()));
  test_assert(text.find("t.later") != std::string::npos);
  test_assert(d->validate().ok() && lib.validate().ok());
}

/* ---- the luminance weights ---- */

Status setWeightsKernel(NodeExecContext &ctx)
{
  const Status s = ctx.runtime().ext<SocketTypeRegistry>().setLuminanceWeights(1, 0, 0);
  return ctx.setOutput(0, GraphValue::ofFloat(s.code() == StatusCode::Busy ? 1 : 0));
}

/* A gray gives its own value, exactly, as a float and as an int: by the default weights,
 * whose sum as doubles isn't 1, and by weights with a negative one. */
void testGrays()
{
  Runtime rt;
  SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
  const SocketType &color = *reg.find("color"), &f = *reg.find("float"),
                   &i = *reg.find("int");
  const double sets[2][3] = {{0.2126, 0.7152, 0.0722},
                             {0.3439664498, 0.7281660966, -0.0721325464}};
  for (const auto &w : sets) {
    test_assert(reg.setLuminanceWeights(w[0], w[1], w[2]).ok());
    int wrong = 0;
    for (int n = 1; n <= 100000; n++) {
      const GraphValue gray = GraphValue::ofVec3(n, n, n);
      GraphValue x, y;
      const bool ok =
          reg.convert(color, f, gray, x).ok() && reg.convert(color, i, gray, y).ok();
      if (!ok || !(x == GraphValue::ofFloat(n)) || !(y == GraphValue::ofInt(n))) {
        if (wrong++ == 0) {
          printf("gray %d: %.17g and %lld\n", n, x.asFloat(), (long long)y.asInt());
        }
      }
    }
    test_assert(wrong == 0);
    /* And a gray that isn't a whole number, a negative one, and 0. */
    for (double v : {0.1, -2.75, 0.0, 1e300}) {
      GraphValue x;
      test_assert(reg.convert(color, f, GraphValue::ofVec3(v, v, v), x).ok() &&
                  x == GraphValue::ofFloat(v));
    }
  }
}

void testWeights()
{
  Runtime rt;
  Library lib(&rt);
  test_assert(registerGraphBlocks(rt).ok());
  SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
  test_assert(reg.luminanceWeights() == (LuminanceWeights{0.2126, 0.7152, 0.0722}));

  /* A color (4, 2, 8) into a float and an int; into a kernel's float; and through a
   * group's float interface, so the chain is color, float, float. */
  const Graph inner = makeGraph(lib, "inner");
  const int64_t ix = addSocket(*inner.def, SocketSide::Input, "x", "float");
  const int64_t iy = addSocket(*inner.def, SocketSide::Output, "y", "float");
  connect(*inner.def,
          add(*inner.def, "graph.input"),
          key(ix),
          add(*inner.def, "graph.output"),
          key(iy));
  const Graph g = makeGraph(lib, "g");
  GraphDef &d = *g.def;
  const NodeId v = add(d, "value.color"), math = add(d, "math.float"),
               group = add(d, "graph.group"), out = add(d, "graph.output");
  test_assert(d.setParam(v, "value", PropValue::ofVec3(4, 2, 8)).ok());
  test_assert(d.setGroup(group, inner.id).ok());
  const char *names[] = {"f", "i", "k", "g"};
  for (const char *name : names) {
    addSocket(d, SocketSide::Output, name, name[0] == 'i' ? "int" : "float");
  }
  const auto &outs = d.interfaceSockets(SocketSide::Output);
  connect(d, v, "value", out, key(outs[0].id));
  connect(d, v, "value", out, key(outs[1].id));
  connect(d, v, "value", math, "a");
  connect(d, math, "value", out, key(outs[2].id));
  connect(d, v, "value", group, key(ix));
  connect(d, group, key(iy), out, key(outs[3].id));
  const SocketPath paths[] = {SocketPath::output("f"),
                              SocketPath::output("i"),
                              SocketPath::output("k"),
                              SocketPath::output("g")};
  GraphInstance inst(&rt, &lib, g.id);
  litestl::util::Vector<Status> results;
  auto gives = [&](double y) {
    const bool ok = inst.evaluate(paths, results).ok();
    bool same = ok;
    for (int n = 0; n < 4; n++) {
      const GraphValue *got = inst.value(paths[n]);
      const GraphValue want =
          n == 1 ? GraphValue::ofInt(int64_t(y)) : GraphValue::ofFloat(y);
      if (!got || !(*got == want || (n != 1 && got->type() == Type::Float &&
                                     std::fabs(got->asFloat() - y) < 1e-12)))
      {
        printf(
            "%s: %s, not %g\n",
            names[n],
            got ? (n == 1 ? std::to_string(got->asInt()) : std::to_string(got->asFloat()))
                      .c_str()
                : "nothing",
            y);
        same = false;
      }
    }
    return same;
  };
  test_assert(gives(luma(4, 2, 8)));

  /* Other weights: a graph evaluated before gives the new means. With these, whose sum is
   * 1: 4 + 0.5 (2 - 4) + 0.25 (8 - 4) = 4. */
  const uint64_t stamp = reg.stamp();
  test_assert(reg.setLuminanceWeights(0.25, 0.5, 0.25).ok());
  test_assert(reg.stamp() != stamp && !inst.isCurrent(paths[0]));
  test_assert(reg.luminanceWeights() == (LuminanceWeights{0.25, 0.5, 0.25}));
  test_assert(gives(4));
  /* The weights it already has: Ok, and nothing moves. */
  const uint64_t edit = rt.lastEdit(), now = reg.stamp();
  test_assert(reg.setLuminanceWeights(0.25, 0.5, 0.25).ok());
  test_assert(reg.stamp() == now && rt.lastEdit() == edit && inst.isCurrent(paths[0]));
  /* Not finite: refused, nothing changes. */
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  test_assert(hasCode(reg.setLuminanceWeights(nan, 0, 0), StatusCode::InvalidArgument));
  test_assert(hasCode(reg.setLuminanceWeights(0, inf, 0), StatusCode::InvalidArgument));
  test_assert(hasCode(reg.setLuminanceWeights(0, 0, -inf), StatusCode::InvalidArgument));
  /* A sum that is zero, negative, or infinite: refused, nothing changes. */
  test_assert(hasCode(reg.setLuminanceWeights(0, 0, 0), StatusCode::InvalidArgument));
  test_assert(hasCode(reg.setLuminanceWeights(1, 1, -2), StatusCode::InvalidArgument));
  test_assert(
      hasCode(reg.setLuminanceWeights(0.5, -1, 0.25), StatusCode::InvalidArgument));
  test_assert(
      hasCode(reg.setLuminanceWeights(1e308, 1e308, 0), StatusCode::InvalidArgument));
  test_assert(reg.stamp() == now && rt.lastEdit() == edit && inst.isCurrent(paths[0]));
  test_assert(reg.luminanceWeights() == (LuminanceWeights{0.25, 0.5, 0.25}));
  /* Relative weights: (2, 2, 2) is the plain mean, 14 / 3; as set, not divided. */
  test_assert(reg.setLuminanceWeights(2, 2, 2).ok());
  test_assert(reg.luminanceWeights() == (LuminanceWeights{2, 2, 2}));
  test_assert(gives(4 + 1.0 / 3 * (2 - 4) + 1.0 / 3 * (8 - 4)));
  /* One negative weight is allowed (ACES AP0's blue): 4 + (w / s)(2 - 4) + (b / s)(8 - 4)
   * with s their sum, which is 1 here up to rounding. */
  const double ap0[3] = {0.3439664498, 0.7281660966, -0.0721325464};
  test_assert(reg.setLuminanceWeights(ap0[0], ap0[1], ap0[2]).ok());
  const double s = ap0[0] + ap0[1] + ap0[2];
  test_assert(gives(4 + ap0[1] / s * (2 - 4) + ap0[2] / s * (8 - 4)));
  /* And back. */
  test_assert(reg.setLuminanceWeights(0.2126, 0.7152, 0.0722).ok() &&
              gives(luma(4, 2, 8)));

  /* Busy while a graph evaluates. */
  NodeTypeDef busy("t.setweights");
  busy.output("busy", "float");
  addType<setWeightsKernel>(rt, busy, "t.setweights");
  const Graph b = makeGraph(lib, "b");
  const int64_t bo = addSocket(*b.def, SocketSide::Output, "busy", "float");
  connect(
      *b.def, add(*b.def, "t.setweights"), "busy", add(*b.def, "graph.output"), key(bo));
  GraphInstance binst(&rt, &lib, b.id);
  test_assert(binst.evaluate(SocketPath::output("busy")).ok());
  test_assert(*binst.value(SocketPath::output("busy")) == GraphValue::ofFloat(1));
  test_assert(reg.luminanceWeights() == LuminanceWeights());
  test_assert(rt.validateAll().ok() && lib.validate().ok());
}

} // namespace

int main()
{
  testType();
  testNodeTypes();
  testDatapath();
  testUnknownSocketType();
  testGrays();
  testWeights();
  return test_end();
}
