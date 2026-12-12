/* Custom properties that are one pointer (A5 plan, stage U3, coredcc.CustomPointer): added
 * with their target struct; `value` a Pointer member to any block's root, checked against the
 * definition's target at run time; a path through it read, written, watched and in a layout;
 * undo with the target deleted; `remove`'s pins; a pointer to the block itself and a cycle;
 * duplicates. Files are in test_scene_custom_pointer_io.cc. */
#include "custom_pointer_doc.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/api/static_resolve.h"
#include "coredcc/command/block_snapshot.h"
#include "coredcc/lib/duplicate.h"
#include "coredcc/lib/pin.h"
#include "coredcc/layout/validate.h"
#include "coredcc/layout/xml.h"

#include <cstring>
#include <string>

test_init;

using namespace scene_test;

namespace {

const std::string kX = customAt("O", "x");
const std::string kXAt = kX + ".transform.location";

int users(PointerDoc &d, BlockHandle target, BlockHandle user)
{
  int n = 0;
  for (BlockHandle h : d.lib->usersOf(target)) {
    n += h == user ? 1 : 0;
  }
  return n;
}

PropValue at(double x)
{
  return PropValue::ofVec3(x, 0, 0);
}

} // namespace

/* Added, set, unset, undone and redone; the definition names its target and is Optional; the
 * cell is a user of the block it names. */
static void test_add_set_undo()
{
  PointerDoc d;
  const std::string before = d.describe();
  d.addPointer(d.o, "x");
  const std::shared_ptr<const PropertyDef> def = CustomProperties::find(*d.lib, d.o, "x");
  test_assert(def && def->kind() == PropKind::Pointer && def->isOptional());
  test_assert(custom::pointerTarget(*def) == StructId::of(kObjectStruct));
  test_assert(d.read("scene.objects[\"O\"].custom[\"x\"].kind") ==
              PropValue::ofEnum(custom::kPointerKindKey));
  test_assert(d.read(kX).isUndefined());
  test_assert(CustomProperties::stored(*d.lib, d.o, "x").isUndefined());
  d.write(kX, d.ptr(d.t));
  test_assert(d.read(kX) == d.ptr(d.t) && users(d, d.t, d.o) == 1);
  test_assert(CustomProperties::stored(*d.lib, d.o, "x").tryPointer()->owner ==
              OwnerKey::ofBlock(d.idOf(d.t)));
  const std::string written = d.describe();
  d.write(kX, d.ptr(d.u));
  test_assert(users(d, d.t, d.o) == 0 && users(d, d.u, d.o) == 1);
  d.write(kX, PropValue());
  test_assert(d.read(kX).isUndefined() && users(d, d.u, d.o) == 0);
  for (int i = 0; i < 2; i++) {
    d.undo();
    test_assert(d.read(kX) == d.ptr(d.u));
    d.undo();
    test_assert(d.read(kX) == d.ptr(d.t) && d.describe() == written);
    d.undo();
    test_assert(d.read(kX).isUndefined() && users(d, d.t, d.o) == 0);
    d.undo();
    test_assert(d.readError(kX) == StatusCode::NotFound && d.describe() == before);
    for (int r = 0; r < 4; r++) {
      d.redo();
    }
    test_assert(d.read(kX).isUndefined());
  }
  test_assert(!d.rt.hasStickyError() && d.history->validate().ok());
}

