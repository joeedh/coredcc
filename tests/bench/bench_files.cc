/* Library files (docs/plans/2026-12-11-a5-schemas-and-custom-props.md, §8 and "F0
 * results"): a library of N blocks of one type whose payload is a bag of 12 fields, saved
 * and loaded. Not a test: run it on an idle machine, with the tool, which builds it
 * first.
 *
 *   node tools/bench.mjs files [-- [--count N] [--reps R] [--seed S]]
 *
 * For each payload shape: the file's bytes as stored and as they would be with nothing
 * compressed, what a block's payload holds, the save and the load (median and best of R),
 * the litestl heap the loaded library holds, and what one block's snapshot takes.
 *
 * The shape is a parameter (Shape): named entries (BlockWriter::bag), fields of a schema
 * (BlockWriter::fields with the bag), and the same fields from a provider that keeps plain
 * C++ members and gives a FieldView, so it has no bag per block. The 12 defs are
 * widgetDefs() and the data is fillWidget(): every shape shares them. For fields, the file
 * is also loaded by two other builds: one whose defs differ in one field's name, and one whose
 * defs differ in one field's UI name. Both take the matchFields path. */

#include "coredcc/api/context.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/base/runtime.h"
#include "coredcc/command/block_snapshot.h"
#include "coredcc/command/snapshot_store.h"
#include "coredcc/lib/bag_refs.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/field_layout.h"
#include "coredcc/lib/io/format.h"
#include "coredcc/lib/io/library_io.h"
#include "coredcc/lib/io/load.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/registry.h"
#include "coredcc/props/bag.h"
#include "coredcc/props/def.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace coredcc;
using litestl::util::Vector;
namespace lbt = litestl::binding::types;

namespace {

void must(const Status &s, const char *what)
{
  if (!s.ok()) {
    fprintf(stderr, "%s failed: %s\n", what, s.message());
    exit(1);
  }
}

template <class Fn> double timeOf(Fn &&fn)
{
  const auto from = std::chrono::steady_clock::now();
  fn();
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                   from)
      .count();
}

struct SplitMix64 {
  uint64_t state;
  uint64_t next()
  {
    state += 0x9E3779B97F4A7C15ull;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  /** Uniform in [lo, hi). */
  double uniform(double lo, double hi)
  {
    return lo + (hi - lo) * double(next() >> 11) * 0x1p-53;
  }
  uint32_t below(uint32_t n)
  {
    return uint32_t(next() % n);
  }
};

/* ---- the type: its 12 defs, its data, and the shapes it can be written in ---- */

/** How a payload holds the fields. */
enum class Shape { Entries, Fields, View };
const Shape kShapes[] = {Shape::Entries, Shape::Fields, Shape::View};

const char *shapeName(Shape s)
{
  switch (s) {
  case Shape::Entries:
    return "named entries (BlockWriter::bag)";
  case Shape::Fields:
    return "fields of a schema (BlockWriter::fields, a bag)";
  case Shape::View:
    return "fields of a schema (BlockWriter::fields, a FieldView of C++ members)";
  }
  return "?";
}

constexpr const char *kWidget = "bench.Widget";

/** Which build's defs: this one's; one where `label` is called `title`; one where `label`
 * has another UI name, which changes only the field's meta (§8's third row). */
enum class Defs { Same, Renamed, UiName };

/** A material-like set of 12 fields, as the build `defs` has them. */
Vector<PropertyDef> widgetDefs(Defs defs = Defs::Same)
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::floatProp("size").range(0, 1000));
  d.append(PropertyDef::floatProp("roughness").range(0, 1));
  d.append(PropertyDef::floatProp("metallic").range(0, 1));
  d.append(
      PropertyDef::floatProp("ior").range(1, 3).defaultValue(PropValue::ofFloat(1.45)));
  d.append(
      PropertyDef::intProp("samples").range(1, 4096).defaultValue(PropValue::ofInt(64)));
  d.append(PropertyDef::boolProp("visible"));
  d.append(
      PropertyDef::enumProp("mode").item("SURFACE", 0).item("VOLUME", 1).item("HAIR", 2));
  PropertyDef label = PropertyDef::stringProp(defs == Defs::Renamed ? "title" : "label");
  if (defs == Defs::UiName) {
    label.uiName("Title");
  }
  d.append(std::move(label));
  d.append(PropertyDef::vecProp("offset", 3));
  d.append(PropertyDef::vecProp("color", 4).subtype(PropSubtype::Color));
  d.append(PropertyDef::pointerProp("link", StructId::of(kWidget))
               .access(PropAccess::Optional));
  d.append(PropertyDef::listProp("weights", PropertyDef::floatProp("w")));
  return d;
}

