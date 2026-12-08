/* A script's reads and writes of the pointers a block keeps inside a list (A2 stage P1b).
 */
#include "../command/kept_fixture.h"

#include "coredcc/bind/facades.h"

test_init;

namespace sc = coredcc::script;

static void test_script_writes()
{
  PaletteWorld f;
  Context &ctx = f.ctx;
  /* A script sets the whole list, undoably, and reads the live view. */
  test_assert(sc::setValue(ctx, "materials", listOf({f.to(f.a), f.to(f.b)})).ok());
  test_assert(f.s.history.size() == 1 &&
              f.is(sc::getValue(ctx, "materials").value, {f.a, f.b}));
  test_assert(f.lib.markDeleted(f.b).ok());
  test_assert(f.is(sc::getValue(ctx, "materials").value, {f.a, {}}));
  /* A changed copy of what it read drops the link it couldn't see, and undo brings the
   * link back. */
  test_assert(sc::setValue(ctx, "materials", listOf({f.to(f.a), PropValue(), f.to(f.c)})).ok());
  test_assert(f.is(f.stored("materials"), {f.a, {}, f.c}));
  test_assert(sc::undo(ctx).ok() && f.is(f.stored("materials"), {f.a, f.b}));

  /* The write that no record owns is refused: what it put back could have lost links. */
  Status s = sc::writeValue(ctx, "materials", listOf({f.to(f.a)}));
  test_assert(s.code() == StatusCode::Unsupported && hasMsg(s, "keeps pointers"));
  test_assert(sc::writeValue(ctx, "materials[0]", f.to(f.c)).code() ==
              StatusCode::Unsupported);
  test_assert(f.is(f.stored("materials"), {f.a, f.b}));
  /* A member that keeps none is written as ever, and a path that isn't there says so. */
  test_assert(sc::writeValue(f.s.ctx, "tool.strength", sc::makeFloat(0.25)).ok());
  test_assert(sc::writeValue(ctx, "nope", sc::makeFloat(1)).code() == StatusCode::NotFound);
}

int main()
{
  test_script_writes();
  return test_end();
}