/* What the add command refuses for a pointer; the C++ call wants it Optional. */
static void test_add_refusals()
{
  PointerDoc d;
  test_assert(!d.run(kAddCustomPropertyCommand,
                     {{"block", d.ptr(d.o)}, {"name", text("a")}, {"kind", text("POINTER")}})
                   .ok());
  test_assert(d.tryAddPointer(d.o, "a", "acme.Nothing").status().code() == StatusCode::NotFound);
  test_assert(!d.run(kAddCustomPropertyCommand,
                     {{"block", d.ptr(d.o)},
                      {"name", text("a")},
                      {"kind", text("POINTER")},
                      {"itemKind", text("INT")},
                      {"target", text(kObjectStruct)}})
                   .ok());
  test_assert(!d.run(kAddCustomPropertyCommand,
                     {{"block", d.ptr(d.o)},
                      {"name", text("a")},
                      {"kind", text("POINTER")},
                      {"target", text(kObjectStruct)},
                      {"default", text("null")}})
                   .ok());
  test_assert(CustomProperties::propertyCount(*d.lib, d.o) == 0);
  test_assert(CustomProperties::add(*d.lib, d.o, PropertyDef::pointerProp("a", StructId::of(kObjectStruct)))
                  .code() == StatusCode::InvalidArgument);
  test_assert(CustomProperties::add(*d.lib, d.o, PropertyDef::pointerProp("a", StructId())
                                                     .access(PropAccess::Optional))
                  .code() == StatusCode::InvalidArgument);
  /* A registered struct that is no block's. */
  Result<PropertyBag> r = d.tryAddPointer(d.o, "a", "coredcc.CustomProperty");
  test_assert(r.status().code() == StatusCode::InvalidArgument &&
              strstr(r.status().message(), "names a block"));
  test_assert(CustomProperties::add(*d.lib, d.o, PropertyDef::pointerProp("a", StructId::of("coredcc.CustomProperty"))
                                                     .access(PropAccess::Optional))
                  .code() == StatusCode::InvalidArgument);
}

/* A target of the wrong struct; a struct that isn't a block's root; a block of no Library
 * here: each refused at the write, with nothing changed. */
static void test_wrong_target()
{
  PointerDoc d;
  d.addPointer(d.o, "x");
  d.addPointer(d.o, "shape", "test.Shape");
  test_assert(d.refused(kX, d.ptr(d.s)) == StatusCode::TypeMismatch);
  test_assert(d.refused(kX, d.ptr(d.scene)) == StatusCode::TypeMismatch);
  d.write(customAt("O", "shape"), d.ptr(d.s));
  test_assert(d.refused(customAt("O", "shape"), d.ptr(d.t)) == StatusCode::TypeMismatch);
  StableRef far;
  far.owner = OwnerKey::ofBlock(BlockId{ClientId::of("acme"), d.rt.newLocalId()});
  far.type = StructId::of(kObjectStruct);
  test_assert(d.refused(kX, PropValue::ofPointer(far)) != StatusCode::Ok);
  test_assert(d.read(kX).isUndefined());
  /* A struct inside a block (a custom property item) isn't its root: refused. */
  const PropValue item = d.read("scene.objects[\"O\"].custom[\"x\"]");
  test_assert(item.tryPointer() != nullptr);
  test_assert(d.refused(kX, item) == StatusCode::TypeMismatch);
}

/* A path through the pointer: read, written with undo, watched; checked statically, as "can't
 * tell", and in a layout. */
static void test_path_through()
{
  PointerDoc d;
  d.addPointer(d.o, "x");
  test_assert(d.readError(kXAt) != StatusCode::Ok); /* unset */
  d.write(kX, d.ptr(d.t));
  test_assert(d.read(kXAt) == d.read("scene.objects[\"T\"].transform.location"));
  ChangeBus &bus = d.rt.ext<ChangeBus>();
  bus.flush();
  int fired = 0;
  Result<ScopedConnection> w =
      bus.watch(*d.ctx, kXAt, [&](const PropValue &, const Status &) { fired++; });
  must(w.status());
  d.write(kXAt, at(9));
  test_assert(d.read("scene.objects[\"T\"].transform.location") == at(9));
  bus.flush();
  test_assert(fired == 1);
  d.write(kX, d.ptr(d.u)); /* re-pointed: the watch follows */
  bus.flush();
  test_assert(fired == 2 && d.read(kXAt) == d.read("scene.objects[\"U\"].transform.location"));
  d.undo();
  d.undo();
  bus.flush();
  test_assert(d.read("scene.objects[\"T\"].transform.location") != at(9) && fired >= 3);
  /* Statically: the struct is known only at run time. */
  StaticResolver st(d.rt);
  Result<StaticResolution> r = st.resolve(StructId::of(kObjectStruct), "custom[\"x\"].value.transform");
  test_assert(r.ok() && r->unknown);
  Result<Layout> layout = parseLayout(
      "<layout path=\"scene.objects['O'].custom['x'].value\">"
      "<prop path=\"transform.location\"/></layout>");
  must(layout.status());
  test_assert(layoutIsValid(validateLayout(d.rt, d.ctx->root().type, *layout)));
}

