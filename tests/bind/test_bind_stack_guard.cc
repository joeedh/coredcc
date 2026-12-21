/* The stack guard on calls into scripts (docs/plans/2026-12-20-script-call-stack-guard.md,
 * section 5), driven with a fake host and a floor set through litestl: no JS stack is
 * needed. The test's own frame address is the reference, and the stack grows down, so a
 * floor `n` bytes below it leaves `n` bytes. */
#include "script_fixture.h"

#include "coredcc/bind/foreign_object.h"
#include "coredcc/bind/stack_guard.h"
#include "coredcc/tool/stroke.h"
#include "coredcc/tool/tool.h"

#include "litestl/binding/foreign.h"

#include <cstdint>
#include <cstring>

test_init;

using sc::ForeignBindings;
namespace lf = litestl::binding::foreign;

#if defined(_MSC_VER)
#define NOINLINE __declspec(noinline)
#else
#define NOINLINE __attribute__((noinline))
#endif

constexpr uintptr_t KB = 1024;
constexpr intptr_t kNoFloor = INTPTR_MIN;

static const void *below(const void *here, intptr_t bytes)
{
  return reinterpret_cast<const void *>(reinterpret_cast<intptr_t>(here) - bytes);
}

/* Restores "no floor" however a test ends. */
struct FloorScope {
  ~FloorScope()
  {
    lf::setStackFloor(nullptr);
  }
};

/* One slot of a command instance, called through ForeignBindings::call. */
struct SlotCall {
  Setup &s;
  lf::Handle h;
  /* The floor is set `room` bytes below this frame, which is a few hundred bytes above
   * ForeignBindings::call's: a negative `room` puts it above, so below the floor. */
  Status call(const char *name, void *ret, intptr_t room)
  {
    lf::setStackFloor(room == kNoFloor ? nullptr : below(LSTL_FRAME_ADDRESS(), room));
    const lbt::_StructBase *iface = coredcc::detail::ifaceDesc<coredcc::Command>();
    const lbt::Method *m = iface->findMethod(name);
    test_assert(m);
    Context *ctx = &s.ctx;
    void *args[2] = {&ctx, nullptr};
    return s.w.rt.ext<ForeignBindings>().call(h, iface, m, args, ret);
  }
  Status canRun(intptr_t room)
  {
    alignas(Status) unsigned char buf[sizeof(Status)];
    Status st = call("canRun", buf, room);
    if (!st.ok()) {
      return st;
    }
    Status *out = reinterpret_cast<Status *>(buf);
    Status result = std::move(*out);
    out->~Status();
    return result;
  }
};

static void test_reserve_and_floor()
{
  Setup s;
  Host host;
  Script k;
  const lf::Handle h = host.add(commandObj(&k));
  SlotCall slot{s, h};
  FloorScope scope;
  const intptr_t reserve = intptr_t(sc::kScriptStackReserve);

  /* No floor: called as before. */
  int calls = host.calls;
  test_assert(slot.canRun(kNoFloor).ok() && host.calls == calls + 1);

  /* At or above the reserve: called. */
  for (intptr_t room : {intptr_t(200 * KB), reserve + intptr_t(8 * KB)}) {
    calls = host.calls;
    test_assert(slot.canRun(room).ok() && host.calls == calls + 1);
  }

  /* Inside the reserve, still above the floor: an ordinary slot is refused, without a
   * call; a cleanup slot is called. */
  const intptr_t inside = reserve - intptr_t(8 * KB);
  calls = host.calls;
  Status refused = slot.canRun(inside);
  test_assert(refused.code() == StatusCode::OutOfRange);
  test_assert(strstr(refused.message(), "too little stack left to call into a script"));
  test_assert(host.calls == calls);
  uint64_t size = 99;
  test_assert(slot.call("byteSize", &size, inside).ok() && size == 16);
  test_assert(slot.call("discard", nullptr, inside).ok() && k.discards == 1);
  test_assert(host.calls == calls + 2);

  /* Below the floor: the ordinary slot is refused, and a cleanup slot is skipped with
   * ok and its neutral result: litestl would refuse it, and a command that worked
   * mustn't report failure. */
  const intptr_t under = -intptr_t(KB);
  calls = host.calls;
  test_assert(slot.canRun(under).code() == StatusCode::OutOfRange);
  size = 99;
  test_assert(slot.call("byteSize", &size, under).ok() && size == 0);
  test_assert(slot.call("discard", nullptr, under).ok() && k.discards == 1);
  test_assert(host.calls == calls);
}

