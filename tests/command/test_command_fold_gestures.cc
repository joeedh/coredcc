/* Records of different run gestures never fold, also for a command that folds by an
 * input of its own: core.object.applyDelta and its `gesture`; and rerunHead refuses a
 * folded record (docs/plans/2026-12-17-script-command-folding.md §3.1, §3.6). */
#include "../scene/command_doc.h"

#include "coredcc/command/set_property.h"

using namespace scene_test;

test_init;

namespace {

/* One object, `a` at x = 1, selected. */
struct Nudges : CommandDoc {
  BlockHandle a;
  Nudges()
  {
    a = object("a", 1);
    select({a});
    history->clear();
  }
  /* applyDelta by `x`, with `input` for its own `gesture` input, under the run's
   * gesture `run` (0 for none). */
  Status nudge(int64_t input, uint64_t run, double x)
  {
    const CommandDef *def = rt.ext<CommandRegistry>().find(kApplyObjectDeltaCommand);
    PropertyBag in = def->newInputs();
    must(in.set("vector", PropValue::ofVec3(x, 0, 0)));
    must(in.set("gesture", PropValue::ofInt(input)));
    return ex->runUndoable(*ctx, *def, Owned<Command>(), run, std::move(in)).status();
  }
  double x()
  {
    return obj(a).channels.get(0);
  }
};

void testRunGestures()
{
  Nudges d;
  const int64_t g = int64_t(beginGesture(d.rt));
  const uint64_t r1 = beginGesture(d.rt), r2 = beginGesture(d.rt);
  /* The same input and run gesture: one step. */
  must(d.nudge(g, r1, 1));
  must(d.nudge(g, r1, 1));
  test_assert(d.history->size() == 1 && d.x() == 3);
  /* Another run gesture is another step, which cancelGesture takes back alone. */
  must(d.nudge(g, r2, 1));
  test_assert(d.history->size() == 2 && d.x() == 4);
  must(cancelGesture(*d.ctx, r2));
  test_assert(d.history->size() == 1 && d.x() == 3);
  must(cancelGesture(*d.ctx, r1));
  test_assert(d.history->size() == 0 && d.x() == 1);
  /* None and none fold, by the input alone; none, then one, don't. */
  must(d.nudge(g, 0, 1));
  must(d.nudge(g, 0, 1));
  test_assert(d.history->size() == 1 && d.x() == 3);
  must(d.nudge(g, r1, 1));
  test_assert(d.history->size() == 2 && d.x() == 4);
  must(cancelGesture(*d.ctx, r1));
  test_assert(d.history->size() == 1 && d.x() == 3);
  must(d.history->validate());
}

/* A refused rerunHead leaves the folded step as it was, and the gesture folds on. */
void testFoldedRerun()
{
  Nudges d;
  const int64_t g = int64_t(beginGesture(d.rt));
  for (int i = 0; i < 3; i++) {
    must(d.nudge(g, 0, 1));
  }
  test_assert(d.history->size() == 1 && d.x() == 4 && d.history->head()->folded());
  const HistoryState before = d.history->state();
  const Status s = d.ex->rerunHead(*d.ctx, PropertyBag(d.history->head()->inputs()));
  test_assert(isError(s, StatusCode::FailedPrecondition, "folded"));
  const HistoryState after = d.history->state();
  test_assert(after.serial == before.serial && after.undoId == before.undoId &&
              d.history->size() == 1 && d.x() == 4);
  must(d.nudge(g, 0, 1));
  test_assert(d.history->size() == 1 && d.x() == 5);
  d.undo();
  test_assert(d.x() == 1);
}

/* A failed rerunHead of an unfolded run that had a gesture puts the run back, with its
 * gesture: cancelGesture still takes it back. */
void testRerunFallback()
{
  Nudges d;
  const uint64_t r = beginGesture(d.rt);
  must(d.nudge(0, r, 1));
  test_assert(d.history->size() == 1 && !d.history->head()->folded());
  PropertyBag in(d.history->head()->inputs());
  must(in.set("objects", d.refsTo(Vector<BlockHandle>())));
  test_assert(!d.ex->rerunHead(*d.ctx, std::move(in)).ok());
  test_assert(d.history->size() == 1 && d.x() == 2 && d.history->head()->gesture() == r);
  must(cancelGesture(*d.ctx, r));
  test_assert(d.history->size() == 0 && d.x() == 1);
}

} // namespace

int main()
{
  testRunGestures();
  testFoldedRerun();
  testRerunFallback();
  return test_end();
}
