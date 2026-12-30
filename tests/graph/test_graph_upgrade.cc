/* Graphs of an older program, upgraded wherever a graph is read (graph/upgrade.h):
 * loading, appending, restoring and duplicating, with undo and redo. */
#include "upgrade_fixture.h"

#include "coredcc/command/block_snapshot.h"
#include "coredcc/command/library_commands.h"
#include "coredcc/lib/duplicate.h"

using namespace fixture;

test_init;

namespace {

/* A file of the old program, and the ids in it. */
struct OldFile {
  ProcDoc doc{Program::Old};
  OldContent c{doc};
  Bytes bytes = doc.save();
};

bool hasLink(const GraphDef &d, NodeId from, const char *out, NodeId to, const char *in)
{
  const GraphLink *l = d.node(to)->linkInto(in);
  return l && l->from->id() == from && eq(l->fromKey, out);
}

/* That `target` has one user, `user`, with one reference of the kind. */
bool usedOnce(const Library &lib, BlockHandle target, BlockHandle user)
{
  const auto users = lib.usersOf(target);
  return users.size() == 1 && users[0] == user;
}

int linksInto(const Library &lib, BlockHandle from, BlockId target)
{
  int n = 0;
  test_assert(
      lib.forEachRef(from, [&](RefCell &cell) { n += cell.target == target; }).ok());
  return n;
}

/* Whether `main` in the library is the old file's, as the new program has it. */
void checkMain(ProcDoc &d, const OldContent &c)
{
  const Graph main = d.named("main"), inner = d.named("inner"), hills = d.named("hills"),
              pond = d.named("pond");
  test_assert(main.def && inner.def && hills.def && pond.def);
  if (!main.def || !inner.def || !hills.def || !pond.def) {
    return;
  }
  const GraphDef &m = *main.def, &in = *inner.def;
  test_assert(m.validate().ok() && in.validate().ok());
  test_assert(m.nodeCount() == 6 && m.linkCount() == 5);

  /* The sweep: renamed, and split. The new node is behind it, and has its readers. */
  const GraphNode &sweep = *m.node(c.sweep);
  const GraphNode *cap = m.nodeAt(2);
  test_assert(m.nodeAt(1) == &sweep && isType(*cap, "t.cap"));
  test_assert(sweep.typeVersion() == 2 && sweep.type() && cap->typeVersion() == 1);
  test_assert(hasLink(m, c.num, "value", c.sweep, "path"));
  test_assert(hasLink(m, c.sweep, "shape", cap->id(), "shape"));
  test_assert(hasLink(m, cap->id(), "shape", c.grid, "a"));
  test_assert(hasLink(m, cap->id(), "shape", c.gone, "a"));
  test_assert(m.link(c.numSweep) && m.link(c.sweepGrid) && m.link(c.sweepGone));
  test_assert(eq(sweep.label(), "a label") && sweep.x() == 7 && sweep.y() == -8);
  test_assert(sweep.extras().size() == 1 && sweep.literals().size() == 2);
  for (const NodeValue &v : sweep.literals()) {
    const bool path = eq(v.name, "path");
    test_assert((path || eq(v.name, "scale")) && v.off == path &&
                v.value == PropValue::ofFloat(path ? 5 : 3));
  }

  /* The grid: its pointers. */
  const GraphNode &grid = *m.node(c.grid);
  test_assert(grid.typeVersion() == 2 && grid.blockRefs().size() == 2);
  test_assert(grid.blockTarget("terrain") == hills.id && !hills.id.isNull());
  test_assert(grid.blockTarget("near") == pond.id);
  for (const NodeBlockRef &r : grid.blockRefs()) {
    test_assert((r.cell.kind == RefKind::Weak) == (eq(r.name, "near")));
  }
  test_assert(m.paramValue(grid, "size") == PropValue::ofFloat(9));
  test_assert(usedOnce(d.lib, hills.h, main.h) && usedOnce(d.lib, pond.h, main.h));
  test_assert(linksInto(d.lib, main.h, hills.id) == 1 &&
              linksInto(d.lib, main.h, pond.id) == 1);

  /* The group, and the graph in it. */
  const GraphNode &group = *m.node(c.group);
  test_assert(m.groupTarget(group) == inner.def && usedOnce(d.lib, inner.h, main.h));
  test_assert(group.literals()[0].value == PropValue::ofString("less_than"));
  test_assert(m.checkLiteral(group, key(c.mode)).ok());
  test_assert(in.checkInterfaceDefault(c.mode).ok() &&
              in.interfaceSocket(c.mode)->defaultValue ==
                  PropValue::ofString("less_than"));
  test_assert(in.nodeCount() == 4 && in.node(c.innerSweep)->typeVersion() == 2);

  /* What couldn't be upgraded is as it was. */
  const GraphNode &gone = *m.node(c.gone);
  test_assert(isType(gone, "t.gone") && gone.typeVersion() == 1 && !gone.type());
  test_assert(d.lib.auditRelations().ok());
}

void checkReport(const GraphDef &d, int nodes, int defaults, NodeId failed = {})
{
  const GraphUpgradeReport &r = d.upgradeReport();
  test_assert(r.nodes == nodes && r.defaults == defaults);
  test_assert(int(r.notes.size()) == (failed ? 1 : 0));
  if (failed && r.notes.size() == 1) {
    test_assert(r.notes[0].kind == GraphUpgradeNote::Kind::Failed &&
                r.notes[0].node == failed && eq(r.notes[0].text, "t.gone was removed"));
  }
}

void testLoad()
{
  const OldFile old;
  g_upgrade = upgradeProc;
  g_calls = 0;
  ProcDoc d(Program::New);
  d.load(old.bytes);
  test_assert(g_calls == 2); /* not for the two graphs of the evaluated kind */
  checkMain(d, old.c);
  checkReport(*d.named("main").def, 3, 0, old.c.gone);
  checkReport(*d.named("inner").def, 1, 1);
  checkReport(*d.named("hills").def, 0, 0);
  /* Only the grid's pointer keeps the hills. */
  test_assert(d.lib.collect().ok());
  checkMain(d, old.c);

  /* The same file gives the same graphs, and the new file changes nothing more. */
  const Bytes saved = d.save();
  ProcDoc twice(Program::New), again(Program::New);
  twice.load(old.bytes);
  test_assert(same(twice.save(), saved) && !same(old.bytes, saved));
  again.load(saved);
  checkMain(again, old.c);
  checkReport(*again.named("main").def, 0, 0, old.c.gone);
  checkReport(*again.named("inner").def, 0, 0);
  test_assert(same(again.save(), saved));

  /* A type that comes later upgrades nothing. */
  NodeTypeDef late = procType("t.gone", 2, "a");
  late.output("shape", "float");
  test_assert(d.rt.ext<NodeTypeRegistry>().add(std::move(late)).ok());
  const GraphNode &gone = *d.named("main").def->node(old.c.gone);
  test_assert(gone.type() && gone.typeVersion() == 1);
}

/* A kind without a function: as before there was one. */
void testWithout()
{
  const OldFile old;
  g_calls = 0;
  ProcDoc same1(Program::Old), other(Program::NewWithoutFunction);
  same1.load(old.bytes);
  test_assert(same(same1.save(), old.bytes));
  checkReport(*same1.named("main").def, 0, 0);
  other.load(old.bytes);
  const Graph main = other.named("main");
  checkReport(*main.def, 0, 0);
  test_assert(main.def->nodeCount() == 5 &&
              main.def->node(old.c.sweep)->typeVersion() == 1);
  test_assert(main.def->node(old.c.grid)->blockTarget("heights") == old.c.hills.id);
  test_assert(main.def->node(old.c.sweep)->linkInto("curve"));
  test_assert(g_calls == 0);
  /* A function that does nothing: the same bytes. */
  g_upgrade = nullptr;
  ProcDoc idle(Program::New);
  idle.load(old.bytes);
  test_assert(g_calls == 2 && same(idle.save(), other.save()));
}

void testAppend()
{
  const OldFile old;
  g_upgrade = upgradeProc;
  ProcDoc d(Program::New);
  d.lib.setFlag(procGraph(d.lib, "own").h, BlockFlags::Root, true);
  const Bytes before = d.save();
  Result<AppendResult> r =
      appendUndo(d.ctx, std::span(old.bytes.data(), size_t(old.bytes.size())));
  test_assert(r.ok() && r->ids.find(old.c.hills.id) == d.named("hills").id);
  test_assert(
      !(d.named("hills").id == old.c.hills.id)); /* so the pointer moved with it */
  checkMain(d, old.c);
  checkReport(*d.named("main").def, 3, 0, old.c.gone);
  const Bytes appended = d.save();
  g_calls = 0;
  for (int i = 0; i < 2; i++) {
    test_assert(d.undo().ok() && !d.named("main").def && same(d.save(), before));
    test_assert(d.lib.collect().ok() && d.redo().ok());
    checkMain(d, old.c);
    checkReport(*d.named("main").def, 3, 0, old.c.gone);
    test_assert(same(d.save(), appended));
  }
  test_assert(g_calls == 0); /* nothing was read */
}

/* An old copy read into a graph that is there. */
void testRestore()
{
  OldFile old;
  g_upgrade = upgradeProc;
  ProcDoc d(Program::New);
  d.load(old.bytes);
  const Bytes loaded = d.save();
  const Graph main = d.named("main");
  const BlockPayload before = old.doc.payload(old.c.main.h);
  test_assert(main.def->removeNode(old.c.grid).ok() && main.def->topology());
  test_assert(d.lib.usersOf(d.named("hills").h).size() == 0);
  test_assert(assignPayload(d.lib, main.h, before).ok());
  d.lib.noteRefsChanged(main.h);
  test_assert(d.named("main").def == main.def);
  checkMain(d, old.c);
  checkReport(*main.def, 3, 0, old.c.gone);
  test_assert(same(d.save(), loaded));
  /* A copy of the graph as it is now: nothing to upgrade, and the note is there again. */
  test_assert(assignPayload(d.lib, main.h, d.payload(main.h)).ok());
  d.lib.noteRefsChanged(main.h);
  checkMain(d, old.c);
  checkReport(*main.def, 0, 0, old.c.gone);
  test_assert(same(d.save(), loaded));
}

/* Edits of an upgraded graph, undone and redone. */
void testUndo()
{
  const OldFile old;
  g_upgrade = upgradeProc;
  ProcDoc d(Program::New);
  d.load(old.bytes);
  const Bytes loaded = d.save();
  const Graph main = d.named("main");
  g_calls = 0;
  for (const NodeId id : nodeIds(*main.def)) {
    test_assert(d.run(kRemoveGraphNodeCommand,
                      {{"graph", pointerTo(main)}, {"node", PropValue::ofInt(id.value)}})
                    .ok());
    test_assert(!main.def->node(id) && d.lib.collect().ok());
    test_assert(d.undo().ok() && d.redo().ok() && d.undo().ok());
    checkMain(d, old.c);
    test_assert(same(d.save(), loaded));
  }
  const std::string grid =
      "graphs[\"main\"].nodes[#" + std::to_string(old.c.grid.value) + "]";
  test_assert(d.set(grid + ".params.terrain", pointerTo(d.named("pond"))).ok());
  test_assert(d.lib.usersOf(d.named("hills").h).size() == 0 && d.lib.collect().ok());
  test_assert(d.undo().ok());
  checkMain(d, old.c);
  test_assert(g_calls == 0);
  checkReport(*main.def, 3, 0, old.c.gone);

  /* A BlockSnapshot restores by reading. */
  BlockSnapshot snap;
  test_assert(snap.willChange(d.ctx, main.h).ok());
  test_assert(main.def->removeNode(old.c.grid).ok() && snap.end(d.ctx).ok());
  for (int i = 0; i < 2; i++) {
    snap.undo(d.ctx);
    test_assert(g_calls == 2 * i + 1);
    checkMain(d, old.c);
    test_assert(same(d.save(), loaded));
    test_assert(snap.redo(d.ctx).ok() && !main.def->node(old.c.grid));
  }
  snap.undo(d.ctx);
  checkMain(d, old.c);
  test_assert(!d.rt.hasStickyError());
  snap.discard();
}

/* A copy is upgraded, and what is copied stays. */
void testDuplicate()
{
  OldFile old;
  g_upgrade = nullptr;
  ProcDoc d(Program::New);
  d.load(old.bytes);
  g_upgrade = upgradeProc;
  const Graph main = d.named("main"), hills = d.named("hills");
  const BlockHandle both[] = {main.h, hills.h};
  Result<IdMap> ids = duplicateBlocks(d.lib, both);
  test_assert(ids.ok() && d.lib.auditRelations().ok());
  const BlockHandle copy = d.lib.find(ids->find(main.id));
  const GraphDef &c = *graphDefOf(d.lib, copy);
  /* The hills were copied too, the pond wasn't. */
  test_assert(c.node(old.c.grid)->blockTarget("terrain") == ids->find(hills.id));
  test_assert(c.node(old.c.grid)->blockTarget("near") == d.named("pond").id);
  test_assert(usedOnce(d.lib, d.lib.find(ids->find(hills.id)), copy));
  test_assert(usedOnce(d.lib, hills.h, main.h));
  test_assert(c.validate().ok() && c.nodeCount() == 6);
  checkReport(c, 3, 0, old.c.gone);
  checkReport(*main.def, 0, 0);
  test_assert(main.def->node(old.c.grid)->typeVersion() == 1);

  /* As a command. */
  const int hillUsers = int(d.lib.usersOf(hills.h).size());
  Result<PropertyBag> out = d.run(kDuplicateBlockCommand, {{"block", pointerTo(main)}});
  test_assert(out.ok());
  test_assert(int(d.lib.usersOf(hills.h).size()) == hillUsers + 1);
  test_assert(d.undo().ok() && d.lib.collect().ok() && d.lib.auditRelations().ok());
  test_assert(d.redo().ok() && int(d.lib.usersOf(hills.h).size()) == hillUsers + 1);
}

} // namespace

int main()
{
  testLoad();
  testWithout();
  testAppend();
  testRestore();
  testUndo();
  testDuplicate();
  g_upgrade = nullptr;
  return test_end();
}
