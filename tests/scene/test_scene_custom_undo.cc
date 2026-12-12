/* Custom properties in the history (A5 plan, stage U1, §4.8 and §4.9): the flag on a
 * write's check, in groups that add, rename or remove the property; the delta undo of
 * the three commands beside writes made inside and outside the history; core.block.detach;
 * block types without `assign` and with `setUndo`. */
#include "custom_doc.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/command/attachment_commands.h"
#include "coredcc/command/library_commands.h"
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/block_io.h"

#include <cstring>
#include <string>
#include <vector>

test_init;

using namespace scene_test;

namespace {

const TypeId kCustom = TypeId::of(kCustomPropertiesType);

bool has(const char *haystack, const char *needle)
{
  if (!strstr(haystack, needle)) {
    fprintf(stderr, "'%s' doesn't say '%s'\n", haystack, needle);
    return false;
  }
  return true;
}

StatusCode readError(CustomDoc &d, const std::string &path)
{
  Result<PropValue> v = getValue(*d.ctx, path);
  return v.ok() ? StatusCode::Ok : v.status().code();
}

void ok(CustomDoc &d, const char *command, Inputs in)
{
  d.ok(command, in);
}

void healthy(CustomDoc &d)
{
  test_assert(!d.rt.hasStickyError() && d.history->validate().ok());
  test_assert(d.history->lastNotice().empty());
}

} // namespace

/* A group that adds `x` and sets it: undone and redone. Without the flag the write's check
 * would find no `x` before the add's redo puts it back, and the redo would be lost. */
static void test_group_add_set()
{
  CustomDoc d;
  const std::string before = d.describe();
  {
    UndoGroup g(*d.ctx, "add and set");
    d.add(d.object_, "x", "INT");
    d.write(d.at("x"), PropValue::ofInt(5));
    must(g.end());
  }
  test_assert(d.history->size() == 1);
  const std::string after = d.describe();
  for (int i = 0; i < 2; i++) {
    d.undo();
    test_assert(d.describe() == before && readError(d, d.at("x")) == StatusCode::NotFound);
    d.redo();
    test_assert(d.describe() == after && d.read(d.at("x")) == PropValue::ofInt(5));
    healthy(d);
  }
}

/* A group that sets `x` and renames it: undone. The write's check runs before the rename's
 * undo brings `x` back. */
static void test_group_set_rename()
{
  CustomDoc d;
  d.add(d.object_, "x", "INT");
  const std::string before = d.describe();
  {
    UndoGroup g(*d.ctx, "set and rename");
    d.write(d.at("x"), PropValue::ofInt(5));
    ok(d, kRenameCustomPropertyCommand, {{"block", d.ptr(d.object_)}, {"name", str("x")}, {"to", str("y")}});
    must(g.end());
  }
  const std::string after = d.describe();
  test_assert(d.read(d.at("y")) == PropValue::ofInt(5));
  for (int i = 0; i < 2; i++) {
    d.undo();
    test_assert(d.describe() == before && d.history->canUndo());
    d.redo();
    test_assert(d.describe() == after);
    healthy(d);
  }
  d.undo();
  d.undo(); /* the add */
  test_assert(!d.lib->hasAttachment(d.object_, kCustom));
  healthy(d);
}

/* A group that sets `x` and removes it: undone, the removal's slot comes back with 5 and
 * the write's undo then unsets it. */
static void test_group_set_remove()
{
  CustomDoc d;
  d.add(d.object_, "x", "INT");
  d.add(d.object_, "keep", "STRING");
  const std::string before = d.describe();
  {
    UndoGroup g(*d.ctx, "set and remove");
    d.write(d.at("x"), PropValue::ofInt(5));
    ok(d, kRemoveCustomPropertyCommand, {{"block", d.ptr(d.object_)}, {"name", str("x")}});
    must(g.end());
  }
  const std::string after = d.describe();
  for (int i = 0; i < 2; i++) {
    d.undo();
    test_assert(d.describe() == before && d.history->canUndo());
    d.redo();
    test_assert(d.describe() == after && readError(d, d.at("x")) == StatusCode::NotFound);
    healthy(d);
  }
}

