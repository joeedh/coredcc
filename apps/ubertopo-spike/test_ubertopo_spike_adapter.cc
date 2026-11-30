/*
 * The UberTopo adapter on today's API (P6b step 7). Each test is named for the row of
 * UberTopo's delegated-undo plan §3.6 that it exercises.
 *
 * The oracle (that plan's §5 S3): the complex's state at the last journal clear, and the
 * edits applied to it since, in order. After each step, content_hash of the complex
 * equals a replay of those edits from that state. An outside write or a host commit is
 * an edit too, and the clear it causes moves the oracle's start.
 *
 * Lines starting "REPORT" go into build/ubertopo-spike/report.txt.
 */
#include "adapter.h"
#include "coredcc/api/ref_text.h"

#include "scene/command_doc.h"

#include "ubertopo/topo/io.h"

#include <cstdio>
#include <vector>

using namespace scene_test;
using namespace ubertopo_spike;

test_init;

namespace {

/* One edit of the complex, as the oracle replays it. */
struct Edit {
  enum Kind { NewVertex, Move, Rebuild } kind;
  double x = 0, y = 0, z = 0;
  uint64_t id = 0;
  uint32_t vertex = 0;
};

ut::EditCode apply(ut::Editor<double> &ed, const Edit &e)
{
  switch (e.kind) {
    case Edit::NewVertex:
      return ed.make_vertex(
          ubertopo::geom::Point<double>(e.x, e.y, e.z), ubertopo::ident::PersistentId{e.id, 0x5157});
    case Edit::Move:
      return ed.set_position(ut::VertRef(e.vertex), ubertopo::geom::Point<double>(e.x, e.y, e.z));
    case Edit::Rebuild:
      return ed.rebuild_regions();
  }
  return ut::EditCode::BadArgument;
}

struct Oracle {
  ut::Complex<double> start;
  std::vector<Edit> edits;

  void restart(const ut::Complex<double> &k)
  {
    start = k;
    edits.clear();
  }
  bool agrees(const ut::Complex<double> &k) const
  {
    ut::Complex<double> replay = start;
    ut::Editor<double> ed(replay);
    for (const Edit &e : edits) {
      if (apply(ed, e) != ut::EditCode::Ok) {
        return false;
      }
    }
    return ut::content_hash(replay) == ut::content_hash(k);
  }
};

/* A document with a complex in it, the oracle, and the commands' calls. */
struct Spike : CommandDoc {
  BlockHandle complex;
  Oracle oracle;
  uint64_t ids = 100;

  /* The `objects` input text that names one block. */
  std::string idText(BlockHandle h)
  {
    const BlockId id = lib->get(h)->id();
    return formatBlockIds(rt, {&id, size_t(1)});
  }

  Spike()
  {
    must(registerUberTopo(rt));
    Result<BlockHandle> h = newComplex(*lib, "K");
    must(h.status());
    complex = *h;
    oracle.restart(data().k);
  }
  ComplexData &data()
  {
    return *complexOf(*lib, complex);
  }
  uint32_t vertex(double x, double y = 0, double z = 0)
  {
    const uint64_t id = ++ids;
    PropertyBag out = ok(kVertexNew,
                         {{"complex", ptr(complex)},
                          {"x", PropValue::ofFloat(x)},
                          {"y", PropValue::ofFloat(y)},
                          {"z", PropValue::ofFloat(z)},
                          {"id", PropValue::ofInt(int64_t(id))}});
    oracle.edits.push_back({Edit::NewVertex, x, y, z, id, 0});
    return uint32_t(out.get("vertex")->tryInt().value());
  }
  Status beginMove(uint32_t v)
  {
    const CommandDef *def = rt.ext<CommandRegistry>().find(kVertexMove);
    PropertyBag in = def->newInputs();
    must(in.set("complex", ptr(complex)));
    must(in.set("vertex", PropValue::ofInt(v)));
    return ex->beginInteractive(*ctx, *def, std::move(in));
  }
  /* What the oracle loses to an undo: the last edit, which must be `e`'s kind. */
  void undone()
  {
    oracle.edits.pop_back();
  }
  bool agrees()
  {
    return oracle.agrees(data().k);
  }
};

double xOf(const TransformState &s)
{
  const double *m = s.world;
  return m[12];
}

const Edit &lastOf(const std::vector<Edit> &v)
{
  return v.back();
}

} // namespace

