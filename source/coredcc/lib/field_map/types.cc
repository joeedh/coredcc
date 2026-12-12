/* How defs and values map onto litestl field types, and how a file's fields map onto a
 * layout's (lib/field_map.h). With write.cc and read.cc beside it, the only files of coredcc
 * that name a litestl field type. */
#include "coredcc/lib/field_map/common.h"

#include "coredcc/base/runtime.h"
#include "coredcc/base/text.h"
#include "coredcc/props/pointer_walk.h"
#include "coredcc/props/value_io.h"

#include "litestl/io/record_value.h"

#include <charconv>
#include <cstring>
#include <optional>
#include <string>

namespace coredcc::detail {

namespace io = litestl::io;
using litestl::util::Vector;
using namespace fmap;

namespace {

/* ---- types ---- */

/* The pointer's Struct. `target` is the meta of its `type` part: the writer's target
 * (targetMeta), which a pointer whose type is left out has. */
void addPointerType(io::TypeBuilder &b, std::span<const uint8_t> target = {})
{
  b.beginStruct();
  b.field("block").ref();
  b.field("owner").scalar(io::FieldKind::String);
  b.field("ownerId").scalar(io::FieldKind::U64);
  b.field("key").array();
  b.beginStruct();
  b.field("member").scalar(io::FieldKind::String);
  b.field("key").scalar(io::FieldKind::String);
  b.field("handle").scalar(io::FieldKind::I64);
  b.endStruct();
  b.field("type", target).scalar(io::FieldKind::String);
  b.field("typeId").scalar(io::FieldKind::U64);
  b.endStruct();
}

/* A def's target as the meta of its pointer's `type` part: nothing for none; kTargetName
 * and the name, when the Runtime or `t.names` knows one that hashes back to it (and not
 * t.byId); else kTargetId and the id, 8 bytes little-endian. Two targets give two field
 * types. */
Vector<uint8_t> targetMeta(const TypeNames &t, StructId target)
{
  Vector<uint8_t> out;
  if (!target) {
    return out;
  }
  if (const char *name = t.byId ? nullptr : knownName(t.rt, t.names, IdDomain::Struct, target.value)) {
    out.append(kTargetName);
    putBytes(out, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(name), strlen(name)));
    return out;
  }
  out.append(kTargetId);
  for (int i = 0; i < 8; i++) {
    out.append(uint8_t(target.value >> (8 * i)));
  }
  return out;
}

void addComponents(io::TypeBuilder &b, int n)
{
  b.fixedArray(uint64_t(n)).scalar(io::FieldKind::F64);
}

/* The field type of `def`, which holds no Collection. False, with `why`, if it can't be one. */
bool addDefType(io::TypeBuilder &b, const TypeNames &t, const PropertyDef &def, std::string &why)
{
  switch (def.kind()) {
  case PropKind::Bool:
    b.scalar(io::FieldKind::Bool);
    return true;
  case PropKind::Int:
    b.scalar(io::FieldKind::I64);
    return true;
  case PropKind::Float:
    b.scalar(io::FieldKind::F64);
    return true;
  case PropKind::String:
    b.scalar(io::FieldKind::String);
    return true;
  case PropKind::Bytes:
    b.scalar(io::FieldKind::Bytes);
    return true;
  case PropKind::Vec2:
  case PropKind::Vec3:
  case PropKind::Vec4:
  case PropKind::Quat:
  case PropKind::Mat4:
    addComponents(b, componentCount(def.kind()));
    return true;
  case PropKind::Enum:
  case PropKind::Flags: {
    const EnumMeta *meta = def.enumMeta();
    if (itemsAtRunTime(def) || !meta) {
      b.scalar(io::FieldKind::String);
      return true;
    }
    Vector<std::string_view> keys;
    for (const EnumItem &item : meta->items) {
      keys.append(std::string_view(item.key.c_str()));
    }
    const std::span<const std::string_view> all(keys.data(), size_t(keys.size()));
    if (def.kind() == PropKind::Flags && all.size() > io::kMaxFlagsItems) {
      why = "flags of more than 64 items";
      return false;
    }
    def.kind() == PropKind::Enum ? b.enumOf(all) : b.flagsOf(all);
    return true;
  }
  case PropKind::Pointer: {
    const Vector<uint8_t> target = targetMeta(t, def.target() ? def.target()->target : StructId());
    addPointerType(b, view(target));
    return true;
  }
  case PropKind::List: {
    const PropertyDef &item = *def.listMeta()->item;
    if (item.kind() == PropKind::StructValue && item.structMeta()->count() == 0) {
      why = "a list of struct values without fields, which litestl can't hold";
      return false;
    }
    b.array(true);
    return addDefType(b, t, item, why);
  }
  case PropKind::StructValue: {
    const StructMeta &m = *def.structMeta();
    b.beginStruct();
    for (int i = 0; i < m.count(); i++) {
      b.field(m.at(i).apiName().c_str());
      if (!addDefType(b, t, m.at(i), why)) {
        return false;
      }
    }
    b.endStruct();
    return true;
  }
  case PropKind::Collection:
    break;
  }
  why = "a Collection, which a bag can't hold";
  return false;
}

/* The type of a field made from a value no def takes. False if it has none: a list whose
 * items are of other types, or a name litestl can't hold. */
bool addValueType(io::TypeBuilder &b, const PropValue &v);

bool valueTypeBytes(const PropValue &v, io::RecordType &out)
{
  io::TypeBuilder t("v");
  t.field("v");
  return addValueType(t, v) && t.finish(out);
}

/* The item type of a list value: the first present item's, if every present item has it. */
bool listItemType(io::TypeBuilder &b, const PropValue &v)
{
  int first = -1;
  bool same = true;
  v.listEach([&](size_t i, const PropValue &item) {
    if (item.isUndefined()) {
      return true;
    }
    if (first < 0) {
      first = int(i);
    }
    same = item.type() == v.listItem(size_t(first)).type();
    return same;
  });
  if (!same) {
    return false;
  }
  if (first < 0) {
    b.scalar(io::FieldKind::Bool); /* no item to say: any type reads back the same */
    return true;
  }
  const PropValue head = v.listItem(size_t(first));
  if (head.type() == PropValue::Type::List || head.type() == PropValue::Type::Struct) {
    io::RecordType a, c;
    if (!valueTypeBytes(head, a)) {
      return false;
    }
    v.listEach([&](size_t, const PropValue &item) {
      if (!item.isUndefined()) {
        const auto x = a.field(0).type().bytes();
        same = valueTypeBytes(item, c);
        const auto y = same ? c.field(0).type().bytes() : x;
        same = same && x.size() == y.size() && memcmp(x.data(), y.data(), x.size()) == 0;
      }
      return same;
    });
    if (!same || (head.type() == PropValue::Type::Struct && head.structSize() == 0)) {
      return false;
    }
  }
  return addValueType(b, head);
}

bool addValueType(io::TypeBuilder &b, const PropValue &v)
{
  switch (v.type()) {
  case PropValue::Type::Undefined:
  case PropValue::Type::Pointer:
    addPointerType(b);
    return true;
  case PropValue::Type::Bool:
    b.scalar(io::FieldKind::Bool);
    return true;
  case PropValue::Type::Int:
    b.scalar(io::FieldKind::I64);
    return true;
  case PropValue::Type::Float:
    b.scalar(io::FieldKind::F64);
    return true;
  case PropValue::Type::String:
    b.scalar(io::FieldKind::String);
    return true;
  case PropValue::Type::Bytes:
    b.scalar(io::FieldKind::Bytes);
    return true;
  case PropValue::Type::Vec2:
  case PropValue::Type::Vec3:
  case PropValue::Type::Vec4:
  case PropValue::Type::Quat:
  case PropValue::Type::Mat4:
    addComponents(b, v.componentCount());
    return true;
  case PropValue::Type::Enum:
    b.enumOf(std::span<const std::string_view>());
    return true;
  case PropValue::Type::Flags:
    b.flagsOf(std::span<const std::string_view>());
    return true;
  case PropValue::Type::List:
    b.array(true);
    return listItemType(b, v);
  case PropValue::Type::Struct:
    b.beginStruct();
    for (size_t i = 0; i < v.structSize(); i++) {
      if (v.structName(i).size() > io::kMaxNameBytes) {
        return false;
      }
      b.field(v.structName(i).c_str());
      if (!addValueType(b, v.structValue(i))) {
        return false;
      }
    }
    b.endStruct();
    return true;
  }
  return false;
}

/* An entry kept in a field of kEntryFieldTag: its tag is the type's body. */
void addEntryType(io::TypeBuilder &b, uint8_t tag)
{
  b.unknown(kEntryFieldTag, std::span<const uint8_t>(&tag, 1));
}

/* The tag a kept entry's value is written under (kEntryFieldTag). */
uint8_t entryTag(const BlockEntry &e)
{
  return e.unknownTag ? e.unknownTag : uint8_t(valueTag(e.value.type()));
}

/* The Runtime's schema of a record with one pointer (FieldLayout::pointerSchema). */
struct PointerSchemaExt {
  static constexpr const char *kExtName = "coredcc.FieldPointerSchema";
  explicit PointerSchemaExt(Runtime *)
  {
  }
  SchemaPtr schema;
};

} // namespace