/* Remove, undo, then undo of an earlier write: the slot came back with its value. */
static void test_remove_then_undo_write()
{
  CustomDoc d;
  d.add(d.object_, "x", "FLOAT");
  d.add(d.object_, "y", "FLOAT");
  d.write(d.at("x"), PropValue::ofFloat(1));
  d.write(d.at("x"), PropValue::ofFloat(2));
  ok(d, kRemoveCustomPropertyCommand, {{"block", d.ptr(d.object_)}, {"name", str("x")}});
  test_assert(readError(d, d.at("x")) == StatusCode::NotFound);
  test_assert(CustomProperties::find(*d.lib, d.object_, "x") == nullptr);
  d.undo();
  test_assert(d.read(d.at("x")) == PropValue::ofFloat(2));
  /* In its place: before y. */
  test_assert(d.read("scene.objects[\"O\"].custom[0].name") == str("x"));
  d.undo();
  test_assert(d.read(d.at("x")) == PropValue::ofFloat(1));
  d.undo();
  test_assert(CustomProperties::stored(*d.lib, d.object_, "x").isUndefined());
  d.redo();
  d.redo();
  d.redo();
  test_assert(readError(d, d.at("x")) == StatusCode::NotFound);
  d.undo();
  test_assert(d.read(d.at("x")) == PropValue::ofFloat(2));
  healthy(d);
}

/* Rename, undo, then undo of an earlier write. */
static void test_rename_then_undo_write()
{
  CustomDoc d;
  d.add(d.object_, "x", "VEC3");
  d.write(d.at("x"), PropValue::ofVec3(1, 2, 3));
  ok(d, kRenameCustomPropertyCommand, {{"block", d.ptr(d.object_)}, {"name", str("x")}, {"to", str("pos")}});
  test_assert(d.read(d.at("pos")) == PropValue::ofVec3(1, 2, 3));
  test_assert(d.read("scene.objects[\"O\"].custom[\"pos\"].uiName") == str("Pos"));
  d.undo();
  test_assert(d.read(d.at("x")) == PropValue::ofVec3(1, 2, 3));
  test_assert(readError(d, d.at("pos")) == StatusCode::NotFound);
  d.undo();
  test_assert(d.read(d.at("x")) == PropValue::ofVec3(0, 0, 0));
  d.redo();
  d.redo();
  test_assert(d.read(d.at("pos")) == PropValue::ofVec3(1, 2, 3));
  /* A write after the rename, under the new name, and its undo. */
  d.write(d.at("pos"), PropValue::ofVec3(4, 5, 6));
  d.undo();
  test_assert(d.read(d.at("pos")) == PropValue::ofVec3(1, 2, 3));
  healthy(d);
}

/* A write outside the history, to another property, stays through an undo of `add` and
 * its redo. */
static void test_write_outside_history()
{
  CustomDoc d;
  d.add(d.object_, "x", "INT");
  d.add(d.object_, "y", "INT");
  must(setValue(*d.ctx, d.at("x"), PropValue::ofInt(7)));
  d.undo();
  test_assert(d.read(d.at("x")) == PropValue::ofInt(7));
  test_assert(readError(d, d.at("y")) == StatusCode::NotFound);
  d.redo();
  test_assert(d.read(d.at("x")) == PropValue::ofInt(7) && d.read(d.at("y")) == PropValue::ofInt(0));
  /* And through a remove's undo of another. */
  ok(d, kRemoveCustomPropertyCommand, {{"block", d.ptr(d.object_)}, {"name", str("y")}});
  must(setValue(*d.ctx, d.at("x"), PropValue::ofInt(8)));
  d.undo();
  test_assert(d.read(d.at("x")) == PropValue::ofInt(8) && d.read(d.at("y")) == PropValue::ofInt(0));
  healthy(d);
}

/* A C++ edit while the history holds a step: the step's undo finds definitions it wasn't
 * made for and fails, as the header says; nothing is half-done. */
static void test_cpp_edit_under_history()
{
  CustomDoc d;
  d.add(d.object_, "x", "INT");
  must(CustomProperties::add(*d.lib, d.object_, PropertyDef::intProp("z")));
  const std::string was = d.describe();
  const Status s = d.ex->undo(*d.ctx);
  const Status sticky = d.rt.hasStickyError() ? d.rt.takeStickyError() : Status();
  const Status failed = !s.ok() ? s : sticky;
  test_assert(!failed.ok() && has(failed.message(), "definitions"));
  test_assert(d.describe() == was);
}

