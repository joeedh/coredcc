/* Custom properties that are lists of pointers (A5 plan, stage U3, §4.8): added with their
 * target struct, written with undo, read live and stored; their cells are references the
 * Library knows of; a target deleted, a target of the wrong struct, a pointer to the block
 * itself and a cycle; `remove`'s undo with the target deleted in between; duplicates and
 * appends. Files are in test_scene_custom_pointer_io.cc. */
#include "custom_pointer_doc.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/command/block_edits.h"
#include "coredcc/lib/duplicate.h"
#include "coredcc/lib/pin.h"

#include <cstring>
#include <string>

test_init;

using namespace scene_test;

namespace {

const std::string kXs = customAt("O", "xs");

int users(PointerDoc &d, BlockHandle target, BlockHandle user)
{
  int n = 0;
  for (BlockHandle h : d.lib->usersOf(target)) {
    n += h == user ? 1 : 0;
  }
  return n;
}

bool has(const char *haystack, const char *needle)
{
  if (!strstr(haystack, needle)) {
    fprintf(stderr, "'%s' doesn't say '%s'\n", haystack, needle);
    return false;
  }
  return true;
}

} // namespace

/* Added, written, undone and redone; the definition names its target; the cells are users
 * of the blocks they name. */
static void test_add_set_undo()
{
  PointerDoc d;
  const std::string before = d.describe();
  d.addList(d.o, "xs");
  const std::shared_ptr<const PropertyDef> def = CustomProperties::find(*d.lib, d.o, "xs");
  test_assert(def && def->kind() == PropKind::List);
  test_assert(custom::pointerTarget(*def) == StructId::of(kObjectStruct));
  test_assert(d.read("scene.objects[\"O\"].custom[\"xs\"].kind") ==
              PropValue::ofEnum(custom::kListKindKey));
  test_assert(d.read(kXs) == PropValue::ofList({}));
  d.write(kXs, d.list({d.t, d.u, d.t}));
  test_assert(d.read(kXs) == d.list({d.t, d.u, d.t}));
  test_assert(users(d, d.t, d.o) == 1 && users(d, d.u, d.o) == 1);
  const std::string written = d.describe();
  d.write(kXs, d.list({d.u}));
  test_assert(users(d, d.t, d.o) == 0);
  for (int i = 0; i < 2; i++) {
    d.undo();
    test_assert(d.read(kXs) == d.list({d.t, d.u, d.t}) && d.describe() == written);
    d.undo();
    /* Unset again, as a list of Floats is: it reads its default, and isn't written. */
    test_assert(d.read(kXs) == PropValue::ofList({}) &&
                CustomProperties::stored(*d.lib, d.o, "xs").isUndefined());
    test_assert(!d.data(d.o)->isSet(*d.data(d.o)->find("xs")));
    test_assert(users(d, d.t, d.o) == 0);
    d.undo();
    test_assert(d.readError(kXs) == StatusCode::NotFound && d.describe() == before);
    d.redo();
    d.redo();
    test_assert(d.read(kXs) == d.list({d.t, d.u, d.t}) && users(d, d.t, d.o) == 1);
    d.redo();
    test_assert(d.read(kXs) == d.list({d.u}));
  }
  /* An item that is null; an Optional list unset. */
  d.write(kXs, d.list({d.t, BlockHandle()}));
  test_assert(d.read(kXs) == d.list({d.t, BlockHandle()}));
  test_assert(!d.rt.hasStickyError() && d.history->validate().ok());
}

