/* Values of enum sockets in a def: inputs of node types, literals and interface defaults,
 * stored as keys, through changes of the socket's type, undo and files. */
#include "edit_fixture.h"
#include "io_compare.h"

#include "coredcc/api/library_io.h"

using namespace fixture;
using litestl::util::Vector;

test_init;

namespace {

constexpr const char *kSide = "proc.side";
constexpr const char *kRoof = "proc.roof";

PropertyDef sideItems()
{
  return PropertyDef::enumProp("item").item("LEFT", 4).item("RIGHT", 7, "Right Hand");
}

/* It shares the key LEFT with proc.side, under another number. */
PropertyDef roofItems()
{
  return PropertyDef::enumProp("item").item("FLAT", 0).item("GABLE", 1).item("LEFT", 2);
}

Status nothing(NodeExecContext &)
{
  return Status();
}

NodeTypeDef wallType(const char *name = "t.wall", const char *socket = kSide)
{
  NodeTypeDef t(name);
  t.input(PropertyDef::floatProp("a").defaultValue(PropValue::ofFloat(2)))
      .enumInput("side", socket)
      .payloadInput("list", "proc.list")
      .enumInput("other", socket, "LEFT", "The Other")
      .input(PropertyDef::intProp("n"))
      .output("value", socket);
  return t;
}

void addEnums(Runtime &rt)
{
  SocketTypeRegistry &reg = rt.ext<SocketTypeRegistry>();
  test_assert(reg.addNamedPayloadType("proc.list").ok());
  test_assert(
      reg.addEnumType(kSide, sideItems().defaultValue(PropValue::ofEnum(7))).ok());
  test_assert(reg.addEnumType(kRoof, roofItems()).ok());
  NodeTypeDef wall = wallType();
  addType<nothing>(rt, wall, "t.wall");
}

PropValue str(const char *s)
{
  return PropValue::ofString(s);
}
PropValue item(int64_t number)
{
  return PropValue::ofEnum(number);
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

/* The values stored at an input, whatever their type. */
NodeValues storedAt(const GraphDef &def, NodeId node, const std::string &key)
{
  NodeValues out;
  for (const NodeValue &v : def.node(node)->literals()) {
    if (key == v.name.c_str()) {
      out.append(v);
    }
  }
  return out;
}
/* Whether that is one String, in use or not. */
bool stores(const GraphDef &def,
            NodeId node,
            const std::string &key,
            const char *text,
            bool off = false)
{
  const NodeValues v = storedAt(def, node, key);
  const bool ok = v.size() == 1 && v[0].value == str(text) && v[0].off == off;
  for (int i = 0; !ok && i < int(v.size()); i++) {
    printf("stored: %s%s\n", v[i].value.toString().c_str(), v[i].off ? " (off)" : "");
  }
  return ok;
}

using Bytes = Vector<uint8_t>;
Bytes save(const Library &lib)
{
  Result<Bytes> b = saveLibrary(lib);
  if (!b.ok()) {
    printf("save: %s\n", b.status().toString().c_str());
  }
  test_assert(b.ok());
  return *b;
}
void load(Doc &d, const Bytes &bytes)
{
  Result<LoadReport> r =
      loadLibrary(d.ctx, std::span<const uint8_t>(bytes.data(), size_t(bytes.size())));
  if (!r.ok()) {
    printf("load: %s\n", r.status().toString().c_str());
  }
  test_assert(r.ok() && r->issues.total == 0);
}
bool same(const Bytes &a, const Bytes &b)
{
  return a.size() == b.size() && memcmp(a.data(), b.data(), size_t(a.size())) == 0;
}
Graph graphNamed(Library &lib, const char *name)
{
  Graph g;
  lib.forEach([&](BlockHandle h, const Datablock &b) {
    if (strcmp(b.name().c_str(), name) == 0 && b.state() == BlockState::Live) {
      g = Graph{h, b.id(), graphDefOf(lib, h)};
    }
  });
  test_assert(g.def);
  return g;
}

/* What is saved is read again, as it was, and gives the same bytes. */
void checkRoundTrip(Doc &d)
{
  const Bytes bytes = save(d.lib);
  Doc other;
  addEnums(other.rt);
  load(other, bytes);
  for (const char *name : {"inner", "outer"}) {
    test_assert(
        sameGraph(*graphNamed(d.lib, name).def, *graphNamed(other.lib, name).def));
  }
  test_assert(same(bytes, save(other.lib)));
}

/* "outer" has a group node of "inner", whose input "choice" is of the given type, and a
 * wall. */
struct Content {
  Graph inner, outer;
  int64_t choice = 0;
  NodeId group, wall;

  Content(Doc &d, const char *type)
      : inner(makeGraph(d.lib, "inner")), outer(makeGraph(d.lib, "outer"))
  {
    d.lib.setFlag(outer.h, BlockFlags::Root, true);
    choice = addSocket(*inner.def, SocketSide::Input, "choice", type);
    group = add(*outer.def, kGraphGroupType);
    wall = add(*outer.def, "t.wall");
    test_assert(outer.def->setGroup(group, inner.id).ok());
  }
  std::string node(NodeId n, const char *rest) const
  {
    return "graphs[\"outer\"].nodes[#" + std::to_string(n.value) + "]" + rest;
  }
  std::string socket(const char *member) const
  {
    return node(group, ".sockets[\"choice\"].") + member;
  }
};

const std::string kDefault = "graphs[\"inner\"].inputs[\"choice\"].default";

Status setType(Doc &d, const Content &c, const char *type)
{
  return runGraphEdit(d.ctx, c.inner.id, "type", [&](GraphEdit &e) {
    return e.setInterfaceType(c.choice, type);
  });
}

/* ---- node types ---- */

void testEnumInput()
{
  Runtime rt;
  addEnums(rt);
  const SocketType *side = rt.ext<SocketTypeRegistry>().find(kSide);
  const NodeTypeRegistry &types = rt.ext<NodeTypeRegistry>();
  const NodeType &wall = *types.find("t.wall");

  /* Every input has its own literal, with an enum and a payload in between. */
  test_assert(wall.inputs.size() == 5 && wall.literalDefs.size() == 4);
  for (int i = 0; i < 5; i++) {
    const PropertyDef *def = wall.literal(i);
    test_assert(bool(def) == (i != 2));
    test_assert(!def || def->apiName() == wall.inputs[i].name);
  }
  test_assert(wall.inputs[1].type == side && wall.inputs[3].type == side);
  test_assert(isText(wall.inputInfos[1].typeName, kSide));
  test_assert(wall.inputs[1].defaultValue == GraphValue::ofString("RIGHT"));
  test_assert(wall.inputs[3].defaultValue == GraphValue::ofString("LEFT"));
  test_assert(wall.literal(1)->kind() == PropKind::Enum &&
              wall.literal(1)->defaultValue() == item(7) &&
              wall.literal(3)->defaultValue() == item(4));
  test_assert(isText(wall.inputs[1].uiName, "Side") &&
              isText(wall.literal(1)->uiName(), "Side"));
  test_assert(isText(wall.inputs[3].uiName, "The Other") &&
              isText(wall.literal(3)->uiName(), "The Other"));

  /* As for a payload, there is no def to change, but there is a UI name. */
  NodeTypeDef named = wallType("t.named");
  test_assert(!named.inputDef("side") && !named.inputDef("list") && named.inputDef("n"));
  test_assert(named.setSocketUiName(false, "side", "Which") && !named.inputDef("side"));
  const NodeType *t = addType<nothing>(rt, named, "t.named");
  test_assert(isText(t->inputs[1].uiName, "Which") &&
              isText(t->literal(1)->uiName(), "Which"));

  auto refused = [&](const char *name, const char *socket, const char *key) {
    NodeTypeDef d("t.bad");
    d.enumInput(name, socket, key).output("value", "float");
    return types.checkDef(d);
  };
  test_assert(hasCode(refused("side", "proc.sied", ""), StatusCode::NotFound));
  const Status key = refused("side", kSide, "LEFTT");
  test_assert(hasCode(key, StatusCode::NotFound) && mentions(key, "'LEFTT'"));
  test_assert(key.suggestions().size() == 1);
  for (const char *socket : {"string", "int", "proc.list"}) {
    test_assert(hasCode(refused("side", socket, ""), StatusCode::InvalidArgument));
  }
  test_assert(hasCode(refused("length", kSide, ""), StatusCode::InvalidArgument));
  NodeTypeDef twin = wallType("t.twin");
  twin.enumInput("a", kSide);
  test_assert(hasCode(types.checkDef(twin), StatusCode::InvalidArgument));
  NodeTypeDef plain("t.plain");
  plain.input(sideItems()).output("value", "float");
  const Status s = types.checkDef(plain);
  test_assert(hasCode(s, StatusCode::InvalidArgument) && mentions(s, "enumInput"));
  test_assert(rt.validateAll().ok());
}

/* A kernel can be replaced if the enum types are the same ones. Defaults don't count. */
void testReplace()
{
  Runtime rt;
  addEnums(rt);
  test_assert(rt.ext<SocketTypeRegistry>().addEnumType("proc.twin", sideItems()).ok());
  const NodeTypeRegistry &types = rt.ext<NodeTypeRegistry>();
  test_assert(types.checkReplace(wallType()).ok());
  test_assert(types.checkReplace(wallType().copy()).ok());
  test_assert(hasCode(types.checkReplace(wallType("t.wall", "proc.twin")),
                      StatusCode::FailedPrecondition));

  auto door = [](const char *socket, const char *key) {
    NodeTypeDef t("t.door");
    t.enumInput("side", socket, key).output("value", "float");
    return t;
  };
  NodeTypeDef first = door(kSide, "LEFT");
  addType<nothing>(rt, first, "t.door");
  test_assert(types.checkReplace(door(kSide, "RIGHT")).ok());
  /* The same items under another name, and text in the place of an enum. */
  test_assert(hasCode(types.checkReplace(door("proc.twin", "LEFT")),
                      StatusCode::FailedPrecondition));
  NodeTypeDef text("t.door");
  text.input(PropertyDef::stringProp("side")).output("value", "float");
  test_assert(hasCode(types.checkReplace(text), StatusCode::FailedPrecondition));
}

/* ---- setting values ---- */

/* The inputs of a kernel's node. */
void testNode()
{
  Doc d;
  addEnums(d.rt);
  const Content c(d, kSide);
  GraphDef &def = *c.outer.def;
  const GraphNode &wall = *def.node(c.wall);
  const SocketType &side = *d.rt.ext<SocketTypeRegistry>().find(kSide);
  const std::string path = c.node(c.wall, ".inputs.side");
  test_assert(d.is(path, item(7)) && d.is(c.node(c.wall, ".inputs.other"), item(4)));

  test_assert(d.set(path, str("LEFT")).ok());
  test_assert(d.is(path, item(4)) && stores(def, c.wall, "side", "LEFT"));
  test_assert(def.literalValue(wall, "side", side) == GraphValue::ofString("LEFT"));
  test_assert(def.usesLiteral(wall, "side") && def.checkLiteral(wall, "side").ok());
  test_assert(d.set(path, item(7)).ok() && stores(def, c.wall, "side", "RIGHT"));
  test_assert(d.undo().ok() && stores(def, c.wall, "side", "LEFT") &&
              d.is(path, item(4)));
  test_assert(d.undo().ok() && storedAt(def, c.wall, "side").size() == 0);
  test_assert(d.redo().ok() && d.is(path, item(4)));

  /* The setter, with a key and with a number; what isn't an item changes nothing. */
  test_assert(def.setLiteral(c.wall, "side", item(7)).ok());
  test_assert(stores(def, c.wall, "side", "RIGHT"));
  test_assert(def.setLiteral(c.wall, "side", str("LEFT")).ok());
  test_assert(
      hasCode(def.setLiteral(c.wall, "side", str("LEFTT")), StatusCode::NotFound));
  test_assert(hasCode(def.setLiteral(c.wall, "side", item(5)), StatusCode::OutOfRange));
  test_assert(hasCode(d.set(path, str("LEFTT")), StatusCode::NotFound));
  test_assert(stores(def, c.wall, "side", "LEFT"));

  /* Out of use and back; reset. */
  test_assert(def.useLiteral(c.wall, "side", false).ok() && d.is(path, item(7)));
  test_assert(stores(def, c.wall, "side", "LEFT", true));
  test_assert(def.useLiteral(c.wall, "side", true).ok() && d.is(path, item(4)));
  test_assert(def.setLiteral(c.wall, "side", PropValue()).ok());
  test_assert(storedAt(def, c.wall, "side").size() == 0 && d.is(path, item(7)));
  /* One that was never set starts with the input's default, as its key. */
  test_assert(def.useLiteral(c.wall, "other", true).ok());
  test_assert(stores(def, c.wall, "other", "LEFT"));
  /* An input that has none, or isn't there. */
  test_assert(def.checkLiteral(wall, "side").ok() && def.checkLiteral(wall, "list").ok());
  test_assert(def.checkLiteral(wall, "no").ok());
  checkRoundTrip(d);
}

/* The default of an interface input, and the value at a group node, which uses it. */
void testInterface()
{
  Doc d;
  addEnums(d.rt);
  const Content c(d, kSide);
  GraphDef &inner = *c.inner.def, &outer = *c.outer.def;
  auto stored = [&]() { return inner.interfaceSocket(c.choice)->defaultValue; };
  test_assert(d.is(kDefault, item(7)) && d.is(c.socket("value"), item(7)));

  test_assert(d.set(kDefault, str("LEFT")).ok() && stored() == str("LEFT"));
  test_assert(d.is(kDefault, item(4)) && d.is(c.socket("value"), item(4)));
  test_assert(inner.checkInterfaceDefault(c.choice).ok());
  test_assert(d.set(kDefault, item(7)).ok() && stored() == str("RIGHT"));
  test_assert(d.undo().ok() && stored() == str("LEFT"));
  test_assert(d.undo().ok() && stored().isUndefined() && d.is(kDefault, item(7)));
  test_assert(d.redo().ok() && stored() == str("LEFT") && d.is(kDefault, item(4)));
  test_assert(inner.setInterfaceDefault(c.choice, item(7)).ok() &&
              stored() == str("RIGHT"));
  test_assert(
      hasCode(inner.setInterfaceDefault(c.choice, str("UP")), StatusCode::NotFound));
  test_assert(
      hasCode(inner.setInterfaceDefault(c.choice, item(0)), StatusCode::OutOfRange));
  test_assert(inner.setInterfaceDefault(c.choice, str("LEFT")).ok());

  /* The group node's own value comes before the default. */
  const std::string at = key(c.choice);
  test_assert(!outer.usesLiteral(*outer.node(c.group), at));
  test_assert(d.set(c.socket("value"), str("RIGHT")).ok());
  test_assert(stores(outer, c.group, at, "RIGHT") && d.is(c.socket("value"), item(7)));
  test_assert(d.is(c.socket("isSet"), PropValue::ofBool(true)));
  test_assert(d.set(c.socket("isSet"), PropValue::ofBool(false)).ok());
  test_assert(d.is(c.socket("value"), item(4)) &&
              stores(outer, c.group, at, "RIGHT", true));
  test_assert(d.undo().ok() && d.is(c.socket("value"), item(7)));
  test_assert(d.undo().ok() && storedAt(outer, c.group, at).size() == 0);
  /* In use without a value of its own: the default's key. */
  test_assert(d.set(c.socket("isSet"), PropValue::ofBool(true)).ok());
  test_assert(stores(outer, c.group, at, "LEFT"));
  checkRoundTrip(d);

  test_assert(outer.setLiteral(c.group, at, PropValue()).ok());
  test_assert(inner.setInterfaceDefault(c.choice, PropValue()).ok());
  test_assert(d.is(kDefault, item(7)) && d.is(c.socket("value"), item(7)));
  test_assert(inner.checkInterfaceDefault(12345).ok()); /* there is none */
}

/* ---- values that no longer fit ---- */

/* An input changes from text, or from an enum, to another enum while a node in another
 * def has a value for it. The new value takes the place of the old one: a second String
 * would make a file that can't be loaded. */
void testTypeChange(const char *from, const char *text, bool byPath)
{
  Doc d;
  addEnums(d.rt);
  const Content c(d, from);
  GraphDef &outer = *c.outer.def, &inner = *c.inner.def;
  const GraphNode &group = *outer.node(c.group);
  const std::string at = key(c.choice);
  auto set = [&](const char *value) {
    return byPath ? d.set(c.socket("value"), str(value))
                  : runGraphEdit(d.ctx, c.outer.id, "set", [&](GraphEdit &e) {
                      return e.setLiteral(c.group, at, str(value));
                    });
  };
  test_assert(set(text).ok() && d.set(kDefault, str(text)).ok());
  test_assert(setType(d, c, kRoof).ok());

  /* The old text stays, unused; the interface's own default goes. */
  const Status misfit = outer.checkLiteral(group, at);
  test_assert(hasCode(misfit, StatusCode::TypeMismatch) && mentions(misfit, text) &&
              mentions(misfit, "FLAT, GABLE, LEFT"));
  test_assert(stores(outer, c.group, at, text) && !outer.usesLiteral(group, at));
  test_assert(d.is(c.socket("value"), item(0)) &&
              d.is(c.socket("isSet"), PropValue::ofBool(false)));
  test_assert(inner.interfaceSocket(c.choice)->defaultValue.isUndefined());
  checkRoundTrip(d);

  test_assert(set("GABLE").ok());
  test_assert(stores(outer, c.group, at, "GABLE") && d.is(c.socket("value"), item(1)));
  test_assert(outer.checkLiteral(group, at).ok());
  checkRoundTrip(d);

  test_assert(d.undo().ok() && stores(outer, c.group, at, text));
  test_assert(!outer.checkLiteral(group, at).ok());
  test_assert(d.undo().ok() && outer.checkLiteral(group, at).ok());
  test_assert(inner.interfaceSocket(c.choice)->defaultValue == str(text));
  test_assert(outer.usesLiteral(group, at));
  test_assert(d.redo().ok() && d.redo().ok());
  test_assert(stores(outer, c.group, at, "GABLE") && d.is(c.socket("value"), item(1)));
  checkRoundTrip(d);

  /* Changing the type back brings no old text back. */
  test_assert(setType(d, c, from).ok() && stores(outer, c.group, at, "GABLE"));
  test_assert(set(text).ok() && stores(outer, c.group, at, text));
  /* A value of another value type is kept beside the text, and is no error. */
  test_assert(setType(d, c, "int").ok() && outer.checkLiteral(group, at).ok());
  test_assert(outer.setLiteral(c.group, at, PropValue::ofInt(3)).ok());
  test_assert(storedAt(outer, c.group, at).size() == 2);
  test_assert(setType(d, c, kRoof).ok() && set("FLAT").ok());
  test_assert(storedAt(outer, c.group, at).size() == 2);
  checkRoundTrip(d);
}

/* A key that both types have is used: by its name, not its number. */
void testSharedKey()
{
  Doc d;
  addEnums(d.rt);
  const Content c(d, "string");
  GraphDef &outer = *c.outer.def;
  test_assert(d.set(c.socket("value"), str("LEFT")).ok() &&
              d.set(kDefault, str("LEFT")).ok());
  test_assert(setType(d, c, kSide).ok());
  test_assert(d.is(c.socket("value"), item(4)) && d.is(kDefault, item(4)));
  test_assert(setType(d, c, kRoof).ok());
  test_assert(d.is(c.socket("value"), item(2)) && d.is(kDefault, item(2)));
  test_assert(outer.checkLiteral(*outer.node(c.group), key(c.choice)).ok());
  test_assert(setType(d, c, "string").ok());
  test_assert(d.is(c.socket("value"), str("LEFT")) && d.is(kDefault, str("LEFT")));
}

/* A value that is out of use and doesn't fit: no error, can't be put in use, and is
 * replaced or reset as any other. */
void testOff()
{
  Doc d;
  addEnums(d.rt);
  const Content c(d, "string");
  GraphDef &outer = *c.outer.def;
  const GraphNode &group = *outer.node(c.group);
  const std::string at = key(c.choice);
  test_assert(d.set(c.socket("value"), str("hello")).ok());
  test_assert(d.set(c.socket("isSet"), PropValue::ofBool(false)).ok());
  test_assert(setType(d, c, kRoof).ok());
  test_assert(outer.checkLiteral(group, at).ok() && d.is(c.socket("value"), item(0)));

  const Status s = outer.useLiteral(c.group, at, true);
  test_assert(hasCode(s, StatusCode::FailedPrecondition) && mentions(s, "'hello'"));
  test_assert(hasCode(d.set(c.socket("isSet"), PropValue::ofBool(true)),
                      StatusCode::FailedPrecondition));
  test_assert(stores(outer, c.group, at, "hello", true));
  test_assert(outer.useLiteral(c.group, at, false).ok());
  checkRoundTrip(d);

  test_assert(d.set(c.socket("value"), str("GABLE")).ok());
  test_assert(stores(outer, c.group, at, "GABLE"));
  test_assert(d.undo().ok() && stores(outer, c.group, at, "hello", true));
  test_assert(outer.setLiteral(c.group, at, PropValue()).ok());
  test_assert(storedAt(outer, c.group, at).size() == 0);
  test_assert(outer.useLiteral(c.group, at, true).ok());
  test_assert(stores(outer, c.group, at, "FLAT"));
}

/* ---- files ---- */

/* Every place that has an enum's value, set. */
Bytes sideFile()
{
  Doc d;
  addEnums(d.rt);
  const Content c(d, kSide);
  test_assert(d.set(kDefault, str("RIGHT")).ok());
  test_assert(d.set(c.socket("value"), str("RIGHT")).ok());
  test_assert(d.set(c.node(c.wall, ".inputs.side"), str("LEFT")).ok());
  test_assert(d.set(c.node(c.wall, ".inputs.other"), str("RIGHT")).ok());
  return save(d.lib);
}

/* The nodes of a loaded sideFile. */
struct Loaded {
  Graph inner, outer;
  NodeId group, wall;
  std::string at;
  explicit Loaded(Library &lib)
      : inner(graphNamed(lib, "inner")), outer(graphNamed(lib, "outer")),
        group(outer.def->nodeAt(0)->id()), wall(outer.def->nodeAt(1)->id()),
        at(inner.def->interfaceSockets(SocketSide::Input)[0].key().c_str())
  {
  }
};

/* A Runtime without the types keeps everything, and uses it once they are there. */
void testNotRegistered()
{
  const Bytes bytes = sideFile();
  Doc d;
  load(d, bytes);
  const Loaded l(d.lib);
  GraphDef &outer = *l.outer.def;
  test_assert(!outer.node(l.wall)->type());
  test_assert(same(bytes, save(d.lib)));
  /* What isn't known isn't wrong, and can't be set. */
  const int64_t choice = l.inner.def->interfaceSockets(SocketSide::Input)[0].id;
  test_assert(outer.checkLiteral(*outer.node(l.group), l.at).ok());
  test_assert(l.inner.def->checkInterfaceDefault(choice).ok());
  test_assert(!outer.setLiteral(l.group, l.at, str("LEFT")).ok());
  test_assert(!l.inner.def->setInterfaceDefault(choice, str("LEFT")).ok());
  test_assert(same(bytes, save(d.lib)));

  addEnums(d.rt);
  test_assert(d.is(kDefault, item(7)));
  test_assert(outer.usesLiteral(*outer.node(l.group), l.at));
  test_assert(d.is("graphs[\"outer\"].nodes[1].inputs.side", item(4)));
  test_assert(same(bytes, save(d.lib)));
}

/* RIGHT isn't an item any more. Its number is another item's, which means nothing. */
void testItemRemoved()
{
  const Bytes bytes = sideFile();
  Doc d;
  SocketTypeRegistry &reg = d.rt.ext<SocketTypeRegistry>();
  test_assert(reg.addNamedPayloadType("proc.list").ok());
  test_assert(
      reg.addEnumType(kSide, PropertyDef::enumProp("item").item("LEFT", 4).item("UP", 7))
          .ok());
  NodeTypeDef type = wallType();
  addType<nothing>(d.rt, type, "t.wall");
  load(d, bytes);
  const Loaded l(d.lib);
  GraphDef &outer = *l.outer.def, &inner = *l.inner.def;
  const GraphNode &group = *outer.node(l.group), &wall = *outer.node(l.wall);
  const int64_t choice = inner.interfaceSockets(SocketSide::Input)[0].id;
  const std::string node = "graphs[\"outer\"].nodes[#";
  const std::string other = node + std::to_string(l.wall.value) + "].inputs.other",
                    value = node + std::to_string(l.group.value) +
                            "].sockets[\"choice\"].value";

  /* Reads give the defaults, and the checks say why. */
  test_assert(d.is(kDefault, item(4)) && d.is(value, item(4)) && d.is(other, item(4)));
  for (const Status &s : {outer.checkLiteral(group, l.at),
                          outer.checkLiteral(wall, "other"),
                          inner.checkInterfaceDefault(choice)})
  {
    test_assert(hasCode(s, StatusCode::TypeMismatch) && mentions(s, "'RIGHT'"));
  }
  test_assert(outer.checkLiteral(wall, "side").ok());
  test_assert(!outer.usesLiteral(wall, "other") && outer.usesLiteral(wall, "side"));
  test_assert(same(bytes, save(d.lib)));

  /* It can't be put in use, though it is; out of use it can. */
  test_assert(
      hasCode(outer.useLiteral(l.wall, "other", true), StatusCode::FailedPrecondition));
  test_assert(same(bytes, save(d.lib)));
  test_assert(outer.useLiteral(l.wall, "other", false).ok());
  test_assert(outer.checkLiteral(wall, "other").ok());
  test_assert(stores(outer, l.wall, "other", "RIGHT", true));
  test_assert(
      hasCode(outer.useLiteral(l.wall, "other", true), StatusCode::FailedPrecondition));

  /* Reset one, and replace the others. */
  test_assert(outer.setLiteral(l.wall, "other", PropValue()).ok());
  test_assert(storedAt(outer, l.wall, "other").size() == 0);
  test_assert(d.set(value, str("UP")).ok() && stores(outer, l.group, l.at, "UP"));
  test_assert(d.set(kDefault, item(7)).ok() && d.is(kDefault, item(7)));
  test_assert(inner.checkInterfaceDefault(choice).ok());
  Doc again;
  load(again, save(d.lib));
  test_assert(sameGraph(outer, *graphNamed(again.lib, "outer").def));
  test_assert(d.undo().ok() && d.undo().ok());
  test_assert(!outer.checkLiteral(group, l.at).ok() &&
              !inner.checkInterfaceDefault(choice).ok());
}

} // namespace

int main()
{
  testEnumInput();
  testReplace();
  testNode();
  testInterface();
  for (const bool byPath : {false, true}) {
    testTypeChange("string", "hello", byPath);
    testTypeChange(kSide, "RIGHT", byPath);
  }
  testSharedKey();
  testOff();
  testNotRegistered();
  testItemRemoved();
  return test_end();
}