/* core.block.detach of the attachment, undone, then undo of an earlier `add`. */
static void test_detach()
{
  CustomDoc d;
  d.add(d.object_, "x", "INT");
  d.write(d.at("x"), PropValue::ofInt(3));
  d.add(d.object_, "y", "INT");
  const std::string withAll = d.describe();
  ok(d, kDetachBlockCommand, {{"block", d.ptr(d.object_)}, {"type", str(kCustomPropertiesType)}});
  test_assert(!d.lib->hasAttachment(d.object_, kCustom));
  test_assert(readError(d, d.at("x")) == StatusCode::NotFound);
  /* The steps below find no attachment until the detach's undo puts it back. */
  d.undo();
  test_assert(d.describe() == withAll);
  d.undo(); /* add y */
  test_assert(readError(d, d.at("y")) == StatusCode::NotFound);
  d.undo(); /* the write */
  test_assert(d.read(d.at("x")) == PropValue::ofInt(0));
  d.undo(); /* add x */
  test_assert(!d.lib->hasAttachment(d.object_, kCustom));
  for (int i = 0; i < 4; i++) {
    d.redo();
  }
  test_assert(!d.lib->hasAttachment(d.object_, kCustom));
  d.undo();
  test_assert(d.describe() == withAll);
  healthy(d);
}

/* Watchers of a custom value and of `custom.length`, and a listener of `custom`, hear
 * core.block.detach of the attachment, its undo and its redo. */
static void test_detach_watchers()
{
  CustomDoc d;
  d.add(d.object_, "x", "INT");
  d.write(d.at("x"), PropValue::ofInt(3));
  ChangeBus &bus = d.rt.ext<ChangeBus>();
  bus.flush();
  std::vector<std::string> heard;
  const auto watch = [&](const std::string &path, const char *tag) {
    Result<ScopedConnection> c =
        bus.watch(*d.ctx, path, [&heard, tag](const PropValue &v, const Status &st) {
          heard.push_back(std::string(tag) + " " + (st.ok() ? v.toString() : "missing"));
        });
    must(c.status());
    return std::move(c).value();
  };
  ScopedConnection value = watch(d.at("x"), "value");
  ScopedConnection length = watch("scene.objects[\"O\"].custom.length", "length");
  const OwnerKey owner = OwnerKey::ofBlock(d.idOf(d.object_));
  int customs = 0;
  ScopedConnection listener = bus.addChangeListener([&](const BusChange &c) {
    customs += c.owner && *c.owner == owner && c.member == kCustomMember;
  });
  const auto step = [&](const char *what, std::vector<std::string> want, int wantCustoms) {
    bus.flush();
    if (heard != want || customs != wantCustoms) {
      fprintf(stderr, "%s: heard %d, custom %d:", what, int(heard.size()), customs);
      for (const std::string &h : heard) {
        fprintf(stderr, " [%s]", h.c_str());
      }
      fprintf(stderr, "\n");
    }
    test_assert(heard == want && customs == wantCustoms);
    heard.clear();
  };
  ok(d, kDetachBlockCommand, {{"block", d.ptr(d.object_)}, {"type", str(kCustomPropertiesType)}});
  step("detach", {"value missing", "length 0"}, 1);
  d.undo();
  step("undo", {"value 3", "length 1"}, 2);
  d.redo();
  step("redo", {"value missing", "length 0"}, 3);
  healthy(d);
}

/* core.block.duplicate of an object with custom properties: the copy shares the set and
 * has the values; undo removes it, redo brings it back with them. */
