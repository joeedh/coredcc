/* A script's run takes a pointer to a subtype of an input's target (plan 13 O2, §4.2:
 * coerce with a Runtime), and an input given as unset stays so; the inputs O3 made
 * Optional run without them. */
#include "command_doc.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/bind/run_facades.h"
#include "coredcc/command/library_commands.h"
#include "coredcc/scene/object.h"

#include <cstring>
#include <string>

test_init;

using namespace scene_test;
namespace sc = coredcc::script;
namespace lbt = litestl::binding::types;

namespace {

PropValue g_object;

struct TakeObject {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    g_object = *ctx.inputs()->get("o");
    return Status();
  }
  void undo(Context &)
  {
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  static lbt::Struct<TakeObject> *defineBindings()
  {
    auto *st = new lbt::Struct<TakeObject>("test::TakeObject", sizeof(TakeObject));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};

} // namespace

static void test_subtype_through_run()
{
  CommandDoc doc;
  Context &ctx = *doc.ctx;
  /* An object's Ref is typed with its own struct, coredcc.Object. */
  const PropValue object = *doc.ok("core.object.new").get("object");
  test_assert(object.asPointer().type == StructId::of(coredcc::kObjectType));
  const StructId base = StructId::of(kSceneObjectStruct);
  test_assert(
      addNativeCommand<TakeObject>(
          ctx.runtime(),
          CommandDef("test.takeObject")
              .input(PropertyDef::pointerProp("o", base).access(PropAccess::Optional)))
          .ok());
  /* A bag without the Runtime compares the types exactly. */
  PropertyBag bag =
      ctx.runtime().ext<CommandRegistry>().find("test.takeObject")->newInputs();
  test_assert(bag.setAt(0, object).code() == StatusCode::TypeMismatch);
  /* A script's run narrows it to the input's target. */
  sc::RunInputs in = sc::newRunInputs();
  test_assert(sc::runInputsSet(in, "o", object).ok());
  test_assert(sc::runAt(ctx, "", "test.takeObject", in, false).status.ok());
  test_assert(g_object.asPointer().type == base &&
              sameTarget(g_object.asPointer(), object.asPointer()));
  /* And so does an invocation's text. */
  g_object = PropValue();
  const std::string text = formatRef(ctx.runtime(), object.asPointer());
  test_assert(invoke(ctx, "test.takeObject(o=\"" + text + "\")").ok());
  test_assert(g_object.asPointer().type == base);
  /* Given as unset, it reaches exec as Undefined. */
  sc::RunInputs none = sc::newRunInputs();
  test_assert(sc::runInputsSet(none, "o", PropValue()).ok());
  test_assert(sc::runAt(ctx, "", "test.takeObject", none, true).status.ok() &&
              g_object.isUndefined());
  g_object = PropValue();
}

/* The inputs the audit made Optional (docs/optional-audit.md, plan 13 O3): each runs
 * without it, and "" in an invocation gives it as unset. */
static void test_newly_optional()
{
  CommandDoc d;
  Context &ctx = *d.ctx;
  const BlockHandle a = d.object("a", 1), b = d.object("b", 2);
  /* core.object.setParent with parent="" clears the parent. */
  d.select({b});
  d.ok(kSetObjectParentCommand, {{"parent", d.ptr(a)}});
  test_assert(d.objRaw(b).parent.target() == d.idOf(a));
  test_assert(invoke(ctx, "core.object.setParent(parent='')").ok());
  test_assert(d.objRaw(b).parent.target() == BlockId());
  /* core.scene.duplicate with scene="" copies the active scene. */
  Result<PropertyBag> copy = invoke(ctx, "core.scene.duplicate(scene='')");
  test_assert(copy.ok());
  const BlockHandle copied = d.blockOut(*copy, "scene");
  test_assert(copied && copied != d.scene && Scene::of(*d.lib, copied) &&
              Scene::of(*d.lib, copied)->objects(*d.lib).size() == 2);
  /* core.scene.setActive without an object clears the active one. */
  d.ok(kSetSceneActiveCommand, {{"object", d.ptr(a)}});
  test_assert(d.sc().activeCell().target == d.idOf(a));
  d.ok(kSetSceneActiveCommand);
  test_assert(d.sc().activeCell().target == BlockId());
  /* core.scene.select by mode, without an object. */
  d.ok(kSelectSceneCommand, {{"mode", PropValue::ofString("ALL")}});
  test_assert(d.sc().selection().size() == 2);
  /* core.block.duplicate and core.block.delete by `blocks`, without `block`. */
  const BlockId ids[1] = {d.idOf(a)};
  const PropValue blocks = PropValue::ofString(formatBlockIds(d.rt, ids).c_str());
  PropertyBag dup = d.ok(kDuplicateBlockCommand, {{"blocks", blocks}});
  const BlockHandle twin = d.blockOut(dup, "block");
  test_assert(twin && twin != a);
  const BlockId twinIds[1] = {d.idOf(twin)};
  d.ok(kDeleteBlockCommand,
       {{"blocks", PropValue::ofString(formatBlockIds(d.rt, twinIds).c_str())}});
  test_assert(!d.lib->get(twin) || d.lib->get(twin)->state() != BlockState::Live);
  /* core.object.new without a parent or data. */
  test_assert(d.blockOut(d.ok(kNewObjectCommand), "object"));
  /* A required one refuses "" before the run starts: core.block.rename's block. */
  test_assert(invoke(ctx, "core.block.rename(block='' name='x')").status().code() ==
              StatusCode::InvalidArgument);
  test_assert(!d.rt.hasStickyError());
}

int main()
{
  test_subtype_through_run();
  test_newly_optional();
  return test_end();
}
