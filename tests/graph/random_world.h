#pragma once

/* The Runtime, defs, kernels and late registrations of test_graph_random.cc, with what
 * the oracle (naive_eval.h) computes for each kernel, and what the test keeps of an
 * instance. */
#include "edit_fixture.h"
#include "naive_eval.h"

#include "fuzz.h"

#include <cmath>
#include <cstdio>

namespace random_graph {

using namespace fixture;
using coredcc_test::SplitMix64;

struct P {
  int n = 0;
};
struct Q {
  int n = 0;
};

} // namespace random_graph

template <> struct coredcc::PayloadTraits<random_graph::P> {
  static constexpr const char *name = "r.P";
};
template <> struct coredcc::PayloadTraits<random_graph::Q> {
  static constexpr const char *name = "r.Q";
};

namespace random_graph {

using naive::BlockRead;
using naive::Environment;
using naive::Value;

/* ---- kernels, and what the oracle computes for them ---- */

inline double wrap(double v)
{
  return std::fmod(std::fabs(v), 16);
}
inline Status fail(StatusCode code)
{
  return Status::error(code, "on purpose");
}

inline Status sumKernel(NodeExecContext &ctx)
{
  const double r = wrap(ctx.input(0).asFloat() +
                        ctx.input(1).asFloat() * double(ctx.param("gain")->asInt()));
  return r == 7 ? fail(StatusCode::OutOfRange) : ctx.setOutput(0, GraphValue::ofFloat(r));
}
inline Status splitKernel(NodeExecContext &ctx)
{
  const int64_t n = ctx.input(0).asInt();
  CDCC_TRY(ctx.setOutput(0, GraphValue::ofInt(n / 2)));
  return ctx.setOutput(1, GraphValue::ofBool(n % 2 != 0));
}
inline Status blockKernel(NodeExecContext &ctx)
{
  const BlockUse u = ctx.paramBlock("thing");
  const Thing *t = static_cast<const Thing *>(u.data);
  return ctx.setOutput(0,
                       GraphValue::ofFloat(t ? wrap(ctx.input(0).asFloat() + t->value)
                                             : (u.handle ? 14 : 15)));
}
inline Status vecKernel(NodeExecContext &ctx)
{
  const double *c = ctx.input(0).components();
  return ctx.setOutput(0, GraphValue::ofFloat(wrap(c[0] + c[1] + c[2])));
}
inline Status makeVecKernel(NodeExecContext &ctx)
{
  const double x = ctx.input(0).asFloat();
  return ctx.setOutput(0, GraphValue::ofVec3(x, wrap(x + 1), 0));
}
inline Status textKernel(NodeExecContext &ctx)
{
  return ctx.setOutput(0, GraphValue::ofString(ctx.param("text")->asString().c_str()));
}
inline Status payKernel(NodeExecContext &ctx)
{
  return ctx.setOutput(0,
                       GraphValue::ofPayload(makePayload(P{int(ctx.input(0).asInt())})));
}
inline Status countKernel(NodeExecContext &ctx)
{
  const P *p = ctx.input(0).payload<P>();
  return ctx.setOutput(0, GraphValue::ofInt(p ? p->n : -1));
}
inline Status lateKernel(NodeExecContext &ctx)
{
  CDCC_TRY(ctx.setOutput(0, GraphValue::ofFloat(wrap(ctx.input(0).asFloat() * 2))));
  return ctx.setOutput(1, GraphValue::ofPayload(makePayload(Q{3})));
}

/* vec2 a, vec4 b, color c and bool on, to vec2 p, vec4 q, color c and bool lit. */
inline Status mixKernel(NodeExecContext &ctx)
{
  const double *a = ctx.input(0).components();
  const double *b = ctx.input(1).components();
  const double *c = ctx.input(2).components();
  const double on = ctx.input(3).asBool() ? 1 : 0;
  CDCC_TRY(
      ctx.setOutput(0, GraphValue::ofVec2(wrap(a[0] + b[3] + on), wrap(a[1] + c[1]))));
  CDCC_TRY(ctx.setOutput(1, GraphValue::ofVec4(a[0], a[1], c[0], wrap(b[0] + 1))));
  CDCC_TRY(ctx.setOutput(2, GraphValue::ofVec3(wrap(c[0] + a[0]), c[1], wrap(b[2]))));
  return ctx.setOutput(3, GraphValue::ofBool(c[0] + a[0] > 2));
}

/* One input and one output of each type of the conversion table: the inputs summed, and
 * the sum in each output. */
inline Status allKernel(NodeExecContext &ctx)
{
  double sum = 0;
  for (int k = 0; k < 7; k++) {
    const GraphValue &v = ctx.input(k);
    if (v.type() == GraphValue::Type::Bool || v.type() == GraphValue::Type::Int) {
      sum +=
          v.type() == GraphValue::Type::Bool ? (v.asBool() ? 1 : 0) : double(v.asInt());
    }
    for (int c = 0; c < v.componentCount(); c++) {
      sum += v.components()[c];
    }
  }
  const double s = wrap(sum);
  CDCC_TRY(ctx.setOutput(0, GraphValue::ofBool(s > 8)));
  CDCC_TRY(ctx.setOutput(1, GraphValue::ofInt(int64_t(s))));
  CDCC_TRY(ctx.setOutput(2, GraphValue::ofFloat(s)));
  CDCC_TRY(ctx.setOutput(3, GraphValue::ofVec2(s, 1)));
  CDCC_TRY(ctx.setOutput(4, GraphValue::ofVec3(s, 0, 1)));
  CDCC_TRY(ctx.setOutput(5, GraphValue::ofVec4(1, s, 0, 2)));
  return ctx.setOutput(6, GraphValue::ofVec3(s, 0.5, 0));
}

/* An e.mode, an e.other and a float, to a float, an e.other and an e.mode. */
inline Status pickKernel(NodeExecContext &ctx)
{
  const std::string mode = ctx.input(0).asString().c_str();
  const std::string other = ctx.input(1).asString().c_str();
  const double add = (mode == "ab" ? 1 : 2) + double(other.size());
  CDCC_TRY(ctx.setOutput(0, GraphValue::ofFloat(wrap(ctx.input(2).asFloat() + add))));
  CDCC_TRY(ctx.setOutput(1, GraphValue::ofString(mode == "ab" ? "ab" : "ef")));
  return ctx.setOutput(2, GraphValue::ofString(other == "abc" ? "cd" : "ab"));
}
/* A text as an e.mode, which it is only if it is one of the keys. */
inline Status keyKernel(NodeExecContext &ctx)
{
  return ctx.setOutput(0, ctx.input(0));
}

inline Status textToVec(const GraphValue &in, GraphValue &out)
{
  if (in.asString().size() == 3) {
    return fail(StatusCode::Unsupported);
  }
  out = GraphValue::ofVec3(double(in.asString().size()), 0, 0);
  return Status();
}
inline Status textToFloat(const GraphValue &in, GraphValue &out)
{
  out = GraphValue::ofFloat(double(in.asString().size()));
  return Status();
}
/* A key stays; of the rest, `abc` gives one and others give no key. */
inline Status textToMode(const GraphValue &in, GraphValue &out)
{
  out = strcmp(in.asString().c_str(), "abc") == 0 ? GraphValue::ofString("cd") : in;
  return Status();
}
inline Status payToInt(const GraphValue &in, GraphValue &out)
{
  const P *p = in.payload<P>();
  if (!p) {
    return fail(StatusCode::Cancelled);
  }
  out = GraphValue::ofInt(p->n);
  return Status();
}

inline Value num(const char *type, double v)
{
  return Value{type, {v}, ""};
}

/* A null payload. Its number is what r.count says of it. */
inline Value nullOf(const char *type)
{
  return Value{type, {-1}, "null"};
}

/* Whether a type's values are texts: `string`, and the enums, which are named `e.`. */
inline bool isTextType(const std::string &type)
{
  return type == "string" || type.substr(0, 2) == "e.";
}

/* `type` says which socket type a Vec3 is of: a color, or else a vec3; and which one a
 * String is of: an enum, or else a string. */
inline Value toValue(const GraphValue &v, const std::string &type = "")
{
  switch (v.type()) {
  case GraphValue::Type::Vec2:
    return Value{"vec2", {v.components()[0], v.components()[1]}, ""};
  case GraphValue::Type::Vec4:
    return Value{
        "vec4",
        {v.components()[0], v.components()[1], v.components()[2], v.components()[3]},
        ""};
  case GraphValue::Type::Bool:
    return num("bool", v.asBool());
  case GraphValue::Type::Int:
    return num("int", double(v.asInt()));
  case GraphValue::Type::Float:
    return num("float", v.asFloat());
  case GraphValue::Type::Vec3:
    return Value{type == "color" ? "color" : "vec3",
                 {v.components()[0], v.components()[1], v.components()[2]},
                 ""};
  case GraphValue::Type::String:
    return Value{isTextType(type) ? type : "string", {}, v.asString().c_str()};
  case GraphValue::Type::Payload:
    if (const P *p = v.payload<P>()) {
      return num("r.P", p->n);
    }
    if (const Q *q = v.payload<Q>()) {
      return num("r.Q", q->n);
    }
    return nullOf("r.?");
  default:
    return Value();
  }
}

/* Whether two of the oracle's values are one GraphValue: a vec3 and a color of the same
 * numbers are, as a socket that changes between the two types keeps its value. So are a
 * string and an enum of the same text. */
inline bool sameAs(Value a, const Value &b)
{
  if ((a.type == "vec3" || a.type == "color") && (b.type == "vec3" || b.type == "color"))
  {
    a.type = b.type;
  }
  if (isTextType(a.type) && isTextType(b.type)) {
    a.type = b.type;
  }
  return a == b;
}

inline bool sameValue(const GraphValue &engine, const Value &oracle)
{
  const Value v = toValue(engine, oracle.type);
  if (v.text == "null") { /* GraphValue doesn't say which type */
    return oracle.text == "null";
  }
  return v == oracle;
}

/* ---- the world ---- */

constexpr int kDefs = 4;
constexpr int kThings = 3;

struct World {
  Runtime rt;
  Library lib;
  Environment env;
  std::vector<Graph> defs;
  std::vector<BlockId> things;
  std::vector<std::pair<std::string, std::string>> lateConversions = {
      {"string", "vec3"}, {"string", "float"}, {"r.P", "int"}, {"string", "e.mode"}};
  bool late = false;
  int names = 0;
  /** How often the oracle's r.key had a text that isn't a key. */
  int wrongKeys = 0;
  /** Edits go through commands, and are undone and redone. */
  const bool undoable;
  LinearHistory history;
  CommandExecutor executor;
  std::unique_ptr<Context> ctx;

