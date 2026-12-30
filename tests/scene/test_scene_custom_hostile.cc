/* Custom properties from hostile files (A5 plan, stage U2, §5 and §7): the attachment's
 * payload and its schema cut and bit-flipped, alone and inside a saved file; 10,000 fields;
 * 10,000 blocks whose definitions all differ, and the tables of sets after they are gone; a
 * schema of many fields named by many blocks, against the load's limit. Each reads, or
 * fails cleanly, or keeps the attachment opaque; nothing crashes, hangs or passes the
 * limit. */
#include "custom_io_doc.h"

#include "coredcc/lib/payload_access.h"
#include "coredcc/lib/unread_access.h"

#include "litestl/util/alloc.h"

#include <limits>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <new>
#include <cstdlib>
#include <cstring>

test_init;

using namespace scene_test;

namespace {

/* Every field set from a view of values, as a provider would write them. */
class Values final : public FieldView {
public:
  Vector<PropValue> values;
  int count() const override
  {
    return int(values.size());
  }
  bool isSet(int i) const override
  {
    return !values[i].isUndefined();
  }
  PropValue stored(int i) const override
  {
    return values[i];
  }
  std::span<const RefCell> cells(int) const override
  {
    return {};
  }
  bool set(int, const PropValue &) override
  {
    return false;
  }
  void unset(int) override
  {
  }
};

/* O with properties of several kinds, an unset one, and two unread fields: a value and a
 * struct value (a kind custom properties don't offer). */
BlockPayload richPayload(CustomIoDoc &d)
{
  Vector<PropertyDef> defs;
  Vector<PropertyDef> fields;
  fields.append(PropertyDef::floatProp("x"));
  defs.append(PropertyDef::structProp("s", std::move(fields)));
  defs.append(PropertyDef::floatProp("f").range(-5, 5));
  defs.append(PropertyDef::stringProp("label"));
  defs.append(PropertyDef::enumProp("mode").item("A", 0).item("B", 1));
  defs.append(PropertyDef::listProp("v", PropertyDef::vecProp("item", 3)));
  defs.append(PropertyDef::intProp("unset").defaultValue(PropValue::ofInt(4)));
  Result<FieldLayout> layout = FieldLayout::make(d.rt, kCustomPropertiesType, std::move(defs));
  must(layout.status());
  Values v;
  Vector<PropValue::Field> s;
  s.append(PropValue::Field{litestl::util::string("x"), PropValue::ofFloat(1)});
  v.values.append(PropValue::ofStruct(std::move(s)));
  v.values.append(PropValue::ofFloat(2.5));
  v.values.append(text("a label"));
  v.values.append(PropValue::ofEnum(1));
  v.values.append(PropValue::ofList({PropValue::ofVec3(1, 2, 3)}));
  v.values.append(PropValue());
  BlockEntry gone;
  gone.name = "gone";
  gone.value = PropValue::ofInt(9);
  BlockWriter out(*d.lib);
  UnreadFields kept;
  detail::UnreadAccess::entries(kept).append(gone); /* as a read would have kept it */
  out.fields(*layout, v, kept);
  Result<BlockPayload> p = PayloadAccess::take(out, 1);
  must(p.status());
  return *p;
}

void attachOpaque(Library &lib, BlockHandle h, const BlockPayload &payload)
{
  OpaqueAttachment o;
  o.typeName = kCustomPropertiesType;
  o.payload = payload;
  must(lib.attachOpaque(h, o));
}

std::string summary(const Library &lib, BlockHandle h)
{
  std::string out;
  for (int i = 0; i < CustomProperties::propertyCount(lib, h); i++) {
    const std::string name = CustomProperties::def(lib, h, i)->apiName().c_str();
    out += name + "=" + CustomProperties::stored(lib, h, name).toString() + ";";
  }
  const custom::Data *d = customData(lib, h);
  return out + "unread " + std::to_string(d && d->unread ? int(d->unread->size()) : 0);
}

} // namespace

/* The payload cut at every byte, and each bit of it and of its schema flipped: a read, or
 * an assign over good data, fails cleanly or reads, within its budget; a failed assign
 * changes nothing. */
