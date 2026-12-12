/* BlockProvider::assign for the built-in types: a payload read into the data a block has,
 * in place (docs/plans/2026-12-02-block-snapshot-undo.md §4.1, stage S1). BlockSnapshot
 * itself is tested in tests/command/test_command_block_snapshot.cc. */
#include "drive_doc.h"

#include "coredcc/command/block_snapshot.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/payload_access.h"
#include "coredcc/scene/object_layouts.h"
#include "coredcc/scene/payload_fields.h"

test_init;

using namespace drive_test;

namespace {

BlockPayload payloadOf(DriveDoc &d, BlockHandle h)
{
  Result<BlockPayload> p = writePayload(*d.lib, h);
  must(p.status());
  return p.ok() ? std::move(p).value() : BlockPayload();
}

/* An object's payload with the transform type `type`, which isn't registered, and one
 * channel of that type, named `channel`. */
BlockPayload objectOfType(DriveDoc &d, const char *type, const char *channel)
{
  Vector<PropertyDef> defs;
  defs.append(PropertyDef::stringProp("transformType"));
  defs.append(PropertyDef::floatProp(channel));
  Result<FieldLayout> layout =
      FieldLayout::make(d.rt, detail::objectRecordName(type, 0), std::move(defs));
  must(layout.status());
  BlockWriter out(*d.lib);
  struct View final : FieldView {
    const char *type;
    int count() const override
    {
      return 2;
    }
    bool isSet(int) const override
    {
      return true;
    }
    PropValue stored(int i) const override
    {
      return i == 0 ? PropValue::ofString(type) : PropValue::ofFloat(3.0);
    }
    std::span<const RefCell> cells(int) const override
    {
      return {};
    }
    bool set(int, const PropValue &) override
    {
      return false;
    }
    void unset(int) override
    {
    }
  } view;
  view.type = type;
  out.fields(*layout, view);
  Result<BlockPayload> p = detail::PayloadAccess::take(out, 2);
  must(p.status());
  return p.ok() ? std::move(p).value() : BlockPayload();
}

/* The members, the selection and the time come back; the scene's address, its evaluator
 * and its last results stay, and the next evaluation sees the members. */
void testScene()
{
  DriveDoc d;
  const BlockHandle a = d.object("A", 1);
  d.evaluate();
  Scene *address = &d.sc();
  const BlockPayload p = payloadOf(d, d.scene);
  const BlockHandle b = d.object("B", 2);
  d.select({b});
  d.sc().frame = 7;
  d.evaluate();
  test_assert(d.sc().evaluatedObjects().size() == 2);
  const uint64_t version = d.sc().lastChanges().version;
  const int evaluations = d.sc().counters().evaluations;
  must(assignPayload(*d.lib, d.scene, p));
  test_assert(Scene::of(*d.lib, d.scene) == address);
  test_assert(d.sc().frame == 0.0 && d.sc().selected(*d.lib).size() == 0);
  test_assert(d.sc().contains(*d.lib, a) && !d.sc().contains(*d.lib, b));
  test_assert(d.sc().objects(*d.lib).size() == 1);
  test_assert(d.sc().lastChanges().version == version);
  test_assert(d.sc().counters().evaluations == evaluations);
  d.evaluate();
  test_assert(d.sc().evaluatedObjects().size() == 1 && d.isAt(a, 1));
  test_assert(d.sc().lastChanges().version > version);
}

/* The channels and the type come back, in place, and the file data the payload holds: a
 * payload without any leaves none, since every write holds the kept fields (master kept
 * the old file data, which a snapshot under another type didn't hold). */
void testObject()
{
  DriveDoc d;
  const BlockHandle a = d.object("A", 1);
  Object *address = &d.objRaw(a);
  const BlockPayload p = payloadOf(d, a);
  d.moveTo(a, 4);
  must(assignPayload(*d.lib, a, p));
  test_assert(&d.objRaw(a) == address && d.stateAt(a)[0] == 1.0);

  must(assignPayload(*d.lib, a, objectOfType(d, "test.Gone", "x")));
  test_assert(strcmp(d.objRaw(a).transformType().c_str(), "test.Gone") == 0);
  test_assert(d.objRaw(a).unreadFields().size() == 1);
  must(assignPayload(*d.lib, a, p)); /* no file data of its own */
  test_assert(strcmp(d.objRaw(a).transformType().c_str(), kTrsTransform) == 0);
  test_assert(d.stateAt(a)[0] == 1.0);
  test_assert(d.objRaw(a).unreadFields().size() == 0);
  d.objRaw(a).setTransformType("test.Gone");
  test_assert(d.objRaw(a).unreadFields().size() == 0);
  /* Type changed while it has them: they stay, and a payload of that state has them. */
  must(assignPayload(*d.lib, a, objectOfType(d, "test.Gone", "x")));
  d.objRaw(a).setTransformType(kTrsTransform);
  const BlockPayload withX = payloadOf(d, a);
  must(assignPayload(*d.lib, a, p));
  test_assert(d.objRaw(a).unreadFields().size() == 0);
  must(assignPayload(*d.lib, a, withX));
  test_assert(d.objRaw(a).unreadFields().size() == 1);
  test_assert(strcmp(d.objRaw(a).unreadFields()[0].name.c_str(), "x") == 0);
  must(assignPayload(*d.lib, a, objectOfType(d, "test.Gone", "y")));
  test_assert(d.objRaw(a).unreadFields().size() == 1 &&
              strcmp(d.objRaw(a).unreadFields()[0].name.c_str(), "y") == 0);
  test_assert(&d.objRaw(a) == address);
}

/* The graphs come back, and the list's own cache of them doesn't outlive the restore. */
void testDriverList()
{
  DriveDoc d;
  const BlockHandle g1 = d.graph("G1");
  const BlockHandle list = DriverList::find(*d.lib);
  DriverList *address = &d.list();
  test_assert(d.list().graphs(*d.lib).size() == 1);
  const BlockPayload p = payloadOf(d, list);
  d.graph("G2");
  test_assert(d.list().graphs(*d.lib).size() == 2);
  must(assignPayload(*d.lib, list, p));
  test_assert(&d.list() == address);
  test_assert(d.list().graphs(*d.lib).size() == 1 && d.list().graphs(*d.lib)[0] == g1);
}

/* A graph restore is seen by the evaluator: a param's value, and the nodes and links. The
 * def keeps its address and serial; its nodes are new, and know their def. */
void testGraph()
{
  DriveDoc d;
  const BlockHandle o = d.object("O", 0);
  const BlockHandle g = d.graph("G");
  const BlockPayload empty = payloadOf(d, g);
  const NodeId v = d.node(g, "value.vec3");
  must(d.def(g).setParam(v, "value", PropValue::ofVec3(5, 0, 0)));
  const NodeId dr = d.driver(g, "vec3", o, "location");
  d.link(g, v, "value", dr, "value");
  d.evaluate();
  test_assert(d.evaluatedAt(o, 5));
  GraphDef *address = &d.def(g);
  const uint64_t serial = address->serial();
  const BlockPayload five = payloadOf(d, g);

  must(d.def(g).setParam(v, "value", PropValue::ofVec3(9, 0, 0)));
  d.evaluate();
  test_assert(d.evaluatedAt(o, 9));
  const uint64_t structure = d.def(g).structureVersion();
  must(assignPayload(*d.lib, g, five));
  test_assert(&d.def(g) == address && d.def(g).serial() == serial);
  test_assert(d.def(g).structureVersion() > structure && d.def(g).validate().ok());
  d.evaluate();
  test_assert(d.evaluatedAt(o, 5));

  must(assignPayload(*d.lib, g, empty));
  test_assert(d.def(g).nodeCount() == 0 && d.def(g).validate().ok());
  d.evaluate();
  test_assert(d.evaluatedAt(o, 0));
  must(assignPayload(*d.lib, g, five));
  test_assert(d.def(g).node(v) && &d.def(g).node(v)->def() == address);
  test_assert(d.def(g).validate().ok());
  d.evaluate();
  test_assert(d.evaluatedAt(o, 5));
}

/* Through BlockSnapshot: a graph edit undone and redone, seen by the evaluator. */
void testGraphSnapshot()
{
  DriveDoc d;
  const BlockHandle o = d.object("O", 0);
  const BlockHandle g = d.graph("G");
  const NodeId v = d.node(g, "value.vec3");
  must(d.def(g).setParam(v, "value", PropValue::ofVec3(5, 0, 0)));
  const NodeId dr = d.driver(g, "vec3", o, "location");
  d.link(g, v, "value", dr, "value");
  d.evaluate();
  BlockSnapshot snap;
  must(snap.willChange(*d.ctx, g));
  must(d.def(g).removeNode(v));
  must(snap.end(*d.ctx));
  d.evaluate();
  test_assert(d.evaluatedAt(o, 0));
  snap.undo(*d.ctx);
  test_assert(!d.rt.hasStickyError());
  d.evaluate();
  test_assert(d.evaluatedAt(o, 5));
  must(snap.redo(*d.ctx));
  d.evaluate();
  test_assert(d.evaluatedAt(o, 0));
  snap.discard();
}

/* A type without assign: Unsupported, and the block as it was. */
void testUnsupported()
{
  DriveDoc d;
  const BlockHandle s = d.shapeBlock("S", 1.0);
  Result<BlockPayload> p = writePayload(*d.lib, s);
  const Status r = p.ok() ? assignPayload(*d.lib, s, *p) : p.status();
  test_assert(r.code() == StatusCode::Unsupported);
}

} // namespace

int main()
{
  testScene();
  testObject();
  testDriverList();
  testGraph();
  testGraphSnapshot();
  testUnsupported();
  return test_end();
}