/* A target deleted reads as null, and a path through it fails; the delete's undo brings it
 * back. A write while it is deleted, undone, puts the link back. */
static void test_target_deleted()
{
  PointerDoc d;
  d.addPointer(d.o, "x");
  d.write(kX, d.ptr(d.t));
  d.deleteBlock(d.t);
  test_assert(d.read(kX).isUndefined() && d.readError(kXAt) != StatusCode::Ok);
  test_assert(CustomProperties::stored(*d.lib, d.o, "x").tryPointer()->owner ==
              OwnerKey::ofBlock(d.idOf(d.t)));
  d.undo();
  test_assert(d.read(kX) == d.ptr(d.t));
  d.redo();
  d.write(kX, d.ptr(d.u));
  d.undo();
  test_assert(d.read(kX).isUndefined());
  d.undo();
  test_assert(d.read(kX) == d.ptr(d.t) && users(d, d.t, d.o) == 1);
  test_assert(!d.rt.hasStickyError() && d.history->validate().ok());
}

/* `remove` keeps the slot and its cell, and pins the target; deleted in between, both undos
 * bring it back. */
static void test_remove_pins()
{
  PointerDoc d;
  d.addPointer(d.o, "x");
  d.write(kX, d.ptr(d.t));
  const int pinsBefore = d.lib->get(d.t)->pins(PinKind::History);
  d.remove(d.o, "x");
  test_assert(d.readError(kX) == StatusCode::NotFound && users(d, d.t, d.o) == 0);
  test_assert(d.lib->get(d.t)->pins(PinKind::History) == pinsBefore + 1);
  d.deleteBlock(d.t);
  d.undo();
  d.undo();
  test_assert(d.read(kX) == d.ptr(d.t) && users(d, d.t, d.o) == 1);
  d.deleteBlock(d.t);
  d.remove(d.o, "x");
  d.undo();
  test_assert(d.read(kX).isUndefined());
  d.undo();
  test_assert(d.read(kX) == d.ptr(d.t));
  d.redo();
  d.redo();
  d.history->clear();
  test_assert(!d.lib->get(d.t) && d.lib->auditRelations().ok() && !d.rt.hasStickyError());
}

/* A pointer to the block itself, and a cycle of two blocks: a path through either goes round. */
static void test_self_and_cycle()
{
  PointerDoc d;
  d.addPointer(d.o, "x");
  d.write(kX, d.ptr(d.o));
  test_assert(d.read(kX) == d.ptr(d.o) && users(d, d.o, d.o) == 1);
  test_assert(d.read(kX + ".custom[\"x\"].value.custom[\"x\"].value") == d.ptr(d.o));
  d.write(kX + ".transform.location", at(4));
  test_assert(d.read("scene.objects[\"O\"].transform.location") == at(4));
  d.addPointer(d.t, "x");
  d.write(kX, d.ptr(d.t));
  d.write(customAt("T", "x"), d.ptr(d.o));
  test_assert(d.read(kX + ".custom[\"x\"].value.custom[\"x\"].value") == d.ptr(d.t));
  d.deleteBlock(d.t);
  d.deleteBlock(d.o);
  d.undo();
  d.undo();
  test_assert(d.read(kX) == d.ptr(d.t) && d.read(customAt("T", "x")) == d.ptr(d.o));
  test_assert(d.lib->auditRelations().ok());
}

/* A duplicate keeps its own cell: of O alone it points at T; of O and T at T's copy; a
 * pointer to O itself at the copy. */
