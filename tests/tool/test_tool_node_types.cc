/* A tool and a layout that use a node type's params, while the type is replaced and
 * removed: paths are found again each time, so nothing old is used. */
#include "../graph/replace_types_fixture.h"

#include "coredcc/layout/validate.h"
#include "coredcc/layout/xml.h"
#include "coredcc/tool/manager.h"
#include "coredcc/tool/tool.h"

#include "litestl/math/transform.h"

#include <string>

using namespace fixture;

test_init;

namespace {

std::string g_path;
Status g_written;

/* Sets a param to x with every move, as one gesture. */
struct ParamTool {
  Status activate(Context &, ToolManager &)
  {
    return Status();
  }
  EventResult onEvent(Context &ctx, ToolManager &, const ViewMath &, const InputEvent &e)
  {
    if (e.type != EventType::PointerMove) {
      return EventResult::Unhandled;
    }
    g_written = setValueUndo(ctx, g_path, PropValue::ofFloat(e.x), 77);
    return EventResult::Handled;
  }
  static lbt::Struct<ParamTool> *defineBindings()
  {
    auto *st = new lbt::Struct<ParamTool>("test::ParamTool", sizeof(ParamTool));
    BIND_STRUCT_METHOD(st, activate, MARGS("ctx", "tm"));
    BIND_STRUCT_METHOD(st, onEvent, MARGS("ctx", "tm", "view", "e"));
    return st;
  }
};

void testTool()
{
  MatDoc d;
  d.makeNodes();
  ToolManager tm(d.rt);
  d.ctx.setTools(&tm);
  test_assert(addNativeTool<ParamTool>(d.rt, ToolDef("test.tool.param")).ok());
  test_assert(tm.setActive(d.ctx, "test.tool.param").ok());
  View view;
  view.viewport[2] = 800;
  view.viewport[3] = 600;
  view.view =
      litestl::math::lookAt(double3(6, -8, 5), double3(0, 0, 0), double3(0, 0, 1));
  view.proj = litestl::math::perspective(0.8, 800.0 / 600.0, 0.1, 1000.0);
  const auto move = [&](double x) {
    InputEvent e;
    e.type = EventType::PointerMove;
    e.x = x;
    const Result<EventResult> r = tm.dispatch(d.ctx, view, e);
    if (!r.ok()) {
      printf("dispatch: %s\n", r.status().toString().c_str());
    }
    test_assert(r.ok());
  };
  g_path = d.path("params.size[0]");
  move(10);
  test_assert(g_written.ok() && d.is(d.path("params.size"), PropValue::ofVec3(10, 0, 0)));
  d.replaceBrick(brickV2());
  move(20);
  test_assert(g_written.ok() && d.history.size() == 1);
  test_assert(d.is(d.path("params.size"), PropValue::ofVec3(20, 0, 0)));
  d.removeBrick();
  move(30);
  test_assert(!g_written.ok() && d.history.size() == 1); /* no such path now */
  test_assert(d.types().add(brickV1()).ok());
  move(40);
  test_assert(g_written.ok() && d.history.size() == 1);
  test_assert(d.undo().ok());
  test_assert(d.is(d.path("params.size"), PropValue::ofVec3(0, 0, 0)));
  tm.shutdown(d.ctx);
  d.ctx.setTools(nullptr);
}

void testLayout()
{
  MatDoc d;
  const Result<Layout> l = parseLayout(
      "<layout><prop path='params.count'/><prop path='params.mode'/></layout>");
  test_assert(l.ok());
  const StructId node = StructId::of(std::string(kGraphNodeStruct) + ":" + kMat);
  const auto issues = [&]() { return int(validateLayout(d.rt, node, *l).size()); };
  test_assert(issues() == 0);
  d.replaceBrick(brickV2()); /* without `count` */
  test_assert(issues() == 1);
  d.removeBrick();
  test_assert(issues() > 0);
  test_assert(d.types().add(brickV1()).ok() && issues() == 0);
}

} // namespace

int main()
{
  testTool();
  testLayout();
  return test_end();
}