/* §3.6 "coredcc and UberTopo steps interleaved": object moves between complex edits. */
static void test_interleaved_with_objects()
{
  Spike s;
  const BlockHandle o = s.blockOut(s.ok("core.object.new", {{"name", PropValue::ofString("o")}}), "object");
  const std::string objects = s.idText(o);
  const auto nudge = [&] {
    s.ok("core.object.applyDelta",
         {{"objects", PropValue::ofString(objects.c_str())},
          {"vector", PropValue::ofVec3(1, 0, 0)}});
  };
  s.vertex(1);
  nudge();
  s.vertex(2);
  nudge();
  test_assert(s.agrees() && s.data().j.undo_count() == 2);
  std::vector<Edit> redo;
  /* Undo all four, redo two, undo one, redo all. */
  for (int i = 0; i < 4; i++) {
    test_assert(s.ex->undo(*s.ctx).ok());
    if (i % 2 == 1) {
      redo.push_back(lastOf(s.oracle.edits));
      s.undone();
    }
    test_assert(s.agrees());
  }
  test_assert(s.data().j.undo_count() == 0 && xOf(s.stateOf(o)) == 0);
  test_assert(s.ex->redo(*s.ctx).ok() && s.ex->redo(*s.ctx).ok());
  s.oracle.edits.push_back(redo.back());
  redo.pop_back();
  test_assert(s.agrees() && xOf(s.stateOf(o)) == 1);
  test_assert(s.ex->undo(*s.ctx).ok() && s.ex->undo(*s.ctx).ok());
  redo.push_back(lastOf(s.oracle.edits));
  s.undone();
  test_assert(s.agrees());
  while (s.history->canRedo()) {
    test_assert(s.ex->redo(*s.ctx).ok());
  }
  for (auto it = redo.rbegin(); it != redo.rend(); ++it) {
    s.oracle.edits.push_back(*it);
  }
  test_assert(s.agrees() && xOf(s.stateOf(o)) == 2 && s.data().j.undo_count() == 2);
}

/* §3.6 "interactive": a drag committed, one cancelled, one that didn't move. */
static void test_drags()
{
  Spike s;
  const uint32_t v = s.vertex(0);
  ComplexData &d = s.data();

  test_assert(s.beginMove(v).ok() && d.ed.depth() == 1);
  test_assert(updateMove(*s.ex, *s.ctx, 1, 0, 0).ok() && d.ed.depth() == 2);
  test_assert(updateMove(*s.ex, *s.ctx, 2, 0, 0).ok() && d.ed.depth() == 2);
  test_assert(s.ex->commit(*s.ctx).ok() && d.ed.depth() == 0 && d.j.undo_count() == 2);
  s.oracle.edits.push_back({Edit::Move, 2, 0, 0, 0, v});
  test_assert(s.agrees());

  test_assert(s.beginMove(v).ok());
  test_assert(updateMove(*s.ex, *s.ctx, 5, 0, 0).ok());
  test_assert(s.ex->cancel(*s.ctx).ok() && d.ed.depth() == 0 && d.j.undo_count() == 2);
  test_assert(s.agrees() && s.history->size() == 2);

  /* No update: the commit pushes no transaction, and the command has none. */
  test_assert(s.beginMove(v).ok() && s.ex->commit(*s.ctx).ok());
  test_assert(d.ed.depth() == 0 && d.j.undo_count() == 2 && s.history->size() == 3);
  test_assert(s.ex->undo(*s.ctx).ok() && d.j.undo_count() == 2 && s.agrees());
  /* The next undo is the committed drag's. */
  test_assert(s.ex->undo(*s.ctx).ok() && d.j.undo_count() == 1);
  s.undone();
  test_assert(s.agrees());
  test_assert(s.ex->redo(*s.ctx).ok() && s.ex->redo(*s.ctx).ok());
  s.oracle.edits.push_back({Edit::Move, 2, 0, 0, 0, v});
  test_assert(s.agrees() && d.j.undo_count() == 2);
  printf("REPORT drags: committed, cancelled and unmoved; depth 0 after each\n");
}

/* §3.6 "outside write": JournalStale on undo; the history drops the command and after. */
static void test_outside_write()
{
  Spike s;
  s.vertex(1);
  s.vertex(2);
  s.vertex(3);
  test_assert(s.ex->undo(*s.ctx).ok());
  s.undone();
  /* A write without the journal. */
  {
    ut::Editor<double> other(s.data().k);
    test_assert(other.make_vertex(ubertopo::geom::Point<double>(9, 9, 9),
                                  ubertopo::ident::PersistentId{999, 0x5157}) ==
                ut::EditCode::Ok);
  }
  s.oracle.edits.push_back({Edit::NewVertex, 9, 9, 9, 999, 0});
  const int before = s.history->size();
  const Status st = s.ex->undo(*s.ctx);
  printf("REPORT outside write, then undo: %s\n", st.message());
  test_assert(!st.ok() && strstr(st.message(), kVertexNew));
  /* It and what came after are dropped; the journal was cleared, so the oracle starts again. */
  test_assert(s.history->size() < before && !s.history->canRedo());
  test_assert(s.data().j.undo_count() == 0 && s.agrees());
  s.oracle.restart(s.data().k);
  /* The next older command fails on its own undo too: one press each. */
  test_assert(s.history->canUndo() && !s.ex->undo(*s.ctx).ok());
  test_assert(s.agrees());
}

