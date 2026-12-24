/* A node's stored list or struct that its definition no longer accepts: edits of a part
 * are refused, and what is stored stays. */
#include "edit_fixture.h"

#include "coredcc/command/list_commands.h"

using namespace fixture;

test_init;

namespace {

using litestl::util::Vector;

Status nothing(NodeExecContext &)
{
  return Status();
}

PropertyDef cornerDef(const char *name)
{
  Vector<PropertyDef> fields;
  fields.append(PropertyDef::floatProp("x"));
  fields.append(PropertyDef::intProp("key").defaultValue(PropValue::ofInt(7)));
  return PropertyDef::structProp(name, std::move(fields));
}

void addTypes(Runtime &rt)
{
  NodeTypeDef d("t.road");
  d.param(PropertyDef::listProp("corners", cornerDef("corner")))
      .param(PropertyDef::listProp("maybe", cornerDef("corner"))
                 .access(PropAccess::Optional))
      .param(cornerDef("start"))
      .param(PropertyDef::vecProp("at", 3))
      .output("value", "float");
  addType<nothing>(rt, d, "t.road");
}

/* A corner with `x`, and with a second field of that name. */
PropValue corner(double x, const char *second)
{
  Vector<PropValue::Field> f;
  f.append({litestl::util::string("x"), PropValue::ofFloat(x)});
  f.append({litestl::util::string(second), PropValue::ofInt(3)});
  return PropValue::ofStruct(std::move(f));
}

PropValue corners(const char *second)
{
  Vector<PropValue> items;
  items.append(corner(1, second));
  items.append(corner(2, second));
  return PropValue::ofList(std::move(items));
}

NodeId addRoad(GraphDef &def, int id, const char *second)
{
  NodeState s;
  s.id = NodeId{id};
  s.typeName = "t.road";
  auto param = [&](const char *name, PropValue v) {
    NodeValue p;
    p.name = name;
    p.value = std::move(v);
    s.params.append(std::move(p));
  };
  param("corners", corners(second));
  param("maybe", corners(second));
  param("start", corner(1, second));
  test_assert(def.insertNode(s).ok());
  return s.id;
}

std::string paramPath(NodeId n, const char *rest)
{
  return "graphs[\"g\"].nodes[#" + std::to_string(n.value) + "].params." + rest;
}

Status run(Doc &d, const char *command, const std::string &path)
{
  const CommandDef *def = d.rt.ext<CommandRegistry>().find(command);
  test_assert(def);
  PropertyBag in = def->newInputs();
  test_assert(in.set("path", PropValue::ofString(path.c_str())).ok());
  if (strcmp(command, kListMoveCommand) == 0) {
    test_assert(in.set("from", PropValue::ofInt(0)).ok());
    test_assert(in.set("to", PropValue::ofInt(1)).ok());
  }
  return d.executor.run(d.ctx, *def, in).status();
}

bool refused(const Status &s, const char *name)
{
  return hasCode(s, StatusCode::FailedPrecondition) &&
         strstr(s.message(), "doesn't fit its definition") && strstr(s.message(), name);
}

void testMisfit()
{
  Doc d;
  test_assert(registerListCommands(d.rt).ok());
  addTypes(d.rt);
  const Graph g = makeGraph(d.lib, "g");
  GraphDef &def = *g.def;
  const NodeId old = addRoad(def, 5, "width"); /* the definition has no `width` */
  const NodeId fits = addRoad(def, 6, "key");
  const char *const kCommands[] = {
      kListInsertCommand, kListRemoveCommand, kListMoveCommand};
  auto stored = [&](NodeId n, const char *name) {
    return def.node(n)->param(name)->value;
  };

  /* Reads give the default, as before; checkParam says why. */
  test_assert(def.paramValue(*def.node(old), "corners").listSize() == 0);
  test_assert(!def.checkParam(*def.node(old), "corners").ok());
  test_assert(def.checkParam(*def.node(fits), "corners").ok());
  test_assert(def.checkParam(*def.node(old), "at").ok() && /* unset */
              def.checkParam(*def.node(old), "no").ok());

  for (const char *name : {"corners", "maybe"}) {
    for (const char *command : kCommands) {
      test_assert(refused(run(d, command, paramPath(old, name)), name));
    }
    test_assert(stored(old, name) == corners("width"));
  }
  /* A field, by both writes. */
  test_assert(refused(d.set(paramPath(old, "start.x"), PropValue::ofFloat(9)), "start"));
  test_assert(refused(setValue(d.ctx, paramPath(old, "start.x"), PropValue::ofFloat(9)),
                      "start"));
  test_assert(stored(old, "start") == corner(1, "width"));

  /* The whole value can be set. Undo brings the old one back, still refused. */
  test_assert(d.set(paramPath(old, "corners"), corners("key")).ok());
  test_assert(run(d, kListInsertCommand, paramPath(old, "corners")).ok());
  test_assert(stored(old, "corners").listSize() == 3);
  test_assert(d.undo().ok() && d.undo().ok());
  test_assert(stored(old, "corners") == corners("width"));
  test_assert(refused(run(d, kListInsertCommand, paramPath(old, "corners")), "corners"));

  /* A stored value that fits, and an unset one. */
  for (const char *command : kCommands) {
    test_assert(run(d, command, paramPath(fits, "corners")).ok());
  }
  test_assert(d.set(paramPath(fits, "corners[0].x"), PropValue::ofFloat(9)).ok());
  test_assert(d.set(paramPath(fits, "start.x"), PropValue::ofFloat(9)).ok());
  test_assert(stored(fits, "start") == corner(9, "key"));
  const NodeId fresh = add(def, "t.road");
  test_assert(run(d, kListInsertCommand, paramPath(fresh, "corners")).ok());
  test_assert(d.set(paramPath(fresh, "start.x"), PropValue::ofFloat(4)).ok());
  test_assert(d.set(paramPath(fresh, "at[1]"), PropValue::ofFloat(4)).ok());
  d.history.clear();
}

} // namespace

int main()
{
  testMisfit();
  return test_end();
}