/* What the add command and the C++ call refuse. */
static void test_add_refusals()
{
  PointerDoc d;
  const auto says = [&](Inputs in, const char *what) {
    Result<PropertyBag> r = d.run(kAddCustomPropertyCommand, in);
    test_assert(!r.ok() && has(r.status().message(), what));
  };
  /* No target; a target for a kind that has none; a struct that isn't registered. */
  says({{"block", d.ptr(d.o)}, {"name", text("a")}, {"kind", text("LIST")}, {"itemKind", text("POINTER")}},
       "target");
  says({{"block", d.ptr(d.o)}, {"name", text("a")}, {"kind", text("INT")}, {"target", text(kObjectStruct)}},
       "target");
  says({{"block", d.ptr(d.o)},
        {"name", text("a")},
        {"kind", text("LIST")},
        {"itemKind", text("POINTER")},
        {"target", text("acme.Nothing")}},
       "acme.Nothing");
  says({{"block", d.ptr(d.o)},
        {"name", text("a")},
        {"kind", text("LIST")},
        {"itemKind", text("POINTER")},
        {"target", text(kObjectStruct)},
        {"default", text("[]")}},
       "default");
  test_assert(CustomProperties::propertyCount(*d.lib, d.o) == 0);
  /* The C++ call: no target, and one that isn't registered. */
  const auto add = [&](const PropertyDef &def) {
    return CustomProperties::add(*d.lib, d.o, def).code();
  };
  test_assert(add(PropertyDef::listProp("a", PropertyDef::pointerProp("item", StructId())
                                                 .access(PropAccess::Optional))) ==
              StatusCode::InvalidArgument);
  test_assert(add(PropertyDef::listProp("a", PropertyDef::pointerProp("item", StructId::of("acme.Nothing"))
                                                 .access(PropAccess::Optional))) ==
              StatusCode::NotFound);
  test_assert(add(PropertyDef::listProp("a", PropertyDef::pointerProp("item", StructId::of(kObjectStruct))
                                                 .access(PropAccess::Optional))) == StatusCode::Ok);
  /* A registered struct that is no block's: a custom pointer names a block. */
  says({{"block", d.ptr(d.o)},
        {"name", text("b")},
        {"kind", text("LIST")},
        {"itemKind", text("POINTER")},
        {"target", text("coredcc.CustomProperty")}},
       "names a block");
  test_assert(add(PropertyDef::listProp("b", PropertyDef::pointerProp("item", StructId::of("coredcc.CustomProperty"))
                                                 .access(PropAccess::Optional))) ==
              StatusCode::InvalidArgument);
  /* A parent struct of a block's struct is one. */
  test_assert(add(PropertyDef::listProp("c", PropertyDef::pointerProp("item", StructId::of("coredcc.SceneObject"))
                                                 .access(PropAccess::Optional))) == StatusCode::Ok);
}

/* Undone, a first write leaves the list unset, as other lists; so does a write of one item,
 * and a write to an empty list. The file then has no value for it. */
static void test_undo_unsets()
{
  PointerDoc d;
  d.addList(d.o, "xs");
  d.add(d.o, PropertyDef::listProp("fs", PropertyDef::floatProp("item")));
  const Bytes before = save(*d.lib);
  d.write(kXs, d.list({d.t}));
  d.write(customAt("O", "fs"), PropValue::ofList({PropValue::ofFloat(1)}));
  d.undo();
  d.undo();
  custom::Data *data = d.data(d.o);
  test_assert(!data->isSet(*data->find("xs")) && !data->isSet(*data->find("fs")));
  test_assert(same(save(*d.lib), before));
  d.redo();
  test_assert(CustomProperties::stored(*d.lib, d.o, "xs") == d.list({d.t}));
  /* An item's write, undone, keeps the rest; a removed target's link comes back. */
  d.write(kXs + "[0]", d.ptr(d.u));
  d.deleteBlock(d.t);
  d.undo();
  d.undo();
  test_assert(CustomProperties::stored(*d.lib, d.o, "xs") == d.list({d.t}) && users(d, d.t, d.o) == 1);
  test_assert(d.lib->auditRelations().ok() && d.history->validate().ok());
}

/* The kept live view: a read after the slot is written, without the epoch moving, reads the
 * write; one after a target's delete reads it absent. */
static void test_kept_live_view()
{
  PointerDoc d;
  d.addList(d.o, "xs");
  d.write(kXs, d.list({d.t, d.u}));
  test_assert(d.read(kXs + "[0]") == d.ptr(d.t) && d.read(kXs + ".length") == PropValue::ofInt(2));
  custom::Data *data = d.data(d.o);
  const uint64_t epoch = d.lib->epoch();
  data->put(*data->find("xs"), d.list({d.u}));
  test_assert(d.lib->epoch() == epoch && d.read(kXs) == d.list({d.u}));
  d.lib->noteRefsChanged(d.o);
  d.deleteBlock(d.u);
  test_assert(d.read(kXs + "[0]").isUndefined() && d.read(kXs + ".length") == PropValue::ofInt(1));
}

/* A target of the wrong struct, and a pointer that isn't into a block of this Library, are
 * refused at the write. */
