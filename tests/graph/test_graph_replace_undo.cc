/* Undo and redo of a node's params and inputs set by path, and of nodes, when the node's
 * type was replaced or removed since, or when the node itself comes and goes. */
#include "replace_types_fixture.h"

#include "coredcc/command/list_commands.h"
#include "coredcc/graph/set_value.h"

using namespace fixture;

test_init;

namespace {

/* Undoes and redoes `steps` steps, all of which must work. */
void undoAll(MatDoc &d, int steps)
{
  for (int i = 0; i < steps; i++) {
    const Status s = d.undo();
    if (!s.ok()) {
      printf("undo %d: %s\n", i, s.toString().c_str());
    }
    test_assert(s.ok());
  }
}
void redoAll(MatDoc &d, int steps)
{
  for (int i = 0; i < steps; i++) {
    const Status s = d.redo();
    if (!s.ok()) {
      printf("redo %d: %s\n", i, s.toString().c_str());
    }
    test_assert(s.ok());
  }
}

/* Writes of every kind. Returns how many steps they are. */
int writeAll(MatDoc &d, BlockHandle one, BlockHandle two)
{
  const PropValue a = pointerTo(idOf(d.lib, one), kImage),
                  b = pointerTo(idOf(d.lib, two), kImage);
  d.write("params.count", PropValue::ofInt(5));
  d.write("params.mode", str("CROSS"));
  d.write("params.stops", stopsOf({stopOf(0, "KEEP"), stopOf(1, "NEGATE")}));
  d.write("params.stops[0].op", str("NEGATE"));
  d.write("params.stops[1].position", num(0.5));
  d.write("params.size[1]", num(3));
  d.write("params.image", a);
  d.write("params.image", b);
  d.write("params.hint", a);
  d.write("inputs.a", num(4));
  d.write("inputs.old", num(6));
  d.write("params.mode", str("ROW"));
  return 12;
}

/* The same steps, undone and redone with the type as `change` leaves it. The graph must
 * be the same text as with the type there all the time. */
template <class Change, class Back> void walk(Change &&change, Back &&back)
{
  MatDoc d;
  d.makeNodes();
  const BlockHandle one = newImage(d.lib, "one"), two = newImage(d.lib, "two");
  const std::string empty = d.text();
  const int steps = writeAll(d, one, two);
  const std::string full = d.text();
  undoAll(d, 4);
  const std::string middle = d.text();
  redoAll(d, 4);
  test_assert(d.history.size() == steps && d.text() == full);

  change(d);
  test_assert(d.text() == full);
  undoAll(d, 4);
  test_assert(d.text() == middle);
  undoAll(d, steps - 4);
  test_assert(d.text() == empty && d.history.size() == steps);
  redoAll(d, steps);
  test_assert(d.text() == full);
  undoAll(d, 4);
  back(d);
  test_assert(d.text() == middle && d.is(d.path("params.mode"), PropValue::ofEnum(2)));
  redoAll(d, 4);
  test_assert(d.text() == full && d.is(d.path("params.mode"), PropValue::ofEnum(1)));
  undoAll(d, steps);
  test_assert(d.text() == empty && d.history.size() == steps);
}

void testWalks()
{
  walk([](MatDoc &d) { d.removeBrick(); },
       [](MatDoc &d) { test_assert(d.types().add(brickV1()).ok()); });
  walk([](MatDoc &d) { d.replaceBrick(brickV2()); },
       [](MatDoc &d) { d.replaceBrick(brickV1()); });
  walk([](MatDoc &) {}, [](MatDoc &) {});
}

/* An enum goes back to the item it had, whatever its number is now. */
void testEnums()
{
  MatDoc d;
  d.makeNodes();
  d.write("params.mode", str("CROSS"));
  d.write("params.mode", str("ROW"));
  d.replaceBrick(brickV2());
  undoAll(d, 1);
  test_assert(d.is(d.path("params.mode"), PropValue::ofEnum(1))); /* CROSS there */
  redoAll(d, 1);
  test_assert(d.is(d.path("params.mode"), PropValue::ofEnum(7)));

  /* A deleted node's too: after the items changed, */
  const PropValue graph = pointerTo(d.g);
  const auto removeNode = [&]() {
    return d
        .run(kRemoveGraphNodeCommand,
             {{"graph", graph}, {"node", PropValue::ofInt(d.n.value)}})
        .ok();
  };
  undoAll(d, 1);
  test_assert(removeNode() && !d.g.def->node(d.n));
  d.replaceBrick(brickV1());
  undoAll(d, 1);
  test_assert(d.is(d.path("params.mode"), PropValue::ofEnum(2)));
  /* and when the type went, the graph was saved without it, and another came. */
  test_assert(removeNode());
  d.removeBrick();
  d.save();
  undoAll(d, 1);
  test_assert(!d.node().type() && d.stored(true, "mode") == str("CROSS"));
  redoAll(d, 1);
  undoAll(d, 1);
  test_assert(d.types().add(brickV2()).ok());
  test_assert(d.is(d.path("params.mode"), PropValue::ofEnum(1)));

  /* core.graph.edit's steps, by the same records. */
  test_assert(runGraphEdit(d.ctx, d.g.id, "edit", [&](GraphEdit &e) {
                return e.setParam(d.n, "mode", str("NEW"));
              }).ok());
  d.replaceBrick(brickV1());
  undoAll(d, 1);
  test_assert(d.is(d.path("params.mode"), PropValue::ofEnum(2)));
}

/* A drag is one step, also across a replacement. */
void testGestures()
{
  MatDoc d;
  d.makeNodes();
  const auto drag = [&](const char *rest, const PropValue &v, uint64_t gesture) {
    const Status s = setValueUndo(d.ctx, d.path(rest), v, gesture);
    test_assert(s.ok());
  };
  drag("params.size[0]", num(1), 7);
  drag("params.size[0]", num(2), 7);
  d.replaceBrick(brickV2());
  drag("params.size[0]", num(3), 7);
  test_assert(d.history.size() == 1);
  drag("params.extra", num(8), 7); /* another member */
  drag("inputs.a", num(1), 8);
  drag("inputs.a", num(2), 9); /* another gesture */
  test_assert(d.history.size() == 4);
  d.removeBrick();
  undoAll(d, 4);
  test_assert(d.node().params().size() == 0);
  redoAll(d, 4);
  test_assert(d.types().add(brickV2()).ok());
  test_assert(d.is(d.path("params.size"), PropValue::ofVec3(3, 0, 0)));
  test_assert(d.is(d.path("params.extra"), num(8)) && d.is(d.path("inputs.a"), num(2)));

  /* The last write of a drag decides which block the step keeps. */
  const BlockHandle one = newImage(d.lib, "one", false),
                    two = newImage(d.lib, "two", false);
  const BlockId id = idOf(d.lib, two);
  drag("params.hint", pointerTo(idOf(d.lib, one), kImage), 20);
  drag("params.hint", pointerTo(id, kImage), 20);
  test_assert(d.history.size() == 5);
  undoAll(d, 1);
  test_assert(d.lib.collect().ok());
  d.removeBrick();
  redoAll(d, 1);
  test_assert(d.node().blockTarget("hint") == id && d.lib.find(id));
}

/* A write posts what it did before, and so do its undo and redo. */
void testNotified()
{
  MatDoc d;
  d.makeNodes();
  ChangeBus &bus = d.rt.ext<ChangeBus>();
  int fired = 0;
  PropValue last;
  Result<ScopedConnection> c =
      bus.watch(d.ctx, d.path("params.count"), [&](const PropValue &v, const Status &) {
        fired++;
        last = v;
      });
  test_assert(c.ok());
  d.write("params.count", PropValue::ofInt(6));
  bus.flush();
  test_assert(fired == 1 && last == PropValue::ofInt(6));
  undoAll(d, 1);
  bus.flush();
  test_assert(fired == 2 && last == PropValue::ofInt(2));
  redoAll(d, 1);
  bus.flush();
  test_assert(fired == 3 && last == PropValue::ofInt(6));
  /* Refused values make no step. */
  test_assert(!d.set(d.path("params.count"), str("no")).ok());
  test_assert(!d.set(d.path("params.stops[3]"), stopOf(0, "KEEP")).ok());
  test_assert(d.history.size() == 1);
}

/* ---- undo groups in which the node comes or goes ---- */

void testGroups()
{
  MatDoc d;
  d.makeNodes();
  const PropValue graph = pointerTo(d.g);
  d.write("params.count", PropValue::ofInt(3)); /* older history */
  const std::string before = d.text();
  NodeId made;
  {
    UndoGroup group(d.ctx, "add and set");
    made = NodeId{
        d.runFor("node", kAddGraphNodeCommand, {{"graph", graph}, {"type", str(kMat)}})};
    test_assert(made);
    test_assert(d.set(d.path("params.mode", made), str("CROSS")).ok());
    test_assert(d.set(d.path("inputs.a", made), num(8)).ok());
    test_assert(group.end().ok());
  }
  const std::string added = d.text();
  test_assert(d.history.size() == 2);
  undoAll(d, 1);
  test_assert(d.text() == before && d.history.size() == 2);
  redoAll(d, 1);
  test_assert(d.text() == added);
  undoAll(d, 1);
  d.removeBrick();
  redoAll(d, 1); /* the node comes back without its type */
  test_assert(d.types().add(brickV2()).ok());
  test_assert(d.is(d.path("params.mode", made), PropValue::ofEnum(1)));
  d.replaceBrick(brickV1());
  test_assert(d.text() == added);

  {
    UndoGroup group(d.ctx, "set and remove");
    test_assert(d.set(d.path("params.count", made), PropValue::ofInt(1)).ok());
    test_assert(d.run(kRemoveGraphNodeCommand,
                      {{"graph", graph}, {"node", PropValue::ofInt(made.value)}})
                    .ok());
    test_assert(group.end().ok());
  }
  test_assert(d.text() == before && d.history.size() == 3);
  undoAll(d, 1);
  test_assert(d.text() == added && d.history.size() == 3);
  redoAll(d, 1);
  d.removeBrick();
  undoAll(d, 3);
  redoAll(d, 3);
  test_assert(d.types().add(brickV1()).ok() && d.text() == before);
  undoAll(d, 3);
}

/* The node went without a step, behind the history's back: undo and redo say so, and keep
 * the step and what is older. */
void testNodeGone()
{
  MatDoc d;
  d.makeNodes();
  d.write("params.count", PropValue::ofInt(3));
  d.write("params.count", PropValue::ofInt(4));
  const NodeState was = d.g.def->stateOf(d.node());
  test_assert(d.g.def->removeNode(d.n).ok());
  test_assert(!d.undo().ok() && d.history.size() == 2 && d.history.canUndo());
  test_assert(d.g.def->insertNode(was).ok());
  undoAll(d, 2);
  redoAll(d, 2);
  test_assert(d.is(d.path("params.count"), PropValue::ofInt(4)));
}

/* Commands without a redo of their own run again when they are redone, which needs the
 * type. Until it is back the redo is refused, and the step stays. */
void testLists()
{
  MatDoc d;
  d.makeNodes();
  test_assert(registerListCommands(d.rt).ok());
  d.write("params.stops", stopsOf({stopOf(2, "NEGATE")}));
  const PropValue stops = str(d.path("params.stops").c_str());
  test_assert(
      d.run("core.list.insert", {{"path", stops}, {"index", PropValue::ofInt(0)}}).ok());
  const std::string two = d.text();
  test_assert(d.is(d.path("params.stops.length"), PropValue::ofInt(2)));
  const CommandDef *set = d.rt.ext<CommandRegistry>().find(kSetGraphNodeValueCommand);
  test_assert(set && set->has(CommandFlags::RerunSafe) &&
              set->has(CommandFlags::Private));
  d.removeBrick();
  undoAll(d, 2);
  redoAll(d, 1);
  const std::string one = d.text();
  test_assert(!d.redo().ok());
  test_assert(d.history.size() == 2 && d.history.canRedo() && d.text() == one);
  undoAll(d, 1);
  redoAll(d, 1);
  test_assert(d.types().add(brickV1()).ok());
  redoAll(d, 1);
  test_assert(d.text() == two);
}

} // namespace

int main()
{
  testWalks();
  testEnums();
  testGestures();
  testNotified();
  testGroups();
  testNodeGone();
  testLists();
  return test_end();
}