  World(uint64_t seed, bool undo) : lib(&rt), undoable(undo), executor(&rt, &history)
  {
    /* Seeded ids, so that a seed always gives the same run. */
    rt.setGuidSource([ids = SplitMix64(~seed)]() mutable {
      const uint64_t hi = ids.next();
      return LocalId{hi, ids.next()};
    });
    addThings(rt);
    test_assert(registerGraphCommands(rt).ok() && registerBlockCommands(rt).ok());
    addDocument(rt);
    ctx = std::make_unique<Context>(&rt, &lib, rt.ext<ApiRegistry>().runtimeOwner("doc"));
    ctx->setExecutor(&executor);
    lib.setQuarantine(undo);
    lib.setAuditRelations(undo);
    SocketTypeRegistry &sockets = rt.ext<SocketTypeRegistry>();
    test_assert(sockets.addPayloadType<P>().ok());
    env.rt = &rt;
    env.lib = &lib;
    env.types = {{"bool", num("bool", 0)},
                 {"int", num("int", 0)},
                 {"float", num("float", 0)},
                 {"vec2", Value{"vec2", {0, 0}, ""}},
                 {"vec3", Value{"vec3", {0, 0, 0}, ""}},
                 {"vec4", Value{"vec4", {0, 0, 0, 0}, ""}},
                 {"color", Value{"color", {0, 0, 0}, ""}},
                 {"string", Value{"string", {}, ""}},
                 {"r.P", nullOf("r.P")}};
    builtinConversions();
    /* Of the strings that random_edits.h makes, `ab` is a key of both enums, with another
     * number in each, and `abc` one of e.other alone. */
    addEnum("e.mode", {{"cd", 0}, {"ab", 3}});
    addEnum("e.other", {{"abc", 5}, {"ab", 1}, {"ef", 3}});

    NodeTypeDef s("r.sum");
    s.input(PropertyDef::floatProp("a"))
        .input(PropertyDef::floatProp("b").defaultValue(PropValue::ofFloat(2)))
        /* To a compiler, a number (test_graph_flat_key_random). */
        .valueParam(
            PropertyDef::intProp("gain").range(-2, 3).defaultValue(PropValue::ofInt(1)))
        .output("value", "float");
    addType<sumKernel>(rt, s, "r.sum");
    env.kernels["r.sum"] = [](auto &in, auto &params, auto &, std::vector<Value> &out) {
      const double r =
          wrap(in[0].numbers[0] + in[1].numbers[0] * double(params.at("gain").asInt()));
      out = {num("float", r)};
      return r == 7 ? StatusCode::OutOfRange : StatusCode::Ok;
    };
    NodeTypeDef sp("r.split");
    sp.input(PropertyDef::intProp("n")).output("half", "int").output("odd", "bool");
    addType<splitKernel>(rt, sp, "r.split");
    env.kernels["r.split"] = [](auto &in, auto &, auto &, std::vector<Value> &out) {
      const int64_t n = int64_t(in[0].numbers[0]);
      out = {num("int", double(n / 2)), num("bool", n % 2 != 0)};
      return StatusCode::Ok;
    };
    NodeTypeDef b("r.block");
    b.input(PropertyDef::floatProp("a"))
        .param(PropertyDef::pointerProp("thing", kThingStruct))
        .output("value", "float");
    addType<blockKernel>(rt, b, "r.block");
    env.kernels["r.block"] =
        [](auto &in, auto &, const BlockRead &r, std::vector<Value> &out) {
          const bool live = r.handle && r.state == BlockState::Live;
          out = {num("float",
                     live ? wrap(in[0].numbers[0] + r.value) : (r.handle ? 14 : 15))};
          return StatusCode::Ok;
        };
    NodeTypeDef v("r.vec");
    v.input(PropertyDef::vecProp("v", 3)).output("value", "float");
    addType<vecKernel>(rt, v, "r.vec");
    env.kernels["r.vec"] = [](auto &in, auto &, auto &, std::vector<Value> &out) {
      const auto &c = in[0].numbers;
      out = {num("float", wrap(c[0] + c[1] + c[2]))};
      return StatusCode::Ok;
    };
    NodeTypeDef mv("r.makeVec");
    mv.input(PropertyDef::floatProp("x")).output("v", "vec3");
    addType<makeVecKernel>(rt, mv, "r.makeVec");
    env.kernels["r.makeVec"] = [](auto &in, auto &, auto &, std::vector<Value> &out) {
      const double x = in[0].numbers[0];
      out = {Value{"vec3", {x, wrap(x + 1), 0}, ""}};
      return StatusCode::Ok;
    };
    NodeTypeDef mx("r.mix");
    mx.input(PropertyDef::vecProp("a", 2))
        .input(PropertyDef::vecProp("b", 4))
        .input(PropertyDef::vecProp("c", 3)
                   .subtype(PropSubtype::Color)
                   .defaultValue(PropValue::ofVec3(1, 0.5, 0)))
        .input(PropertyDef::boolProp("on"))
        .output("p", "vec2")
        .output("q", "vec4")
        .output("c", "color")
        .output("lit", "bool");
    addType<mixKernel>(rt, mx, "r.mix");
    env.kernels["r.mix"] = [](auto &in, auto &, auto &, std::vector<Value> &out) {
      const auto &a = in[0].numbers, &b = in[1].numbers, &c = in[2].numbers;
      const double on = in[3].numbers[0] != 0 ? 1 : 0;
      out = {Value{"vec2", {wrap(a[0] + b[3] + on), wrap(a[1] + c[1])}, ""},
             Value{"vec4", {a[0], a[1], c[0], wrap(b[0] + 1)}, ""},
             Value{"color", {wrap(c[0] + a[0]), c[1], wrap(b[2])}, ""},
             num("bool", c[0] + a[0] > 2)};
      return StatusCode::Ok;
    };
    NodeTypeDef all("r.all");
    all.input(PropertyDef::boolProp("b"))
        .input(PropertyDef::intProp("i"))
        .input(PropertyDef::floatProp("f"))
        .input(PropertyDef::vecProp("v2", 2))
        .input(PropertyDef::vecProp("v3", 3))
        .input(PropertyDef::vecProp("v4", 4))
        .input(PropertyDef::vecProp("c", 3).subtype(PropSubtype::Color))
        .output("b", "bool")
        .output("i", "int")
        .output("f", "float")
        .output("v2", "vec2")
        .output("v3", "vec3")
        .output("v4", "vec4")
        .output("c", "color");
    addType<allKernel>(rt, all, "r.all");
    env.kernels["r.all"] = [](auto &in, auto &, auto &, std::vector<Value> &out) {
      double sum = 0;
      for (const Value &v : in) {
        for (double d : v.numbers) {
          sum += d; /* in the kernel's order */
        }
      }
      const double s = wrap(sum);
      out = {num("bool", s > 8),
             num("int", double(int64_t(s))),
             num("float", s),
             Value{"vec2", {s, 1}, ""},
             Value{"vec3", {s, 0, 1}, ""},
             Value{"vec4", {1, s, 0, 2}, ""},
             Value{"color", {s, 0.5, 0}, ""}};
      return StatusCode::Ok;
    };
    NodeTypeDef pk("r.pick");
    pk.enumInput("mode", "e.mode", "ab")
        .enumInput("other", "e.other")
        .input(PropertyDef::floatProp("a"))
        .output("value", "float")
        .output("other", "e.other")
        .output("mode", "e.mode");
    addType<pickKernel>(rt, pk, "r.pick");
    env.kernels["r.pick"] = [](auto &in, auto &, auto &, std::vector<Value> &out) {
      const bool ab = in[0].text == "ab";
      out = {num("float",
                 wrap(in[2].numbers[0] + ((ab ? 1 : 2) + double(in[1].text.size())))),
             Value{"e.other", {}, ab ? "ab" : "ef"},
             Value{"e.mode", {}, in[1].text == "abc" ? "cd" : "ab"}};
      return StatusCode::Ok;
    };
    NodeTypeDef ky("r.key");
    ky.input(PropertyDef::stringProp("s").defaultValue(PropValue::ofString("cd")))
        .output("mode", "e.mode");
    addType<keyKernel>(rt, ky, "r.key");
    env.kernels["r.key"] = [this](auto &in, auto &, auto &, std::vector<Value> &out) {
      out = {Value{"e.mode", {}, in[0].text}};
      const bool key = env.items.at("e.mode").count(in[0].text) > 0;
      wrongKeys += !key;
      return key ? StatusCode::Ok : StatusCode::TypeMismatch;
    };
    NodeTypeDef t("r.text");
    t.param(PropertyDef::stringProp("text").defaultValue(PropValue::ofString("ab")))
        .output("s", "string");
    addType<textKernel>(rt, t, "r.text");
    env.kernels["r.text"] = [](auto &, auto &params, auto &, std::vector<Value> &out) {
      out = {Value{"string", {}, params.at("text").asString().c_str()}};
      return StatusCode::Ok;
    };
    NodeTypeDef p("r.pay");
    p.input(PropertyDef::intProp("n")).output("p", "r.P");
    addType<payKernel>(rt, p, "r.pay");
    env.kernels["r.pay"] = [](auto &in, auto &, auto &, std::vector<Value> &out) {
      out = {num("r.P", in[0].numbers[0])};
      return StatusCode::Ok;
    };
    NodeTypeDef c("r.count");
    c.payloadInput("p", "r.P").output("n", "int");
    addType<countKernel>(rt, c, "r.count");
    env.kernels["r.count"] = [](auto &in, auto &, auto &, std::vector<Value> &out) {
      out = {num("int", in[0].numbers[0])};
      return StatusCode::Ok;
    };

    for (int i = 0; i < kDefs; i++) {
      defs.push_back(makeGraph(lib, ("def" + std::to_string(i)).c_str()));
      lib.setFlag(defs.back().h, BlockFlags::Root, true);
    }
    for (int i = 0; i < kThings; i++) {
      things.push_back(idOf(lib, newThing(lib, "thing", i)));
    }
    if (seed / 2 % 2 == 0) {
      registerLateConversion(); /* the one to e.mode, which is hardly met if it's late */
    }
  }

