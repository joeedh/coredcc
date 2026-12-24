/* Evaluating with enum sockets: values through groups, from clients, from kernels and from
 * the columns of a foreach, and what is said of a text that isn't a key. */
#include "foreach_fixture.h"

#include "coredcc/graph/socket_type.h"

using namespace fixture;

test_init;

namespace {

constexpr const char *kSide = "proc.side";
constexpr const char *kRoof = "proc.roof";
constexpr const char *kNotASide = "a socket of type 'proc.side' can't be 'LEFTT', which "
                                  "isn't one of its items: LEFT, RIGHT";

GraphValue text(const char *s)
{
  return GraphValue::ofString(s);
}
PropValue str(const char *s)
{
  return PropValue::ofString(s);
}

/* LEFT gives a, RIGHT -a; `other` is the other side. */
Status sideKernel(NodeExecContext &ctx)
{
  const bool left = *ctx.input("side") == text("LEFT");
  const double a = ctx.input("a")->asFloat();
  CDCC_TRY(ctx.setOutput("value", GraphValue::ofFloat(left ? a : -a)));
  return ctx.setOutput("other", text(left ? "RIGHT" : "LEFT"));
}
/* Sets `side` to a text, and may not say how that went. */
Status textKernel(NodeExecContext &ctx)
{
  const Status s = ctx.setOutput("side", ctx.input(0));
  return ctx.param("ignore")->asBool() ? Status() : s;
}

/* proc.side has the items LEFT and RIGHT, its default, and proc.roof shares LEFT. */
void addEnums(Runtime &rt)
{
  SocketTypeRegistry &types = rt.ext<SocketTypeRegistry>();
  const PropertyDef side = PropertyDef::enumProp("item")
                               .item("LEFT", 4)
                               .item("RIGHT", 7)
                               .defaultValue(PropValue::ofEnum(7));
  const PropertyDef roof =
      PropertyDef::enumProp("item").item("FLAT", 0).item("GABLE", 1).item("LEFT", 2);
  test_assert(types.addEnumType(kSide, side).ok());
  test_assert(types.addEnumType(kRoof, roof).ok());
  NodeTypeDef s("t.side");
  s.enumInput("side", kSide)
      .input(PropertyDef::floatProp("a").defaultValue(PropValue::ofFloat(2)))
      .output("value", "float")
      .output("other", kSide);
  addType<sideKernel>(rt, s, "t.side");
  NodeTypeDef t("t.text");
  t.input(PropertyDef::stringProp("text"))
      .param(PropertyDef::boolProp("ignore"))
      .output("side", kSide);
  addType<textKernel>(rt, t, "t.text");
}

/* Whether the socket has that value. */
bool gives(GraphInstance &inst, const SocketPath &p, const GraphValue &want)
{
  const Status s = inst.evaluate(p);
  const GraphValue *v = inst.value(p);
  const bool ok = s.ok() && v && *v == want;
  if (!ok) {
    printf("%s: %s\n",
           s.toString().c_str(),
           v && v->type() == GraphValue::Type::String ? v->asString().c_str() : "?");
  }
  return ok;
}
bool says(const Status &s, StatusCode code, const std::string &message)
{
  const bool ok = s.code() == code && message == s.message();
  if (!ok) {
    printf("got: %s\n", s.toString().c_str());
  }
  return ok;
}

/* A def whose input `side` goes to a node of `type`, or to a group, and whose outputs `v`
 * and `o` come from it. */
Graph wrapped(World &w, const char *name, const char *type, const Graph *group)
{
  const Graph g = makeGraph(w.lib, name);
  GraphDef &d = *g.def;
  const int64_t side = addSocket(d, SocketSide::Input, "side", kSide),
                v = addSocket(d, SocketSide::Output, "v", "float"),
                o = addSocket(d, SocketSide::Output, "o", kSide);
  const NodeId in = add(d, "graph.input"), out = add(d, "graph.output"), n = add(d, type);
  if (group) {
    test_assert(d.setGroup(n, group->id).ok());
  }
  /* The node's socket `own`, which a group node has for `iface` of its def. */
  auto socket = [&](SocketSide s, const char *own, const char *iface) {
    return std::string(group ? group->def->interfaceSocket(s, iface)->key().c_str()
                             : own);
  };
  connect(d, in, key(side), n, socket(SocketSide::Input, "side", "side"));
  connect(d, n, socket(SocketSide::Output, "value", "v"), out, key(v));
  connect(d, n, socket(SocketSide::Output, "other", "o"), out, key(o));
  return g;
}

void testGroups()
{
  World w;
  addEnums(w.rt);
  const Graph inner = wrapped(w, "inner", "t.side", nullptr);
  const Graph outer = wrapped(w, "outer", "graph.group", &inner);
  const Graph root = makeGraph(w.lib, "root");
  GraphDef &d = *root.def;
  const NodeId g = add(d, "graph.group"), n = add(d, "t.side");
  test_assert(d.setGroup(g, outer.id).ok());
  const InterfaceSocket &side = *outer.def->interfaceSocket(SocketSide::Input, "side");
  const std::string in = side.key().c_str();
  auto output = [&](const char *name) {
    return SocketPath::of(
        g, outer.def->interfaceSocket(SocketSide::Output, name)->key().c_str());
  };
  const SocketPath v = output("v"), o = output("o");
  GraphInstance inst(&w.rt, &w.lib, root.id);
  /* The type's default, then the interface's, then the group node's own, by the key and
   * by the number. */
  test_assert(gives(inst, v, GraphValue::ofFloat(-2)) && gives(inst, o, text("LEFT")));
  test_assert(outer.def->setInterfaceDefault(side.id, str("LEFT")).ok());
  test_assert(gives(inst, v, GraphValue::ofFloat(2)) && gives(inst, o, text("RIGHT")));
  test_assert(d.setLiteral(g, in, str("RIGHT")).ok());
  test_assert(gives(inst, v, GraphValue::ofFloat(-2)));
  const uint64_t runs = inst.totalRuns();
  test_assert(d.setLiteral(g, in, PropValue::ofEnum(7)).ok());
  test_assert(gives(inst, v, GraphValue::ofFloat(-2)));
  test_assert(d.setLiteral(g, in, PropValue::ofEnum(4)).ok());
  test_assert(gives(inst, v, GraphValue::ofFloat(2)) && inst.totalRuns() > runs);
  /* From a node's output, through both groups. */
  connect(d, n, "other", g, in);
  test_assert(gives(inst, v, GraphValue::ofFloat(2)) && gives(inst, o, text("RIGHT")));
  test_assert(d.setLiteral(n, "side", str("LEFT")).ok());
  test_assert(gives(inst, v, GraphValue::ofFloat(-2)) && gives(inst, o, text("LEFT")));
}

void testSetInput()
{
  World w;
  addEnums(w.rt);
  const Graph g = wrapped(w, "g", "t.side", nullptr);
  const SocketPath v = SocketPath::output("v");
  GraphInstance inst(&w.rt, &w.lib, g.id);
  test_assert(inst.setInput("side", text("LEFT")).ok());
  test_assert(gives(inst, v, GraphValue::ofFloat(2)));
  const Status wrong = inst.setInput("side", text("LEFTT"));
  test_assert(says(
      wrong, StatusCode::TypeMismatch, std::string("input 'side': ") + kNotASide));
  test_assert(wrong.suggestions().size() == 1 &&
              strcmp(wrong.suggestions()[0].c_str(), "LEFT") == 0);
  test_assert(says(inst.setInput("side", GraphValue::ofInt(4)),
                   StatusCode::TypeMismatch,
                   "input 'side': a socket of type 'proc.side' can't hold a value of "
                   "type Int"));
  test_assert(gives(inst, v, GraphValue::ofFloat(2)));

  /* A value set before the input's type changed counts while it fits. */
  const Graph h = makeGraph(w.lib, "h");
  const int64_t id = addSocket(*h.def, SocketSide::Input, "s", kSide);
  const SocketPath s = SocketPath::of(add(*h.def, "graph.input"), key(id));
  GraphInstance other(&w.rt, &w.lib, h.id);
  test_assert(other.setInput("s", text("LEFT")).ok() && gives(other, s, text("LEFT")));
  test_assert(h.def->setInterfaceType(id, kRoof).ok() && gives(other, s, text("LEFT")));
  test_assert(other.setInput("s", text("GABLE")).ok() && gives(other, s, text("GABLE")));
  test_assert(h.def->setInterfaceType(id, kSide).ok() && gives(other, s, text("RIGHT")));
  test_assert(h.def->setInterfaceType(id, "string").ok() &&
              gives(other, s, text("GABLE")));
}

void testKernels()
{
  World w;
  addEnums(w.rt);
  const Graph g = makeGraph(w.lib, "g");
  GraphDef &d = *g.def;
  const NodeId t = add(d, "t.text"), n = add(d, "t.side");
  connect(d, t, "side", n, "side");
  GraphInstance inst(&w.rt, &w.lib, g.id);
  const SocketPath v = SocketPath::of(n, "value");
  test_assert(d.setLiteral(t, "text", str("LEFT")).ok());
  test_assert(gives(inst, v, GraphValue::ofFloat(2)));
  const std::string message = std::string("output 'side': ") + kNotASide;
  test_assert(d.setLiteral(t, "text", str("LEFTT")).ok());
  test_assert(hasCode(inst.evaluate(v), StatusCode::TypeMismatch));
  test_assert(says(inst.error(v)->status, StatusCode::TypeMismatch, message) &&
              inst.error(v)->origin == at({}, t));
  /* The node fails even if the kernel goes on. */
  test_assert(d.setParam(t, "ignore", PropValue::ofBool(true)).ok());
  test_assert(hasCode(inst.evaluate(v), StatusCode::Internal));
  test_assert(says(inst.error(v)->status, StatusCode::Internal, message));
  test_assert(d.setLiteral(t, "text", str("RIGHT")).ok());
  test_assert(gives(inst, v, GraphValue::ofFloat(-2)));
}

/* A table with one column of texts. */
Elements texts(const char *column, std::initializer_list<const char *> values)
{
  Elements t;
  Elements::Column c;
  c.name = column;
  for (const char *s : values) {
    t.keys.append(int64_t(t.keys.size()) + 1);
    c.values.append(text(s));
  }
  t.columns.append(std::move(c));
  return t;
}
bool hasTexts(const Elements *t,
              const char *column,
              std::initializer_list<const char *> want)
{
  const Elements::Column *c = t ? t->column(column) : nullptr;
  bool ok = c && int(c->values.size()) == int(want.size());
  for (int i = 0; ok && i < int(want.size()); i++) {
    ok = c->values[i] == text(want.begin()[i]);
  }
  return ok;
}

Status lowerCase(const GraphValue &in, GraphValue &out)
{
  if (in == text("left")) {
    out = text("LEFT");
    return Status();
  }
  return Status::error(StatusCode::Unsupported, "no such side");
}

void testColumns()
{
  World w;
  addEnums(w.rt);
  Loop l(w);
  GraphDef &d = *l.inner.def;
  const int64_t side = addSocket(d, SocketSide::Input, "side", kSide),
                o = addSocket(d, SocketSide::Output, "o", kSide);
  const NodeId n = add(d, "t.side");
  connect(d, l.innerIn, key(side), n, "side");
  connect(d, n, "other", l.innerOut, key(o));

  /* A column of keys, and the output's column, which is text again. */
  l.set(texts("side", {"LEFT", "RIGHT", "LEFT"}));
  test_assert(l.evaluate().ok() && hasTexts(l.result(), "o", {"RIGHT", "LEFT", "RIGHT"}));
  /* It feeds a string input and an enum input of another foreach. */
  const Graph next = makeGraph(w.lib, "next");
  const int64_t in = addSocket(*next.def, SocketSide::Input, "o", "string"),
                out = addSocket(*next.def, SocketSide::Output, "same", "string");
  const NodeId from = add(*next.def, "graph.input"), to = add(*next.def, "graph.output");
  connect(*next.def, from, key(in), to, key(out));
  GraphDef &r = *l.root.def;
  const NodeId second = add(r, kGraphForeachType);
  test_assert(r.setGroup(second, next.id).ok());
  connect(r, l.node, kElementsSocket, second, kElementsSocket);
  const SocketPath p = SocketPath::of(second, kElementsSocket);
  auto result = [&]() {
    const Status s = l.inst.evaluate(p);
    return s.ok() ? l.inst.value(p)->payload<Elements>() : nullptr;
  };
  test_assert(hasTexts(result(), "same", {"RIGHT", "LEFT", "RIGHT"}));
  test_assert(next.def->setInterfaceType(in, kSide).ok() &&
              next.def->setInterfaceType(out, kSide).ok());
  test_assert(hasTexts(result(), "same", {"RIGHT", "LEFT", "RIGHT"}));

  /* What doesn't fit names the column, and the items where it is a text. */
  l.set(texts("side", {"LEFT", "LEFTT"}));
  const std::string where = "column 'side': ";
  test_assert(l.fails(
      StatusCode::TypeMismatch, {2}, ("element 2: " + where + kNotASide).c_str()));
  l.set(table({5}, {{"side", {4}}}));
  test_assert(l.fails(StatusCode::TypeMismatch,
                      {5},
                      "element 5: column 'side': there is no conversion from float to "
                      "proc.side"));
  /* One of the node's own, without the column. */
  l.set(table({1}, {}));
  test_assert(r.setLiteral(l.node, key(side), str("LEFT")).ok());
  test_assert(l.evaluate().ok() && hasTexts(l.result(), "o", {"RIGHT"}));

  /* An added conversion has the texts that aren't keys, and its own errors. */
  SocketTypeRegistry &types = w.rt.ext<SocketTypeRegistry>();
  test_assert(types.addConversion("string", kSide, lowerCase).ok());
  l.set(texts("side", {"left", "RIGHT"}));
  test_assert(l.evaluate().ok() && hasTexts(l.result(), "o", {"RIGHT", "LEFT"}));
  l.set(texts("side", {"left", "up"}));
  test_assert(l.fails(
      StatusCode::Unsupported, {2}, "element 2: column 'side': no such side"));
}

} // namespace

int main()
{
  testGroups();
  testSetInput();
  testKernels();
  testColumns();
  return test_end();
}
