/* The snapshot store's chunks, and the history's budget over it
 * (retired plan 2026-12-02-block-snapshot-undo §11.6, §11.7, stage S3). */
#include "flex_command.h"

#include "coredcc/command/snapshot_store.h"

#include <cstring>

test_init;

using Raw = litestl::util::Vector<uint8_t>;

/* Bytes that don't compress. */
static std::string noise(size_t n, uint64_t seed)
{
  std::string out(n, '\0');
  uint64_t x = seed * 0x9E3779B97F4A7C15ull + 1;
  for (char &c : out) {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    c = char(x >> 32);
  }
  return out;
}

static std::span<const uint8_t> bytesOf(const std::string &s)
{
  return std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(s.data()), s.size());
}

/* ---- chunks ---- */

/* What splits joins again, at any size, and equal bytes split alike. */
static void test_split_and_join()
{
  Runtime rt;
  SnapshotStore store(rt.secretKey());
  const std::string all = noise(400000, 1);
  for (size_t n : {size_t(0),
                   size_t(1),
                   size_t(2047),
                   size_t(2048),
                   size_t(2049),
                   size_t(32768),
                   size_t(32769),
                   size_t(400000)})
  {
    const std::string raw = all.substr(0, n);
    ChunkKeys keys, again;
    test_assert(store.putChunks(bytesOf(raw), keys).ok() && keys.size() >= 1);
    test_assert(n > size_t(SnapshotStore::kMinChunk) || keys.size() == 1);
    Raw back;
    test_assert(store.readChunks(keys, back).ok() && size_t(back.size()) == n);
    test_assert(n == 0 || memcmp(back.data(), raw.data(), n) == 0);
    const int chunks = store.chunkCount();
    test_assert(store.putChunks(bytesOf(raw), again).ok());
    test_assert(store.chunkCount() == chunks && again.size() == keys.size());
    store.releaseChunks(again);
    if (n == 400000) {
      /* About 10 KB each: between a chunk per 6 KB and one per 16 KB. */
      test_assert(keys.size() > 25 && keys.size() < 67);
    }
    store.releaseChunks(keys);
    test_assert(keys.size() == 0 && store.chunkCount() == 0 && store.total() == 0);
  }
  /* No boundary anywhere: cut at the most, and equal chunks stored once. */
  ChunkKeys keys;
  test_assert(store.putChunks(bytesOf(std::string(10 * 32768, 'x')), keys).ok());
  test_assert(keys.size() == 10 && store.chunkCount() == 1 &&
              store.holders(keys[0]) == 10);
  ChunkKeys gone = keys;
  store.releaseChunks(keys);
  Raw back;
  test_assert(store.readChunks(gone, back).code() == StatusCode::NotFound);
  test_assert(store.validate().ok());
}

/* An edit stores a few chunks: bytes changed in place, put in, and taken out. */
static void test_edits_share()
{
  Runtime rt;
  SnapshotStore store(rt.secretKey());
  const std::string raw = noise(400000, 2);
  ChunkKeys first;
  test_assert(store.putChunks(bytesOf(raw), first).ok());
  const int before = store.chunkCount();
  std::string changed = raw, longer = raw, shorter = raw;
  changed[200000] = char(changed[200000] + 1);
  longer.insert(200000, "a few bytes more");
  shorter.erase(200000, 100);
  for (const std::string &s : {changed, longer, shorter}) {
    ChunkKeys keys;
    test_assert(store.putChunks(bytesOf(s), keys).ok());
    const int added = store.chunkCount() - before;
    test_assert(added >= 1 && added <= 4);
    store.releaseChunks(keys);
    test_assert(store.chunkCount() == before);
  }
  store.releaseChunks(first);
}

/* ---- the budget ---- */

struct Budgeted : FlexSetup {
  std::shared_ptr<SnapshotStore> store;
  Budgeted() : store(history.snapshotStore(w.rt))
  {
  }
  /* Gives `h` other bytes, as a step of `flex`. */
  Status text(BlockHandle h, std::string t)
  {
    return edit([=, this](Context &cx, Flex &f) {
      CDCC_TRY(f.snap.willChange(cx, h));
      noteOf(w.lib, h).text = t;
      return Status();
    });
  }
};

/* A step that changes a little of a large block takes little, and undo and redo bring
 * every byte back. */