static void test_duplicate_command()
{
  CustomDoc d;
  d.add(d.object_, "x", "INT");
  d.write(d.at("x"), PropValue::ofInt(7));
  const std::string before = CommandDoc::liveOnly(d.describe());
  PropertyBag out = d.ok(kDuplicateBlockCommand, {{"block", d.ptr(d.object_)}});
  const BlockHandle copy = d.blockOut(out, "block");
  test_assert(copy && CustomProperties::stored(*d.lib, copy, "x") == PropValue::ofInt(7));
  test_assert(CustomProperties::shareDefinitions(*d.lib, d.object_, copy));
  const std::string after = CommandDoc::liveOnly(d.describe());
  for (int i = 0; i < 2; i++) {
    d.undo();
    test_assert(CommandDoc::liveOnly(d.describe()) == before);
    d.redo();
    test_assert(CommandDoc::liveOnly(d.describe()) == after);
    const BlockHandle again = d.lib->find(d.idOf(copy));
    test_assert(again && CustomProperties::stored(*d.lib, again, "x") == PropValue::ofInt(7));
    test_assert(CustomProperties::shareDefinitions(*d.lib, d.object_, again));
  }
  /* The copy's values are its own; the original's undo doesn't touch them. */
  must(setValue(*d.ctx, "scene.objects[\"O\"].custom[\"x\"].value", PropValue::ofInt(1)));
  test_assert(CustomProperties::stored(*d.lib, copy, "x") == PropValue::ofInt(7));
  test_assert(CustomProperties::liveDefinitionSetCount(d.rt) == 1);
  healthy(d);
}

namespace {

/* A persistent attachment without `assign`, on test.Shape, which has none either. */
struct Tag {
  int n = 0;
};

struct TagProvider {
  void destroy(void *data)
  {
    litestl::alloc::Delete(static_cast<Tag *>(data));
  }
  Status serialize(const Datablock &, const void *data, BlockWriter &out) const
  {
    out.bytes().i32(static_cast<const Tag *>(data)->n);
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Tag *t = litestl::alloc::New<Tag>("Tag");
    t->n = in.bytes().i32();
    in.setData(t);
    return Status();
  }
  static lbt::Struct<TagProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<TagProvider>("test::TagProvider", sizeof(TagProvider));
    BIND_STRUCT_METHOD(st, destroy, MARGS("data"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "data", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    return st;
  }
};

} // namespace

/* A block of a type without `assign`, with another persistent attachment without it. */
static void test_without_assign()
{
  CustomDoc d;
  must(registerImpl<AttachmentProvider, TagProvider>(d.rt, "test.Tag#provider"));
  Result<Owned<AttachmentProvider>> owned =
      own<AttachmentProvider>(d.rt, "test.Tag#provider", litestl::alloc::New<TagProvider>("p"));
  must(owned.status());
  AttachmentTypeInfo info;
  info.name = "test.Tag";
  must(d.rt.ext<AttachmentTypeRegistry>().add(info, std::move(owned).value()).status());
  Tag *tag = litestl::alloc::New<Tag>("Tag");
  tag->n = 9;
  must(d.lib->attach(d.shape, TypeId::of("test.Tag"), tag));
  const AttachmentTypeRegistry::Entry *e = d.rt.ext<AttachmentTypeRegistry>().find(TypeId::of("test.Tag"));
  test_assert(e && !e->provider->hasAssign());

  const std::string path = "scene.objects[\"O\"].data.custom[\"w\"].value";
  const std::string before = d.describe();
  d.add(d.shape, "w", "FLOAT");
  d.write(path, PropValue::ofFloat(2));
  ok(d, kRenameCustomPropertyCommand, {{"block", d.ptr(d.shape)}, {"name", str("w")}, {"to", str("v")}});
  ok(d, kRemoveCustomPropertyCommand, {{"block", d.ptr(d.shape)}, {"name", str("v")}});
  test_assert(!d.lib->hasAttachment(d.shape, kCustom));
  const std::string after = d.describe();
  for (int i = 0; i < 4; i++) {
    d.undo();
  }
  test_assert(d.describe() == before);
  for (int i = 0; i < 4; i++) {
    d.redo();
  }
  test_assert(d.describe() == after);
  d.undo();
  test_assert(d.read("scene.objects[\"O\"].data.custom[\"v\"].value") == PropValue::ofFloat(2));
  test_assert(static_cast<Tag *>(d.lib->attachment(d.shape, TypeId::of("test.Tag")))->n == 9);
  healthy(d);
}

/* A block type with `setUndo`, which would take any write under its blocks: `value`'s own
 * handler takes a custom property's. */
static void test_block_set_undo()
{
  int taken = 0;
  CustomDoc d;
  {
    const char *name = "test.Taken";
    SlotProvider *p = litestl::alloc::New<SlotProvider>("provider");
    p->query = &d.query;
    must(registerImpl<BlockProvider, SlotProvider>(d.rt, "test.Taken#provider"));
    Result<Owned<BlockProvider>> owned = own<BlockProvider>(d.rt, "test.Taken#provider", p);
    must(owned.status());
    BlockTypeInfo info;
    info.name = name;
    info.client = ClientId::of(kCoredccClient);
    info.dataStruct = StructId::of(name);
    info.storage = BlockStorage::Transient;
    info.setUndo = [&taken](Context &, const ResolvedPath &, const Path &, const PropValue &, uint64_t) {
      taken++;
      return Status::error(StatusCode::Unsupported, "test.Taken's setUndo");
    };
    must(d.rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).status());
    ApiStruct st(name);
    st.parent(StructId::of(kObjectDataStruct));
    ValueAccessor size;
    size.get = [](const PointerRef &, Context &) { return PropValue::ofFloat(1); };
    size.set = [](const PointerRef &, Context &, const PropValue &) { return Status(); };
    st.add(PropertyDef::floatProp("size"), std::move(size));
    must(d.rt.ext<ApiRegistry>().add(std::move(st)).status());
  }
  const BlockHandle taker = d.addSlot<Shape>("test.Taken", "T");
  d.setData(d.object_, taker);
  d.add(taker, "x", "INT");
  const std::string path = "scene.objects[\"O\"].data.custom[\"x\"].value";
  d.write(path, PropValue::ofInt(4));
  test_assert(taken == 0 && d.read(path) == PropValue::ofInt(4));
  d.undo();
  test_assert(d.read(path) == PropValue::ofInt(0));
  /* Its other members are still its own. */
  test_assert(!setValueUndo(*d.ctx, "scene.objects[\"O\"].data.size", PropValue::ofFloat(2)).ok());
  test_assert(taken == 1);
  healthy(d);
}