Status buildLayout(const Runtime &rt,
                   std::string_view typeName,
                   std::span<const PropertyDef> defs,
                   std::span<const PropValue> data,
                   const NameTable *names,
                   SchemaPtr &schema,
                   SchemaPtr &pointer)
{
  const TypeNames t{rt, names, false};
  io::TypeBuilder b(typeName);
  for (size_t i = 0; i < defs.size(); i++) {
    const PropertyDef &def = defs[i];
    std::string why;
    Vector<uint8_t> meta;
    CDCC_TRY(fieldMeta(rt, names, def, i < data.size() ? data[i] : PropValue(), meta));
    b.field(def.apiName().c_str(), view(meta));
    if (!addDefType(b, t, def, why)) {
      return Status::error(StatusCode::InvalidArgument,
                           ("FieldLayout: '" + std::string(def.apiName().c_str()) +
                            "' can't be a field: " + why)
                               .c_str());
    }
  }
  io::RecordType type, ptr;
  const char *err = nullptr;
  if (!b.finish(type, &err)) {
    return Status::error(StatusCode::InvalidArgument,
                         (std::string("FieldLayout: ") + (err ? err : "a bad type")).c_str());
  }
  /* The pointer's schema is the same for every layout: one per Runtime, made on first use
   * (on the thread that makes layouts, as every extension is). */
  PointerSchemaExt *one = rt.findExt<PointerSchemaExt>();
  if (!one) {
    one = &const_cast<Runtime &>(rt).ext<PointerSchemaExt>();
  }
  if (!one->schema) {
    io::TypeBuilder p("pointer");
    p.field("p");
    addPointerType(p);
    if (!p.finish(ptr, &err)) {
      return Status::error(StatusCode::Internal, "FieldLayout: the pointer's type");
    }
    one->schema = PayloadSchema::of(std::move(ptr));
  }
  schema = PayloadSchema::of(std::move(type));
  pointer = one->schema;
  return Status();
}