/* §3.6 "host commit": a transaction of the host's on top; the label check refuses. */
static void test_host_commit()
{
  Spike s;
  s.vertex(1);
  ComplexData &d = s.data();
  test_assert(d.ed.begin("host") == ut::EditCode::Ok);
  test_assert(d.ed.make_vertex(ubertopo::geom::Point<double>(4, 4, 4), ubertopo::ident::PersistentId{77, 1}) ==
              ut::EditCode::Ok);
  test_assert(d.ed.commit() == ut::EditCode::Ok);
  s.oracle.edits.push_back({Edit::NewVertex, 4, 4, 4, 0, 0});
  s.oracle.restart(d.k); /* the host's id isn't the oracle's: start again here */
  const ubertopo::ident::PersistentId h = ut::content_hash(d.k);
  const Status st = s.ex->undo(*s.ctx);
  printf("REPORT host commit, then undo: %s\n", st.message());
  test_assert(!st.ok() && strstr(st.message(), "isn't this command's"));
  test_assert(ut::content_hash(d.k) == h && s.history->size() == 0 && d.j.undo_count() == 2);
}

/* §3.6 "release": clear, NoUndo, eviction. Today's Journal can't release one transaction. */
static void test_release()
{
  Spike s;
  for (int i = 0; i < 6; i++) {
    s.vertex(i);
  }
  ComplexData &d = s.data();
  uint64_t journal = 0;
  for (uint32_t i = 0; i < d.j.undo_count(); i++) {
    journal += txnBytes(d.j, i);
  }
  const uint64_t used = s.history->memoryUsed();
  test_assert(used == journal && used > 0);
  s.history->setMemoryBudget(used / 2);
  test_assert(s.history->size() < 6 && d.j.undo_count() == 6);
  printf("REPORT eviction: history keeps %d of 6 records, %llu bytes by its count; the journal "
         "keeps 6 transactions, %llu bytes\n",
         s.history->size(), (unsigned long long)s.history->memoryUsed(),
         (unsigned long long)journal);
  s.history->clear();
  test_assert(d.j.undo_count() == 6 && s.history->memoryUsed() == 0);
  printf("REPORT clear: the history is empty, the journal still has %u transactions\n",
         d.j.undo_count());
  test_assert(s.agrees());
}

/* §3.6 "barrier": checked by position only. A barrier of the host's at the same position
 * after a clear passes the check: a known failure, until UberTopo has generations. */
static void test_barrier_aba()
{
  Spike s;
  s.vertex(1);
  s.ok(kRegionsRebuild, {{"complex", s.ptr(s.complex)}});
  s.oracle.edits.push_back({Edit::Rebuild});
  test_assert(s.agrees());
  test_assert(s.ex->undo(*s.ctx).ok());
  s.undone();
  test_assert(s.agrees());
  test_assert(s.ex->redo(*s.ctx).ok());
  s.oracle.edits.push_back({Edit::Rebuild});

  /* The host clears the journal and makes a vertex and a barrier of its own. */
  ComplexData &d = s.data();
  d.j.clear();
  s.oracle.restart(d.k);
  test_assert(d.ed.begin("host") == ut::EditCode::Ok);
  test_assert(d.ed.make_vertex(ubertopo::geom::Point<double>(3, 3, 3), ubertopo::ident::PersistentId{55, 1}) ==
              ut::EditCode::Ok);
  test_assert(d.ed.commit() == ut::EditCode::Ok);
  test_assert(d.ed.rebuild_regions() == ut::EditCode::Ok && d.j.undo_count() == 2);
  /* coredcc's undo of its barrier (position 2) undoes the host's instead. */
  const Status st = s.ex->undo(*s.ctx);
  const bool wrong = st.ok();
  printf("REPORT barrier ABA: %s\n",
         wrong ? "KNOWN FAILURE: the host's barrier was undone as coredcc's (needs UberTopo's "
                 "generations)"
               : "refused (unexpected with today's API)");
}

int main()
{
  test_interleaved_with_objects();
  test_drags();
  test_outside_write();
  test_host_commit();
  test_release();
  test_barrier_aba();
  return test_end();
}
