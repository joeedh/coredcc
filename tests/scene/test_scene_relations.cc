/* A scene reports its members, its selection and its active object to the relations index
 * as deltas, naming its block, so that no change of them rebuilds the index whole or
 * enumerates the scene again (docs/plans/2026-12-08-relations-index.md, stage S2b).
 * CommandDoc checks that no command, undo or redo rebuilds it; these count the deltas. */
#include "command_doc.h"

#include "relations_watch.h"

using namespace scene_test;
using coredcc_test::RelationsWatch;

test_init;

namespace {

/* Since the last check: deltas only, at least `deltas`, and no block enumerated. */
void deltasOnly(RelationsWatch &watch, const char *what, int deltas)
{
  const uint64_t rescans = watch.lib.relationsStats().rescans - watch.before.rescans;
  const uint64_t cells = watch.lib.relationsStats().cells - watch.before.cells;
  if (rescans != 0 || cells != 0) {
    fprintf(
        stderr, "%s: %d rescans, %d cells enumerated\n", what, int(rescans), int(cells));
  }
  test_assert(rescans == 0 && cells == 0);
  watch.check(what, deltas, 0);
}

bool uses(Doc &d, BlockHandle target, BlockHandle user)
{
  return d.lib->usersOf(target).contains(user);
}

/* The Scene methods, called directly. */
void testMethods()
{
  Doc d;
  d.lib->setAuditRelations(true);
  const BlockHandle a = d.object("a"), b = d.object("b"), c = d.loose("c"),
                    e = d.loose("e"), f = d.loose("f");
  Scene &sc = d.sc();
  RelationsWatch watch(*d.lib);
  uint64_t epoch = d.lib->epoch();
  const auto moved = [&]() {
    const bool m = d.lib->epoch() != epoch;
    epoch = d.lib->epoch();
    return m;
  };

  must(sc.add(*d.lib, d.scene, c, 0));
  test_assert(moved() && uses(d, c, d.scene));
  deltasOnly(watch, "add", 1);
  const BlockHandle two[] = {e, f};
  must(sc.addMany(*d.lib, d.scene, two));
  test_assert(moved() && uses(d, e, d.scene) && uses(d, f, d.scene));
  deltasOnly(watch, "addMany", 2);

  Result<int> at = sc.remove(*d.lib, d.scene, d.idOf(c));
  test_assert(at.ok() && *at == 0 && moved() && !uses(d, c, d.scene));
  deltasOnly(watch, "remove", 1);
  const BlockId ids[] = {d.idOf(a), d.idOf(f)};
  Result<Vector<Scene::Place>> places = sc.removeMany(*d.lib, d.scene, ids);
  must(places.status());
  test_assert(moved() && !uses(d, a, d.scene) && !uses(d, f, d.scene));
  deltasOnly(watch, "removeMany", 2);
  must(sc.putBack(*d.lib, d.scene, {places->data(), size_t(places->size())}));
  test_assert(moved() && uses(d, a, d.scene) && uses(d, f, d.scene));
  test_assert(sc.indexOf(*d.lib, a) == 0 && sc.objects(*d.lib).size() == 4);
  deltasOnly(watch, "putBack", 2);

  /* The selection: what leaves and what comes. */
  Vector<BlockId> chosen;
  chosen.append(d.idOf(a));
  chosen.append(d.idOf(b));
  sc.setSelection(*d.lib, d.scene, chosen);
  test_assert(moved() && sc.selected(*d.lib).size() == 2);
  deltasOnly(watch, "a selection", 2);
  chosen.clear();
  chosen.append(d.idOf(e));
  chosen.append(d.idOf(e));
  sc.setSelection(*d.lib, d.scene, chosen);
  test_assert(moved() && sc.selection().size() == 1);
  deltasOnly(watch, "another", 3);
  sc.setSelection(*d.lib, d.scene, {});
  test_assert(moved() && sc.selection().size() == 0);
  deltasOnly(watch, "none", 1);

  /* The active object. */
  must(d.lib->writeRef(d.scene, sc.activeCell(), d.idOf(b)));
  test_assert(moved() && sc.active(*d.lib) == b);
  deltasOnly(watch, "the active object", 1);
  must(d.lib->writeRef(d.scene, sc.activeCell(), BlockId()));
  test_assert(!sc.active(*d.lib));
  deltasOnly(watch, "no active object", 1);

  /* A member without a record goes with the next prune; one deleted stays. */
  must(d.lib->markDeleted(a));
  must(d.lib->markDeleted(b));
  must(d.lib->destroyFromHistory(b));
  watch.check("a destroy", 0, 0);
  test_assert(sc.prune(*d.lib, d.scene) == 1 && sc.cells().size() == 3 && moved());
  deltasOnly(watch, "prune", 1);
  test_assert(sc.prune(*d.lib, d.scene) == 0);
  deltasOnly(watch, "nothing to prune", 0);
}

/* A Scene that is no block's data reports nothing, and works all the same. */
void testInNoBlock()
{
  Doc d;
  d.lib->setAuditRelations(true);
  const BlockHandle a = d.loose("a"), b = d.loose("b");
  Scene loose;
  RelationsWatch watch(*d.lib);
  const uint64_t epoch = d.lib->epoch();
  must(loose.add(*d.lib, BlockHandle(), a));
  must(loose.add(*d.lib, d.scene, b)); /* a block whose data is another scene */
  Vector<BlockId> ids;
  ids.append(d.idOf(a));
  loose.setSelection(*d.lib, BlockHandle(), ids);
  must(loose.remove(*d.lib, BlockHandle(), d.idOf(b)).status());
  test_assert(d.lib->epoch() != epoch && loose.objects(*d.lib).size() == 1);
  test_assert(d.lib->usersOf(a).size() == 0 && d.lib->usersOf(b).size() == 0);
  watch.check("a scene in no block", 0, 0);
}

/* The datapath's activeObject: a delta, and the safety net of setValue, which enumerates
 * the scene again (plan OQ2). */
void testActivePath()
{
  Doc d;
  d.lib->setAuditRelations(true);
  const BlockHandle a = d.object("a");
  RelationsWatch watch(*d.lib);
  StableRef r;
  r.owner = OwnerKey::ofBlock(d.idOf(a));
  r.type = StructId::of(kSceneObjectStruct);
  must(setValue(*d.ctx, "scene.activeObject", PropValue::ofPointer(r)));
  test_assert(d.sc().active(*d.lib) == a && uses(d, a, d.scene));
  watch.check("activeObject", 1, 1);
  must(setValue(*d.ctx, "scene.activeObject", PropValue()));
  test_assert(!d.sc().active(*d.lib));
  watch.check("no activeObject", 1, 1);
}

/* The membership commands, each run, undone and redone twice (CommandDoc::cycle). */
void testCommands()
{
  CommandDoc d;
  const BlockHandle a = d.object("a"), b = d.loose("b"), c = d.object("c");
  for (int i = 0; i < 20; i++) {
    d.object("more");
  }
  RelationsWatch watch(*d.lib);

  d.cycle(kLinkSceneCommand, {{"object", d.ptr(b)}}); /* addMany; removeMany */
  test_assert(uses(d, b, d.scene));
  deltasOnly(watch, "link", 5);
  d.cycle(kUnlinkSceneCommand, {{"objects", d.refsTo({a, b})}}); /* putBack in undo */
  test_assert(!uses(d, a, d.scene) && !uses(d, b, d.scene));
  deltasOnly(watch, "unlink", 10);
  d.undo();
  test_assert(uses(d, a, d.scene) && uses(d, b, d.scene));
  deltasOnly(watch, "unlink undone", 2);

  d.cycle(kSetSceneActiveCommand, {{"object", d.ptr(a)}});
  test_assert(d.sc().active(*d.lib) == a);
  deltasOnly(watch, "setActive", 5);
  d.cycle(kSetSceneActiveCommand);
  deltasOnly(watch, "no active object", 5);

  d.cycle(kSelectSceneCommand, {{"objects", d.refsTo({a, c})}});
  test_assert(d.sc().selected(*d.lib).size() == 2);
  deltasOnly(watch, "select", 10);
  d.cycle(kSelectSceneCommand, {{"mode", PropValue::ofEnum(5)}}); /* none */
  test_assert(d.sc().selection().size() == 0);
  deltasOnly(watch, "select none", 10);

  /* A new object is a new record, which is enumerated once: the scene isn't. */
  const uint64_t cells = d.lib->relationsStats().cells;
  PropertyBag out = d.cycle(kNewObjectCommand, {{"select", PropValue::ofBool(true)}});
  const BlockHandle made = d.blockOut(out, "object");
  test_assert(uses(d, made, d.scene) && d.sc().active(*d.lib) == made);
  test_assert(d.lib->relationsStats().cells - cells < uint64_t(d.sc().cells().size()));
  watch.check("new object", 15, 1);
}

/* Deleted objects whose records a memory budget takes go with the next command's prune.
 */
void testPruneAfterBudget()
{
  CommandDoc d;
  const BlockHandle a = d.object("a"), b = d.object("b");
  d.object("c");
  const BlockHandle e = d.loose("e");
  d.select({b});
  d.ok(kDeleteObjectCommand);
  d.select({a});
  d.ok(kDeleteObjectCommand);
  test_assert(d.sc().cells().size() == 3);
  const BlockId aId = d.idOf(a);
  RelationsWatch watch(*d.lib);
  d.history->setMemoryBudget(1);
  test_assert(d.history->size() == 1 && !d.lib->get(b) && d.lib->get(a));
  watch.check("the budget", 0, 0);
  d.ok(kLinkSceneCommand, {{"object", d.ptr(e)}}); /* prunes first */
  test_assert(d.sc().cells().size() == 3 && d.sc().contains(*d.lib, e));
  /* The budget took `a` after the command. */
  test_assert(d.sc().cells()[0].target == aId && !d.lib->get(a));
  deltasOnly(watch, "the prune", 2);
}

} // namespace

int main()
{
  testMethods();
  testInNoBlock();
  testActivePath();
  testCommands();
  testPruneAfterBudget();
  return test_end();
}