  /* An enum type, whose default is the first item. */
  void addEnum(const char *name, std::vector<std::pair<const char *, int64_t>> items)
  {
    PropertyDef def = PropertyDef::enumProp("items");
    for (const auto &[key, number] : items) {
      def.item(key, number);
      env.items[name][key] = number;
    }
    def.defaultValue(PropValue::ofEnum(items[0].second));
    test_assert(rt.ext<SocketTypeRegistry>().addEnumType(name, std::move(def)).ok());
    env.types[name] = Value{name, {}, items[0].first};
  }

  /* The table, as socket_type.h says it, written again here: the oracle doesn't ask the
   * registry. */
  void builtinConversions()
  {
    const char *table[] = {"bool", "int", "float", "vec2", "vec3", "vec4", "color"};
    for (const char *from : table) {
      for (const char *to : table) {
        if (std::string(from) != to) {
          env.conversions[{from, to}] =
              [this, f = std::string(from), t = std::string(to)](const Value &in,
                                                                 Value &out) {
                out = convert(f, t, in);
                return StatusCode::Ok;
              };
        }
      }
    }
  }
  Value convert(const std::string &from, const std::string &to, const Value &in) const
  {
    const bool number = from == "bool" || from == "int" || from == "float";
    const std::vector<double> &c = in.numbers;
    double x = number ? c[0] : 0;
    if (from == "color" && (to == "float" || to == "int")) {
      /* The weighted mean, measured from red so a gray is exact; the plain one where that
       * is NaN from infinities. Written as the registry's doc says, for bit-equal
       * results. */
      const double *w = env.luminance;
      const double total = w[0] + w[1] + w[2];
      const double red = c[0];
      x = red + (w[1] / total) * (c[1] - red) + (w[2] / total) * (c[2] - red);
      if (x != x) {
        x = (w[0] * c[0] + w[1] * c[1] + w[2] * c[2]) / total;
      }
    } else if (!number) {
      double sum = 0;
      for (double d : c) {
        sum += d;
      }
      x = sum / double(c.size());
    }
    if (to == "bool") {
      bool any = false;
      for (double d : c) {
        any = any || d != 0;
      }
      return num("bool", any);
    }
    if (to == "int") {
      return num("int",
                 std::isnan(x) ? 0 : std::trunc(x)); /* nothing here is past 2^63 */
    }
    if (to == "float") {
      return num("float", x);
    }
    const size_t n = to == "vec2" ? 2 : to == "vec4" ? 4 : 3;
    std::vector<double> v(n, number ? x : 0.0);
    for (size_t i = 0; !number && i < n && i < c.size(); i++) {
      v[i] = c[i];
    }
    return Value{to, v, ""};
  }