/* Gestures fold consecutive writes into one step, as for any member. */
static void test_gesture()
{
  CustomDoc d;
  d.add(d.object_, "x", "FLOAT");
  const int steps = d.history->size();
  for (int i = 1; i <= 3; i++) {
    must(setValueUndo(*d.ctx, d.at("x"), PropValue::ofFloat(i), 77));
  }
  test_assert(d.history->size() == steps + 1);
  d.undo();
  test_assert(CustomProperties::stored(*d.lib, d.object_, "x").isUndefined());
  healthy(d);
}

/* The record's checks ask only for the library: a step whose block went is HistoryLost
 * at undo, with a notice, as any. */
static void test_commands_refuse()
{
  CustomDoc d;
  d.add(d.object_, "x", "INT");
  test_assert(d.fails(kRemoveCustomPropertyCommand, {{"block", d.ptr(d.object_)}, {"name", str("nope")}}).code() == StatusCode::NotFound);
  test_assert(d.fails(kRenameCustomPropertyCommand, {{"block", d.ptr(d.object_)}, {"name", str("x")}, {"to", str("not one")}}).code() == StatusCode::InvalidArgument);
  d.add(d.object_, "y", "INT");
  test_assert(d.fails(kRenameCustomPropertyCommand, {{"block", d.ptr(d.object_)}, {"name", str("x")}, {"to", str("y")}}).code() == StatusCode::AlreadyExists);
  /* A rename to its own name records nothing. */
  test_assert(d.fails(kRenameCustomPropertyCommand, {{"block", d.ptr(d.object_)}, {"name", str("x")}, {"to", str("x")}}).code() == StatusCode::InvalidArgument);
  test_assert(d.fails(kAddCustomPropertyCommand, {{"block", d.ptr(d.object_)}, {"name", str("z")}, {"kind", str("INT")}, {"default", str("1.5")}}).code() != StatusCode::Ok);
  healthy(d);
}

int main()
{
  test_group_add_set();
  test_group_set_rename();
  test_group_set_remove();
  test_remove_then_undo_write();
  test_rename_then_undo_write();
  test_write_outside_history();
  test_cpp_edit_under_history();
  test_detach();
  test_detach_watchers();
  test_duplicate_command();
  test_without_assign();
  test_block_set_undo();
  test_gesture();
  test_commands_refuse();
  return test_end();
}
