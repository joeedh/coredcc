/* What a load charges against its limit (LoadLimits::maxBytes), against what it holds
 * after and at most during it. Split from test_scene_formats.cc. */
#include "io_doc.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <thread>

test_init;

using namespace scene_test;

namespace {

/* The most charged for a kept field of an 8-byte name, measured in both orders
 * (2026-12-12: 1,159); each byte of name adds about 7.5 (8,632 for 1,000 bytes). */
constexpr double kChargedMost = 1160;

/* More than any file here takes: where the searches for a limit start. */
constexpr uint64_t kEnough = uint64_t(1) << 25;

/* Whether `bytes` loads within `limit`, with no issue. */
bool loadsWithin(IoDoc &d, const Bytes &bytes, uint64_t limit)
{
  Library lib(&d.rt);
  Context ctx(&d.rt, &lib, d.ctx->root());
  LoadOptions options;
  options.limits.maxBytes = limit;
  Result<LoadReport> r = loadLibrary(ctx, view(bytes), options);
  return r.ok() && r->issues.total == 0;
}

/* The most litestl's heap held while `fn` ran, above what it held before: another thread
 * reads its count as often as it can, so this is at most the true peak, and on a busy
 * machine well under it. Never subtract one of these from another: what is taken away
 * must be a number that can't come out low. Where there are no threads (WASM), what it
 * holds after. */
template <class Fn> uint64_t peakOf(Fn &&fn)
{
  const size_t before = litestl::alloc::getMemorySize();
#if defined(__EMSCRIPTEN__)
  fn();
  const size_t most = litestl::alloc::getMemorySize();
#else
  std::atomic<bool> done{false};
  std::atomic<size_t> high{before};
  std::thread watch([&] {
    while (!done.load(std::memory_order_relaxed)) {
      const size_t now = litestl::alloc::getMemorySize();
      if (now > high.load(std::memory_order_relaxed)) {
        high.store(now, std::memory_order_relaxed);
      }
    }
  });
  fn();
  done = true;
  watch.join();
  const size_t most = std::max(high.load(), litestl::alloc::getMemorySize());
#endif
  return most > before ? uint64_t(most - before) : 0;
}


/* Ids from a counter, so that the save's order (by local id) is fixed: every block made
 * from now on sorts before the Scene, which IoDoc made with a random id, or after it. */
void fixIds(IoDoc &d, bool objectsFirst)
{
  auto next = std::make_shared<uint64_t>(objectsFirst ? 1 : ~uint64_t(0) - (uint64_t(1) << 40));
  d.rt.setGuidSource([next]() {
    LocalId id;
    id.hi = ++*next;
    id.lo = *next;
    return id;
  });
}

/* ---- memory ---- */

/* What a load says it needs, for each object; in a file whose Scene record comes before
 * its objects or after them (`objectsFirst`). */
void testLoadCost(bool objectsFirst)
{
  IoDoc d;
  fixIds(d, objectsFirst);
  constexpr int kObjects = 2000;
  BlockHandle last;
  for (int i = 0; i < kObjects; i++) {
    const BlockHandle h = d.object(("o" + std::to_string(i)).c_str(), 1.0);
    if (last) {
      d.setParent(h, last);
    }
    last = h;
  }
  const Bytes bytes = save(*d.lib);
  uint64_t low = 0, high = kEnough;
  while (low + 10000 < high) {
    const uint64_t at = (low + high) / 2;
    Library lib(&d.rt);
    Context ctx(&d.rt, &lib, d.ctx->root());
    LoadOptions options;
    options.limits.maxBytes = at;
    Result<LoadReport> r = loadLibrary(ctx, view(bytes), options);
    (r.ok() && r->issues.total == 0 ? high : low) = at;
  }
  printf("a load takes %d bytes of its limit for an object\n", int(high / kObjects));
  test_assert(high / kObjects < 5000);
}

/* Fields kept whole (unreadFields()): what a load charges for each, against the litestl
 * heap each holds after it and the most the load held at once (peakOf). Of names of 8,
 * 100 and 1,000 bytes, values and lists, of a typed object and a waiting one; the object
 * before the Scene in the file or after it. The document holds nothing else, so what is
 * taken from the peak is what the empty document's load holds after: a number that
 * doesn't depend on the watching thread. */
void testKeptCost(bool objectsFirst)
{
  IoDoc d;
  fixIds(d, objectsFirst);
  const Bytes bytes = save(*d.lib);
  const auto limitOf = [&](const Bytes &file) {
    uint64_t lo = 0, hi = kEnough;
    while (lo + 256 < hi) {
      const uint64_t at = (lo + hi) / 2;
      (loadsWithin(d, file, at) ? hi : lo) = at;
    }
    test_assert(hi < kEnough);
    return hi;
  };
  const auto heapOf = [&](const Bytes &file, uint64_t *peak) {
    Library lib(&d.rt);
    Context ctx(&d.rt, &lib, d.ctx->root());
    const size_t before = litestl::alloc::getMemorySize();
    *peak = peakOf([&] { must(loadLibrary(ctx, view(file)).status()); });
    return uint64_t(litestl::alloc::getMemorySize() - before);
  };
  uint64_t unused = 0;
  const uint64_t baseLimit = limitOf(bytes), baseHeap = heapOf(bytes, &unused);
  for (const int nameBytes : {8, 100, 1000}) {
    const int kept = nameBytes == 1000 ? 300 : 3000;
    for (const int form : {0, 1, 2, 3}) {
      const bool list = form & 1, waiting = form & 2;
      ObjectFields f(d,
                     waiting ? "coredcc.Object:io.gone:0"
                             : "coredcc.Object:core.transform.trs:0");
      for (int i = 0; i < kept; i++) {
        std::string name = (list ? "l" : "x") + std::to_string(i);
        name.resize(size_t(nameBytes), 'n');
        Vector<PropValue> one;
        one.append(PropValue::ofFloat(i));
        f.plain(name.c_str(), list ? PropValue::ofList(std::move(one)) : PropValue::ofFloat(i));
      }
      f.value("transformType", PropValue::ofString(waiting ? "io.gone" : kTrsTransform));
      BlockHandle h;
      d.lib->setAuditRelations(false);
      must(readInto(d, kObjectType, f.payload(), &h));
      test_assert(d.obj(h).unreadFields().size() == kept && d.obj(h).unread().empty());
      d.lib->setFlag(h, BlockFlags::Root, true);
      const Bytes large = save(*d.lib);
      uint64_t peak = 0;
      const uint64_t limit = limitOf(large), heap = heapOf(large, &peak);
      const double charged = double(limit - baseLimit) / kept,
                   held = double(heap - baseHeap) / kept,
                   most = double(peak > baseHeap ? peak - baseHeap : 0) / kept;
      printf("a field kept whole, a %d-byte name, %s%s: %.0f bytes charged, %.0f held after "
             "the load, %.0f at most during it\n",
             nameBytes, list ? "a list" : "a value", waiting ? ", waiting" : "", charged, held,
             most);
      /* What stays, what a Vector growing by half holds while it moves (2.5 times its
       * count), and the most seen at once; and not far over the most measured (in either
       * order, with a quarter to spare: an overcharge refuses files that would load). */
      test_assert(charged >= 1.5 * held && charged >= most);
      test_assert(charged <= 1.25 * (kChargedMost + 7.5 * (nameBytes - 8)));
      /* A limit under what it held at most refuses it; one at the charge loads it. */
      test_assert(loadsWithin(d, large, limit));
      test_assert(!loadsWithin(d, large, baseLimit + uint64_t(kept * std::max(held, most)) - 1));
      d.lib->setFlag(h, BlockFlags::Root, false);
      must(d.lib->collect().status());
    }
  }
}

/* What a load charges and what it held, of `file`, above `base`. */
struct Cost {
  uint64_t charged = 0, peak = 0;
};

Cost costOf(IoDoc &d, const Bytes &base, const Bytes &file)
{
  Cost c;
  const auto limitOf = [&](const Bytes &f) {
    uint64_t lo = 0, hi = kEnough;
    while (lo + 256 < hi) {
      const uint64_t at = (lo + hi) / 2;
      (loadsWithin(d, f, at) ? hi : lo) = at;
    }
    test_assert(hi < kEnough);
    return hi;
  };
  /* The most a load of `f` held (`sampled`), or what it holds after (not sampled). */
  const auto heap = [&](const Bytes &f, bool sampled) {
    Library lib(&d.rt);
    Context ctx(&d.rt, &lib, d.ctx->root());
    const size_t before = litestl::alloc::getMemorySize();
    const uint64_t most = peakOf([&] { must(loadLibrary(ctx, view(f)).status()); });
    return sampled ? most : uint64_t(litestl::alloc::getMemorySize() - before);
  };
  const uint64_t lb = limitOf(base), lf = limitOf(file);
  c.charged = lf > lb ? lf - lb : 0;
  const uint64_t pb = heap(base, false), pf = heap(file, true);
  c.peak = pf > pb ? pf - pb : 0;
  return c;
}

/* Objects waiting for types of 900-byte names, each its own record: a load is charged the
 * same whether or not another document holds those plans (the fourth review's bug 3: it
 * was charged only for plans no one held), and at least what it held at most. */
void testWaitingPlans()
{
  IoDoc d;
  fixIds(d, true);
  d.lib->setAuditRelations(false);
  const Bytes base = save(*d.lib);
  constexpr int kObjects = 60;
  for (int o = 0; o < kObjects; o++) {
    std::string t = "io.gone" + std::to_string(o);
    t.resize(900, 'x');
    ObjectFields f(d, typedRecord(t.c_str()));
    f.value("transformType", PropValue::ofString(t.c_str()));
    BlockHandle h;
    must(readInto(d, kObjectType, f.payload(), &h));
    d.lib->setFlag(h, BlockFlags::Root, true);
  }
  const Bytes file = save(*d.lib);
  const Cost held = costOf(d, base, file);
  d.lib->forEach([&](BlockHandle x, const Datablock &b) {
    if (b.type() == TypeId::of(kObjectType)) {
      d.lib->setFlag(x, BlockFlags::Root, false);
    }
  });
  must(d.lib->collect().status());
  test_assert(d.rt.ext<ObjectLayouts>().pendingPlans() == 0);
  const Cost alone = costOf(d, base, file);
  printf("%d waiting objects of 900-byte types: %llu bytes charged while a document holds "
         "their plans, %llu after, %llu at most\n",
         kObjects, (unsigned long long)held.charged, (unsigned long long)alone.charged,
         (unsigned long long)alone.peak);
  test_assert(held.charged + 512 >= alone.charged && alone.charged + 512 >= held.charged);
  test_assert(alone.charged >= alone.peak);
}

/* An append is charged for each waiting plan it uses, whether the Library it appends to
 * holds that plan already (a first append of the same file) or not: each load has its own
 * limit, and a second load in the same Library isn't given the first one's charges. A
 * chargeOnce mark that outlived its load (kept by the Library, not the load) fails this:
 * planted in the sixth review, the second append took 377,344 bytes against 763,392. */
void testAppendsCharged()
{
  IoDoc d;
  fixIds(d, true);
  d.lib->setAuditRelations(false);
  for (int o = 0; o < 30; o++) {
    std::string t = "io.gone" + std::to_string(o);
    t.resize(900, 'x');
    ObjectFields f(d, typedRecord(t.c_str()));
    f.value("transformType", PropValue::ofString(t.c_str()));
    BlockHandle h;
    must(readInto(d, kObjectType, f.payload(), &h));
    d.lib->setFlag(h, BlockFlags::Root, true);
  }
  const Bytes file = save(*d.lib);
  d.lib->forEach([&](BlockHandle x, const Datablock &b) {
    if (b.type() == TypeId::of(kObjectType)) {
      d.lib->setFlag(x, BlockFlags::Root, false);
    }
  });
  must(d.lib->collect().status());
  const auto limitOf = [&](bool appendedBefore) {
    uint64_t lo = 0, hi = kEnough;
    while (lo + 256 < hi) {
      const uint64_t at = (lo + hi) / 2;
      Library lib(&d.rt);
      Context ctx(&d.rt, &lib, d.ctx->root());
      if (appendedBefore) {
        must(appendLibrary(ctx, view(file)).status());
      }
      AppendOptions options;
      options.limits.maxBytes = at;
      Result<AppendResult> r = appendLibrary(ctx, view(file), options);
      (r.ok() && r->report.issues.total == 0 ? hi : lo) = at;
    }
    test_assert(hi < kEnough);
    return hi;
  };
  const uint64_t alone = limitOf(false), second = limitOf(true);
  printf("an append of 30 waiting objects: %llu bytes of limit, %llu after the same append\n",
         (unsigned long long)alone, (unsigned long long)second);
  test_assert(alone + 2048 >= second && second + 2048 >= alone);
}

} // namespace

int main()
{
  testLoadCost(true);
  testLoadCost(false);
  testKeptCost(true);
  testKeptCost(false);
  testWaitingPlans();
  testAppendsCharged();
  return test_end();
}