static void test_payload_damage()
{
  CustomIoDoc d;
  const BlockPayload good = richPayload(d);
  attachOpaque(*d.lib, d.o, good);
  Loaded l(d, save(*d.lib));
  const BlockHandle o = l.byName("O");
  const std::string was = summary(l.lib, o);
  test_assert(was == "f=2.5;label=\"a label\";mode=#1;v=[(1, 2, 3)];unset=Undefined;unread 2");

  const uint64_t kBudget = 1u << 20;
  int n = 0, failed = 0;
  const auto tryRead = [&](const BlockPayload &p) {
    n++;
    uint64_t left = kBudget;
    BlockReader in(l.lib, p);
    PayloadAccess::setBudget(in, &left);
    Result<custom::Data *> r = custom::readData(d.rt, in);
    test_assert(left <= kBudget);
    if (r.ok()) {
      litestl::alloc::Delete(*r);
    } else {
      failed++;
    }
    const Status s = assignAttachmentPayload(l.lib, o, kCustomType, p);
    if (!s.ok()) {
      test_assert(summary(l.lib, o) == was);
    } else {
      test_assert(assignAttachmentPayload(l.lib, o, kCustomType, good).ok());
    }
    test_assert(r.ok() == s.ok());
    d.rt.takeStickyError().ignore();
  };
  const size_t size = size_t(good.bytes.size());
  for (size_t cut = 0; cut < size; cut++) {
    BlockPayload p = good;
    p.bytes.resize(cut);
    tryRead(p);
  }
  for (size_t at = 0; at < size; at++) {
    for (int bit = 0; bit < 8; bit++) {
      BlockPayload p = good;
      p.bytes[int(at)] ^= uint8_t(1 << bit);
      tryRead(p);
    }
  }
  const std::span<const uint8_t> schema = good.schema->bytes();
  int schemas = 0;
  for (size_t at = 0; at < schema.size(); at++) {
    Vector<uint8_t> bytes;
    for (uint8_t b : schema) {
      bytes.append(b);
    }
    bytes[int(at)] ^= uint8_t(1 << (at % 8));
    Result<SchemaPtr> flipped =
        PayloadSchema::read(std::span<const uint8_t>(bytes.data(), size_t(bytes.size())));
    if (flipped.ok()) {
      BlockPayload p = good;
      p.schema = *flipped;
      tryRead(p);
      schemas++;
    }
  }
  /* None at all, and bytes past the record. */
  BlockPayload none = good;
  none.schema = nullptr;
  tryRead(none);
  BlockPayload longer = good;
  longer.bytes.append(0);
  tryRead(longer);
  fprintf(stderr, "%d payloads (%d with a flipped schema): %d failed\n", n, schemas, failed);
  test_assert(failed >= int(size) && summary(l.lib, o) == was);
}

/* In a file: each byte of the payload, and of the schema in SCHM, with a bit flipped. The
 * load goes on: O's properties read, or its attachment is kept opaque with an issue. */
static void test_file_damage()
{
  CustomIoDoc d;
  const BlockPayload good = richPayload(d);
  attachOpaque(*d.lib, d.o, good);
  const Bytes file = save(*d.lib);
  int opaque = 0, read = 0, refused = 0;
  const auto tryLoad = [&](const Bytes &bad) {
    Library lib(&d.rt);
    Context ctx(&d.rt, &lib, d.ctx->root());
    LoadOptions options;
    options.limits.maxBytes = 64u << 20;
    Result<LoadReport> r = loadLibrary(ctx, view(bad), options);
    const BlockHandle o = r.ok() ? lib.find(d.idOf(d.o)) : BlockHandle();
    if (!o || lib.get(o)->state() != BlockState::Live) {
      refused++; /* SCHM unreadable, or the record itself damaged */
    } else if (lib.hasAttachment(o, kCustomType) && !customData(lib, o)) {
      opaque++;
      test_assert(r->issues.total >= 1);
    } else {
      read++;
    }
  };
  const std::span<const uint8_t> payload(good.bytes.data(), size_t(good.bytes.size()));
  const int64_t at = findIn(file, payload);
  test_assert(at >= 0);
  for (size_t i = 0; at >= 0 && i < payload.size(); i++) {
    Bytes bad = file;
    bad[int(at + int64_t(i))] ^= uint8_t(1 << (i % 8));
    resealFile(bad);
    tryLoad(bad);
  }
  const std::span<const uint8_t> schema = good.schema->bytes();
  for (size_t i = 0; i < schema.size(); i++) {
    tryLoad(withChunk(file, detail::libio::kTagSchemas, [&](Bytes &body) {
      const int64_t in = findIn(body, schema);
      test_assert(in >= 0);
      body[int(in + int64_t(i))] ^= uint8_t(1 << (i % 8));
    }));
  }
  fprintf(stderr, "flips in a file: %d read, %d opaque, %d refused or placeholders\n", read, opaque, refused);
  test_assert(opaque > 0);
}

