/* RefCells (lib/ref_cells.h, A5 plan stage U3): the cells of the pointers into blocks that
 * one value holds, which BagRefs and custom properties both keep. BagRefs's own behaviour is
 * tested in test_lib_kept_pointers. */
#include "coredcc/lib/ref_cells.h"

#include "io_fixture.h"

test_init;

using namespace coredcc;
using namespace coredcc_test;

namespace {

PropValue listOf(std::initializer_list<PropValue> items)
{
  Vector<PropValue> v;
  for (const PropValue &p : items) {
    v.append(p);
  }
  return PropValue::ofList(std::move(v));
}

} // namespace

/* A cell per pointer into a block, in order; a pointer of a runtime owner has none. */
static void test_assign()
{
  IoWorld w;
  const BlockHandle a = w.doc(1, "A"), b = w.doc(2, "B");
  StableRef runtime;
  runtime.owner = OwnerKey::ofRuntime(TypeId::of("owner:x").value);
  const PropValue v = listOf({pointerTo(w.id(a)), PropValue(), PropValue::ofPointer(runtime),
                              pointerTo(w.id(b)), pointerTo(w.id(a))});
  RefCells cells;
  cells.assign(v, RefKind::Weak);
  test_assert(cells.size() == 3);
  test_assert(cells.cells()[0].target == w.id(a) && cells.cells()[1].target == w.id(b) &&
              cells.cells()[2].target == w.id(a));
  for (const RefCell &c : cells.cells()) {
    test_assert(c.kind == RefKind::Weak);
  }
  test_assert(cells.inStep(v) && cells.value(v) == v);
  /* A value with another count of pointers is out of step, and is all there is. */
  const PropValue fewer = listOf({pointerTo(w.id(a))});
  test_assert(!cells.inStep(fewer) && cells.value(fewer) == fewer);
  cells.clear();
  test_assert(cells.size() == 0 && cells.inStep(PropValue::ofList({})));
  /* A single Pointer value is a value of one pointer. */
  cells.assign(pointerTo(w.id(b)), RefKind::OptStrong);
  test_assert(cells.size() == 1 && cells.cells()[0].target == w.id(b));
}

/* The cells are the truth: the stored view names their blocks, a null cell is absent, and
 * the live view leaves out a block that isn't Live. */
static void test_views()
{
  IoWorld w;
  const BlockHandle a = w.doc(1, "A"), b = w.doc(2, "B"), c = w.doc(3, "C");
  const PropValue v = listOf({pointerTo(w.id(a)), pointerTo(w.id(b))});
  RefCells cells;
  cells.assign(v, RefKind::OptStrong);
  cells.cells()[0].target = w.id(c); /* as a remap writes it */
  cells.cells()[1].target = BlockId(); /* as an unlink does */
  const PropValue stored = cells.value(v);
  test_assert(stored.listSize() == 2 && stored.listItem(0) == pointerTo(w.id(c)) &&
              stored.listItem(1).isUndefined());
  test_assert(cells.value(v) == stored); /* kept */
  cells.cells()[1].target = w.id(b);
  test_assert(cells.value(v).listItem(1) == pointerTo(w.id(b)));
  test_assert(w.lib.markDeleted(c).ok());
  const PropValue live = cells.liveValue(w.lib, v);
  test_assert(live.listItem(0).isUndefined() && live.listItem(1) == pointerTo(w.id(b)));
  test_assert(cells.value(v).listItem(0) == pointerTo(w.id(c))); /* still kept */
  int visited = 0;
  RefVisitor counter([](void *n, RefCell &) { ++*static_cast<int *>(n); }, &visited);
  cells.forEachRef(counter);
  test_assert(visited == 2);
}

int main()
{
  test_assign();
  test_views();
  return test_end();
}