struct Widget {
  PropertyBag bag;
  BagRefs refs;
  Vector<BlockEntry> unread;
};

PropertyBag newBag(Defs defs = Defs::Same)
{
  PropertyBag bag;
  for (const PropertyDef &def : widgetDefs(defs)) {
    must(bag.add(def), "PropertyBag::add");
  }
  return bag;
}

/** Block i's values, all 12 set. `link` is the block its pointer is into. */
void fillWidget(Widget &w, size_t i, SplitMix64 &r, const BlockId &link)
{
  PropertyBag &b = w.bag;
  must(b.set("size", PropValue::ofFloat(r.uniform(0.01, 100))), "size");
  must(b.set("roughness", PropValue::ofFloat(r.uniform(0, 1))), "roughness");
  must(b.set("metallic", PropValue::ofFloat(r.uniform(0, 1))), "metallic");
  must(b.set("ior", PropValue::ofFloat(r.uniform(1, 2.5))), "ior");
  must(b.set("samples", PropValue::ofInt(1 + int64_t(r.below(1024)))), "samples");
  must(b.set("visible", PropValue::ofBool(r.below(8) != 0)), "visible");
  must(b.set("mode", PropValue::ofEnum(int64_t(r.below(3)))), "mode");
  const std::string label =
      "Part." + std::to_string(i) + "." + std::to_string(r.below(100));
  must(b.set("label", PropValue::ofString(label)), "label");
  must(b.set(
           "offset",
           PropValue::ofVec3(r.uniform(-10, 10), r.uniform(-10, 10), r.uniform(-10, 10))),
       "offset");
  must(b.set("color",
             PropValue::ofVec4(r.uniform(0, 1), r.uniform(0, 1), r.uniform(0, 1), 1.0)),
       "color");
  StableRef ref;
  ref.owner = OwnerKey::ofBlock(link);
  ref.type = StructId::of(kWidget);
  must(w.refs.set(b, "link", PropValue::ofPointer(std::move(ref))), "link");
  Vector<PropValue> weights;
  for (uint32_t k = 2 + r.below(4); k > 0; k--) {
    weights.append(PropValue::ofFloat(r.uniform(0, 1)));
  }
  must(b.set("weights", PropValue::ofList(std::move(weights))), "weights");
}

/** Shape::View's data: the 12 fields as C++ members, as a host's table of fields keeps
 * them, and a bit per field that is set. */
struct PlainWidget {
  double size = 0, roughness = 0, metallic = 0, ior = 1.45;
  int64_t samples = 64;
  bool visible = false;
  int64_t mode = 0;
  litestl::util::string label;
  double offset[3] = {}, color[4] = {};
  RefCell link{RefKind::OptStrong};
  Vector<double> weights;
  uint32_t set = 0;
  Vector<BlockEntry> unread;
};

