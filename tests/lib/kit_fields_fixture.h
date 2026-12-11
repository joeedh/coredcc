#pragma once

/* For the tests of stage F4 of plan A5: test.Fld (fields_fixture.h) registered by a kit,
 * `acme`, so that a file saved with it can be loaded without it, read with readFields, and
 * resolved once the kit is there. */

#include "coredcc/base/kit.h"
#include "coredcc/lib/read_fields.h"

#include <cstring>

#include "fields_fixture.h"

namespace fields_test {

inline constexpr uint32_t kAcmeVersion = 3;

struct KitWorld : IoWorld {
  FldHost fld;

  /* Without the kit, when `kit` is false: test.Fld isn't registered. */
  explicit KitWorld(bool kit = true, uint32_t version = kAcmeVersion, Vector<PropertyDef> defs = everyKind())
  {
    if (kit) {
      addKit(version, std::move(defs));
    }
  }
  void addKit(uint32_t version = kAcmeVersion, Vector<PropertyDef> defs = everyKind())
  {
    KitDef def("acme");
    def.version(version).registerFn([this](Runtime &r) {
      registerFld(r, fld);
      return Status();
    });
    Result<const Kit *> k = rt.kits().add(std::move(def));
    if (!k.ok()) {
      fprintf(stderr, "kit: %s\n", k.status().message());
    }
    test_assert(k.ok());
    fld.layout = layoutOf(rt, std::move(defs));
  }
  BlockHandle make(const char *name)
  {
    Fld *f = litestl::alloc::New<Fld>("Fld");
    f->bag = bagOf(fld.layout);
    Result<BlockHandle> h = lib.create(kFld, name, f);
    test_assert(h.ok());
    return h.ok() ? *h : BlockHandle();
  }
  Fld &f(BlockHandle h) const
  {
    return *static_cast<Fld *>(lib.get(h)->clientData());
  }
  void set(BlockHandle h, const char *name, const PropValue &v)
  {
    Fld &x = f(h);
    const int i = x.bag.indexOf(name);
    test_assert(i >= 0);
    const Status s = x.bag.def(i).holdsPointer() ? x.refs.set(x.bag, name, v) : x.bag.set(name, v);
    if (!s.ok()) {
      fprintf(stderr, "set %s: %s\n", name, s.message());
    }
    test_assert(s.ok());
    lib.noteRefsChanged();
  }
  PropValue get(BlockHandle h, const char *name) const
  {
    const Fld &x = f(h);
    const int i = x.bag.indexOf(name);
    return i < 0 ? PropValue() : x.refs.value(x.bag, i);
  }
  bool isSet(BlockHandle h, const char *name) const
  {
    const Fld &x = f(h);
    const int i = x.bag.indexOf(name);
    return i >= 0 && x.refs.isSet(x.bag, i);
  }
  /* The only block of test.Fld. */
  BlockHandle fldBlock() const
  {
    BlockHandle found;
    lib.forEach([&](BlockHandle h, const Datablock &b) {
      if (b.type() == kFld || std::string_view(b.placeholderType().c_str()) == "test.Fld") {
        found = h;
      }
    });
    return found;
  }
};

inline const char *const kEveryName[] = {"on",  "count", "size",  "blob", "at",     "pos",
                                         "color", "rot", "xform", "mode", "bits",   "kind",
                                         "target", "ints", "links", "pair", "stops", "need"};

/* Every field but `label` set, with pointers into two Doc blocks. */
inline BlockHandle fillEveryKind(KitWorld &w, BlockHandle a, BlockHandle b)
{
  const BlockHandle h = w.make("h");
  const uint8_t blob[4] = {0, 0xff, 7, 0};
  double m[16];
  for (int i = 0; i < 16; i++) {
    m[i] = i * 0.5 - 3;
  }
  w.set(h, "on", PropValue::ofBool(true));
  w.set(h, "count", PropValue::ofInt(-1234567890123));
  w.set(h, "size", PropValue::ofFloat(2.5));
  w.set(h, "blob", PropValue::ofBytes(blob));
  w.set(h, "at", PropValue::ofVec2(1, -2));
  w.set(h, "pos", PropValue::ofVec3(1e-300, 0, -0.0));
  w.set(h, "color", PropValue::ofVec4(0.1, 0.2, 0.3, 1));
  w.set(h, "rot", PropValue::ofQuat(0, 0, 0, 1));
  w.set(h, "xform", PropValue::ofComponents(PropValue::Type::Mat4, m));
  w.set(h, "mode", PropValue::ofEnum(5));
  w.set(h, "bits", PropValue::ofFlags(1 | 4));
  w.set(h, "kind", PropValue::ofEnum(7)); /* an item the dynamic hook adds */
  w.set(h, "target", pointerTo(w.id(a)));
  w.set(h, "ints", list({PropValue::ofInt(3), PropValue::ofInt(-4)}));
  w.set(h, "links", list({pointerTo(w.id(a)), PropValue(), pointerTo(w.id(b), "faces")}));
  w.set(h,
        "pair",
        structOf({{"a", pointerTo(w.id(b))},
                  {"n", PropValue::ofInt(9)},
                  {"inner", structOf({{"x", PropValue::ofFloat(0.5)}, {"tag", PropValue::ofString("t")}})}}));
  w.set(h,
        "stops",
        list({structOf({{"position", PropValue::ofFloat(0.25)}, {"mode", PropValue::ofEnum(1)}}),
              structOf({{"position", PropValue::ofFloat(1)}, {"mode", PropValue::ofEnum(0)}})}));
  w.set(h, "need", pointerTo(w.id(b)));
  w.root(h);
  return h;
}

/* A saved file's header and chunks, to change one and build it again. */
inline FileBuilder split(const Bytes &file)
{
  FileBuilder out;
  BytesReader in(view(file).subspan(sizeof(detail::libio::kMagic)));
  out.version = in.u32();
  out.minReader = in.u32();
  in.u64();
  const uint32_t n = in.u32();
  for (uint32_t i = 0; i < n; i++) {
    FileBuilder::Chunk c;
    c.tag = in.u32();
    c.flags = in.u32();
    c.raw = in.u64();
    const uint64_t stored = in.u64();
    const std::span<const uint8_t> b = in.raw(size_t(stored));
    c.bytes.resize(b.size());
    memcpy(c.bytes.data(), b.data(), b.size());
    out.chunks.push_back(std::move(c));
  }
  test_assert(in.ok());
  return out;
}

inline FileBuilder::Chunk *chunkOf(FileBuilder &f, uint32_t tag)
{
  for (FileBuilder::Chunk &c : f.chunks) {
    if (c.tag == tag) {
      return &c;
    }
  }
  return nullptr;
}

} // namespace fields_test