BlockHandle named(const Library &lib, const char *name)
{
  BlockHandle found;
  lib.forEach([&](BlockHandle h, const Datablock &b) {
    found = strcmp(b.name().c_str(), name) == 0 ? h : found;
  });
  return found;
}

/* A file whose O has `n` Int properties, every third unset. */
Bytes manyFields(int n)
{
  CustomIoDoc d;
  Vector<PropertyDef> defs;
  Values v;
  for (int i = 0; i < n; i++) {
    defs.append(PropertyDef::intProp("f" + std::to_string(i)));
    v.values.append(i % 3 ? PropValue::ofInt(i) : PropValue());
  }
  Result<FieldLayout> layout = FieldLayout::make(d.rt, kCustomPropertiesType, std::move(defs));
  must(layout.status());
  BlockWriter out(*d.lib);
  out.fields(*layout, v);
  Result<BlockPayload> p = PayloadAccess::take(out, 1);
  must(p.status());
  attachOpaque(*d.lib, d.o, *p);
  return save(*d.lib);
}

/* Milliseconds to load `file` in a Runtime that hasn't seen its definitions. */
double loadMs(const Bytes &file, int n)
{
  CustomIoDoc fresh;
  Library lib(&fresh.rt);
  Context ctx(&fresh.rt, &lib, fresh.ctx->root());
  LoadOptions options;
  options.limits.maxBytes = uint64_t(1) << 31;
  const auto from = std::chrono::steady_clock::now();
  Result<LoadReport> r = loadLibrary(ctx, view(file), options);
  const double ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
  must(r.status());
  test_assert(r->issues.total == 0);
  const BlockHandle o = named(lib, "O");
  test_assert(CustomProperties::propertyCount(lib, o) == n);
  const int k = (n - 1) % 3 ? n - 1 : n - 2; /* every third is unset */
  test_assert(CustomProperties::stored(lib, o, "f" + std::to_string(k)) == PropValue::ofInt(k));
  return ms;
}

/* Many fields in one attachment: a load takes time in proportion to them (each name is
 * found by a lookup, not a scan). Measured on two sizes eight times apart, the best of
 * up to three runs each: quadratic paths made it over 100 times; linear is about 8. Then an edit
 * and a save keep them. */
static void test_many_fields()
{
  const int small = sizeof(void *) == 4 ? 5000 : 20000; /* wasm32: what its memory holds */
  const int large = small * 8;
  const Bytes a = manyFields(small), b = manyFields(large);
  double ta = 1e30, tb = std::numeric_limits<double>::infinity();
  for (int k = 0; k < 3 && tb >= 24 * ta + 20; k++) {
    ta = std::min(ta, loadMs(a, small));
    tb = std::min(tb, loadMs(b, large));
  }
  fprintf(stderr, "%d fields load in %.1f ms, %d in %.1f ms (%.1f times)\n", small, ta, large, tb,
          tb / ta);
  test_assert(tb < 24 * ta + 20);

  CustomIoDoc d;
  Loaded l(d, a);
  const std::string last = "f" + std::to_string(small - 1);
  must(setValue(l.ctx, customAt("O", last), PropValue::ofInt(-1)));
  Loaded again(d, save(l.lib));
  test_assert(CustomProperties::stored(again.lib, again.byName("O"), last) == PropValue::ofInt(-1));
}
/* `n` objects in a new library of d's Runtime, each with a definition of its own default. */
Bytes distinctSets(CustomIoDoc &d, int n, int salt)
{
  CustomIoDoc src;
  for (int i = 0; i < n; i++) {
    const std::string name = "o" + std::to_string(i);
    const BlockHandle h = src.object(name.c_str());
    src.add(h, PropertyDef::floatProp("w").defaultValue(PropValue::ofFloat(double(i + salt * n))));
  }
  (void)d;
  return save(*src.lib);
}

/* 10,000 blocks whose definitions all differ: 10,000 schemas and sets. When the library goes,
 * so do they, and the Runtime's tables of them stay bounded however often it happens. */