static void test_wrong_target()
{
  PointerDoc d;
  d.addList(d.o, "xs");
  d.addList(d.o, "shapes", "test.Shape");
  test_assert(d.refused(kXs, d.list({d.t, d.s})) == StatusCode::TypeMismatch);
  d.write(customAt("O", "shapes"), d.list({d.s}));
  test_assert(d.refused(customAt("O", "shapes"), d.list({d.o})) == StatusCode::TypeMismatch);
  /* A block of another Library: no such block here. */
  PointerDoc other;
  StableRef far;
  far.owner = OwnerKey::ofBlock(BlockId{ClientId::of("acme"), d.rt.newLocalId()});
  far.type = StructId::of(kObjectStruct);
  test_assert(d.refused(kXs, PropValue::ofList({PropValue::ofPointer(far)})) != StatusCode::Ok);
  test_assert(d.read(kXs) == PropValue::ofList({}));
}

/* A target deleted reads as absent, and comes back with the delete's undo; the stored view
 * keeps it throughout. A write while it is deleted keeps no link to it. */
static void test_target_deleted()
{
  PointerDoc d;
  d.addList(d.o, "xs");
  d.write(kXs, d.list({d.t, d.u}));
  d.deleteBlock(d.t);
  test_assert(d.read(kXs) == d.list({BlockHandle(), d.u}));
  test_assert(CustomProperties::stored(*d.lib, d.o, "xs") == d.list({d.t, d.u}));
  d.undo();
  test_assert(d.read(kXs) == d.list({d.t, d.u}));
  d.redo();
  /* Written while T is deleted: its undo puts T back in the stored view. */
  d.write(kXs, d.list({d.u, d.u}));
  test_assert(d.read(kXs) == d.list({d.u, d.u}));
  d.undo();
  test_assert(CustomProperties::stored(*d.lib, d.o, "xs") == d.list({d.t, d.u}));
  d.undo();
  test_assert(d.read(kXs) == d.list({d.t, d.u}) && users(d, d.t, d.o) == 1);
  test_assert(!d.rt.hasStickyError() && d.history->validate().ok());
}

/* `remove` keeps the slot, with its cells, and pins the blocks they name: the target
 * deleted while the property is gone comes back with both undos. */
static void test_remove_pins()
{
  PointerDoc d;
  d.addList(d.o, "xs");
  d.write(kXs, d.list({d.t, d.u, d.t}));
  const int pinsBefore = d.lib->get(d.t)->pins(PinKind::History);
  d.remove(d.o, "xs");
  test_assert(d.readError(kXs) == StatusCode::NotFound && users(d, d.t, d.o) == 0);
  test_assert(d.lib->get(d.t)->pins(PinKind::History) == pinsBefore + 1);
  d.deleteBlock(d.t);
  d.undo(); /* the delete */
  d.undo(); /* the remove */
  test_assert(d.read(kXs) == d.list({d.t, d.u, d.t}) && users(d, d.t, d.o) == 1);
  /* Deleted, then removed: both undone in turn. */
  d.deleteBlock(d.t);
  d.remove(d.o, "xs");
  d.undo();
  test_assert(d.read(kXs) == d.list({BlockHandle(), d.u, BlockHandle()}));
  test_assert(CustomProperties::stored(*d.lib, d.o, "xs") == d.list({d.t, d.u, d.t}));
  d.undo();
  test_assert(d.read(kXs) == d.list({d.t, d.u, d.t}));
  d.redo();
  d.redo();
  test_assert(d.readError(kXs) == StatusCode::NotFound);
  /* The pins go with the records, and T, deleted and named by nothing, with them. */
  d.history->clear();
  test_assert(!d.lib->get(d.t) && d.lib->auditRelations().ok());
  test_assert(!d.rt.hasStickyError());
}

/* A pointer to the block itself, and a cycle of two blocks; an item read and written by its
 * path. A path doesn't continue past a pointer a value holds (the datapath's rule for any
 * list member), so `value[0].name` is refused. */
