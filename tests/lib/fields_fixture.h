#pragma once

/* For the tests of payloads of fields (plan A5, stage F2): a block type, test.Fld, whose
 * provider keeps a bag, its BagRefs and its unread entries, and writes them with
 * BlockWriter::fields through the host's FieldLayout. The host says which shape it writes
 * (fields, named entries, or fields through a FieldView) and reads, so one world can make
 * a payload of one build and read it as another. */

#include "coredcc/lib/field_layout.h"
#include "coredcc/props/pointer_walk.h"
#include "coredcc/lib/unread_access.h"

#include "io_fixture.h"

#include <string>

namespace fields_test {

using namespace coredcc;
using namespace coredcc_test;
using litestl::util::Vector;

struct Fld {
  PropertyBag bag;
  BagRefs refs{RefKind::OptStrong};
  /* What fields() kept, or (the Entries shape) what bag() kept, through UnreadAccess. */
  UnreadFields unread;
};

/* Entries a test puts among the unread ones, as a read would have kept them. */
inline Vector<BlockEntry> &unreadOf(Fld &f)
{
  return detail::UnreadAccess::entries(f.unread);
}

enum class Shape { Fields, Entries, View };

inline PropertyBag bagOf(const FieldLayout &layout)
{
  PropertyBag bag;
  for (int i = 0; i < layout.size(); i++) {
    test_assert(bag.add(layout.def(i)).ok());
  }
  return bag;
}

/* A FieldView over a bag and its refs, as a provider without a bag per block would keep
 * one: values in a vector, cells beside them. */
class FldView final : public FieldView {
public:
  FldView(Fld &f) : f_(f)
  {
  }
  int count() const override
  {
    return f_.bag.size();
  }
  bool isSet(int i) const override
  {
    return f_.refs.isSet(f_.bag, i);
  }
  PropValue stored(int i) const override
  {
    const PropertyDef &def = f_.bag.def(i);
    if (def.holdsPointer()) {
      return f_.refs.value(f_.bag, i);
    }
    if (def.kind() == PropKind::Enum && (def.isDynamic() || def.hasItemsAtRunTime())) {
      return storedValue(f_.bag.resolvedDef(i), f_.bag.value(i));
    }
    return f_.bag.value(i);
  }
  std::span<const RefCell> cells(int i) const override
  {
    cells_.clear();
    const PropertyDef &def = f_.bag.def(i);
    if (!def.holdsPointer()) {
      return {};
    }
    visitPointers(f_.refs.value(f_.bag, i), [&](const StableRef &r) {
      if (r.owner.kind == OwnerKey::Kind::Block) {
        RefCell c(RefKind::OptStrong);
        c.target = r.owner.block;
        cells_.append(c);
      }
      return true;
    });
    return {cells_.data(), size_t(cells_.size())};
  }
  bool set(int i, const PropValue &value) override
  {
    sets++;
    const PropertyDef &def = f_.bag.def(i);
    return (def.holdsPointer() ? f_.refs.set(f_.bag, def.apiName().c_str(), value)
                               : f_.bag.set(def.apiName().c_str(), value))
        .ok();
  }
  void unset(int i) override
  {
    f_.refs.reset(f_.bag, f_.bag.def(i).apiName().c_str()).ignore();
  }
  int sets = 0;

private:
  Fld &f_;
  mutable Vector<RefCell> cells_;
};

struct FldHost {
  Runtime *rt = nullptr;
  FieldLayout layout;
  Shape write = Shape::Fields;
  Shape read = Shape::Fields;
  litestl::util::function<void(BlockReader &)> onDeserialize;
  /** After the read, as deserialize returns. */
  litestl::util::function<void(BlockReader &, Fld &)> afterRead;
  litestl::util::function<void(BlockWriter &)> onSerialize;
};

struct FldProvider {
  FldHost *host = nullptr;

  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    Fld *f = static_cast<Fld *>(b.clientData());
    if (!f) {
      return; /* a record made for readPayload, not read yet */
    }
    f->refs.forEachRef(v);
    f->unread.forEachCell([&](RefCell &c) { v.visit(c); });
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<Fld *>(b.clientData()));
  }
  Status serialize(const Datablock &b, BlockWriter &out) const
  {
    Fld *f = static_cast<Fld *>(b.clientData());
    const UnreadFields &unread = f->unread;
    if (host->onSerialize) {
      host->onSerialize(out);
    }
    switch (host->write) {
    case Shape::Fields:
      out.fields(host->layout, f->bag, f->refs, unread);
      break;
    case Shape::Entries:
      out.bag(f->bag, f->refs, detail::UnreadAccess::view(unread));
      break;
    case Shape::View: {
      const FldView view(*f);
      out.fields(host->layout, view, unread);
      break;
    }
    }
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Fld *f = litestl::alloc::New<Fld>("Fld");
    f->bag = bagOf(host->layout);
    in.setData(f);
    if (host->onDeserialize) {
      host->onDeserialize(in);
    }
    switch (host->read) {
    case Shape::Fields:
      in.fields(host->layout, f->bag, f->refs, f->unread);
      break;
    case Shape::Entries:
      in.bag(f->bag, f->refs, unreadOf(*f));
      break;
    case Shape::View: {
      FldView view(*f);
      in.fields(host->layout, view, f->unread);
      break;
    }
    }
    if (host->afterRead) {
      host->afterRead(in, *f);
    }
    return Status();
  }
  static lbt::Struct<FldProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<FldProvider>("test::FldProvider", sizeof(FldProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    return st;
  }
};

inline const TypeId kFld = TypeId::of("test.Fld");
inline const StructId kMesh = StructId::of("acme.Mesh");

