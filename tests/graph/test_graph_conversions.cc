/* The conversion table (socket_type.h): each of its 42 pairs with its values, the pairs
 * it refuses, links that worked before it, and a closure, which converts to nothing. */
#include "graph_fixture.h"

#include "coredcc/graph/instance.h"

#include <cmath>
#include <limits>
#include <set>
#include <string>

using namespace fixture;

test_init;

namespace {

struct Closure {};

} // namespace

template <> struct coredcc::PayloadTraits<Closure> {
  static constexpr const char *name = "test.closure";
};

namespace {

const double kNan = std::numeric_limits<double>::quiet_NaN();

GraphValue b(bool v)
{
  return GraphValue::ofBool(v);
}
GraphValue i(int64_t v)
{
  return GraphValue::ofInt(v);
}
GraphValue f(double v)
{
  return GraphValue::ofFloat(v);
}
GraphValue v2(double x, double y)
{
  return GraphValue::ofVec2(x, y);
}
GraphValue v3(double x, double y, double z)
{
  return GraphValue::ofVec3(x, y, z);
}
GraphValue v4(double x, double y, double z, double w)
{
  return GraphValue::ofVec4(x, y, z, w);
}

/* The luminance of a color by the default weights: their weighted mean, written as the
 * weighted sum over the sum of the weights (same() allows for the rounding). */
double luma(double r, double g, double bl)
{
  return (0.2126 * r + 0.7152 * g + 0.0722 * bl) / (0.2126 + 0.7152 + 0.0722);
}

struct Case {
  const char *from, *to;
  GraphValue in, out;
};

bool same(const GraphValue &a, const GraphValue &e)
{
  if (a == e) {
    return true;
  }
  if (a.type() == GraphValue::Type::Float && e.type() == GraphValue::Type::Float) {
    const double x = a.asFloat(), y = e.asFloat();
    return (std::isnan(x) && std::isnan(y)) ||
           std::fabs(x - y) < 1e-12; /* NaN of any sign */
  }
  return false;
}

std::string text(const GraphValue &v)
{
  std::string s = graphValueTypeName(v.type());
  if (v.type() == GraphValue::Type::Bool) {
    return s + (v.asBool() ? " true" : " false");
  }
  if (v.type() == GraphValue::Type::Int) {
    return s + " " + std::to_string(v.asInt());
  }
  for (int c = 0; c < v.componentCount(); c++) {
    s += " " + std::to_string(v.components()[c]);
  }
  return s;
}

void testTable()
{
  Runtime rt;
  const SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
  const char *table[] = {"bool", "int", "float", "vec2", "vec3", "vec4", "color"};
  for (const char *name : table) {
    test_assert(reg.find(name) != nullptr);
  }
  /* Every ordered pair of the table converts; each is in `cases` below. */
  for (const char *from : table) {
    for (const char *to : table) {
      test_assert(reg.canConvert(*reg.find(from), *reg.find(to)));
    }
  }

  const double big = 1e30;
  const double inf = std::numeric_limits<double>::infinity();
  const double two63 = 9223372036854775808.0; /* INT64_MAX as a float rounds up to 2^63 */
  const Case cases[] = {
      /* bool, int and float, as before */
      {"bool", "int", b(true), i(1)},
      {"bool", "int", b(false), i(0)},
      {"bool", "float", b(true), f(1)},
      {"int", "bool", i(-1), b(true)},
      {"int", "bool", i(0), b(false)},
      {"int", "float", i(-3), f(-3)},
      {"float", "bool", f(0.25), b(true)},
      {"float", "bool", f(0), b(false)},
      {"float", "bool", f(-0.0), b(false)},
      {"float", "bool", f(kNan), b(true)},
      {"float", "int", f(2.9), i(2)},
      {"float", "int", f(-2.9), i(-2)},
      {"float", "int", f(kNan), i(0)},
      {"float", "int", f(big), i(INT64_MAX)},
      {"float", "int", f(-big), i(INT64_MIN)},
      {"float", "int", f(inf), i(INT64_MAX)},
      {"float", "int", f(-inf), i(INT64_MIN)},
      {"float", "bool", f(inf), b(true)},
      {"float", "bool", f(-inf), b(true)},
      /* a number to a vector or color: in every component, by way of float */
      {"bool", "vec2", b(true), v2(1, 1)},
      {"bool", "vec3", b(false), v3(0, 0, 0)},
      {"bool", "vec4", b(true), v4(1, 1, 1, 1)},
      {"bool", "color", b(true), v3(1, 1, 1)},
      {"int", "vec2", i(-3), v2(-3, -3)},
      {"int", "vec3", i(5), v3(5, 5, 5)},
      {"int", "vec4", i(7), v4(7, 7, 7, 7)},
      {"int", "vec3", i(INT64_MAX), v3(two63, two63, two63)},
      {"int", "vec3", i(INT64_MIN), v3(-two63, -two63, -two63)},
      {"int", "color", i(2), v3(2, 2, 2)},
      {"float", "vec2", f(2.5), v2(2.5, 2.5)},
      {"float", "vec3", f(-1.5), v3(-1.5, -1.5, -1.5)},
      {"float", "vec4", f(0.5), v4(0.5, 0.5, 0.5, 0.5)},
      {"float", "color", f(0.25), v3(0.25, 0.25, 0.25)},
      {"float", "color", f(kNan), v3(kNan, kNan, kNan)},
      /* a vector to float: the mean */
      {"vec2", "float", v2(1, 2), f(1.5)},
      {"vec3", "float", v3(1, 2, 3), f(2)},
      {"vec3", "float", v3(0, 0, 5), f(5.0 / 3.0)},
      {"vec3", "float", v3(kNan, 0, 0), f(kNan)},
      {"vec4", "float", v4(1, 2, 3, 4), f(2.5)},
      {"vec3", "float", v3(inf, 1, 2), f(inf)},
      {"vec2", "float", v2(-inf, 5), f(-inf)},
      {"vec3", "float", v3(inf, -inf, 0), f(kNan)},
      /* a color to float: its luminance */
      {"color", "float", v3(1, 0.5, 0.25), f(luma(1, 0.5, 0.25))},
      {"color", "float", v3(0, 10, 0), f(luma(0, 10, 0))},
      {"color", "float", v3(0, 0, 0), f(0)},
      {"color", "float", v3(-0.0, -0.0, -0.0), f(0)},
      {"color", "float", v3(3, 3, 3), f(3)},     /* a gray is its value */
      {"color", "float", v3(inf, 0, 1), f(inf)}, /* the plain weighted mean's limit */
      {"color", "float", v3(inf, inf, inf), f(inf)},
      {"color", "float", v3(inf, -inf, 0), f(kNan)},
      /* to int: that float, then truncated and saturated, NaN 0 */
      {"vec2", "int", v2(1, 2), i(1)},
      {"vec2", "int", v2(-3, -4), i(-3)},
      {"vec3", "int", v3(1, 2, 3), i(2)},
      {"vec3", "int", v3(big, big, big), i(INT64_MAX)},
      {"vec3", "int", v3(-big, -big, -big), i(INT64_MIN)},
      {"vec3", "int", v3(kNan, 1, 1), i(0)},
      {"vec3", "int", v3(two63, two63, two63), i(INT64_MAX)},
      {"vec3", "int", v3(-two63, -two63, -two63), i(INT64_MIN)},
      {"vec3", "int", v3(inf, 0, 0), i(INT64_MAX)},
      {"vec4", "int", v4(-inf, 0, 0, 0), i(INT64_MIN)},
      {"vec4", "int", v4(1, 2, 3, 4), i(2)},
      {"color", "int", v3(0, 10, 0), i(7)},
      {"color", "int", v3(1, 0.5, 0.25), i(0)},
      {"color", "int", v3(-big, 0, 0), i(INT64_MIN)},
      {"color", "int", v3(kNan, 0, 0), i(0)},
      {"color", "int", v3(5, 5, 5), i(5)}, /* not 4: a gray is its value */
      {"color", "int", v3(two63, two63, two63), i(INT64_MAX)},
      {"color", "int", v3(-inf, 0, 0), i(INT64_MIN)},
      /* to bool: whether any component isn't 0; NaN isn't */
      {"vec2", "bool", v2(0, 0), b(false)},
      {"vec2", "bool", v2(0, -1), b(true)},
      {"vec3", "bool", v3(0, 0, 0), b(false)},
      {"vec3", "bool", v3(0, 0, 5), b(true)},
      {"vec3", "bool", v3(kNan, 0, 0), b(true)},
      {"vec3", "bool", v3(-0.0, 0, 0), b(false)},
      {"vec3", "bool", v3(0, inf, 0), b(true)},
      {"vec2", "bool", v2(-inf, 0), b(true)},
      {"vec4", "bool", v4(0, 0, 0, 0), b(false)},
      {"vec4", "bool", v4(0, 0, 0, 1), b(true)},
      {"color", "bool", v3(0, 0, 0), b(false)},
      {"color", "bool", v3(0, 0.5, 0), b(true)},
      {"color", "bool", v3(-0.0, -0.0, -0.0), b(false)},
      {"color", "bool", v3(0, 0, -inf), b(true)},
      /* vectors to each other: dropped from the end, or zeros */
      {"vec2", "vec3", v2(1, 2), v3(1, 2, 0)},
      {"vec2", "vec4", v2(1, 2), v4(1, 2, 0, 0)},
      {"vec3", "vec2", v3(1, 2, 3), v2(1, 2)},
      {"vec3", "vec4", v3(1, 2, 3), v4(1, 2, 3, 0)},
      {"vec4", "vec2", v4(1, 2, 3, 4), v2(1, 2)},
      {"vec4", "vec3", v4(1, 2, 3, 4), v3(1, 2, 3)},
      /* vec3 and color: as they are; vec2 and vec4 by way of vec3 */
      {"vec3", "color", v3(1, -2, 3), v3(1, -2, 3)},
      {"color", "vec3", v3(0.5, 2, kNan), v3(0.5, 2, kNan)},
      {"vec2", "color", v2(1, 2), v3(1, 2, 0)},
      {"vec4", "color", v4(1, 2, 3, 4), v3(1, 2, 3)},
      {"color", "vec2", v3(1, 2, 3), v2(1, 2)},
      {"color", "vec4", v3(1, 2, 3), v4(1, 2, 3, 0)},
  };
  std::set<std::pair<std::string, std::string>> seen;
  for (const Case &c : cases) {
    GraphValue out = GraphValue::ofString("untouched");
    const Status s = reg.convert(*reg.find(c.from), *reg.find(c.to), c.in, out);
    const bool ok = s.ok() && same(out, c.out);
    if (!ok) {
      printf("%s -> %s of %s: %s %s, not %s\n",
             c.from,
             c.to,
             text(c.in).c_str(),
             s.toString().c_str(),
             s.ok() ? text(out).c_str() : "",
             text(c.out).c_str());
    }
    test_assert(ok);
    seen.insert({c.from, c.to});
  }
  test_assert(seen.size() == 42);
}

/* mat4, quat, string and payloads convert to nothing and from nothing. */
void testRefused()
{
  Runtime rt;
  SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
  test_assert(reg.addPayloadType<Closure>().ok());
  const char *all[] = {"bool",
                       "int",
                       "float",
                       "vec2",
                       "vec3",
                       "vec4",
                       "color",
                       "mat4",
                       "quat",
                       "string",
                       PayloadTraits<Closure>::name};
  const std::set<std::string> table = {
      "bool", "int", "float", "vec2", "vec3", "vec4", "color"};
  int refused = 0;
  for (const char *from : all) {
    for (const char *to : all) {
      const SocketType &a = *reg.find(from), &c = *reg.find(to);
      const bool can = &a == &c || (table.count(from) && table.count(to));
      test_assert(reg.canConvert(a, c) == can);
      if (!can) {
        GraphValue out = GraphValue::ofInt(9);
        test_assert(
            hasCode(reg.convert(a, c, a.defaultValue, out), StatusCode::TypeMismatch));
        test_assert(out == GraphValue::ofInt(9));
        refused++;
      }
    }
  }
  test_assert(refused == 11 * 11 - 4 - 7 * 7);
  /* A pair of the table can't be registered again; others can. */
  auto fn = [](const GraphValue &, GraphValue &out) {
    out = GraphValue::ofVec3(1, 2, 3);
    return Status();
  };
  test_assert(hasCode(reg.addConversion("vec3", "float", fn), StatusCode::AlreadyExists));
  test_assert(hasCode(reg.addConversion("color", "vec2", fn), StatusCode::AlreadyExists));
  test_assert(reg.addConversion("quat", "vec3", fn).ok());
  test_assert(rt.validateAll().ok());
}

/* ---- in graphs ---- */

/* `value.<from>` set to `in`, into an interface output of type `to`. */
GraphValue throughGraph(
    Runtime &rt, Library &lib, const char *from, const char *to, const PropValue &in)
{
  static int n = 0;
  const Graph g = makeGraph(lib, ("g" + std::to_string(n++)).c_str());
  const int64_t out = addSocket(*g.def, SocketSide::Output, "out", to);
  const NodeId v = add(*g.def, (std::string("value.") + from).c_str());
  test_assert(g.def->setParam(v, "value", in).ok());
  connect(*g.def, v, "value", add(*g.def, "graph.output"), key(out));
  GraphInstance inst(&rt, &lib, g.id);
  test_assert(inst.evaluate(SocketPath::output("out")).ok());
  return *inst.value(SocketPath::output("out"));
}

/* Each link that worked before the table gives what it gave. */
void testLinksOfBefore()
{
  Runtime rt;
  Library lib(&rt);
  test_assert(registerGraphBlocks(rt).ok());
  const struct {
    const char *from, *to;
    PropValue in;
    GraphValue out;
  } cases[] = {
      {"bool", "int", PropValue::ofBool(true), i(1)},
      {"bool", "float", PropValue::ofBool(true), f(1)},
      {"int", "bool", PropValue::ofInt(-2), b(true)},
      {"int", "float", PropValue::ofInt(-2), f(-2)},
      {"float", "bool", PropValue::ofFloat(0), b(false)},
      {"float", "int", PropValue::ofFloat(-2.9), i(-2)},
      {"float", "int", PropValue::ofFloat(1e300), i(INT64_MAX)},
      {"float", "vec2", PropValue::ofFloat(1.5), v2(1.5, 1.5)},
      {"float", "vec3", PropValue::ofFloat(1.5), v3(1.5, 1.5, 1.5)},
      {"float", "vec4", PropValue::ofFloat(1.5), v4(1.5, 1.5, 1.5, 1.5)},
      {"vec3", "vec3", PropValue::ofVec3(1, 2, 3), v3(1, 2, 3)},
      /* and new ones, in a graph */
      {"vec3", "float", PropValue::ofVec3(1, 2, 3), f(2)},
      {"color", "float", PropValue::ofVec3(0, 10, 0), f(luma(0, 10, 0))},
      {"vec4", "color", PropValue::ofVec4(1, 2, 3, 4), v3(1, 2, 3)},
      {"int", "vec2", PropValue::ofInt(3), v2(3, 3)},
  };
  for (const auto &c : cases) {
    const GraphValue got = throughGraph(rt, lib, c.from, c.to, c.in);
    if (!same(got, c.out)) {
      printf("%s -> %s: %s\n", c.from, c.to, text(got).c_str());
    }
    test_assert(same(got, c.out));
  }
  test_assert(rt.validateAll().ok() && lib.validate().ok());
}

/* ---- a closure ---- */

Status closureKernel(NodeExecContext &ctx)
{
  return ctx.setOutput(0, GraphValue::ofPayload(makePayload(Closure{})));
}

/* A payload of an empty struct links to itself and to nothing else, on nodes and on a
 * group's interface. */
void testClosure()
{
  Runtime rt;
  Library lib(&rt);
  test_assert(registerGraphBlocks(rt).ok());
  test_assert(rt.ext<SocketTypeRegistry>().addPayloadType<Closure>().ok());
  NodeTypeDef bsdf("t.bsdf");
  bsdf.input(PropertyDef::vecProp("color", 3).subtype(PropSubtype::Color))
      .payloadInput("next", "test.closure")
      .output("closure", "test.closure");
  addType<closureKernel>(rt, bsdf, "t.bsdf");

  const Graph g = makeGraph(lib, "g");
  GraphDef &d = *g.def;
  const NodeId a = add(d, "t.bsdf"), c = add(d, "t.bsdf");
  const NodeId fl = add(d, "value.float"), col = add(d, "value.color");
  connect(d, a, "closure", c, "next");
  test_assert(hasCode(d.link({a, "closure"}, {c, "color"}), StatusCode::TypeMismatch));
  test_assert(hasCode(d.link({fl, "value"}, {c, "next"}), StatusCode::TypeMismatch));
  test_assert(hasCode(d.link({col, "value"}, {c, "next"}), StatusCode::TypeMismatch));
  connect(d, col, "value", c, "color");

  /* A group whose interface has a closure in and out. */
  const Graph inner = makeGraph(lib, "inner");
  GraphDef &in = *inner.def;
  const int64_t ci = addSocket(in, SocketSide::Input, "c", "test.closure");
  const int64_t fi = addSocket(in, SocketSide::Input, "x", "float");
  const int64_t co = addSocket(in, SocketSide::Output, "out", "test.closure");
  const NodeId input = add(in, "graph.input"), output = add(in, "graph.output");
  connect(in, input, key(ci), output, key(co));
  test_assert(
      hasCode(in.link({input, key(fi)}, {output, key(co)}), StatusCode::TypeMismatch));
  const NodeId group = add(d, "graph.group");
  test_assert(d.setGroup(group, inner.id).ok());
  connect(d, c, "closure", group, key(ci));
  test_assert(hasCode(d.link({fl, "value"}, {group, key(ci)}), StatusCode::TypeMismatch));
  test_assert(
      hasCode(d.link({c, "closure"}, {group, key(fi)}), StatusCode::TypeMismatch));
  test_assert(hasCode(d.link({group, key(co)}, {a, "color"}), StatusCode::TypeMismatch));
  const NodeId last = add(d, "t.bsdf");
  connect(d, group, key(co), last, "next");

  const int64_t out = addSocket(d, SocketSide::Output, "out", "test.closure");
  connect(d, last, "closure", add(d, "graph.output"), key(out));
  GraphInstance inst(&rt, &lib, g.id);
  test_assert(inst.evaluate(SocketPath::output("out")).ok());
  test_assert(inst.value(SocketPath::output("out"))->payload<Closure>() != nullptr);
  test_assert(d.validate().ok() && rt.validateAll().ok() && lib.validate().ok());
}

} // namespace

int main()
{
  testTable();
  testRefused();
  testLinksOfBefore();
  testClosure();
  return test_end();
}