/** A PlainWidget's fields, in widgetDefs' order. */
class PlainView final : public FieldView {
public:
  explicit PlainView(PlainWidget &w) : w_(w)
  {
  }
  int count() const override
  {
    return 12;
  }
  bool isSet(int i) const override
  {
    return w_.set >> i & 1;
  }
  PropValue stored(int i) const override
  {
    switch (i) {
    case 0:
      return PropValue::ofFloat(w_.size);
    case 1:
      return PropValue::ofFloat(w_.roughness);
    case 2:
      return PropValue::ofFloat(w_.metallic);
    case 3:
      return PropValue::ofFloat(w_.ior);
    case 4:
      return PropValue::ofInt(w_.samples);
    case 5:
      return PropValue::ofBool(w_.visible);
    case 6:
      return PropValue::ofEnum(w_.mode);
    case 7:
      return PropValue::ofString(w_.label.c_str());
    case 8:
      return PropValue::ofVec3(w_.offset[0], w_.offset[1], w_.offset[2]);
    case 9:
      return PropValue::ofVec4(w_.color[0], w_.color[1], w_.color[2], w_.color[3]);
    case 10: {
      if (w_.link.isNull()) {
        return PropValue();
      }
      StableRef ref;
      ref.owner = OwnerKey::ofBlock(w_.link.target);
      ref.type = StructId::of(kWidget);
      return PropValue::ofPointer(std::move(ref));
    }
    default:
      return PropValue::ofNumbers({w_.weights.data(), size_t(w_.weights.size())});
    }
  }
  std::span<const RefCell> cells(int i) const override
  {
    return i == 10 && !w_.link.isNull() ? std::span<const RefCell>(&w_.link, 1)
                                        : std::span<const RefCell>();
  }
  bool set(int i, const PropValue &v) override
  {
    switch (i) {
    case 0:
      w_.size = *v.tryFloat();
      break;
    case 1:
      w_.roughness = *v.tryFloat();
      break;
    case 2:
      w_.metallic = *v.tryFloat();
      break;
    case 3:
      w_.ior = *v.tryFloat();
      break;
    case 4:
      w_.samples = *v.tryInt();
      break;
    case 5:
      w_.visible = *v.tryBool();
      break;
    case 6:
      w_.mode = *v.tryEnum();
      break;
    case 7:
      w_.label = *v.tryString();
      break;
    case 8:
      for (int k = 0; k < 3; k++) {
        w_.offset[k] = v.component(k);
      }
      break;
    case 9:
      for (int k = 0; k < 4; k++) {
        w_.color[k] = v.component(k);
      }
      break;
    case 10:
      w_.link.target = v.tryPointer() ? v.tryPointer()->owner.block : BlockId();
      break;
    default:
      w_.weights.clear();
      for (size_t k = 0; k < v.listSize(); k++) {
        w_.weights.append(*v.listItem(k).tryFloat());
      }
    }
    w_.set |= 1u << i;
    return true;
  }
  void unset(int i) override
  {
    if (i == 10) {
      w_.link.target = BlockId();
    }
    w_.set &= ~(1u << i);
  }

private:
  PlainWidget &w_;
};

struct WidgetProvider {
  Shape shape = Shape::Entries;
  FieldLayout layout;
  /** What a read uses, when not `layout`: the other build's, whose defs are `readDefs`. */
  const FieldLayout *readAs = nullptr;
  Defs readDefs = Defs::Same;

  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    Vector<BlockEntry> *unread = nullptr;
    if (shape == Shape::View) {
      PlainWidget *w = static_cast<PlainWidget *>(b.clientData());
      v.visit(w->link);
      unread = &w->unread;
    } else {
      Widget *w = static_cast<Widget *>(b.clientData());
      w->refs.forEachRef(v);
      unread = &w->unread;
    }
    for (BlockEntry &e : *unread) {
      for (RefCell &c : e.refs) {
        v.visit(c);
      }
    }
  }
  void destroy(const Datablock &b)
  {
    if (shape == Shape::View) {
      litestl::alloc::Delete(static_cast<PlainWidget *>(b.clientData()));
    } else {
      litestl::alloc::Delete(static_cast<Widget *>(b.clientData()));
    }
  }
  Status serialize(const Datablock &b, BlockWriter &out) const
  {
    if (shape == Shape::View) {
      PlainWidget *w = static_cast<PlainWidget *>(b.clientData());
      out.fields(layout, PlainView(*w), {w->unread.data(), size_t(w->unread.size())});
      return Status();
    }
    const Widget *w = static_cast<const Widget *>(b.clientData());
    const std::span<const BlockEntry> unread(w->unread.data(), size_t(w->unread.size()));
    if (shape == Shape::Entries) {
      out.bag(w->bag, w->refs, unread);
    } else {
      out.fields(layout, w->bag, w->refs, unread);
    }
    return Status();
  }
  const FieldLayout &reading() const
  {
    return readAs ? *readAs : layout;
  }
  /* Into `w`, which has a new bag. */
  void read(BlockReader &in, Widget &w) const
  {
    if (shape == Shape::Entries) {
      in.bag(w.bag, w.refs, w.unread);
    } else {
      in.fields(reading(), w.bag, w.refs, w.unread);
    }
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    if (shape == Shape::View) {
      PlainWidget *w = litestl::alloc::New<PlainWidget>("bench PlainWidget");
      in.setData(w);
      PlainView view(*w);
      in.fields(reading(), view, w->unread);
      return Status();
    }
    Widget *w = litestl::alloc::New<Widget>("bench Widget");
    w->bag = newBag(readAs ? readDefs : Defs::Same);
    in.setData(w);
    read(in, *w);
    return Status();
  }
  Status assign(const Datablock &b, BlockReader &in)
  {
    if (shape == Shape::View) {
      PlainWidget fresh;
      PlainView view(fresh);
      in.fields(reading(), view, fresh.unread);
      CDCC_TRY(in.finished());
      *static_cast<PlainWidget *>(b.clientData()) = std::move(fresh);
      return Status();
    }
    Widget fresh;
    fresh.bag = newBag(readAs ? readDefs : Defs::Same);
    read(in, fresh);
    CDCC_TRY(in.finished());
    *static_cast<Widget *>(b.clientData()) = std::move(fresh);
    return Status();
  }
  static lbt::Struct<WidgetProvider> *defineBindings()
  {
    auto *st =
        new lbt::Struct<WidgetProvider>("bench::WidgetProvider", sizeof(WidgetProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, assign, MARGS("block", "in"));
    return st;
  }
};