  /* Weights from a few, so that some changes are to the same. The third's sum isn't 1,
   * and one of them is negative. */
  void setWeights(int which)
  {
    const double sets[3][3] = {{0.2126, 0.7152, 0.0722}, {0.25, 0.5, 0.25}, {3, 2, -1}};
    const double *w = sets[which % 3];
    test_assert(rt.ext<SocketTypeRegistry>().setLuminanceWeights(w[0], w[1], w[2]).ok());
    if (w[0] != env.luminance[0] || w[1] != env.luminance[1] || w[2] != env.luminance[2])
    {
      env.luminanceChanges++;
      for (int i = 0; i < 3; i++) {
        env.luminance[i] = w[i];
      }
    }
  }

  void registerLateConversion()
  {
    if (lateConversions.empty()) {
      return;
    }
    const auto c = lateConversions.back();
    lateConversions.pop_back();
    SocketTypeRegistry &sockets = rt.ext<SocketTypeRegistry>();
    const SocketConvertFn fn = c.second == "vec3"     ? textToVec
                               : c.second == "e.mode" ? textToMode
                               : c.first == "string"  ? textToFloat
                                                      : payToInt;
    test_assert(sockets.addConversion(c.first, c.second, fn).ok());
    env.conversions[c] = [c](const Value &in, Value &out) {
      if (c.second == "vec3") {
        out = Value{"vec3", {double(in.text.size()), 0, 0}, ""};
        return in.text.size() == 3 ? StatusCode::Unsupported : StatusCode::Ok;
      }
      if (c.second == "e.mode") {
        out = Value{"e.mode", {}, in.text == "abc" ? "cd" : in.text};
        return out.text == "ab" || out.text == "cd" ? StatusCode::Ok
                                                    : StatusCode::Internal;
      }
      if (c.first == "string") {
        out = num("float", double(in.text.size()));
        return StatusCode::Ok;
      }
      out = num(c.second.c_str(), in.numbers[0]);
      return in.text == "null" ? StatusCode::Cancelled : StatusCode::Ok;
    };
  }

