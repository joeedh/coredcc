/* A script's run takes a pointer to a subtype of an input's target (plan 13 O2, §4.2:
 * coerce with a Runtime), and an input given as unset stays so. */
#include "command_doc.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/bind/run_facades.h"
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

int main()
{
  test_subtype_through_run();
  return test_end();
}
