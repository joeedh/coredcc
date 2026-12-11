/* Lists of drivers and objects report their references with their owner, so the relations
 * index takes them as deltas and rescans, without full rebuilds
 * (docs/plans/2026-12-08-relations-index.md, stage S2a). Objects are measured in no
 * scene; test_scene_relations.cc measures the scene's own cells. */
#include "drive_doc.h"

#include "coredcc/drive/commands.h"

#include "relations_watch.h"

using namespace drive_test;
using coredcc_test::RelationsWatch;

test_init;

namespace {

/* core.driver.add and core.driver.remove, undone and redone. */
void testDriverCommands()
{
  DriveDoc d;
  const BlockHandle a = d.object("a");
  const BlockHandle g = d.graph("g", false), h = d.graph("h", false);
  d.driveLocation(g, a, 5);
  RelationsWatch watch(*d.lib);

  d.ok(kAddDriverCommand, {{"graph", d.ptr(g)}}); /* makes the list */
  watch.check("the first add", 0, 1);
  const BlockHandle list = DriverList::find(*d.lib);
  test_assert(d.lib->usersOf(g).size() == 1 && d.lib->usersOf(g)[0] == list);
  d.undo();
  watch.check("its undo", 1, 0);
  test_assert(d.lib->usersOf(g).size() == 0);
  d.redo();
  watch.check("its redo", 1, 0);
  d.ok(kAddDriverCommand, {{"graph", d.ptr(h)}});
  watch.check("a second add", 1, 0);

  /* A cell twice, in two lists. */
  Result<BlockHandle> second = newDriverList(*d.lib);
  must(second.status());
  d.lib->setFlag(*second, BlockFlags::Root, false);
  must(DriverList::of(*d.lib, *second)->insert(*d.lib, *second, d.idOf(g)));
  must(d.list().insertCell(*d.lib, list, d.idOf(g), 0));
  test_assert(d.lib->usersOf(g).size() == 2);
  watch.check("inserts", 1, 1);
  d.ok(kRemoveDriverCommand, {{"graph", d.ptr(g)}});
  test_assert(d.lib->usersOf(g).size() == 0);
  watch.check("a removal", 3, 0);
  d.undo();
  d.redo();
  d.undo();
  test_assert(d.lib->usersOf(g).size() == 2);
  watch.check("its undo and redo", 9, 0);
}

/* The Library-level writes of objects that are in no scene. */
void testObjectWrites()
{
  DriveDoc d;
  const BlockHandle o = d.loose("o"), p = d.loose("p"), q = d.loose("q");
  const BlockHandle shape = d.shapeBlock("shape", 1.0);
  RelationsWatch watch(*d.lib);

  must(writeParent(*d.ctx, o, d.idOf(p)));
  watch.check("writeParent", 0, 1);
  test_assert(d.lib->usersOf(p).size() == 1);
  must(writeParent(*d.ctx, o, BlockId()));
  watch.check("no parent", 0, 1);
  test_assert(d.lib->usersOf(p).size() == 0);

  const TypeId fbx = d.fbx->id();
  must(writeTransformType(*d.ctx, o, fbx, d.fbx->defaults()));
  watch.check("writeTransformType", 0, 1);
  must(writeTransform(*d.ctx, o, d.fbx->defaults()));
  watch.check("writeTransform", 0, 0);

  /* Through the datapath: the setter's delta, or a rescan, and setValue's rescan. */
  const auto member = [&](BlockHandle h, const char *name) {
    StableRef r;
    r.owner = OwnerKey::ofBlock(d.idOf(h));
    r.key.append(KeySegment::member(name));
    Result<ResolvedPath> rp = resolve(*d.ctx, r);
    must(rp.status());
    return std::move(rp).value();
  };
  must(setValue(*d.ctx, member(o, "parent"), d.ptr(q)));
  watch.check("parent", 1, 1);
  must(setValue(*d.ctx, member(o, "data"), d.ptr(shape)));
  watch.check("data", 1, 1);
  test_assert(d.lib->usersOf(q).size() == 1 && d.lib->usersOf(shape).size() == 1);
}

} // namespace

int main()
{
  testDriverCommands();
  testObjectWrites();
  return test_end();
}