static void test_a_set_per_block()
{
  CustomIoDoc d;
  custom::DefSets &sets = d.rt.ext<custom::DefSets>();
  const int base = CustomProperties::liveDefinitionSetCount(d.rt);
  {
    const Bytes file = distinctSets(d, 10000, 0);
    test_assert(schemaCount(file) == kObjectSchemas + 10000);
    Library lib(&d.rt);
    Context ctx(&d.rt, &lib, d.ctx->root());
    LoadOptions options;
    options.limits.maxBytes = uint64_t(1) << 30;
    must(loadLibrary(ctx, view(file), options).status());
    test_assert(CustomProperties::liveDefinitionSetCount(d.rt) == base + 10000);
  }
  test_assert(CustomProperties::liveDefinitionSetCount(d.rt) == base);
  /* A library that holds sets read from schemas now gone (an append keeps none of the
   * file's): a later schema at a freed one's address must not find its set. */
  Library held(&d.rt);
  {
    Context ctx(&d.rt, &held, d.ctx->root());
    must(appendLibrary(ctx, view(distinctSets(d, 500, 100))).status()); /* drops its schemas */
  }
  /* Without asking for the count (which sweeps), loads and edits keep the tables bounded:
   * each sweeps when it has grown to twice what was alive at the last. */
  for (int round = 1; round <= 6; round++) {
    const Bytes file = distinctSets(d, 2000, round);
    Library lib(&d.rt);
    Context ctx(&d.rt, &lib, d.ctx->root());
    LoadOptions options;
    options.limits.maxBytes = uint64_t(1) << 30;
    must(loadLibrary(ctx, view(file), options).status());
    int wrong = 0;
    lib.forEach([&](BlockHandle h, const Datablock &b) {
      if (b.name().c_str()[0] == 'o') {
        const double want = double(atoi(b.name().c_str() + 1) + round * 2000);
        const std::shared_ptr<const PropertyDef> def = CustomProperties::def(lib, h, 0);
        wrong += !def || !(def->defaultValue() == PropValue::ofFloat(want));
      }
    });
    test_assert(wrong == 0);
  }
  fprintf(stderr, "tables after six rounds of 2,000: %d entries\n", sets.tableSize());
  test_assert(sets.tableSize() <= 3 * 2000 + 2 * 64 + 2 * (base + 500));
  test_assert(CustomProperties::liveDefinitionSetCount(d.rt) == base + 500);
}

/* The heap, counted: litestl's allocator counts its own, and the global operator new below
 * counts the rest (std::make_shared, std::map), so a load's whole cost is measured. */
std::atomic<int64_t> gNewBytes{0};

size_t heapNow()
{
  const size_t lite = litestl::alloc::getMemorySize();
  return (lite == size_t(-1) ? 0 : lite) + size_t(gNewBytes.load());
}

/* What a load of `file` into a new Runtime does under `limit`: ok, refused (a status), or
 * loaded with issues. `heap`, when given, gets the heap the loaded library holds. */
struct LoadUnder {
  bool ok = false;
  StatusCode code = StatusCode::Ok;
  int64_t issues = 0;
};
LoadUnder loadUnder(const Bytes &file, uint64_t limit, size_t *heap = nullptr)
{
  CustomIoDoc fresh;
  Library lib(&fresh.rt);
  Context ctx(&fresh.rt, &lib, fresh.ctx->root());
  LoadOptions options;
  options.limits.maxBytes = limit;
  const size_t before = heapNow();
  Result<LoadReport> r = loadLibrary(ctx, view(file), options);
  if (heap) {
    *heap = heapNow() - before;
  }
  LoadUnder out;
  out.ok = r.ok();
  out.code = r.status().code();
  out.issues = r.ok() ? r->issues.total : 0;
  return out;
}

/* The least limit that loads `file` whole: what the load charged, within 1 KiB. */
uint64_t chargeOf(const Bytes &file)
{
  uint64_t lo = 0, hi = uint64_t(1) << 31;
  while (hi - lo > 1024) {
    const uint64_t mid = lo + (hi - lo) / 2;
    const LoadUnder r = loadUnder(file, mid);
    (r.ok && r.issues == 0 ? hi : lo) = mid;
  }
  return hi;
}

/* `n` objects, each with one definition: a default of each one's own (a set each), or one
 * default for all (one set). */
