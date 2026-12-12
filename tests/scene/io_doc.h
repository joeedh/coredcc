#pragma once

/* Documents that are saved and loaded, and payloads made by hand. */

#include "command_doc.h"

#include "coredcc/api/library_io.h"
#include "coredcc/lib/payload_access.h"
#include "coredcc/lib/read_fields.h"
#include "coredcc/lib/unread_access.h"
#include "coredcc/scene/object_layouts.h"
#include "coredcc/scene/payload_fields.h"

#include <cstring>
#include <string>

namespace scene_test {

using Bytes = Vector<uint8_t>;
using detail::PayloadAccess;

inline std::span<const uint8_t> view(const Bytes &b)
{
  return std::span<const uint8_t>(b.data(), size_t(b.size()));
}
inline bool same(const Bytes &a, const Bytes &b)
{
  return a.size() == b.size() && memcmp(a.data(), b.data(), size_t(a.size())) == 0;
}
inline bool sameBits(double a, double b)
{
  return memcmp(&a, &b, sizeof(a)) == 0;
}
inline Bytes save(const Library &lib)
{
  SaveReport report;
  Result<Bytes> b = saveLibrary(lib, &report);
  must(b.status());
  test_assert(report.issues.total == 0);
  return *b;
}

/* A transform type with a channel of each kind. `version` 1 has other channels: `size` is
 * an Int, `count` a Float, `mode` has other items and numbers, and `extra` isn't there.
 */
inline TransformTypeInfo everyKind(int version)
{
  TransformTypeInfo info;
  info.name = "io.type";
  info.channels.append(PropertyDef::boolProp("on"));
  PropertyDef size =
      version ? PropertyDef::intProp("size") : PropertyDef::floatProp("size");
  info.channels.append(size);
  info.channels.append(version ? PropertyDef::floatProp("count")
                               : PropertyDef::intProp("count"));
  const int base = version ? 20 : 0;
  PropertyDef mode = PropertyDef::enumProp("mode");
  if (!version) {
    mode.item("ONE", 1)
        .item("TWO", 2)
        .item("THREE", 3)
        .defaultValue(PropValue::ofEnum(1));
  } else {
    mode.item("TWO", base + 2)
        .item("ONE", base + 1)
        .defaultValue(PropValue::ofEnum(base + 2));
  }
  info.channels.append(std::move(mode));
  if (!version) {
    info.channels.append(PropertyDef::vecProp("extra", 3));
  }
  info.channels.append(PropertyDef::vecProp("at", 2));
  info.channels.append(PropertyDef::vecProp("four", 4));
  info.channels.append(PropertyDef::quatProp("turn"));
  return info;
}

struct IoDoc : CommandDoc {
  IoDoc()
  {
    lib->setAuditRelations(true);
  }
  void addEveryKind(int version = 0, const char *name = "io.type")
  {
    const std::string implName = std::string(name) + "#impl";
    const char *impl = implName.c_str();
    must(registerImpl<TransformModel, FnModel>(rt, impl));
    FnModel *m = litestl::alloc::New<FnModel>("FnModel");
    m->fn = [](const EvalContext &, const TransformState &p) { return p; };
    Result<Owned<TransformModel>> owned = own<TransformModel>(rt, impl, m);
    must(owned.status());
    TransformTypeInfo info = everyKind(version);
    info.name = name;
    must(rt.ext<TransformRegistry>().add(std::move(info), std::move(owned).value()).status());
  }
  BlockHandle byName(const char *name)
  {
    BlockHandle found;
    lib->forEach([&](BlockHandle h, const Datablock &b) {
      if (strcmp(b.name().c_str(), name) == 0 && b.state() == BlockState::Live) {
        found = h;
      }
    });
    return found;
  }
};

/* Loads into a library of its own. */
struct Loaded {
  Library lib;
  Context ctx;
  LoadReport report;

  Loaded(IoDoc &d, const Bytes &bytes, int64_t issues = 0)
      : lib(&d.rt), ctx(&d.rt, &lib, d.ctx->root())
  {
    lib.setAuditRelations(true);
    Result<LoadReport> r = loadLibrary(ctx, view(bytes));
    must(r.status());
    report = *r;
    for (const IoIssue &i : report.issues.first) {
      if (issues == 0) {
        printf("issue: %s\n", i.why.toString().c_str());
      }
    }
    test_assert(report.issues.total == issues);
    ctx.setScene(byName("Scene"));
  }
  BlockHandle byName(const char *name) const
  {
    BlockHandle found;
    lib.forEach([&](BlockHandle h, const Datablock &b) {
      if (strcmp(b.name().c_str(), name) == 0 && b.state() == BlockState::Live) {
        found = h;
      }
    });
    return found;
  }
  Object &obj(const char *name) const
  {
    const BlockHandle h = byName(name);
    test_assert(bool(h));
    return *static_cast<Object *>(lib.get(h)->clientData());
  }
  Scene &sc() const
  {
    return *Scene::of(lib, byName("Scene"));
  }
};

inline bool sameChannels(const ChannelBlock &a, const ChannelBlock &b)
{
  bool same = a.size() == b.size();
  for (int i = 0; i < a.size() && same; i++) {
    same = sameBits(a.get(i), b.get(i));
  }
  return same;
}

/* Entries of a build that doesn't exist, for a payload of named entries (a Scene's). */
struct Fields {
  IoDoc &d;
  BlockWriter out;
  Vector<BlockEntry> fields;

