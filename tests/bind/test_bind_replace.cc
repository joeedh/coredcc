/* Script commands removed and registered again, while the history has steps of them. */
#include "script_fixture.h"

test_init;

static void test_script_id_again()
{
  Host host;
  Script first, second;
  {
    Setup s;
    CommandRegistry &reg = s.w.rt.ext<CommandRegistry>();
    test_assert(registerScript(s, host, &first, "js.add", kCore).ok());
    test_assert(sc::invoke(s.ctx, "js.add(amount=2)").status.ok() && s.w.tool.count == 6);
    const CommandDef *old = reg.find("js.add");
    test_assert(reg.remove("js.add").ok());
    test_assert(sc::invoke(s.ctx, "js.add()").status.code() == StatusCode::NotFound);

    test_assert(registerScript(s, host, &second, "js.add", kCore).ok());
    const CommandDef *now = reg.find("js.add");
    test_assert(now->generation() == 2 && now->implType() == TypeId::of("js.add#impl@2"));
    /* The input's last value came through the removal. */
    test_assert(sc::invoke(s.ctx, "js.add()").status.ok() && s.w.tool.count == 8);
    test_assert(first.execs == 1 && second.execs == 1);

    /* Each step by the class that made it; without a redo slot, its exec runs again. */
    test_assert(&s.history.at(0).def() == old && &s.history.at(1).def() == now);
    test_assert(s.ex.undo(s.ctx).ok() && s.ex.undo(s.ctx).ok());
    test_assert(s.w.tool.count == 4 && first.undos == 1 && second.undos == 1);
    test_assert(s.ex.redo(s.ctx).ok() && first.execs == 2 && second.execs == 1);
    test_assert(s.ex.redo(s.ctx).ok() && second.execs == 2 && s.w.tool.count == 8);
    test_assert(first.makes == 1 && second.makes == 1);
    test_assert(s.w.rt.validateAll().ok() && !s.w.rt.hasStickyError());
  }
  test_assert(host.allReleasedOnce());
}

/* A script can't take a registered id, so a script command isn't replaced by accident. */
static void test_script_id_taken()
{
  Host host;
  Script k;
  {
    Setup s;
    fakehost::lf::Handle f = 0;
    test_assert(registerScript(s, host, &k, "js.add", kCore).ok());
    test_assert(registerScript(s, host, &k, "js.add", kCore, 0, &f).code() ==
                    StatusCode::AlreadyExists &&
                host.releasesOf(f) == 1);
  }
  test_assert(host.allReleasedOnce());
}

int main()
{
  test_script_id_again();
  test_script_id_taken();
  return test_end();
}