static void test_small_edit_of_large_block()
{
  Budgeted s;
  const std::string big = noise(300000, 3);
  noteOf(s.w.lib, s.a).text = big;
  std::string next = big;
  next.insert(150000, "new");
  test_assert(s.text(s.a, next).ok());
  test_assert(s.store->total() > 300000 && s.store->total() < 450000);
  test_assert(s.history.memoryUsed() > s.store->total());
  test_assert(s.history.memoryUsed() < s.store->total() + 20000);
  test_assert(s.ex.undo(s.ctx).ok() && noteOf(s.w.lib, s.a).text == big);
  test_assert(s.ex.redo(s.ctx).ok() && noteOf(s.w.lib, s.a).text == next);
}

/* Eviction brings the total under the budget, and no further than it must: each step's
 * before image is the last one's after image, so it frees one image's bytes. */
static void test_eviction()
{
  Budgeted s;
  for (int i = 0; i < 10; i++) {
    test_assert(s.text(s.a, noise(100000, 10 + i)).ok());
  }
  test_assert(s.history.size() == 10 && s.store->total() > 1000000);
  s.history.setMemoryBudget(550000);
  test_assert(s.history.memoryUsed() <= 550000 && s.history.memoryUsed() > 440000);
  test_assert(s.history.size() == 4 && s.history.cursor() == 4); /* five images */
  test_assert(s.history.validate().ok() && s.store->validate().ok());
  for (int i = 8; i >= 5; i--) {
    test_assert(s.ex.undo(s.ctx).ok());
    test_assert(noteOf(s.w.lib, s.a).text == noise(100000, 10 + i));
  }
  test_assert(!s.history.canUndo());
  /* The newest stays, whatever it takes. */
  test_assert(s.ex.redo(s.ctx).ok());
  s.history.setMemoryBudget(1);
  test_assert(s.history.canUndo() && s.history.validate().ok());
}

/* A barrier among the records that go, and one that stays. */
static void test_eviction_and_barrier()
{
  for (const int barrierAt : {2, 8}) {
    Budgeted s;
    for (int i = 0; i < 10; i++) {
      test_assert(s.text(s.a, noise(100000, 10 + i)).ok());
      if (i + 1 == barrierAt) {
        s.history.pushBarrier();
      }
    }
    s.history.setMemoryBudget(550000);
    test_assert(s.history.size() == 4 && s.history.validate().ok());
    int undone = 0;
    while (s.history.canUndo()) {
      test_assert(s.ex.undo(s.ctx).ok());
      undone++;
    }
    test_assert(undone == (barrierAt == 2 ? 4 : 2));
  }
}