  explicit Fields(IoDoc &doc) : d(doc), out(*doc.lib)
  {
  }
};

/* Values by field, with a pointer's cell, given back as set. */
class ValuesView final : public FieldView {
public:
  Vector<PropValue> values;
  Vector<RefCell> cellOf;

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
  std::span<const RefCell> cells(int i) const override
  {
    return cellOf[i].isNull() ? std::span<const RefCell>()
                              : std::span<const RefCell>(&cellOf[i], 1);
  }
  bool set(int i, const PropValue &v) override
  {
    values[i] = v;
    return true;
  }
  void unset(int i) override
  {
    values[i] = PropValue();
  }
};

/* The def a value of a build that doesn't exist was written with: of its type. */
inline PropertyDef defOf(const char *name, const PropValue &v)
{
  switch (v.type()) {
  case PropValue::Type::Bool:
    return PropertyDef::boolProp(name);
  case PropValue::Type::Int:
    return PropertyDef::intProp(name);
  case PropValue::Type::String:
    return PropertyDef::stringProp(name);
  case PropValue::Type::Vec2:
    return PropertyDef::vecProp(name, 2);
  case PropValue::Type::Vec3:
    return PropertyDef::vecProp(name, 3);
  case PropValue::Type::Vec4:
    return PropertyDef::vecProp(name, 4);
  case PropValue::Type::Quat:
    return PropertyDef::quatProp(name);
  case PropValue::Type::List:
    return PropertyDef::listProp(name, PropertyDef::floatProp("item"));
  default:
    return PropertyDef::floatProp(name);
  }
}

/* An object's payload in the form this build writes (version 2), made by hand: fields of
 * defs given here, under the record type name `record`, with kept fields of other builds
 * before them (keep, plain). */
struct ObjectFields {
  IoDoc &d;
  std::string record;
  Vector<PropertyDef> defs;
  ValuesView view;
  UnreadFields kept;

  explicit ObjectFields(IoDoc &doc, std::string rec = "coredcc.Object:core.transform.trs:0")
      : d(doc), record(std::move(rec))
  {
  }
  ObjectFields &field(PropertyDef def, PropValue v, RefCell cell = RefCell())
  {
    defs.append(std::move(def));
    view.values.append(std::move(v));
    view.cellOf.append(cell);
    return *this;
  }
  /* A field of the value's type. */
  ObjectFields &value(const char *name, PropValue v)
  {
    PropertyDef def = defOf(name, v); /* before v is moved from */
    return field(std::move(def), std::move(v));
  }
  /* An Optional pointer field into `target`, whose row is of `kind`. */
  ObjectFields &pointer(const char *name,
                        BlockHandle target,
                        const char *to = kSceneObjectStruct,
                        RefKind kind = RefKind::OptStrong)
  {
    RefCell cell(kind);
    cell.target = d.idOf(target);
    StableRef ref;
    ref.owner = OwnerKey::ofBlock(cell.target);
    ref.type = StructId::of(to);
    return field(PropertyDef::pointerProp(name, StructId::of(to)).access(PropAccess::Optional),
                 PropValue::ofPointer(std::move(ref)),
                 cell);
  }
  /* The fields of `other` as kept fields of this one: written with their defs, and read
   * back through a layout that has none of them. */
  ObjectFields &keep(ObjectFields &other)
  {
    const BlockPayload p = other.payload();
    Result<FieldLayout> none = FieldLayout::make(d.rt, "test.none", Vector<PropertyDef>());
    must(none.status());
    BlockReader in(*d.lib, p);
    ValuesView nothing;
    UnreadFields read;
    in.fields(*none, nothing, read);
    must(in.finished());
    for (const BlockEntry &e : detail::UnreadAccess::view(read)) {
      detail::UnreadAccess::entries(kept).append(e);
    }
    return *this;
  }
  /* Plain values, written without defs. */
  ObjectFields &plain(const char *name, PropValue v)
  {
    BlockEntry e;
    e.name = name;
    e.value = std::move(v);
    Result<UnreadFields> more = kept.withPlain(std::span<const BlockEntry>(&e, 1));
    must(more.status());
    kept = std::move(more).value();
    return *this;
  }
  BlockPayload payload()
  {
    Result<FieldLayout> layout = FieldLayout::make(d.rt, record, defs);
    must(layout.status());
    BlockWriter out(*d.lib);
    out.fields(*layout, view, kept);
    Result<BlockPayload> p = PayloadAccess::take(out, 2);
    must(p.status());
    return p.ok() ? std::move(p).value() : BlockPayload();
  }
};

/* The record name of transform type `type` at `version`. */
inline std::string typedRecord(const char *type, uint32_t version = 0)
{
  return detail::objectRecordName(type, version);
}

/* Whether a block's payload sets a field of the name: its own, or one kept. */
inline bool hasField(Library &lib, BlockHandle h, const char *name)
{
  const Result<BlockPayload> p = writePayload(lib, h);
  must(p.status());
  const Result<FieldValues> v = readPayloadFields(lib, *p);
  must(v.status());
  return v.ok() && v->fields.field(name).has_value();
}

inline Status
readInto(IoDoc &d, const char *type, const BlockPayload &p, BlockHandle *out = nullptr)
{
  const BlockId id{ClientId::of(kCoredccClient), d.rt.newLocalId()};
  Result<BlockHandle> h = d.lib->createWithId(TypeId::of(type), id, "read", nullptr);
  must(h.status());
  const Status s = readPayload(*d.lib, *h, p);
  test_assert(s.ok() == (d.lib->get(*h)->clientData() != nullptr));
  if (out) {
    *out = *h;
  }
  return s;
}

} // namespace scene_test