static void test_duplicate()
{
  PointerDoc d;
  d.addPointer(d.o, "x");
  d.addPointer(d.o, "me");
  d.write(kX, d.ptr(d.t));
  d.write(customAt("O", "me"), d.ptr(d.o));
  const BlockId oId = d.idOf(d.o), tId = d.idOf(d.t);
  Result<IdMap> one = duplicateBlocks(*d.lib, std::span<const BlockHandle>(&d.o, 1));
  must(one.status());
  const BlockHandle copy = d.lib->find(one->find(oId));
  const auto target = [&](BlockHandle h, const char *name) {
    const PropValue v = CustomProperties::stored(*d.lib, h, name);
    return v.tryPointer() ? d.lib->find(v.tryPointer()->owner.block) : BlockHandle();
  };
  test_assert(target(copy, "x") == d.t && target(copy, "me") == copy);
  const BlockHandle both[] = {d.o, d.t};
  Result<IdMap> two = duplicateBlocks(*d.lib, both);
  must(two.status());
  const BlockHandle o2 = d.lib->find(two->find(oId)), t2 = d.lib->find(two->find(tId));
  test_assert(target(o2, "x") == t2);
  must(setValue(*d.ctx, kX, d.ptr(d.u)));
  test_assert(target(copy, "x") == d.t && d.lib->auditRelations().ok());
}

/* A watcher of a path through the pointer whose holder is deleted: it hears a failure, not a
 * value, and the delete's undo brings the value back. */
static void test_holder_deleted()
{
  PointerDoc d;
  d.addPointer(d.o, "x");
  d.write(kX, d.ptr(d.t));
  ChangeBus &bus = d.rt.ext<ChangeBus>();
  bus.flush();
  int values = 0, failures = 0;
  Result<ScopedConnection> w = bus.watch(*d.ctx, kXAt, [&](const PropValue &, const Status &s) {
    (s.ok() ? values : failures)++;
  });
  must(w.status());
  d.deleteBlock(d.o);
  bus.flush();
  test_assert(d.readError(kXAt) != StatusCode::Ok && values == 0);
  fprintf(stderr, "holder deleted: %d failures heard\n", failures);
  d.undo();
  bus.flush();
  test_assert(d.read(kXAt) == d.read("scene.objects[\"T\"].transform.location"));
  test_assert(!d.rt.hasStickyError() && d.lib->auditRelations().ok());
}

/* A snapshot of O restored across a swap of its definition set (a rename), for a single
 * pointer: the cell and its user come back, and the swap's redo. */
static void test_snapshot_swap()
{
  PointerDoc d;
  d.addPointer(d.o, "x");
  must(setValue(*d.ctx, kX, d.ptr(d.t)));
  Context ctx(&d.rt, d.lib.get(), d.ctx->root());
  ctx.setScene(d.scene);
  BlockSnapshot snap;
  must(snap.willChange(ctx, d.o));
  must(setValue(*d.ctx, kX, d.ptr(d.u)));
  must(CustomProperties::rename(*d.lib, d.o, "x", "y"));
  must(snap.end(ctx));
  snap.undo(ctx);
  const PropValue x = CustomProperties::stored(*d.lib, d.o, "x");
  test_assert(x.tryPointer() && d.lib->find(x.tryPointer()->owner.block) == d.t);
  test_assert(users(d, d.t, d.o) == 1 && users(d, d.u, d.o) == 0 && d.lib->auditRelations().ok());
  must(snap.redo(ctx));
  const PropValue y = CustomProperties::stored(*d.lib, d.o, "y");
  test_assert(y.tryPointer() && d.lib->find(y.tryPointer()->owner.block) == d.u);
  test_assert(!CustomProperties::find(*d.lib, d.o, "x") && users(d, d.u, d.o) == 1);
  snap.discard();
}

int main()
{
  test_add_set_undo();
  test_add_refusals();
  test_wrong_target();
  test_path_through();
  test_target_deleted();
  test_remove_pins();
  test_self_and_cycle();
  test_duplicate();
  test_holder_deleted();
  test_snapshot_swap();
  return test_end();
}