Bytes setsFile(int n, bool each)
{
  CustomIoDoc src;
  for (int i = 0; i < n; i++) {
    const std::string name = "o" + std::to_string(i);
    src.add(src.object(name.c_str()),
            PropertyDef::intProp("w").defaultValue(PropValue::ofInt(each ? i : 1)));
  }
  return save(*src.lib);
}

/* Definitions that differ per block: a set each. What the sets add to a load's heap, over
 * one set for all, stays within 1.5 times what they add to its charge; and a limit that
 * admits less than they cost fails the load cleanly. */
static void test_set_charge()
{
  const int n = 2000;
  const Bytes each = setsFile(n, true), shared = setsFile(n, false);
  size_t heapEach = 0, heapShared = 0;
  test_assert(loadUnder(each, uint64_t(1) << 31, &heapEach).ok);
  test_assert(loadUnder(shared, uint64_t(1) << 31, &heapShared).ok);
  const uint64_t chargeEach = chargeOf(each), chargeShared = chargeOf(shared);
  const double heapPerSet = (double(heapEach) - double(heapShared)) / n;
  const double chargePerSet = (double(chargeEach) - double(chargeShared)) / n;
  fprintf(stderr, "a set each: %.0f bytes of heap and %.0f charged a set, over one shared set\n",
          heapPerSet, chargePerSet);
  test_assert(heapPerSet <= 1.5 * chargePerSet);
  const LoadUnder under = loadUnder(each, chargeShared + uint64_t(0.6 * heapPerSet * n));
  test_assert(under.ok ? under.issues > 0 : under.code == StatusCode::OutOfRange);
}
/* One schema of 2,000 fields, named by 300 blocks whose payloads set none: what the slots
 * take is charged to the load, which a small limit then refuses. */
static void test_slots_charged()
{
  CustomIoDoc d;
  Vector<PropertyDef> defs;
  for (int i = 0; i < 2000; i++) {
    defs.append(PropertyDef::floatProp("f" + std::to_string(i)));
  }
  Result<FieldLayout> layout = FieldLayout::make(d.rt, kCustomPropertiesType, std::move(defs));
  must(layout.status());
  Values v;
  v.values.resize(2000);
  BlockWriter out(*d.lib);
  out.fields(*layout, v);
  Result<BlockPayload> p = PayloadAccess::take(out, 1);
  must(p.status());
  for (int i = 0; i < 300; i++) {
    attachOpaque(*d.lib, d.object(("o" + std::to_string(i)).c_str()), *p);
  }
  SaveReport report;
  Result<Bytes> file = saveLibrary(*d.lib, &report);
  must(file.status());
  const uint64_t slots = 300ull * 2000 * sizeof(custom::Slot);
  for (const uint64_t limit : {report.loadBytes + slots / 4, report.loadBytes + 2 * slots + (8u << 20)}) {
    Library lib(&d.rt);
    Context ctx(&d.rt, &lib, d.ctx->root());
    LoadOptions options;
    options.limits.maxBytes = limit;
    Result<LoadReport> r = loadLibrary(ctx, view(*file), options);
    if (limit < report.loadBytes + slots) {
      test_assert(!r.ok() ? r.status().code() == StatusCode::OutOfRange : r->issues.total > 0);
    } else {
      must(r.status());
      test_assert(r->issues.total == 0);
    }
  }
}

int main()
{
  test_payload_damage();
  test_file_damage();
  test_many_fields();
  test_a_set_per_block();
  test_slots_charged();
  test_set_charge();
  return test_end();
}

/* Counts what operator new hands out (gNewBytes), with the size in a header before it. */
void *operator new(size_t size)
{
  void *p = std::malloc(size + 16);
  if (!p) {
    std::abort();
  }
  *static_cast<size_t *>(p) = size;
  gNewBytes += int64_t(size);
  return static_cast<char *>(p) + 16;
}
void *operator new[](size_t size)
{
  return operator new(size);
}
void operator delete(void *p) noexcept
{
  if (p) {
    char *base = static_cast<char *>(p) - 16;
    gNewBytes -= int64_t(*reinterpret_cast<size_t *>(base));
    std::free(base);
  }
}
void operator delete[](void *p) noexcept
{
  operator delete(p);
}
void operator delete(void *p, size_t) noexcept
{
  operator delete(p);
}
void operator delete[](void *p, size_t) noexcept
{
  operator delete(p);
}