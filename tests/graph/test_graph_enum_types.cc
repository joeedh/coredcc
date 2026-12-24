/* Enum socket types, and payload types registered by name: registering them in every
 * order, what is refused, who owns them, and an enum type's values and structs. */
#include "edit_fixture.h"

#include "coredcc/base/kit.h"
#include "coredcc/graph/foreach.h"

using namespace fixture;
using Type = GraphValue::Type;

test_init;

namespace {

struct Mesh {
  int verts = 0;
};
/* A second C++ type under Mesh's name. */
struct Impostor {
  int x = 0;
};
/* One that has the name of a type with a literal. */
struct NotFloat {
  int x = 0;
};

} // namespace

template <> struct coredcc::PayloadTraits<Mesh> {
  static constexpr const char *name = "test.Mesh";
};
template <> struct coredcc::PayloadTraits<Impostor> {
  static constexpr const char *name = "test.Mesh";
};
template <> struct coredcc::PayloadTraits<NotFloat> {
  static constexpr const char *name = "float";
};

namespace {

constexpr const char *kSide = "proc.side";
constexpr const char *kSideSocket = "coredcc.GraphSocket:proc.side";
constexpr const char *kSideInterface = "coredcc.GraphInterface:proc.side";

PropertyDef sideItems()
{
  return PropertyDef::enumProp("item").item("LEFT", 4).item("RIGHT", 7, "Right Hand");
}

bool isText(const litestl::util::string &a, const char *b)
{
  return strcmp(a.c_str(), b) == 0;
}
bool mentions(const Status &s, const char *text)
{
  const bool found = strstr(s.message(), text) != nullptr;
  if (!found) {
    printf("'%s' isn't in: %s\n", text, s.message());
  }
  return found;
}
GraphValue str(const char *s)
{
  return GraphValue::ofString(s);
}
bool hasStruct(Runtime &rt, const char *name)
{
  return rt.ext<ApiRegistry>().find(StructId::of(name)) != nullptr;
}

/* ---- payload types by name ---- */

void testNamedPayload()
{
  Runtime rt;
  SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
  const uint64_t before = reg.stamp();
  Result<const SocketType *> list = reg.addNamedPayloadType("proc.list");
  test_assert(list.ok() && reg.find("proc.list") == *list && reg.stamp() > before);
  const SocketType &type = **list;
  test_assert(type.valueType == Type::Payload && !type.hasLiteral() && !type.enumMeta());
  test_assert(type.defaultValue == GraphValue::ofPayload(PayloadRef()));
  test_assert(type.holds(type.defaultValue) && type.checkValue(type.defaultValue).ok());
  test_assert(!reg.canConvert(type, *reg.find("string")) && reg.canConvert(type, type));

  /* Again: the same type, and nothing changes. */
  const uint64_t after = reg.stamp();
  test_assert(*reg.addNamedPayloadType("proc.list") == *list && reg.stamp() == after);

  /* Another payload doesn't fit, and checkValue says so. */
  const GraphValue mesh = GraphValue::ofPayload(makePayload(Mesh{1}));
  test_assert(!type.holds(mesh));
  test_assert(hasCode(type.checkValue(mesh), StatusCode::TypeMismatch));
  test_assert(mentions(type.checkValue(mesh), "proc.list"));

  for (const char *bad : {"", ".", "a.", ".a", "a..b", "1a", "a b", "a-b"}) {
    test_assert(hasCode(reg.addNamedPayloadType(bad), StatusCode::InvalidArgument));
  }
  test_assert(hasCode(reg.addNamedPayloadType("float"), StatusCode::AlreadyExists));
  test_assert(reg.addEnumType(kSide, sideItems()).ok());
  test_assert(hasCode(reg.addNamedPayloadType(kSide), StatusCode::AlreadyExists));
  {
    EvaluationScope scope(rt);
    test_assert(hasCode(reg.addNamedPayloadType("proc.late"), StatusCode::Busy));
  }
  test_assert(!reg.find("proc.late"));
  test_assert(rt.validateAll().ok());
}

/* By name and by C++ type, in either order: one type. */
void testNamedAndTyped()
{
  const GraphValue mesh = GraphValue::ofPayload(makePayload(Mesh{1}));
  {
    Runtime rt;
    SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
    Result<const SocketType *> named = reg.addNamedPayloadType("test.Mesh");
    test_assert(named.ok() && (*named)->holds(mesh) && reg.typeOf(mesh) == *named);
    test_assert(*reg.addPayloadType<Mesh>() == *named);
    /* Mesh has the name now, whoever asks. */
    test_assert(hasCode(reg.addPayloadType<Impostor>(), StatusCode::AlreadyExists));
    test_assert(*reg.addNamedPayloadType("test.Mesh") == *named);
    test_assert(*reg.addPayloadType<Mesh>() == *named);
    test_assert(rt.validateAll().ok());
  }
  {
    Runtime rt;
    SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
    Result<const SocketType *> typed = reg.addPayloadType<Mesh>();
    test_assert(typed.ok() && *reg.addNamedPayloadType("test.Mesh") == *typed);
    test_assert(hasCode(reg.addPayloadType<Impostor>(), StatusCode::AlreadyExists));
    test_assert(hasCode(reg.addPayloadType<NotFloat>(), StatusCode::AlreadyExists));
    test_assert(rt.validateAll().ok());
  }
  {
    /* The payload that NodeTypeRegistry adds when it is made. */
    Runtime rt;
    SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
    const char *name = PayloadTraits<Elements>::name;
    Result<const SocketType *> named = reg.addNamedPayloadType(name);
    test_assert(named.ok());
    rt.ext<NodeTypeRegistry>();
    test_assert(*reg.addPayloadType<Elements>() == *named);
    test_assert(rt.validateAll().ok());
  }
}

/* ---- registering an enum type ---- */

/* Whether NodeTypeRegistry is there already or not, the type and its structs are too. */
void testEnumOrder(bool nodesFirst)
{
  Runtime rt;
  SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
  if (nodesFirst) {
    rt.ext<NodeTypeRegistry>();
  }
  test_assert(bool(rt.findExt<NodeTypeRegistry>()) == nodesFirst);
  const uint64_t stamp = reg.stamp();
  const uint64_t epoch = nodesFirst ? rt.ext<ChangeBus>().epoch() : 0;
  Result<const SocketType *> side = reg.addEnumType(kSide, sideItems());
  test_assert(side.ok() && reg.find(kSide) == *side && reg.stamp() > stamp);
  test_assert(!nodesFirst || rt.ext<ChangeBus>().epoch() > epoch);
  test_assert(rt.findExt<NodeTypeRegistry>());
  test_assert(hasStruct(rt, kSideSocket) && hasStruct(rt, kSideInterface));
  test_assert(hasStruct(rt, "coredcc.GraphSocket:float"));

  /* The value members are Enums with the items. */
  const ApiRegistry &api = rt.ext<ApiRegistry>();
  const ApiMember *value = api.findMember(StructId::of(kSideSocket), "value");
  const ApiMember *def = api.findMember(StructId::of(kSideInterface), "default");
  test_assert(value && value->def().kind() == PropKind::Enum);
  test_assert(def && def->def().enumMeta()->findKey("RIGHT")->value == 7);

  /* A String that says nothing of its socket is a string. */
  const SocketType *string = reg.find("string");
  test_assert(reg.builtin(Type::String) == string && string != *side);
  test_assert(reg.typeOf(str("LEFT")) == string);
  test_assert(reg.literalType(sideItems()) == nullptr);

  /* It links to itself alone, until a host adds a conversion. */
  Result<const SocketType *> twin = reg.addEnumType("proc.twin", sideItems());
  test_assert(twin.ok() && reg.canConvert(**side, **side));
  for (const SocketType *other : {string, reg.find("int"), *twin}) {
    test_assert(!reg.canConvert(**side, *other) && !reg.canConvert(*other, **side));
  }
  test_assert(rt.validateAll().ok());
}

void testEnumAgain()
{
  Runtime rt;
  SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
  const SocketType *side = *reg.addEnumType(kSide, sideItems());
  const uint64_t stamp = reg.stamp(), epoch = rt.ext<ChangeBus>().epoch();

  /* Another name, other UI names, and the default given instead of implied. */
  PropertyDef same = PropertyDef::enumProp("other").item("LEFT", 4, "L").item("RIGHT", 7);
  same.uiName("Other").defaultValue(PropValue::ofEnum(4));
  test_assert(*reg.addEnumType(kSide, same) == side);
  test_assert(isText(side->enumMeta()->items[1].uiName, "Right Hand"));
  test_assert(reg.stamp() == stamp && rt.ext<ChangeBus>().epoch() == epoch);

  const PropertyDef others[] = {
      PropertyDef::enumProp("item").item("LEFT", 4),
      PropertyDef::enumProp("item").item("LEFT", 4).item("RIGHT", 8),
      PropertyDef::enumProp("item").item("LEFT", 4).item("WRONG", 7),
      PropertyDef::enumProp("item").item("LEFT", 4).item("RIGHT", 7).item("UP", 9),
      sideItems().defaultValue(PropValue::ofEnum(7)),
      /* The order, with the same default. */
      PropertyDef::enumProp("item")
          .item("RIGHT", 7)
          .item("LEFT", 4)
          .defaultValue(PropValue::ofEnum(4)),
  };
  for (const PropertyDef &def : others) {
    test_assert(hasCode(reg.addEnumType(kSide, def), StatusCode::AlreadyExists));
  }
  test_assert(side->enumMeta()->items.size() == 2 && reg.stamp() == stamp);
  test_assert(rt.validateAll().ok());
}

void testEnumRefused()
{
  Runtime rt;
  SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
  auto refused = [&](const char *name, const PropertyDef &def, StatusCode code) {
    int before = 0, after = 0;
    reg.forEachType([&](const SocketType &) { before++; });
    const bool ok = hasCode(reg.addEnumType(name, def), code);
    reg.forEachType([&](const SocketType &) { after++; });
    return ok && before == after;
  };
  const StatusCode invalid = StatusCode::InvalidArgument;

  for (const char *bad : {"", "a.", "a..b", "1a", "a b"}) {
    test_assert(refused(bad, sideItems(), invalid));
  }
  /* Defs that aren't valid: no items, a key twice, a default that is no item. */
  test_assert(refused(kSide, PropertyDef::enumProp("item"), invalid));
  test_assert(refused(kSide, sideItems().item("LEFT", 9), invalid));
  test_assert(refused(kSide, sideItems().defaultValue(PropValue::ofEnum(5)), invalid));
  test_assert(refused(kSide, sideItems().apiName("not a name"), invalid));
  /* Other kinds, and what a socket type can't be. */
  test_assert(refused(kSide, PropertyDef::intProp("item"), invalid));
  test_assert(refused(kSide, PropertyDef::flagsProp("item").item("A", 1), invalid));
  test_assert(refused(kSide, sideItems().access(PropAccess::Optional), invalid));
  test_assert(refused(kSide, sideItems().itemsAtRunTime(), invalid));
  test_assert(refused(kSide, sideItems().fromContext("side"), invalid));
  test_assert(
      refused(kSide, sideItems().dynamic([](PropertyDef &, const void *) {}), invalid));
  /* None of these got as far as making the node types. */
  test_assert(!rt.findExt<NodeTypeRegistry>());

  /* Names that are taken: by a built-in type, a payload, and the one that is added with
   * the node types. */
  rt.ext<NodeTypeRegistry>();
  test_assert(reg.addNamedPayloadType("proc.list").ok());
  for (const char *used : {"string", "color", "proc.list", PayloadTraits<Elements>::name})
  {
    test_assert(refused(used, sideItems(), StatusCode::AlreadyExists));
  }
  /* A struct's name: neither the type nor the other struct is registered. */
  test_assert(rt.ext<ApiRegistry>().add(ApiStruct(kSideInterface)).ok());
  test_assert(refused(kSide, sideItems(), StatusCode::AlreadyExists));
  test_assert(!hasStruct(rt, kSideSocket));
  {
    EvaluationScope scope(rt);
    test_assert(refused("proc.late", sideItems(), StatusCode::Busy));
  }
  test_assert(rt.validateAll().ok());
}

/* ---- kits ---- */

/* The kit that registers a type owns it and its structs, also when that is what makes the
 * node types, which are coredcc's. A later registration changes no owner. */
void testKits()
{
  Runtime rt;
  KitRegistry &kits = rt.kits();
  KitDef first("test.first");
  first.registerFn([](Runtime &r) {
    SocketTypeRegistry &reg = r.ext<SocketTypeRegistry>();
    CDCC_TRY(reg.addEnumType(kSide, sideItems()).status());
    return reg.addNamedPayloadType("test.Mesh").status();
  });
  Result<const Kit *> a = kits.add(std::move(first));
  test_assert(a.ok());
  KitDef second("test.second");
  second.registerFn([](Runtime &r) {
    SocketTypeRegistry &reg = r.ext<SocketTypeRegistry>();
    CDCC_TRY(reg.addEnumType(kSide, sideItems()).status());
    return reg.addPayloadType<Mesh>().status();
  });
  test_assert(kits.add(std::move(second)).ok());

  test_assert(kits.ownerOf<SocketTypeRegistry>(kSide) == *a);
  test_assert(kits.ownerOf<SocketTypeRegistry>("test.Mesh") == *a);
  test_assert(kits.ownerOf<ApiRegistry>(kSideSocket) == *a);
  test_assert(kits.ownerOf<ApiRegistry>(kSideInterface) == *a);
  test_assert(kits.ownerOf<ApiRegistry>("coredcc.GraphSocket:float") == kits.core());
  test_assert(kits.ownerOf<NodeTypeRegistry>("value.float") == kits.core());

  /* A strict host refuses both outside a kit, and nothing of them is left. */
  kits.setStrict();
  SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
  const Status s = reg.addEnumType("proc.loose", sideItems()).status();
  test_assert(hasCode(s, StatusCode::FailedPrecondition) && mentions(s, "proc.loose"));
  test_assert(!reg.find("proc.loose") &&
              !hasStruct(rt, "coredcc.GraphSocket:proc.loose"));
  test_assert(
      hasCode(reg.addNamedPayloadType("proc.loose"), StatusCode::FailedPrecondition));
  test_assert(rt.validateAll().ok());
}

/* ---- values ---- */

void testEnumValues()
{
  Runtime rt;
  SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
  const SocketType &side = **reg.addEnumType(
      kSide, sideItems().uiName("Leaks").defaultValue(PropValue::ofEnum(7)));
  test_assert(side.hasLiteral() && side.valueType == Type::String);
  test_assert(side.defaultValue == str("RIGHT"));
  test_assert(side.enumMeta() && side.enumMeta()->items.size() == 2);
  test_assert(!reg.find("string")->enumMeta() && !reg.find("color")->enumMeta());

  test_assert(side.holds(str("LEFT")) && side.checkValue(str("LEFT")).ok());
  for (const char *bad : {"LEFTT", "left", ""}) {
    test_assert(!side.holds(str(bad)));
    test_assert(hasCode(side.checkValue(str(bad)), StatusCode::TypeMismatch));
  }
  const Status wrong = side.checkValue(str("LEFTT"));
  test_assert(mentions(wrong, "'LEFTT'") && mentions(wrong, "LEFT, RIGHT"));
  test_assert(mentions(wrong, kSide) && wrong.suggestions().size() == 1);
  test_assert(!side.holds(GraphValue::ofInt(4)) && !side.holds(GraphValue()));
  test_assert(mentions(side.checkValue(GraphValue::ofInt(4)), "Int"));
  test_assert(!side.checkValue(GraphValue()).ok());
  test_assert(reg.find("float")->checkValue(GraphValue::ofFloat(1)).ok());
  test_assert(mentions(reg.find("float")->checkValue(str("x")), "String"));

  /* The literal's def: its own name, the items and the default, and nothing else. */
  const PropertyDef def = side.literalDef("edgeSide");
  test_assert(def.validate().ok() && def.kind() == PropKind::Enum);
  test_assert(isText(def.apiName(), "edgeSide") && isText(def.uiName(), "Edge Side"));
  test_assert(def.defaultValue() == PropValue::ofEnum(7));
  test_assert(def.enumMeta()->items.size() == 2 &&
              isText(def.enumMeta()->items[1].uiName, "Right Hand"));

  /* Numbers in properties, keys in sockets. */
  test_assert(*side.fromProp(PropValue::ofEnum(4)) == str("LEFT"));
  test_assert(*side.fromProp(*coerce(def, PropValue::ofString("RIGHT"))) == str("RIGHT"));
  test_assert(hasCode(side.fromProp(PropValue::ofEnum(5)), StatusCode::OutOfRange));
  test_assert(*side.fromProp(PropValue::ofString("LEFT")) == str("LEFT"));
  test_assert(side.fromProp(PropValue())->isNone());
  test_assert(side.toProp(str("RIGHT")) == PropValue::ofEnum(7));
  test_assert(side.toProp(str("LEFTT")).isUndefined());
  test_assert(side.toProp(GraphValue::ofInt(4)).isUndefined());

  /* Every other type: what GraphValue's do. */
  reg.forEachType([&](const SocketType &t) {
    if (&t != &side && t.hasLiteral()) {
      const PropValue p = t.toProp(t.defaultValue);
      test_assert(p == t.defaultValue.toProp() && *t.fromProp(p) == t.defaultValue);
      test_assert(hasCode(t.fromProp(PropValue::ofEnum(4)), StatusCode::Unsupported));
    }
  });

  /* A conversion that gives no key of the type is the conversion's error. */
  test_assert(reg.addConversion("string",
                                kSide,
                                [](const GraphValue &in, GraphValue &out) {
                                  out = in;
                                  return Status();
                                })
                  .ok());
  GraphValue out;
  const SocketType &string = *reg.find("string");
  test_assert(reg.convert(string, side, str("LEFT"), out).ok() && out == str("LEFT"));
  const Status bad = reg.convert(string, side, str("UP"), out);
  test_assert(hasCode(bad, StatusCode::Internal) && mentions(bad, "'UP'"));
  test_assert(out == str("LEFT") && rt.validateAll().ok());
}

/* ---- in a graph ---- */

/* What is stored is the key; at a path it reads as the number. A key that is no item
 * reads as the default. */
void testPaths()
{
  Doc d;
  test_assert(d.rt.ext<SocketTypeRegistry>().addEnumType(kSide, sideItems()).ok());
  const Graph g = makeGraph(d.lib, "g");
  GraphDef &def = *g.def;
  const int64_t in = addSocket(def, SocketSide::Input, "side", kSide);
  const std::string input = "graphs[\"g\"].inputs[\"side\"]";
  test_assert(d.is(input + ".type", PropValue::ofString(kSide)));
  test_assert(d.is(input + ".default", PropValue::ofEnum(4)));
  test_assert(def.restoreInterfaceDefault(in, PropValue::ofString("RIGHT")).ok());
  test_assert(d.is(input + ".default", PropValue::ofEnum(7)));
  test_assert(def.restoreInterfaceDefault(in, PropValue::ofString("GONE")).ok());
  test_assert(d.is(input + ".default", PropValue::ofEnum(4)));

  const int64_t out = addSocket(def, SocketSide::Output, "side", kSide);
  const NodeId node = add(def, kGraphOutputType);
  const std::string socket =
      "graphs[\"g\"].nodes[#" + std::to_string(node.value) + "].sockets[\"side\"]";
  test_assert(d.is(socket + ".value", PropValue::ofEnum(4)));
  for (const char *stored : {"RIGHT", "GONE"}) {
    NodeValue v;
    v.name = key(out).c_str();
    v.value = PropValue::ofString(stored);
    NodeValues values;
    values.append(v);
    test_assert(def.restoreValues(node, false, key(out), values).ok());
    const bool fits = strcmp(stored, "RIGHT") == 0;
    test_assert(d.is(socket + ".value", PropValue::ofEnum(fits ? 7 : 4)));
  }
}

Status sideKernel(NodeExecContext &ctx)
{
  return ctx.setOutput(0, str("LEFT"));
}

/* An output of a node type, and links: to the same type, and to no other. */
void testNodeTypes()
{
  Doc d;
  SocketTypeRegistry &reg = d.rt.ext<SocketTypeRegistry>();
  test_assert(reg.addEnumType(kSide, sideItems()).ok());
  test_assert(reg.addNamedPayloadType("proc.list").ok());
  NodeTypeDef type("t.side");
  type.payloadInput("list", "proc.list").output("value", kSide);
  test_assert(addType<sideKernel>(d.rt, type, "t.side")->outputs[0].type ==
              reg.find(kSide));

  /* An enum isn't a payload, and an Enum def names no enum type. */
  const NodeTypeRegistry &types = d.rt.ext<NodeTypeRegistry>();
  NodeTypeDef payload("t.payload"), input("t.input");
  payload.payloadInput("side", kSide).output("value", kSide);
  test_assert(hasCode(types.checkDef(payload), StatusCode::InvalidArgument));
  input.input(sideItems()).output("value", kSide);
  test_assert(hasCode(types.checkDef(input), StatusCode::InvalidArgument));

  const Graph g = makeGraph(d.lib, "g");
  GraphDef &def = *g.def;
  const int64_t side = addSocket(def, SocketSide::Output, "side", kSide);
  const int64_t text = addSocket(def, SocketSide::Output, "text", "string");
  const NodeId a = add(def, "t.side"), s = add(def, "value.string"),
               o = add(def, kGraphOutputType);
  connect(def, a, "value", o, key(side));
  test_assert(hasCode(def.link({a, "value"}, {o, key(text)}), StatusCode::TypeMismatch));
  test_assert(hasCode(def.link({s, "value"}, {o, key(side)}), StatusCode::TypeMismatch));
}

} // namespace

int main()
{
  testNamedPayload();
  testNamedAndTyped();
  testEnumOrder(false);
  testEnumOrder(true);
  testEnumAgain();
  testEnumRefused();
  testKits();
  testEnumValues();
  testPaths();
  testNodeTypes();
  return test_end();
}