FieldLayout layoutOf(const Runtime &rt, Defs defs)
{
  Result<FieldLayout> l = FieldLayout::make(rt, kWidget, widgetDefs(defs));
  must(l.status(), "FieldLayout::make");
  return std::move(l).value();
}

TypeId addWidgetType(Runtime &rt, Shape shape, WidgetProvider **provider)
{
  must(rt.ext<ApiRegistry>().add(ApiStruct(kWidget)).status(), "ApiRegistry::add");
  const std::string impl = std::string(kWidget) + "#provider";
  must((registerImpl<BlockProvider, WidgetProvider>(rt, impl)), "registerImpl");
  WidgetProvider *p = litestl::alloc::New<WidgetProvider>("bench provider");
  p->shape = shape;
  p->layout = layoutOf(rt, Defs::Same);
  *provider = p;
  Result<Owned<BlockProvider>> owned = own<BlockProvider>(rt, impl, p);
  must(owned.status(), "own");
  BlockTypeInfo info;
  info.name = kWidget;
  info.client = ClientId::of(kCoredccClient);
  info.dataStruct = StructId::of(kWidget);
  must(rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).status(),
       "BlockTypeRegistry::add");
  return TypeId::of(kWidget);
}

/* ---- the file, taken apart ---- */

uint64_t le(const uint8_t *p, int n)
{
  uint64_t v = 0;
  for (int i = n - 1; i >= 0; i--) {
    v = v << 8 | p[i];
  }
  return v;
}

/** A file's chunks and blobs as stored and raw (lib/io/format.h). */
struct FileParts {
  uint64_t stored = 0, raw = 0;
  uint64_t nameStored = 0, nameRaw = 0, blockStored = 0, blockRaw = 0;
  uint64_t schemaStored = 0, schemaRaw = 0;
  uint64_t blobs = 0, blobsLz4 = 0, blobStored = 0, blobRaw = 0;
  uint32_t version = 0;
};

