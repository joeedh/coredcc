/* A driver graph with a color into a float: the luminance weights reach what it drives,
 * the first time and after they change. */
#include "drive_doc.h"

#include <cmath>

test_init;

using namespace drive_test;

namespace {

bool near(DriveDoc &d, BlockHandle h, double x)
{
  const double3 p = solve::translationOf(d.result(h).state.world);
  if (std::fabs(p[0] - x) < 1e-12 && p[1] == 0 && p[2] == 0) {
    return true;
  }
  fprintf(stderr, "at %g %g %g, not %g 0 0\n", p[0], p[1], p[2], x);
  return false;
}

void testWeights()
{
  DriveDoc d;
  const BlockHandle a = d.object("a");
  const BlockHandle g = d.graph("g");
  const NodeId c = d.node(g, "value.color");
  must(d.def(g).setParam(c, "value", PropValue::ofVec3(4, 2, 8)));
  const NodeId comb = d.node(g, "vec.combine");
  d.link(g, c, "value", comb, "x"); /* a color into a float */
  d.link(g, comb, "vector", d.driver(g, "vec3", a, "location"), "value");
  d.evaluate();
  test_assert(near(d, a, 0.2126 * 4 + 0.7152 * 2 + 0.0722 * 8));

  SocketTypeRegistry &types = d.rt.ext<SocketTypeRegistry>();
  must(types.setLuminanceWeights(0.25, 0.5, 0.25));
  d.evaluate();
  test_assert(near(d, a, 4));
  must(types.setLuminanceWeights(0, 0, 1));
  d.evaluate();
  test_assert(near(d, a, 8));
  must(d.def(g).setParam(c, "value", PropValue::ofVec3(3, 2, 6)));
  d.evaluate();
  test_assert(near(d, a, 6));
  test_assert(d.rt.validateAll().ok());
}

} // namespace

int main()
{
  testWeights();
  return test_end();
}