  void registerLateType()
  {
    if (late) {
      return;
    }
    late = true;
    test_assert(rt.ext<SocketTypeRegistry>().addPayloadType<Q>().ok());
    env.types["r.Q"] = nullOf("r.Q");
    NodeTypeDef l("r.late");
    l.input(PropertyDef::floatProp("a")).output("value", "float").output("z", "r.Q");
    addType<lateKernel>(rt, l, "r.late");
    env.kernels["r.late"] = [](auto &in, auto &, auto &, std::vector<Value> &out) {
      out = {num("float", wrap(in[0].numbers[0] * 2)), num("r.Q", 3)};
      return StatusCode::Ok;
    };
  }

  bool live(const Graph &g) const
  {
    const Datablock *b = lib.get(g.h);
    return b && b->state() == BlockState::Live;
  }
  void notify(BlockId id)
  {
    env.notified[id]++;
    rt.ext<ChangeBus>().notify(OwnerKey::ofBlock(id));
  }
};

/* ---- one instance, and what the test knows about it ---- */

using GroupIds = std::vector<int64_t>;

struct Client {
  struct Run {
    std::string type;
    std::vector<Value> inputs;
    std::vector<std::string> sources;
    std::map<std::string, PropValue> params;
    uint64_t paramVersion = 0;
    BlockRead block;
    bool failed = false;
  };
  struct Node {
    std::string type;
    uint64_t runs = 0;
    bool visited = false;
    bool failed = false;
    naive::Error error;
    std::vector<Value> outputs;
    std::vector<int> versions;
    bool hasRun = false;
    Run run;
  };
  struct Last {
    SocketPath path;
    bool failed = false;
    naive::Error error;
    /* The engine's: the oracle has no messages, so only its changes count. */
    std::string message;
    bool hasValue = false;
    Value good;
    uint64_t changedAt = 0;
  };