FileParts partsOf(const Vector<uint8_t> &file)
{
  using namespace detail::libio;
  FileParts f;
  const uint8_t *p = file.data();
  f.stored = uint64_t(file.size());
  f.version = uint32_t(le(p + 8, 4));
  const uint32_t chunks = uint32_t(le(p + 24, 4));
  size_t at = kHeaderBytes;
  f.raw = kHeaderBytes + 8;
  for (uint32_t c = 0; c < chunks; c++) {
    const uint32_t tag = uint32_t(le(p + at, 4));
    const uint64_t raw = le(p + at + 8, 8), stored = le(p + at + 16, 8);
    const uint8_t *body = p + at + 24;
    f.raw += 24 + (tag == kTagData ? 0 : raw);
    if (tag == kTagName) {
      f.nameStored = stored;
      f.nameRaw = raw;
    } else if (tag == kTagSchemas) {
      f.schemaStored = stored;
      f.schemaRaw = raw;
    } else if (tag == kTagBlocks) {
      f.blockStored = stored;
      f.blockRaw = raw;
    } else if (tag == kTagData) {
      f.blobs = le(body, 4);
      f.raw += 4;
      size_t b = 4;
      for (uint64_t i = 0; i < f.blobs; i++) {
        const uint64_t bRaw = le(body + b + 1, 8), bStored = le(body + b + 9, 8);
        f.blobsLz4 += body[b] ? 1 : 0;
        f.blobRaw += bRaw;
        f.blobStored += bStored;
        f.raw += kBlobBytes + bRaw;
        b += kBlobBytes + size_t(bStored);
      }
    }
    at += 24 + size_t(stored);
  }
  return f;
}

/* ---- measuring ---- */