/* The decision alone, for every cleanup slot, and the slots that are not. */
static void test_verdicts()
{
  const void *here = LSTL_FRAME_ADDRESS();
  const auto above = [](const void *p, uintptr_t n) { return below(p, -intptr_t(n)); };
  const auto verdict = [&](const lbt::_StructBase *iface, const char *name, const void *floor) {
    const lbt::Method *m = iface->findMethod(name);
    test_assert(m);
    return sc::checkScriptStack(here, floor, iface, m);
  };
  const lbt::_StructBase *cmd = coredcc::detail::ifaceDesc<coredcc::Command>();
  const void *inReserve = below(here, 10 * KB);
  const void *belowFloor = above(here, KB);
  for (const char *name : {"discard", "byteSize"}) {
    test_assert(verdict(cmd, name, inReserve) == sc::StackVerdict::Call);
    test_assert(verdict(cmd, name, belowFloor) == sc::StackVerdict::Skip);
  }
  for (const char *name : {"canRun", "exec", "undo", "redo", "checkUndo", "checkRedo",
                           "putBack", "finishInteractive", "writeInteractive"})
  {
    test_assert(verdict(cmd, name, inReserve) == sc::StackVerdict::Refuse);
    test_assert(verdict(cmd, name, belowFloor) == sc::StackVerdict::Refuse);
    test_assert(verdict(cmd, name, nullptr) == sc::StackVerdict::Call);
  }
  const lbt::_StructBase *tool = coredcc::detail::ifaceDesc<coredcc::Tool>();
  test_assert(verdict(tool, "deactivate", belowFloor) == sc::StackVerdict::Skip);
  test_assert(verdict(tool, "activate", inReserve) == sc::StackVerdict::Refuse);
  test_assert(verdict(tool, "onEvent", inReserve) == sc::StackVerdict::Refuse);
  const lbt::_StructBase *modal = coredcc::detail::ifaceDesc<coredcc::Modal>();
  test_assert(verdict(modal, "end", belowFloor) == sc::StackVerdict::Skip);
  test_assert(verdict(modal, "onEvent", inReserve) == sc::StackVerdict::Refuse);
  const lbt::_StructBase *brush = coredcc::detail::ifaceDesc<coredcc::StrokeBrush>();
  test_assert(verdict(brush, "byteSize", belowFloor) == sc::StackVerdict::Skip);
  test_assert(verdict(brush, "apply", inReserve) == sc::StackVerdict::Refuse);
  const lbt::_StructBase *object = coredcc::detail::ifaceDesc<coredcc::ObjectModel>();
  test_assert(verdict(object, "release", belowFloor) == sc::StackVerdict::Skip);
  test_assert(verdict(object, "read", inReserve) == sc::StackVerdict::Refuse);
}

/* Not inlined: the floor is set from this function's frame, and what it runs is below. */
NOINLINE static Status invokeLow(Setup &s, intptr_t room)
{
  lf::setStackFloor(below(LSTL_FRAME_ADDRESS(), room));
  return sc::invoke(s.ctx, "js.add()").status;
}

/* A script command that is made while the stack is low is refused, with nothing changed. */
static void test_command_refused_when_low()
{
  Setup s;
  Host host;
  Script k;
  FloorScope scope;
  test_assert(registerScript(s, host, &k, "js.add", kCore).ok());
  Status r = invokeLow(s, 30 * KB);
  test_assert(r.code() == StatusCode::OutOfRange);
  test_assert(strstr(r.message(), "too little stack left"));
  test_assert(k.makes == 0 && s.history.size() == 0 && s.history.validate().ok());
  lf::setStackFloor(nullptr);
  test_assert(sc::invoke(s.ctx, "js.add()").status.ok() && k.makes == 1);
}

NOINLINE static bool runAddLow(Setup &s, intptr_t room)
{
  lf::setStackFloor(below(LSTL_FRAME_ADDRESS(), room));
  return s.runAdd(1).ok();
}

/* Plan 5.2: a native command that works, run with little stack left, drops a script
 * command's undone record from the history. Its discard is called, and the run is ok. */
static void test_discard_at_low_stack()
{
  Setup s;
  Host host;
  Script k;
  FloorScope scope;
  test_assert(registerScript(s, host, &k, "js.add", kCore).ok());
  test_assert(sc::invoke(s.ctx, "js.add()").status.ok());
  test_assert(sc::undo(s.ctx).ok());
  const int64_t before = count(s.ctx);
  test_assert(runAddLow(s, 40 * KB));
  lf::setStackFloor(nullptr);
  test_assert(count(s.ctx) == before + 1);
  test_assert(k.discards == 1);
  test_assert(!s.w.rt.hasStickyError());
  test_assert(s.history.validate().ok());
}

int main()
{
  test_reserve_and_floor();
  test_verdicts();
  test_command_refused_when_low();
  test_discard_at_low_stack();
  return test_end();
}
