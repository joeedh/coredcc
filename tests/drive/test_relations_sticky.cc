/* A provider's forEachRef fails while an earlier sticky error is still pending: the
 * enumeration must still report the failure, so the relations index keeps the block
 * dirty with its old counts instead of recording the cells it got before the failure
 * (docs/debugging.md, "The relations index forgets a block's references after a
 * provider failed twice"). */
#include "items_doc.h"

#include <cstdio>
#include <string>

using namespace relations_test;

test_init;

namespace {

/* Appends a Strong cell to `to`, unreported: the caller marks the owner dirty. */
void addUnreported(World &w, BlockHandle owner, BlockHandle to)
{
  RefCell cell(RefKind::Strong);
  must(w.lib->initRef(cell, w.lib->get(to)->id()));
  w.cellsOf(owner).cells.push_back(cell);
}

bool sameText(const char *got, const char *want)
{
  if (std::string(got) == want) {
    return true;
  }
  fprintf(stderr, "got '%s', want '%s'\n", got, want);
  return false;
}

/* A rescan behind a pending sticky error. */
void testRescanBehindPendingError()
{
  World w;
  Library &lib = *w.lib;
  const BlockHandle x = w.item("x"), u = w.item("u");
  w.addCell(u, w.cellsOf(u).cells, RefKind::Weak, lib.get(x)->id());
  test_assert(lib.auditRelations().ok());

  addUnreported(w, u, x);
  lib.noteRefsChanged(u);
  w.rt.setStickyError(Status::error(StatusCode::Internal, "earlier"));
  w.hooks.failing = "u";
  w.hooks.failures = 1;
  const uint64_t rescans = lib.relationsStats().rescans;
  const Vector<RefUse> uses = lib.usesOf(x);
  test_assert(w.hooks.failures == 0);
  test_assert(lib.relationsStats().rescans == rescans);
  /* The old counts: the Strong cell isn't in them. */
  test_assert(uses.size() == 1 && uses[0].user == u && uses[0].counts.weak == 1 &&
              uses[0].counts.strong == 0);
  /* The first error stays sticky. */
  test_assert(sameText(w.rt.takeStickyError().message(), "earlier"));
  test_assert(!w.rt.hasStickyError());

  /* The next settle rescans u. */
  test_assert(lib.usersOf(x).size() == 1 && lib.usersOf(x)[0] == u);
  const Vector<RefUse> now = lib.usesOf(x);
  test_assert(now.size() == 1 && now[0].counts.weak == 1 && now[0].counts.strong == 1);
  test_assert(lib.relationsStats().rescans == rescans + 1);
  test_assert(lib.auditRelations().ok());
}

/* The enumeration's own Status names the provider's error, and an enumeration that
 * succeeds behind a pending error leaves it alone. */
void testEnumerationStatus()
{
  World w;
  Library &lib = *w.lib;
  const BlockHandle x = w.item("x"), u = w.item("u");
  w.addCell(u, w.cellsOf(u).cells, RefKind::Weak, lib.get(x)->id());
  w.rt.setStickyError(Status::error(StatusCode::Internal, "earlier"));
  int cells = 0;
  test_assert(lib.forEachRef(u, [&](RefCell &) { cells++; }).ok());
  test_assert(cells == 1);
  test_assert(sameText(w.rt.takeStickyError().message(), "earlier"));

  w.hooks.failing = "u";
  w.hooks.failures = 1;
  const Status s = lib.forEachRef(u, [](RefCell &) {});
  test_assert(
      sameText(s.message(), "forEachRef: a provider of 'u' failed: forEachRef threw"));
  test_assert(sameText(w.rt.takeStickyError().message(), "forEachRef threw"));
}

/* destroyFromHistory settles once to find Strong users and again before its sweep, and
 * takes the sticky error only at its end. u's rescan fails in both. */
void testDestroyFromHistorySettlesTwice()
{
  World w;
  Library &lib = *w.lib;
  const BlockHandle x = w.item("x"), t = w.item("t"), u = w.item("u");
  w.addCell(u, w.cellsOf(u).cells, RefKind::Weak, lib.get(t)->id());
  must(lib.markDeleted(x));
  test_assert(lib.auditRelations().ok());

  addUnreported(w, u, t);
  lib.noteRefsChanged(u);
  w.hooks.failing = "u";
  w.hooks.failures = 100;
  w.hooks.enumerations = 0;
  const uint64_t rescans = lib.relationsStats().rescans;
  const Status s = lib.destroyFromHistory(x);
  const int failed = 100 - w.hooks.failures;
  w.hooks.failures = 0;
  test_assert(sameText(s.message(), "forEachRef threw"));
  test_assert(!w.rt.hasStickyError());
  test_assert(!lib.get(x));
  test_assert(failed >= 2); /* both settles enumerated u */
  test_assert(lib.relationsStats().rescans == rescans);

  const Vector<RefUse> uses = lib.usesOf(t);
  test_assert(uses.size() == 1 && uses[0].user == u && uses[0].counts.weak == 1 &&
              uses[0].counts.strong == 1);
  test_assert(lib.relationsStats().rescans == rescans + 1);
  test_assert(lib.auditRelations().ok());
}

} // namespace

int main()
{
  testRescanBehindPendingError();
  testEnumerationStatus();
  testDestroyFromHistorySettlesTwice();
  return test_end();
}