static void test_self_and_cycle()
{
  PointerDoc d;
  d.addList(d.o, "xs");
  d.addList(d.t, "xs");
  d.write(kXs, d.list({d.o, d.t}));
  d.write(customAt("T", "xs"), d.list({d.o}));
  test_assert(d.read(kXs + "[0]") == d.ptr(d.o) && d.read(kXs + ".length") == PropValue::ofInt(2));
  test_assert(d.readError(kXs + "[0].name") == StatusCode::InvalidArgument);
  d.write(kXs + "[1]", d.ptr(d.u));
  test_assert(d.read(kXs) == d.list({d.o, d.u}) && users(d, d.t, d.o) == 0);
  test_assert(d.refused(kXs + "[1]", d.ptr(d.s)) == StatusCode::TypeMismatch);
  d.undo();
  test_assert(d.read(kXs) == d.list({d.o, d.t}));
  test_assert(users(d, d.o, d.o) == 1 && users(d, d.o, d.t) == 1);
  /* Deleted with the cycle in place; undone. */
  d.deleteBlock(d.t);
  test_assert(d.read(kXs) == d.list({d.o, BlockHandle()}));
  d.deleteBlock(d.o);
  d.undo();
  d.undo();
  test_assert(d.read(kXs) == d.list({d.o, d.t}) && d.read(customAt("T", "xs")) == d.list({d.o}));
  test_assert(d.lib->auditRelations().ok());
}

/* Listeners: a watch of the value, and of a path through it, fires on a write and its undo;
 * `custom` and `attachments` are posted on the block. */
static void test_watchers()
{
  PointerDoc d;
  ChangeBus &bus = d.rt.ext<ChangeBus>();
  bus.flush();
  int customs = 0, attachments = 0, values = 0, items = 0;
  const OwnerKey owner = OwnerKey::ofBlock(d.idOf(d.o));
  ScopedConnection listener = bus.addChangeListener([&](const BusChange &c) {
    const bool mine = c.owner && *c.owner == owner;
    customs += mine && c.member == kCustomMember;
    attachments += mine && c.member == "attachments";
  });
  d.addList(d.o, "xs");
  bus.flush();
  test_assert(attachments == 1 && customs == 1);
  Result<ScopedConnection> wv =
      bus.watch(*d.ctx, kXs, [&](const PropValue &, const Status &) { values++; });
  must(wv.status());
  d.write(kXs, d.list({d.t}));
  bus.flush();
  test_assert(values == 1 && customs == 2);
  Result<ScopedConnection> wi =
      bus.watch(*d.ctx, kXs + "[0]", [&](const PropValue &v, const Status &) {
        items += v == d.ptr(d.u) ? 1 : 0;
      });
  must(wi.status());
  d.write(kXs + "[0]", d.ptr(d.u));
  bus.flush();
  test_assert(items == 1 && values == 2);
  const int customsBefore = customs;
  d.undo();
  bus.flush();
  test_assert(values == 3 && customs == customsBefore + 1);
}

/* A duplicate keeps its own cells: a duplicate of O alone points at T; of O and T, at T's
 * copy; a pointer to O itself points at the copy, as a block's own pointers do. */
static void test_duplicate()
{
  PointerDoc d;
  d.addList(d.o, "xs");
  d.write(kXs, d.list({d.t, d.o}));
  const BlockId oId = d.idOf(d.o), tId = d.idOf(d.t);
  Result<IdMap> one = duplicateBlocks(*d.lib, std::span<const BlockHandle>(&d.o, 1));
  must(one.status());
  const BlockHandle copy = d.lib->find(one->find(oId));
  test_assert(CustomProperties::stored(*d.lib, copy, "xs") == d.list({d.t, copy}));
  test_assert(CustomProperties::stored(*d.lib, d.o, "xs") == d.list({d.t, d.o}));
  const BlockHandle both[] = {d.o, d.t};
  Result<IdMap> two = duplicateBlocks(*d.lib, both);
  must(two.status());
  const BlockHandle o2 = d.lib->find(two->find(oId)), t2 = d.lib->find(two->find(tId));
  test_assert(CustomProperties::stored(*d.lib, o2, "xs") == d.list({t2, o2}));
  /* A write to the original leaves the copy's cells. */
  must(setValue(*d.ctx, "scene.objects[\"O\"].custom[\"xs\"].value", d.list({d.u})));
  test_assert(CustomProperties::stored(*d.lib, copy, "xs") == d.list({d.t, copy}));
  test_assert(d.lib->auditRelations().ok());
}

int main()
{
  test_add_set_undo();
  test_add_refusals();
  test_undo_unsets();
  test_kept_live_view();
  test_wrong_target();
  test_target_deleted();
  test_remove_pins();
  test_self_and_cycle();
  test_watchers();
  test_duplicate();
  return test_end();
}
