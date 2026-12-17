/* Records of different run gestures never fold, also for a command that folds by an
 * input of its own: core.object.applyDelta and its `gesture`
 * (docs/plans/2026-12-17-script-command-folding.md §3.1). */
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

} // namespace

int main()
{
  testRunGestures();
  return test_end();
}
