/* script::hostGate (docs/plans/2026-12-22-script-ubertopo-geometry.md, §4.1): a host's own
 * facades refused inside a script's model slots however many frames lie between, and a
 * write refused under a command's undo or redo. The frames are pushed through
 * ForeignBindings::call with a fake host whose every slot calls the next in a chain, so no
 * real tool or command is needed. */
#include "script_fixture.h"

#include "coredcc/bind/foreign_object.h"
#include "coredcc/graph/node_type.h"
#include "coredcc/scene/transform.h"
#include "coredcc/tool/stroke.h"
#include "coredcc/tool/tool.h"

#include <cstring>
#include <string>
#include <vector>

test_init;

using sc::ForeignBindings;
using sc::HostGate;
namespace lf = litestl::binding::foreign;

namespace {

/* One frame of a chain: an interface and one of its slots. */
struct Slot {
  const lbt::_StructBase *iface;
  const char *method;
};

template <class I> Slot slot(const char *method)
{
  return Slot{coredcc::detail::ifaceDesc<I>(), method};
}

/* Calls `chain[0]`, whose body calls `chain[1]`, and so on; the innermost runs the gate. */
struct Chain {
  Setup s;
  Host host;
  std::vector<Slot> chain;
  size_t at = 0;
  Status gate;
  lf::Handle h = 0;

  void next()
  {
    const Slot sl = chain[at++];
    const lbt::Method *m = sl.iface->findMethod(sl.method);
    test_assert(m);
    alignas(16) unsigned char ret[256];
    void *args[8] = {};
    const Status st = s.w.rt.ext<ForeignBindings>().call(h, sl.iface, m, args, ret);
    test_assert(st.ok());
  }
};

} // namespace

static Status gateUnder(std::vector<Slot> frames, HostGate kind)
{
  Chain c;
  c.chain = frames;
  /* Every slot calls next(); the innermost one, with nothing after it, runs the gate. */
  Obj o;
  const char *names[] = {"read", "geometryFill", "geometryVersion", "localBounds", "evaluate",
                         "onEvent", "activate", "drawOverlay", "beginDrag", "exec", "undo",
                         "redo", "canRun", "apply"};
  for (const char *n : names) {
    o.methods[n] = [&c, kind](void **, void *, string *) {
      if (c.at == c.chain.size()) {
        c.gate = sc::hostGate(c.s.ctx, "host.render", kind);
      } else {
        c.next();
      }
      return true;
    };
  }
  c.h = c.host.add(std::move(o));
  if (frames.empty()) {
    return sc::hostGate(c.s.ctx, "host.render", kind);
  }
  c.next();
  return c.gate;
}

static bool busyNaming(const Status &s, const char *frame)
{
  const bool good = s.code() == StatusCode::Busy && strstr(s.message(), frame) &&
                    strstr(s.message(), "host.render");
  if (!good) {
    fprintf(stderr, "expected Busy naming %s, got: %s\n", frame, s.toString().c_str());
  }
  return good;
}

static void test_outside_slots()
{
  test_assert(gateUnder({}, HostGate::Read).ok());
  test_assert(gateUnder({}, HostGate::Write).ok());
}

static void test_model_slots()
{
  const Slot models[] = {slot<ObjectModel>("read"),
                         slot<ObjectModel>("geometryFill"),
                         slot<ObjectModel>("geometryVersion"),
                         slot<ObjectModel>("localBounds"),
                         slot<TransformModel>("evaluate"),
                         slot<GraphKernel>("evaluate")};
  for (const Slot &m : models) {
    const std::string name = std::string(m.iface->name.c_str()) + "." + m.method;
    for (HostGate kind : {HostGate::Read, HostGate::Write}) {
      /* Directly, and with a tool's event slot or a command's exec between. */
      test_assert(busyNaming(gateUnder({m}, kind), name.c_str()));
      test_assert(busyNaming(gateUnder({m, slot<coredcc::Tool>("onEvent")}, kind), name.c_str()));
      test_assert(
          busyNaming(gateUnder({slot<Command>("exec"), m, slot<Command>("exec")}, kind),
                     name.c_str()));
    }
  }
}

static void test_reads()
{
  test_assert(gateUnder({slot<Command>("exec")}, HostGate::Read).ok());
  test_assert(gateUnder({slot<Command>("canRun")}, HostGate::Read).ok());
  test_assert(gateUnder({slot<coredcc::Tool>("onEvent")}, HostGate::Read).ok());
  test_assert(gateUnder({slot<coredcc::Tool>("drawOverlay")}, HostGate::Read).ok());
  test_assert(gateUnder({slot<StrokeBrush>("apply")}, HostGate::Read).ok());
}

static void test_writes()
{
  test_assert(gateUnder({slot<Command>("exec")}, HostGate::Write).ok());
  test_assert(gateUnder({slot<coredcc::Tool>("onEvent")}, HostGate::Write).ok());
  test_assert(gateUnder({slot<coredcc::Tool>("activate")}, HostGate::Write).ok());
  test_assert(gateUnder({slot<Gizmo>("beginDrag")}, HostGate::Write).ok());
  test_assert(gateUnder({slot<coredcc::Tool>("onEvent"), slot<Command>("exec")}, HostGate::Write).ok());
  /* The innermost frame decides when nothing below refuses. */
  test_assert(busyNaming(gateUnder({slot<coredcc::Tool>("drawOverlay")}, HostGate::Write),
                         "coredcc::Tool.drawOverlay"));
  test_assert(busyNaming(gateUnder({slot<Command>("canRun")}, HostGate::Write),
                         "coredcc::Command.canRun"));
  /* Under undo or redo, however many frames lie between. */
  for (const char *m : {"undo", "redo"}) {
    const std::string name = std::string("coredcc::Command.") + m;
    test_assert(busyNaming(gateUnder({slot<Command>(m)}, HostGate::Write), name.c_str()));
    test_assert(busyNaming(
        gateUnder({slot<Command>(m), slot<coredcc::Tool>("onEvent"), slot<Command>("exec")},
                  HostGate::Write),
        name.c_str()));
    test_assert(
        gateUnder({slot<Command>(m), slot<coredcc::Tool>("onEvent")}, HostGate::Read).ok());
  }
  test_assert(busyNaming(
      gateUnder({slot<StrokeBrush>("apply"), slot<coredcc::Tool>("onEvent")}, HostGate::Write),
      "coredcc::StrokeBrush.apply"));
  /* The outermost frame that refuses is the one named. */
  test_assert(busyNaming(gateUnder({slot<Command>("undo"), slot<ObjectModel>("read")},
                                   HostGate::Write),
                         "coredcc::Command.undo"));
}

int main()
{
  test_outside_slots();
  test_model_slots();
  test_reads();
  test_writes();
  return test_end();
}