bool defFieldType(const TypeNames &t, const PropertyDef &def, io::RecordType &out)
{
  io::TypeBuilder b("def");
  b.field("f");
  std::string why;
  return addDefType(b, t, def, why) && b.finish(out);
}

Result<SchemaPtr> schemaWithUnread(const FieldLayout &layout,
                                   std::span<const BlockEntry> unread)
{
  io::TypeBuilder b(layout.typeName().c_str());
  for (const BlockEntry &e : unread) {
    if (isKeptField(e)) {
      std::span<const uint8_t> typeBytes, value;
      io::RecordType kept;
      if (!splitKept(view(e.raw), typeBytes, value) || !io::RecordType::read(typeBytes, kept) ||
          kept.fieldCount() != 1)
      {
        return Status::error(StatusCode::InvalidArgument,
                             ("an unread field '" + std::string(e.name.c_str()) +
                              "' whose kept bytes aren't a field")
                                 .c_str());
      }
      const io::Field f = kept.field(0);
      b.field(f.name(), f.meta()).type(f.type());
      continue;
    }
    if (e.name.size() == 0 || e.name.size() > io::kMaxNameBytes) {
      return Status::error(StatusCode::InvalidArgument,
                           "an unread entry whose name can't be a field's (1 to 1,024 bytes)");
    }
    io::RecordType made;
    b.field(e.name.c_str());
    if (!e.unknownTag && valueTypeBytes(e.value, made)) {
      b.type(made.field(0).type());
    } else {
      addEntryType(b, entryTag(e));
    }
  }
  const io::RecordType &own = layout.schema()->type();
  for (int i = 0; i < own.fieldCount(); i++) {
    const io::Field f = own.field(i);
    b.field(f.name(), f.meta()).type(f.type());
  }
  io::RecordType type;
  const char *err = nullptr;
  if (!b.finish(type, &err)) {
    return Status::error(StatusCode::InvalidArgument,
                         (std::string("the schema of a payload with unread fields: ") +
                          (err ? err : "a bad type"))
                             .c_str());
  }
  return PayloadSchema::of(std::move(type));
}