inline void registerFld(Runtime &rt, FldHost &host, uint32_t version = 2)
{
  host.rt = &rt;
  const char *impl = "test.Fld#provider";
  test_assert((registerImpl<BlockProvider, FldProvider>(rt, impl).ok()));
  FldProvider *p = litestl::alloc::New<FldProvider>("provider");
  p->host = &host;
  Result<Owned<BlockProvider>> owned = own<BlockProvider>(rt, impl, p);
  BlockTypeInfo info;
  info.name = "test.Fld";
  info.client = ClientId::of(kCoredccClient);
  info.payloadVersion = version;
  test_assert(owned.ok() &&
              rt.ext<BlockTypeRegistry>().add(info, std::move(owned).value()).ok());
}

inline PropertyDef optPointer(const char *name)
{
  return PropertyDef::pointerProp(name, kMesh).access(PropAccess::Optional);
}

/* One def of every kind a bag holds. */
inline Vector<PropertyDef> everyKind()
{
  Vector<PropertyDef> d;
  d.append(PropertyDef::boolProp("on"));
  d.append(PropertyDef::intProp("count"));
  d.append(PropertyDef::floatProp("size").range(0, 10));
  d.append(PropertyDef::stringProp("label"));
  d.append(PropertyDef::bytesProp("blob"));
  d.append(PropertyDef::vecProp("at", 2));
  d.append(PropertyDef::vecProp("pos", 3));
  d.append(PropertyDef::vecProp("color", 4));
  d.append(PropertyDef::quatProp("rot"));
  d.append(PropertyDef::mat4Prop("xform"));
  d.append(PropertyDef::enumProp("mode").item("A", 0).item("B", 1).item("C", 5));
  d.append(PropertyDef::flagsProp("bits").item("X", 1).item("Y", 4));
  d.append(PropertyDef::enumProp("kind").item("BASE", 0).dynamic(
      [](PropertyDef &def, const void *) { def.item("RUN", 7); }));
  d.append(optPointer("target"));
  d.append(PropertyDef::listProp("ints", PropertyDef::intProp("i")));
  d.append(PropertyDef::listProp("links", optPointer("link")));
  Vector<PropertyDef> inner;
  inner.append(PropertyDef::floatProp("x"));
  inner.append(PropertyDef::stringProp("tag"));
  Vector<PropertyDef> pair;
  pair.append(optPointer("a"));
  pair.append(PropertyDef::intProp("n"));
  pair.append(PropertyDef::structProp("inner", std::move(inner)));
  d.append(PropertyDef::structProp("pair", std::move(pair)));
  Vector<PropertyDef> stop;
  stop.append(PropertyDef::floatProp("position"));
  stop.append(PropertyDef::enumProp("mode").item("A", 0).item("B", 1));
  d.append(PropertyDef::listProp("stops", PropertyDef::structProp("stop", std::move(stop))));
  /* Required: a save that nulls its row leaves it not set, never unread. A list's item and
   * a struct value's field can't be (a Pointer item def or field must be Optional). */
  d.append(PropertyDef::pointerProp("need", kMesh));
  return d;
}

inline FieldLayout layoutOf(const Runtime &rt, Vector<PropertyDef> defs)
{
  Result<FieldLayout> l = FieldLayout::make(rt, "test.Fld", std::move(defs));
  if (!l.ok()) {
    fprintf(stderr, "layout: %s\n", l.status().message());
  }
  test_assert(l.ok());
  return l.ok() ? std::move(l).value() : FieldLayout();
}

inline litestl::util::string ls(const char *s)
{
  return litestl::util::string(s);
}

inline PropValue list(std::initializer_list<PropValue> items)
{
  Vector<PropValue> v;
  for (const PropValue &p : items) {
    v.append(p);
  }
  return PropValue::ofList(std::move(v));
}

inline PropValue structOf(std::initializer_list<std::pair<const char *, PropValue>> fields)
{
  Vector<PropValue::Field> f;
  for (const auto &p : fields) {
    f.append({ls(p.first), p.second});
  }
  return PropValue::ofStruct(std::move(f));
}

/* A world with things to point at, test.Fld, and the Doc types. */
struct FldWorld : IoWorld {
  FldHost fld;

  explicit FldWorld(Vector<PropertyDef> defs = everyKind(), uint32_t version = 2)
  {
    registerFld(rt, fld, version);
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
  /* Sets a field, through the refs if it holds pointers. */
  void set(BlockHandle h, const char *name, const PropValue &v)
  {
    Fld &x = f(h);
    const int i = x.bag.indexOf(name);
    test_assert(i >= 0);
    const Status s = x.bag.def(i).holdsPointer() ? x.refs.set(x.bag, name, v)
                                                  : x.bag.set(name, v);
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
  /* Writes h's payload and reads it into a new block. */
  Result<BlockHandle> through(BlockHandle h, const char *name, BlockPayload *saved = nullptr)
  {
    Result<BlockPayload> p = writePayload(lib, h);
    if (!p.ok()) {
      return p.status();
    }
    Result<BlockHandle> back = lib.create(kFld, name, nullptr);
    test_assert(back.ok());
    CDCC_TRY(readPayload(lib, *back, *p));
    if (saved) {
      *saved = std::move(p).value();
    }
    return back;
  }
};

inline bool sameValue(const PropValue &a, const PropValue &b)
{
  if (a == b) {
    return true;
  }
  fprintf(stderr, "values differ (%s, %s)\n", propValueTypeName(a.type()),
          propValueTypeName(b.type()));
  return false;
}

} // namespace fields_test
