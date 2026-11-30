/* The UberTopo spike links (P6b step 6): a Complex<double> made with UberTopo's builder,
 * one Editor transaction, and a coredcc Runtime, in one binary. */
#include "adapter.h"

#include "coredcc/scene/commands.h"

#include "ubertopo/topo/builder.h"
#include "ubertopo/topo/io.h"

#include "litestl/tests/test_util.h"

test_init;

using namespace ubertopo_spike;

/* Scoped, so that everything is freed before test_end's leak check. */
static void test_link()
{
  ut::Builder<double> b;
  b.vertex(ubertopo::ident::PersistentId{1, 7}, ubertopo::geom::Point<double>(0, 0, 0));
  b.vertex(ubertopo::ident::PersistentId{2, 7}, ubertopo::geom::Point<double>(1, 0, 0));
  ut::Complex<double> k;
  ut::BuildReport report;
  test_assert(b.build(k, report));
  const ubertopo::ident::PersistentId before = ut::content_hash(k);

  ut::Journal<double> j;
  ut::Editor<double> ed(k, &j);
  test_assert(ed.begin("link") == ut::EditCode::Ok);
  ut::VertRef v;
  test_assert(ed.make_vertex(ubertopo::geom::Point<double>(0, 1, 0), ubertopo::ident::PersistentId{3, 7},
                             &v) == ut::EditCode::Ok);
  test_assert(ed.commit() == ut::EditCode::Ok && j.undo_count() == 1);
  test_assert(j.txn(0).label == "link");
  test_assert(!(ut::content_hash(k) == before));
  test_assert(ed.undo() == ut::EditCode::Ok && ut::content_hash(k) == before);

  Runtime rt;
  test_assert(registerSceneCommands(rt).ok());
  test_assert(registerUberTopo(rt).ok());
  test_assert(rt.validateAll().ok());
}

int main()
{
  test_link();
  return test_end();
}
