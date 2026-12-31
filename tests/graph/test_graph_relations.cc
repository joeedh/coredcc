/* A graph's references reach the relations index as deltas and rescans of the graph's
 * block, without full rebuilds (retired plan 2026-12-08-relations-index, stage S2a): its
 * edits, its undo and redo, and the writes undo makes without checks. */
#include "edit_fixture.h"

#include "relations_watch.h"

using namespace fixture;
using coredcc_test::RelationsWatch;

test_init;

namespace {

void must(const Status &s)
{
  if (!s.ok()) {
    fprintf(stderr, "%s\n", s.message());
  }
  test_assert(s.ok());
}

Status nothing(NodeExecContext &)
{
  return Status();
}

void addTypes(Runtime &rt)
{
  NodeTypeDef d("t.point");
  d.param(PropertyDef::pointerProp("thing", kThingStruct)).output("value", "float");
  addType<nothing>(rt, d, "t.point");
}

std::string path(const char *graph, NodeId n, const char *rest)
{
  return std::string("graphs[\"") + graph + "\"].nodes[#" + std::to_string(n.value) +
         "]" + rest;
}

/* Params and groups set through datapaths, undone and redone. */
void testDatapaths()
{
  Doc d;
  addTypes(d.rt);
  const Graph g = makeGraph(d.lib, "g"), h = makeGraph(d.lib, "h");
  const BlockHandle t1 = newThing(d.lib, "t1", 1), t2 = newThing(d.lib, "t2", 2);
  const NodeId n = add(*g.def, "t.point"), group = add(*g.def, "graph.group");
  const std::string thing = path("g", n, ".params.thing");
  const std::string to = path("g", group, ".group");
  RelationsWatch watch(d.lib);

  must(d.set(thing, pointerTo(idOf(d.lib, t1), kThingStruct)));
  watch.check("a param", 1, 1); /* the setter's delta; setValue's rescan */
  must(d.set(thing, pointerTo(idOf(d.lib, t2), kThingStruct)));
  watch.check("another", 1, 1);
  must(d.undo()); /* of a param: only the setter's delta */
  watch.check("undo", 1, 0);
  must(d.redo());
  watch.check("redo", 1, 0);
  test_assert(d.lib.usersOf(t2).size() == 1 && d.lib.usersOf(t1).size() == 0);

  must(d.set(to, pointerTo(h)));
  watch.check("a group", 1, 1);
  must(d.undo());
  must(d.redo());
  watch.check("its undo and redo", 0, 2);
  test_assert(d.lib.usersOf(h.h).size() == 1);

  /* A link to a block that isn't Live is put back by writing the cell itself. */
  must(d.lib.markDeleted(t2));
  must(d.set(thing, pointerTo(idOf(d.lib, t1), kThingStruct)));
  must(d.undo());
  test_assert(g.def->node(n)->blockTarget("thing") == idOf(d.lib, t2));
  watch.check("undo to a deleted block", 1, 1);
  must(d.lib.restoreFromHistory(t2));
}

/* The writes of undo, which check nothing, and nodes that come and go. */
void testRestores()
{
  Doc d;
  addTypes(d.rt);
  const Graph g = makeGraph(d.lib, "g"), h = makeGraph(d.lib, "h");
  GraphDef &def = *g.def;
  const BlockHandle t1 = newThing(d.lib, "t1", 1);
  const NodeId n = add(def, "t.point"), group = add(def, "graph.group");
  RelationsWatch watch(d.lib);

  must(def.restoreRef(group, "", h.id));
  watch.check("a group", 1, 0);
  /* Any node has a group cell, but only groups and foreach nodes report it. */
  must(def.restoreRef(n, "", h.id));
  watch.check("the group of a node that isn't one", 0, 0);
  test_assert(d.lib.usersOf(h.h).size() == 1);
  must(def.restoreRef(n, "thing", idOf(d.lib, t1)));
  watch.check("a param", 1, 0);

  /* A node whose type isn't registered gets its param cells as they are written. */
  NodeState late;
  late.id = NodeId{def.newId()};
  late.typeName = "t.late";
  must(def.insertNode(late));
  must(def.restoreRef(late.id, "thing", idOf(d.lib, t1)));
  watch.check("a param of an unknown type", 1, 0);
  test_assert(d.lib.usersOf(t1).size() == 1);
  NodeTypeDef type("t.late");
  type.param(PropertyDef::pointerProp("thing", kThingStruct), true)
      .output("value", "float");
  addType<nothing>(d.rt, type, "t.late");
  test_assert(def.node(late.id)->type());
  watch.check("its type comes (the cell turns Weak)", 0, 1);

  /* Extras with references, which only files and undo write. */
  NodeExtras extras;
  BlockEntry e;
  e.name = "editor.link";
  e.refs.append(RefCell(RefKind::Weak));
  e.refs[0].target = idOf(d.lib, t1);
  extras.append(e);
  must(def.restoreExtra(n, "editor.link", extras));
  watch.check("an extra", 0, 1);

  /* A node with all of them goes, and comes back. */
  const NodeState was = def.stateOf(*def.node(n));
  must(def.removeNode(n));
  watch.check("removed", 0, 1);
  test_assert(d.lib.usersOf(h.h).size() == 1); /* the group node's */
  must(def.restoreNode(was));
  watch.check("restored", 1, 1);
}

/* Node commands, undone and redone. */
void testCommands()
{
  Doc d;
  addTypes(d.rt);
  const Graph g = makeGraph(d.lib, "g");
  const BlockHandle t1 = newThing(d.lib, "t1", 1);
  const NodeId n = add(*g.def, "t.point");
  must(g.def->setParam(n, "thing", pointerTo(idOf(d.lib, t1), kThingStruct)));
  RelationsWatch watch(d.lib);
  must(d.run(kRemoveGraphNodeCommand,
             {{"graph", pointerTo(g)}, {"node", PropValue::ofInt(n.value)}})
           .status());
  test_assert(d.lib.usersOf(t1).size() == 0);
  must(d.undo());
  test_assert(d.lib.usersOf(t1).size() == 1);
  must(d.redo());
  test_assert(d.lib.usersOf(t1).size() == 0);
  watch.check("remove, undo, redo", 1, 1);
}

} // namespace

int main()
{
  testDatapaths();
  testRestores();
  testCommands();
  return test_end();
}