  /* A prepared socket, and what its handle gave last. */
  struct Prepared {
    SocketPath path;
    SocketHandle handle;
    bool evaluated = false;
    StatusCode code = StatusCode::Ok;
    std::string message;
    GraphValue value;
    uint64_t changedAt = 0;
  };

  int def;
  std::unique_ptr<GraphInstance> inst;
  /* Of the prepared sockets: an instance of its own, as the runs of `inst` are counted.
   */
  std::unique_ptr<GraphInstance> batch;
  std::vector<Prepared> prepared;
  std::map<int64_t, std::pair<Value, int>> external;
  std::map<int64_t, GraphValue> given;
  int externalVersion = 0;
  int versions = 0;
  std::map<std::pair<GroupIds, int64_t>, Node> nodes;
  std::map<GroupIds, uint64_t> frameDefs;
  std::map<std::string, Last> last;
  uint64_t rootSerial = 0;

  void dropBelow(const GroupIds &p)
  {
    auto under = [&p](const GroupIds &q) {
      return q.size() >= p.size() && std::equal(p.begin(), p.end(), q.begin());
    };
    for (auto it = nodes.begin(); it != nodes.end();) {
      it = under(it->first.first) ? nodes.erase(it) : std::next(it);
    }
    for (auto it = frameDefs.begin(); it != frameDefs.end();) {
      it = under(it->first) ? frameDefs.erase(it) : std::next(it);
    }
  }
};

struct Counts {
  uint64_t ops = 0, pulls = 0, runs = 0, musts = 0, mays = 0, visits = 0, errors = 0,
           cycles = 0, groups = 0, recursions = 0, undos = 0, redos = 0, fullPasses = 0,
           forcedPasses = 0, handles = 0, moved = 0;
};
inline Counts g_counts;
/* Over all worlds: what the oracle converted, by pair. */
inline std::map<std::pair<std::string, std::string>, uint64_t> g_converted;
inline uint64_t g_reweighed = 0;
/* Over all worlds, of enums: Environment's enumKeys and enumMisfits, World's wrongKeys,
 * and the wrong keys that setInput refused. */
inline uint64_t g_enumKeys = 0, g_enumMisfits = 0, g_wrongKeys = 0, g_refusedKeys = 0;
inline uint64_t g_seed = 0;
inline int g_batch = 0;

} // namespace random_graph
