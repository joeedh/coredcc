/* Writing a record of fields (lib/field_map.h). */
#include "coredcc/lib/field_map/common.h"

#include "coredcc/base/text.h"
#include "coredcc/props/pointer_walk.h"
#include "coredcc/props/value_io.h"

#include "litestl/io/record_value.h"

#include <charconv>
#include <optional>
#include <string>

namespace coredcc::detail {

namespace io = litestl::io;
using litestl::util::Vector;
using namespace fmap;

/* ---- writing ---- */

namespace {

struct W {
  FieldWrite &c;
  io::RecordWriter &w;
  /* The cells of the field being written, used in order. */
  std::span<const RefCell> cells;
  size_t next = 0;

  bool fail(StatusCode code, const std::string &why)
  {
    if (c.status.ok()) {
      c.status = Status::error(code, why.c_str());
    }
    w.fail("a value its field doesn't take");
    return false;
  }
  bool mismatch(const PropertyDef &def, const PropValue &v)
  {
    return fail(StatusCode::Internal,
                "'" + std::string(def.apiName().c_str()) + "' holds a " +
                    propValueTypeName(v.type()) + ", not its kind");
  }
};

void writeComponents(W &x, const PropValue &v)
{
  const int n = v.componentCount();
  x.w.beginArray(uint64_t(n));
  for (int i = 0; i < n; i++) {
    x.w.writeF64(v.component(i));
  }
  x.w.endArray();
}

bool writePointer(W &x, const PropValue &v, StructId target)
{
  bool present[kPointerParts] = {};
  if (v.isUndefined()) {
    x.w.beginStruct(present); /* set to null: a pointer with no parts */
    x.w.endStruct();
    return true;
  }
  const StableRef &ref = v.asPointer();
  const char *owner = nullptr, *type = nullptr;
  if (ref.owner.kind == OwnerKey::Kind::Block) {
    present[kBlock] = true;
  } else {
    owner = knownName(x.c.rt, x.c.names, IdDomain::Type, ref.owner.nameHash);
    present[owner ? kOwner : kOwnerId] = true;
  }
  if (ref.key.size() > kMaxKeySegments) {
    return x.fail(StatusCode::OutOfRange, "a pointer whose key is too long");
  }
  present[kKey] = ref.key.size() > 0;
  if (ref.type != target) {
    type = ref.type ? knownName(x.c.rt, x.c.names, IdDomain::Struct, ref.type.value) : nullptr;
    present[type ? kType : kTypeId] = true;
  }
  x.w.beginStruct(present);
  if (present[kBlock]) {
    if (x.next >= x.cells.size()) {
      return x.fail(StatusCode::Internal,
                    "a pointer into a block that has no cell: it was set without its refs");
    }
    const RefCell &cell = x.cells[x.next++];
    RefCell row(cell.kind);
    row.target = cell.target;
    x.c.rows.append(row);
    x.w.writeRef();
  }
  if (owner) {
    x.w.writeString(owner);
  } else if (present[kOwnerId]) {
    x.w.writeU64(ref.owner.nameHash);
  }
  if (present[kKey]) {
    x.w.beginArray(uint64_t(ref.key.size()));
    for (const KeySegment &s : ref.key) {
      bool part[kSegmentParts] = {};
      part[s.kind == KeySegment::Kind::Member      ? kMember
           : s.kind == KeySegment::Kind::StringKey ? kStringKey
                                                   : kHandle] = true;
      x.w.beginStruct(part);
      if (s.kind == KeySegment::Kind::Handle) {
        if (s.handle < 0) {
          return x.fail(StatusCode::InvalidArgument, "a pointer with a negative handle in its key");
        }
        x.w.writeI64(s.handle);
      } else {
        x.w.writeString(s.text.c_str());
      }
      x.w.endStruct();
    }
    x.w.endArray();
  }
  if (type) {
    x.w.writeString(type);
  } else if (present[kTypeId]) {
    x.w.writeU64(ref.type.value);
  }
  x.w.endStruct();
  return !x.w.failed();
}

/* A dynamic def's Enum or Flags: its keys, or its number as text. */
bool writeKeys(W &x, const PropertyDef &def, const PropValue &v)
{
  if (const litestl::util::string *s = v.tryString()) {
    x.w.writeString(s->c_str());
  } else if (const std::optional<int64_t> e = v.tryEnum()) {
    x.w.writeString(std::to_string(*e));
  } else if (const std::optional<uint64_t> f = v.tryFlags()) {
    x.w.writeString(std::to_string(*f));
  } else {
    return x.mismatch(def, v);
  }
  return true;
}

bool writeByDef(W &x, const PropertyDef &def, const PropValue &v);

bool writeList(W &x, const PropertyDef &item, const PropValue &v)
{
  Vector<bool> present;
  present.resize(v.listSize());
  v.listEach([&](size_t i, const PropValue &it) {
    present[int(i)] = !it.isUndefined();
    return true;
  });
  x.w.beginArray(v.listSize(), std::span<const bool>(present.data(), present.size()));
  const bool ok = v.listEach([&](size_t, const PropValue &it) {
    return it.isUndefined() || writeByDef(x, item, it);
  });
  x.w.endArray();
  return ok;
}

bool writeStructValue(W &x, const PropertyDef &def, const PropValue &v)
{
  const StructMeta &m = *def.structMeta();
  Vector<bool> present;
  present.resize(size_t(m.count()));
  size_t at = 0;
  for (int i = 0; i < m.count(); i++) {
    present[i] = at < v.structSize() && v.structName(at) == m.at(i).apiName();
    at += present[i] ? 1 : 0;
  }
  if (at != v.structSize()) {
    return x.fail(StatusCode::Internal,
                  "'" + std::string(def.apiName().c_str()) +
                      "' holds a struct value with a field its def lacks, or out of order");
  }
  x.w.beginStruct(std::span<const bool>(present.data(), present.size()));
  at = 0;
  for (int i = 0; i < m.count(); i++) {
    if (present[i] && !writeByDef(x, m.at(i), v.structValue(at++))) {
      return false;
    }
  }
  x.w.endStruct();
  return true;
}

bool writeEnum(W &x, const PropertyDef &def, const PropValue &v)
{
  const EnumMeta &m = *def.enumMeta();
  if (def.kind() == PropKind::Enum) {
    const std::optional<int64_t> e = v.tryEnum();
    if (!e) {
      return x.mismatch(def, v);
    }
    for (int i = 0; i < int(m.items.size()); i++) {
      if (m.items[i].value == *e) {
        x.w.writeEnumItem(uint32_t(i));
        return true;
      }
    }
    x.w.writeEnumValue(*e);
    return true;
  }
  const std::optional<uint64_t> f = v.tryFlags();
  if (!f) {
    return x.mismatch(def, v);
  }
  uint64_t mask = 0, covered = 0;
  for (int i = 0; i < int(m.items.size()); i++) {
    const uint64_t bit = uint64_t(m.items[i].value);
    mask |= (*f & bit) ? uint64_t(1) << i : 0;
    covered |= bit;
  }
  x.w.writeFlags(mask, *f & ~covered);
  return true;
}

bool writeByDef(W &x, const PropertyDef &def, const PropValue &v)
{
  switch (def.kind()) {
  case PropKind::Bool:
    if (!v.tryBool()) {
      return x.mismatch(def, v);
    }
    x.w.writeBool(*v.tryBool());
    break;
  case PropKind::Int:
    if (v.type() != PropValue::Type::Int) {
      return x.mismatch(def, v);
    }
    x.w.writeI64(v.asInt());
    break;
  case PropKind::Float:
    if (v.type() != PropValue::Type::Float) {
      return x.mismatch(def, v);
    }
    x.w.writeF64(v.asFloat());
    break;
  case PropKind::String:
    if (!v.tryString()) {
      return x.mismatch(def, v);
    }
    x.w.writeString(v.tryString()->c_str());
    break;
  case PropKind::Bytes: {
    const std::optional<std::span<const uint8_t>> b = v.tryBytes();
    if (!b) {
      return x.mismatch(def, v);
    }
    x.w.writeBytes(*b);
    break;
  }
  case PropKind::Vec2:
  case PropKind::Vec3:
  case PropKind::Vec4:
  case PropKind::Quat:
  case PropKind::Mat4:
    if (v.type() != valueTypeFor(def.kind())) {
      return x.mismatch(def, v);
    }
    writeComponents(x, v);
    break;
  case PropKind::Enum:
  case PropKind::Flags:
    if (itemsAtRunTime(def) || !def.enumMeta()) {
      return writeKeys(x, def, v);
    }
    return writeEnum(x, def, v);
  case PropKind::Pointer:
    if (!v.isUndefined() && !v.tryPointer()) {
      return x.mismatch(def, v);
    }
    return writePointer(x, v, def.target() ? def.target()->target : StructId());
  case PropKind::List:
    if (v.type() != PropValue::Type::List) {
      return x.mismatch(def, v);
    }
    return writeList(x, *def.listMeta()->item, v);
  case PropKind::StructValue:
    if (v.type() != PropValue::Type::Struct) {
      return x.mismatch(def, v);
    }
    return writeStructValue(x, def, v);
  case PropKind::Collection:
    return x.mismatch(def, v);
  }
  return !x.w.failed();
}

/* A value no def takes, as addValueType typed it. */
bool writeByValue(W &x, const PropValue &v)
{
  switch (v.type()) {
  case PropValue::Type::Undefined:
  case PropValue::Type::Pointer:
    return writePointer(x, v, StructId());
  case PropValue::Type::Bool:
    x.w.writeBool(v.asBool());
    break;
  case PropValue::Type::Int:
    x.w.writeI64(v.asInt());
    break;
  case PropValue::Type::Float:
    x.w.writeF64(v.asFloat());
    break;
  case PropValue::Type::String:
    x.w.writeString(v.asString().c_str());
    break;
  case PropValue::Type::Bytes:
    x.w.writeBytes(v.asBytes());
    break;
  case PropValue::Type::Vec2:
  case PropValue::Type::Vec3:
  case PropValue::Type::Vec4:
  case PropValue::Type::Quat:
  case PropValue::Type::Mat4:
    writeComponents(x, v);
    break;
  case PropValue::Type::Enum:
    x.w.writeEnumValue(v.asEnum());
    break;
  case PropValue::Type::Flags:
    x.w.writeFlags(0, v.asFlags());
    break;
  case PropValue::Type::List: {
    Vector<bool> present;
    present.resize(v.listSize());
    v.listEach([&](size_t i, const PropValue &it) {
      present[int(i)] = !it.isUndefined();
      return true;
    });
    x.w.beginArray(v.listSize(), std::span<const bool>(present.data(), present.size()));
    const bool ok = v.listEach(
        [&](size_t, const PropValue &it) { return it.isUndefined() || writeByValue(x, it); });
    x.w.endArray();
    return ok;
  }
  case PropValue::Type::Struct: {
    Vector<bool> present;
    present.resize(v.structSize());
    for (size_t i = 0; i < v.structSize(); i++) {
      present[int(i)] = true;
    }
    x.w.beginStruct(std::span<const bool>(present.data(), present.size()));
    for (size_t i = 0; i < v.structSize(); i++) {
      if (!writeByValue(x, v.structValue(i))) {
        return false;
      }
    }
    x.w.endStruct();
    break;
  }
  }
  return !x.w.failed();
}

/* An element of a later type, as RecordReader::skip answers one: its length, its Refs and
 * its bytes. */
void writeLater(W &x, std::span<const uint8_t> body, uint64_t refs)
{
  Vector<uint8_t> element;
  putVarint(element, body.size());
  putVarint(element, refs);
  putBytes(element, body);
  x.w.raw(std::span<const uint8_t>(element.data(), element.size()), refs);
}

void appendRows(W &x, const BlockEntry &e)
{
  for (const RefCell &c : e.refs) {
    RefCell row(c.kind);
    row.target = c.target;
    x.c.rows.append(row);
  }
}

bool writeUnread(W &x, const BlockEntry &e, io::FieldType type)
{
  if (isKeptField(e)) {
    std::span<const uint8_t> typeBytes, value;
    splitKept(view(e.raw), typeBytes, value); /* schemaWithUnread checked it */
    x.w.raw(value, uint64_t(e.refs.size())); /* which checks the bytes against the type */
    if (x.w.failed()) {
      return x.fail(StatusCode::InvalidArgument,
                    "an unread field '" + std::string(e.name.c_str()) +
                        "' whose kept bytes aren't a value of its type with its refs");
    }
    appendRows(x, e);
    return true;
  }
  if (type.kind() == io::FieldKind::Unknown) {
    if (e.unknownTag) {
      writeLater(x, view(e.raw), uint64_t(e.refs.size()));
      appendRows(x, e);
      return !x.w.failed();
    }
    /* A value whose items have no one type: its body as an entry writes it. */
    BytesWriter body;
    EntryCodec codec(x.c.rt, x.c.names);
    codec.begin(&e);
    writeValueBody(body, e.value, codec);
    if (!body.status().ok()) {
      return x.fail(body.status().code(), body.status().message());
    }
    writeLater(x, view(body.data()), uint64_t(e.refs.size()));
    appendRows(x, e);
    return !x.w.failed();
  }
  /* Its pointers into blocks take the rows that name a block, in order. */
  Vector<RefCell> cells;
  for (const RefCell &c : e.refs) {
    if (!c.isNull()) {
      cells.append(c);
    }
  }
  x.cells = std::span<const RefCell>(cells.data(), cells.size());
  x.next = 0;
  if (!writeByValue(x, e.value)) {
    return false;
  }
  if (x.next != x.cells.size()) {
    return x.fail(StatusCode::Internal,
                  "an unread entry '" + std::string(e.name.c_str()) +
                      "' has rows its pointers don't use");
  }
  return true;
}

} // namespace

bool writeRecord(FieldWrite &c,
                 const FieldLayout &layout,
                 const SchemaPtr &schema,
                 const FieldView &view,
                 std::span<const BlockEntry> unread,
                 io::RecordSink &sink)
{
  const int n = int(unread.size()), total = n + layout.size();
  Vector<bool> present;
  present.resize(size_t(total));
  for (int i = 0; i < total; i++) {
    /* A kept field the record it came from left out stays out (kKeptFieldTag's absent form). */
    present[i] = i < n ? !(isKeptField(unread[i]) && !unread[i].value.asBool())
                       : view.isSet(i - n);
  }
  /* On the heap: a writer is 1.5 KB, and a command's undo can reach a save. */
  io::RecordWriter *w = heapNew<io::RecordWriter>(
      schema->type(), sink, std::span<const bool>(present.data(), present.size()));
  W x{c, *w, {}, 0};
  bool ok = true;
  for (int i = 0; ok && i < n; i++) {
    if (!present[i]) {
      continue;
    }
    ok = writeUnread(x, unread[i], schema->type().field(i).type());
  }
  for (int i = 0; ok && i < layout.size(); i++) {
    if (!present[n + i]) {
      continue;
    }
    x.cells = view.cells(i);
    x.next = 0;
    ok = writeByDef(x, layout.def(i), view.stored(i));
    if (ok && x.next != x.cells.size()) {
      ok = x.fail(StatusCode::Internal,
                  "'" + std::string(layout.def(i).apiName().c_str()) +
                      "' has more cells than pointers into blocks");
    }
  }
  ok = ok && w->finish();
  if (!ok && c.status.ok()) {
    c.status = Status::error(StatusCode::Internal, w->error() ? w->error() : "fields");
  }
  litestl::alloc::Delete(w);
  return ok;
}

} // namespace coredcc::detail