/* A command whose discard asks the history where it is. */
static LinearHistory *g_asked = nullptr;
static int g_answers = 0;
static uint64_t g_lastSerial = 0;
/* All of them go, the newest too. */
static bool g_losing = false;
struct Asker : Flex {
  uint64_t byteSize() const
  {
    return 1000;
  }
  void discard()
  {
    Flex::discard();
    if (g_asked) {
      const HistoryState st = g_asked->state();
      if (g_losing) {
        test_assert(st.undoId == 0 ? st.oldestId == 0 : st.oldestId <= st.undoId);
      } else {
        test_assert(g_asked->canUndo() && g_asked->head() && st.undoId > 0);
        test_assert(st.oldestId > 0 && st.oldestId <= st.undoId);
      }
      test_assert(st.serial > g_lastSerial);
      g_lastSerial = st.serial;
      g_answers++;
    }
  }
  static lbt::Struct<Asker> *defineBindings()
  {
    auto *st = new lbt::Struct<Asker>("test::Asker", sizeof(Asker));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

static void test_discard_asks()
{
  Budgeted s;
  const CommandDef *asker = *addNativeCommand<Asker>(s.w.rt, CommandDef("test.asker"));
  for (int i = 0; i < 6; i++) {
    test_assert(s.run(asker).ok());
  }
  g_asked = &s.history;
  g_answers = 0;
  g_lastSerial = 0;
  s.history.setMemoryBudget(2500);
  test_assert(g_answers == 4 && s.history.size() == 2 && s.history.validate().ok());
  /* The same when an undo finds the history lost. */
  s.history.setMemoryBudget(1000000);
  test_assert(s.run(asker).ok() && s.set(s.a, 10).ok());
  test_assert(s.w.lib.markDeleted(s.a).ok() && s.w.lib.destroyFromHistory(s.a).ok());
  g_losing = true;
  g_answers = 0;
  test_assert(s.ex.undo(s.ctx).ok() && g_answers == 3);
  test_assert(s.history.size() == 0 && s.history.validate().ok());
  g_losing = false;
  g_asked = nullptr;
}

/* An open group's snapshots count, also when the history has no record to drop. */
static void test_open_group()
{
  Budgeted s;
  test_assert(s.ex.beginGroup(s.ctx, "group").ok());
  test_assert(s.text(s.a, noise(100000, 4)).ok());
  test_assert(s.history.size() == 0 && s.history.memoryUsed() > 100000);
  s.history.setMemoryBudget(1);
  test_assert(s.history.size() == 0 && s.history.validate().ok());
  test_assert(s.ex.endGroup(s.ctx).ok() && s.history.size() == 1);
  test_assert(s.ex.undo(s.ctx).ok() && noteOf(s.w.lib, s.a).text.empty());
}

/* rerunHead near the budget: the old run and the new one together are over it, but the
 * older step fits with either. Also when the new run fails and the old one comes back. */
static void test_rerun()
{
  for (const bool fail : {false, true}) {
    Budgeted s;
    test_assert(s.text(s.b, noise(50000, 5)).ok());
    int seed = 6;
    const auto body = [&](Context &ctx, Flex &f) {
      CDCC_TRY(f.snap.willChange(ctx, s.a));
      noteOf(s.w.lib, s.a).text = noise(150000, seed);
      return Status();
    };
    test_assert(s.edit(body).ok() && s.history.size() == 2);
    s.history.setMemoryBudget(250000);
    test_assert(s.history.size() == 2);
    seed = 7;
    if (fail) {
      g_flexExec = [&](Context &ctx, Flex &f) {
        CDCC_TRY(body(ctx, f));
        return Status::error(StatusCode::Internal, "no");
      };
    }
    Status r = s.ex.rerunHead(s.ctx, s.flex->newInputs());
    test_assert(fail ? hasMsg(r, "no") : r.ok());
    test_assert(s.history.size() == 2 && s.history.memoryUsed() <= 250000);
    test_assert(noteOf(s.w.lib, s.a).text == noise(150000, fail ? 6 : 7));
    /* Released, the budget applies at once: a run that takes more pushes out the older
     * step, not itself. */
    if (!fail) {
      g_flexExec = [&](Context &ctx, Flex &f) {
        CDCC_TRY(f.snap.willChange(ctx, s.a));
        noteOf(s.w.lib, s.a).text = noise(230000, 9);
        return Status();
      };
      test_assert(s.ex.rerunHead(s.ctx, s.flex->newInputs()).ok());
      test_assert(s.history.size() == 1 && s.history.validate().ok());
      continue;
    }
    g_flexExec = nullptr;
    test_assert(s.text(s.b, noise(150000, 8)).ok() && s.history.size() < 3);
  }
}

namespace {
/* A custom history that gives no store: its records count their chunks in full. */
struct PlainHistory final : UndoHistory {
  RecordPtr last;
  ~PlainHistory() override
  {
    clear();
  }
  void push(RecordPtr rec) override
  {
    clear();
    last = std::move(rec);
  }
  void pushBarrier() override
  {
  }
  bool canUndo() const override
  {
    return last != nullptr;
  }
  bool canRedo() const override
  {
    return false;
  }
  Status undo(Context &) override
  {
    return Status();
  }
  Status redo(Context &) override
  {
    return Status();
  }
  CommandRecord *head() override
  {
    return last.get();
  }
  RecordPtr popHead() override
  {
    return std::move(last);
  }
  void clear() override
  {
    if (last) {
      last->discard();
      last.reset();
    }
  }
};
} // namespace

static void test_custom_history()
{
  Budgeted s;
  test_assert(s.text(s.a, noise(100000, 9)).ok());
  test_assert(s.history.head()->byteSize() < 20000); /* the history counts the store */
  BlockSnapshot &kept = s.history.head()->command().as<Flex>()->snap;
  BlockSnapshot moved;
  moved = std::move(kept);
  test_assert(moved.size() == 1 && moved.byteSize() < 20000);
  PlainHistory plain;
  CommandExecutor ex(&s.w.rt, &plain);
  Context ctx = s.w.context();
  g_flexExec = [&](Context &c, Flex &f) {
    CDCC_TRY(f.snap.willChange(c, s.a));
    noteOf(s.w.lib, s.a).text = noise(100000, 10);
    return Status();
  };
  test_assert(ex.run(ctx, *s.flex, s.flex->newInputs()).ok());
  test_assert(plain.last && plain.last->byteSize() > 200000);
  const std::shared_ptr<SnapshotStore> shared =
      s.w.rt.ext<detail::SharedSnapshotStore>().store();
  test_assert(shared->total() > 200000);
  plain.clear();
  test_assert(shared->total() == 0);
}

int main()
{
  test_split_and_join();
  test_edits_share();
  test_small_edit_of_large_block();
  test_eviction();
  test_eviction_and_barrier();
  test_discard_asks();
  test_open_group();
  test_rerun();
  test_custom_history();
  return test_end();
}