namespace {

bool clean(std::string_view s)
{
  return !memchr(s.data(), 0, s.size());
}

bool cleanType(io::FieldType t)
{
  switch (t.kind()) {
  case io::FieldKind::Enum:
  case io::FieldKind::Flags:
    for (int i = 0; i < t.itemCount(); i++) {
      if (!clean(t.itemName(i))) {
        return false;
      }
    }
    return true;
  case io::FieldKind::Array:
    return cleanType(t.item());
  case io::FieldKind::Struct:
    for (int i = 0; i < t.fieldCount(); i++) {
      if (!clean(t.field(i).name()) || !cleanType(t.field(i).type())) {
        return false;
      }
    }
    return true;
  default:
    return true;
  }
}

} // namespace

bool cleanNames(const PayloadSchema &file)
{
  const io::RecordType &t = file.type();
  for (int i = 0; i < t.fieldCount(); i++) {
    if (!clean(t.field(i).name()) || !cleanType(t.field(i).type())) {
      return false;
    }
  }
  return true;
}

bool tailIsLayout(const PayloadSchema &file, const FieldLayout &layout, int kept)
{
  const io::RecordType &f = file.type(), &l = layout.schema()->type();
  if (kept < 0 || f.fieldCount() != kept + l.fieldCount() || f.name() != l.name()) {
    return false;
  }
  for (int j = 0; j < l.fieldCount(); j++) {
    const io::Field a = f.field(kept + j), b = l.field(j);
    const std::span<const uint8_t> am = a.meta(), bm = b.meta();
    if (a.name() != b.name() || am.size() != bm.size() ||
        (am.size() > 0 && memcmp(am.data(), bm.data(), am.size()) != 0) ||
        !io::sameType(a.type(), b.type()))
    {
      return false;
    }
  }
  return true;
}

bool planFields(const PayloadSchema &file, const FieldLayout &layout, Vector<FieldPlan> &out)
{
  const io::RecordType &t = file.type();
  /* The layout's former names, grouped by def (FieldLayout::formerly). */
  Vector<std::string_view> olds;
  Vector<int> firsts; /* each def's first former name in `olds`, and one past the end */
  for (int d = 0; d < layout.size(); d++) {
    firsts.append(int(olds.size()));
    for (const FieldLayout::Alias &a : layout.aliases()) {
      if (a.field == layout.def(d).apiName()) {
        olds.append(a.formerly.c_str());
      }
    }
  }
  firsts.append(int(olds.size()));
  Vector<io::FieldAlias> aliases;
  for (int d = 0; d < layout.size(); d++) { /* `olds` no longer moves */
    if (firsts[d + 1] > firsts[d]) {
      const size_t n = size_t(firsts[d + 1] - firsts[d]);
      aliases.append(io::FieldAlias{
          layout.def(d).apiName().c_str(),
          std::span<const std::string_view>(olds.data() + firsts[d], n)});
    }
  }
  Vector<io::FieldMatch> m;
  m.resize(size_t(t.fieldCount()));
  if (!io::matchFields(t,
                       layout.schema()->type(),
                       std::span<const io::FieldAlias>(aliases.data(), aliases.size()),
                       std::span<io::FieldMatch>(m.data(), m.size())))
  {
    return false;
  }
  out.resize(size_t(t.fieldCount()));
  for (int i = 0; i < t.fieldCount(); i++) {
    out[i].def = m[i].field;
    out[i].sameType = m[i].sameType;
    out[i].form = formOf(t.field(i).type());
  }
  return true;
}

} // namespace coredcc::detail