double median(std::vector<double> v)
{
  std::sort(v.begin(), v.end());
  const size_t n = v.size();
  return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

void timeLine(const char *what, const std::vector<double> &ms)
{
  printf("  %-46s median %9.2f ms  best %9.2f ms\n",
         what,
         median(ms),
         *std::min_element(ms.begin(), ms.end()));
}

void bytesLine(const char *what, double bytes)
{
  printf("  %-46s %12.0f bytes\n", what, bytes);
}

/** What one block's payload of named entries holds besides the values, from the format
 * (BlockWriter::writeEntry): a u32 count, and per entry the name (u32 length and its
 * bytes), a u8 tag, a u32 count of refs, a u32 index per ref, and a u32 body length. */
void entryOverhead(uint64_t &names, uint64_t &framing)
{
  names = 0;
  framing = 4;
  for (const PropertyDef &def : widgetDefs()) {
    names += 4 + strlen(def.apiName().c_str());
    framing += 1 + 4 + 4 + (def.kind() == PropKind::Pointer ? 4 : 0);
  }
}

void measure(Shape shape, size_t count, int reps, uint64_t seed)
{
  printf("\n%s, %zu blocks\n", shapeName(shape), count);
  Runtime rt;
  WidgetProvider *provider = nullptr;
  const TypeId type = addWidgetType(rt, shape, &provider);
  Library lib(&rt);
  SplitMix64 r{seed};
  std::vector<BlockId> ids(count);
  std::vector<BlockHandle> handles(count);
  for (size_t i = 0; i < count; i++) {
    /* Ids as random as newLocalId's, but the same in every run. */
    ids[i] = BlockId{ClientId::of(kCoredccClient), LocalId{r.next(), r.next()}};
    void *data = nullptr;
    if (shape == Shape::View) {
      data = litestl::alloc::New<PlainWidget>("bench PlainWidget");
    } else {
      Widget *w = litestl::alloc::New<Widget>("bench Widget");
      w->bag = newBag();
      data = w;
    }
    Result<BlockHandle> h = lib.createWithId(type, ids[i], "w" + std::to_string(i), data);
    must(h.status(), "createWithId");
    handles[i] = *h;
    lib.setFlag(*h, BlockFlags::Root, true);
  }
  for (size_t i = 0; i < count; i++) {
    const size_t to = (i + 1 + r.below(uint32_t(count > 1 ? count - 1 : 1))) % count;
    if (shape == Shape::View) {
      /* The same values, through the bag that fills the other shapes. */
      Widget w;
      w.bag = newBag();
      fillWidget(w, i, r, ids[to]);
      PlainView view(*static_cast<PlainWidget *>(lib.get(handles[i])->clientData()));
      for (int k = 0; k < w.bag.size(); k++) {
        view.set(k, w.refs.value(w.bag, k));
      }
    } else {
      fillWidget(*static_cast<Widget *>(lib.get(handles[i])->clientData()), i, r, ids[to]);
    }
  }
  lib.noteRefsChanged();

  /* The save. */
  std::vector<double> saves;
  Vector<uint8_t> file;
  SaveReport report;
  for (int k = 0; k < reps; k++) {
    Result<Vector<uint8_t>> bytes = Vector<uint8_t>();
    saves.push_back(timeOf([&] { bytes = saveLibrary(lib, &report); }));
    must(bytes.status(), "saveLibrary");
    if (k > 0 && (bytes->size() != file.size() ||
                  memcmp(bytes->data(), file.data(), size_t(file.size())) != 0))
    {
      fprintf(stderr, "two saves of one library gave other bytes\n");
      exit(1);
    }
    file = std::move(bytes).value();
  }
  if (report.issues.total != 0 || report.blocks != int64_t(count)) {
    fprintf(stderr, "the save had issues, or left blocks out\n");
    exit(1);
  }

  const FileParts f = partsOf(file);
  uint64_t names = 0, framing = 0;
  entryOverhead(names, framing);
  printf(" the file (CDCCLIB version %u)\n", f.version);
  bytesLine("as stored", double(f.stored));
  bytesLine("with nothing compressed", double(f.raw));
  bytesLine("  NAME chunk, stored", double(f.nameStored));
  bytesLine("  SCHM chunk (schemas), stored", double(f.schemaStored));
  bytesLine("  SCHM chunk, raw", double(f.schemaRaw));
  bytesLine("  BLCK chunk (records), stored", double(f.blockStored));
  bytesLine("  BLCK chunk, raw", double(f.blockRaw));
  bytesLine("  DATA blobs (payloads), stored", double(f.blobStored));
  bytesLine("  DATA blobs, raw", double(f.blobRaw));
  printf("  %-46s %12llu of %llu\n",
         "  payloads lz4-compressed",
         (unsigned long long)f.blobsLz4,
         (unsigned long long)f.blobs);
  printf(" one block's payload\n");
  bytesLine("mean, raw", double(f.blobRaw) / double(count));
  if (shape == Shape::Entries) {
    bytesLine("  field names (u32 length and text)", double(names));
    bytesLine("  entry framing (tags, counts, lengths)", double(framing));
    bytesLine("  values", double(f.blobRaw) / double(count) - double(names + framing));
  }
  bytesLine("its record in BLCK, mean, raw", double(f.blockRaw) / double(count));

  /* The load, each into a new library. */
  std::vector<double> loads;
  LoadOptions options;
  options.limits.maxBytes =
      std::max<uint64_t>(options.limits.maxBytes, report.loadBytes * 2);
  size_t held = 0;
  /* The first block's field i, as the provider of this shape holds it. */
  const auto fieldOf = [&](const Library &in, BlockHandle h, int i) {
    void *data = in.get(h)->clientData();
    if (shape == Shape::View) {
      return PlainView(*static_cast<PlainWidget *>(data)).stored(i);
    }
    const Widget *w = static_cast<const Widget *>(data);
    return w->refs.value(w->bag, i);
  };
  /* Loads into a new library, by the build whose defs are `defs`. */
  const auto loadOnce = [&](Defs defs) {
    Library loaded(&rt);
    const size_t before = litestl::alloc::getMemorySize();
    Result<LoadReport> lr = LoadReport();
    const double ms = timeOf([&] {
      lr = detail::loadLibrary(loaded, {file.data(), size_t(file.size())}, options);
    });
    must(lr.status(), "loadLibrary");
    held = litestl::alloc::getMemorySize() - before;
    if (lr->issues.total != 0 || loaded.size() != int(count) || lr->missingType != 0) {
      fprintf(stderr, "the load had issues, or lost blocks\n");
      exit(1);
    }
    const BlockHandle b = loaded.find(ids[0]);
    for (int i = 0; i < 12; i++) {
      if (!(i == 7 && defs == Defs::Renamed) && !(fieldOf(lib, handles[0], i) == fieldOf(loaded, b, i))) {
        fprintf(stderr, "the load gave another field %d\n", i);
        exit(1);
      }
    }
    return ms;
  };
  for (int k = 0; k < reps; k++) {
    loads.push_back(loadOnce(Defs::Same));
  }
  std::vector<double> renamedLoads, uiNameLoads;
  if (shape != Shape::Entries) {
    for (Defs defs : {Defs::Renamed, Defs::UiName}) {
      const FieldLayout other = layoutOf(rt, defs);
      provider->readAs = &other;
      provider->readDefs = defs;
      for (int k = 0; k < reps; k++) {
        (defs == Defs::Renamed ? renamedLoads : uiNameLoads).push_back(loadOnce(defs));
      }
      provider->readAs = nullptr;
      provider->readDefs = Defs::Same;
    }
  }
  printf(" times (%d runs)\n", reps);
  timeLine("saveLibrary", saves);
  timeLine("loadLibrary, into a new library", loads);
  if (!renamedLoads.empty()) {
    timeLine("  by defs with a field renamed (matchFields)", renamedLoads);
    timeLine("  by defs with a UI name changed (matchFields)", uiNameLoads);
  }
  /* The last load is another build's when there was one: measure memory from a plain load. */
  if (!renamedLoads.empty()) {
    loadOnce(Defs::Same);
  }
  printf(" memory\n");
  bytesLine("litestl heap the loaded library holds", double(held));
  bytesLine("  per block", double(held) / double(count));
  const size_t bagFrom = litestl::alloc::getMemorySize();
  {
    const PropertyBag empty = newBag();
    bytesLine("  of it, a bag of the 12 defs, nothing set",
              double(litestl::alloc::getMemorySize() - bagFrom));
  }

  /* A snapshot of the first 1,000 blocks' before images. */
  const size_t n = std::min<size_t>(count - 1, 1000);
  Context ctx(&rt, &lib, PointerRef());
  BlockSnapshot snap;
  for (size_t i = 0; i < n; i++) {
    must(snap.willChange(ctx, handles[i]), "willChange");
  }
  BlockSnapshot one;
  must(one.willChange(ctx, handles[n]), "willChange");
  SnapshotStore store(rt.secretKey());
  uint64_t chunkBytes = 0;
  for (size_t i = 0; i < n; i++) {
    Result<BlockPayload> p = writePayload(lib, handles[i]);
    must(p.status(), "writePayload");
    Result<ChunkKey> key = store.put({p->bytes.data(), size_t(p->bytes.size())});
    must(key.status(), "SnapshotStore::put");
    chunkBytes += store.sizeOf(*key);
  }
  printf(" a block snapshot (command/block_snapshot.h), before images only\n");
  bytesLine("BlockSnapshot::byteSize of one block", double(one.byteSize()));
  bytesLine("  per block, of 1,000 in one snapshot", double(snap.byteSize()) / double(n));
  bytesLine("  its chunk: SnapshotStore::sizeOf, mean", double(chunkBytes) / double(n));
  snap.discard();
  one.discard();
}

} // namespace

int main(int argc, char **argv)
{
  size_t count = 100000;
  int reps = 7;
  uint64_t seed = 20261211;
  for (int i = 1; i + 1 < argc; i++) {
    if (strcmp(argv[i], "--count") == 0) {
      count = size_t(atoll(argv[i + 1]));
    } else if (strcmp(argv[i], "--reps") == 0) {
      reps = atoi(argv[i + 1]);
    } else if (strcmp(argv[i], "--seed") == 0) {
      seed = uint64_t(atoll(argv[i + 1]));
    }
  }
  count = std::max<size_t>(count, 2);
  reps = std::max(reps, 1);
#if defined(__clang__)
  const char *compiler = "clang " __clang_version__;
#elif defined(_MSC_VER)
  const char *compiler = "MSVC";
#else
  const char *compiler = "other";
#endif
#ifdef NDEBUG
  const char *config = "NDEBUG";
#else
  const char *config = "asserts on";
#endif
  printf("bench_files: %zu blocks, %d runs, seed %llu; %s, %s, %zu-bit\n",
         count,
         reps,
         (unsigned long long)seed,
         compiler,
         config,
         sizeof(void *) * 8);
  for (Shape shape : kShapes) {
    measure(shape, count, reps, seed);
  }
  return 0;
}
