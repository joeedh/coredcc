/* Reading a record of fields (lib/field_map.h). */
#include "coredcc/lib/field_map/common.h"

#include "coredcc/base/text.h"
#include "coredcc/lib/read_fields.h"
#include "coredcc/props/def_data.h"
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

/* ---- reading ---- */

namespace {

struct R {
  FieldRead &c;
  io::RecordReader &r;
  const FieldLayout &layout;
  /** The value can't be made (a count past what a value holds, a NUL in a string): the
   * field goes unread. */
  bool bad = false;

  bool damaged(const char *why, StatusCode code = StatusCode::InvalidArgument)
  {
    if (c.status.ok()) {
      c.status = Status::error(code, why);
    }
    r.fail(why);
    return false;
  }
  bool charge(uint64_t n)
  {
    return c.charge(n) || damaged("the fields need more memory than allowed", StatusCode::OutOfRange);
  }
  /* A row by a Ref's ordinal. */
  const RefCell *row(uint64_t ordinal)
  {
    if (ordinal >= c.rows.size()) {
      damaged("a field's reference past the block's ref table");
      return nullptr;
    }
    return &c.rows[ordinal];
  }
  /* Of a name in a pointer: as ValueCodec::readName takes it. */
  uint64_t nameId(IdDomain domain, std::string_view name)
  {
    const uint64_t id = hashId(domain, name);
    if (name.empty() || id == 0 || memchr(name.data(), 0, name.size())) {
      damaged("a pointer with an empty or bad name");
      return 0;
    }
    const char *known = c.rt.nameOf(domain, id);
    if (!known && c.names && !(known = c.names->nameOf(domain, id))) {
      /* A name new to the Library's table is the load's memory too. */
      if (!charge(name.size() + NameTable::kEntryBytes)) {
        return 0;
      }
      if (!c.names->add(domain, name)) {
        known = c.names->nameOf(domain, id);
      }
    }
    if (known && name != known) {
      damaged("a name in a pointer with the same id as another");
      return 0;
    }
    return id;
  }
};

/* Whether `t` is the pointer's Struct, whatever target its `type` part's meta names. */
bool isPointer(R &x, io::FieldType t)
{
  const io::FieldType p = x.layout.pointerSchema()->type().field(0).type();
  if (t.kind() != io::FieldKind::Struct || t.fieldCount() != p.fieldCount()) {
    return false;
  }
  for (int i = 0; i < p.fieldCount(); i++) {
    if (t.field(i).name() != p.field(i).name() ||
        !io::sameType(t.field(i).type(), p.field(i).type()))
    {
      return false;
    }
  }
  return true;
}

/* The writer's target, from the meta of the pointer type's `type` part (targetMeta). */
StructId fileTarget(R &x, io::FieldType t)
{
  const std::span<const uint8_t> m = t.field(kType).meta();
  if (m.empty()) {
    return StructId();
  }
  if (m[0] == kTargetName && m.size() > 1) {
    const std::string_view name(reinterpret_cast<const char *>(m.data() + 1), m.size() - 1);
    return StructId{x.nameId(IdDomain::Struct, name)};
  }
  if (m[0] == kTargetId && m.size() == 9) {
    uint64_t id = 0;
    for (int i = 0; i < 8; i++) {
      id |= uint64_t(m[size_t(1 + i)]) << (8 * i);
    }
    if (id != 0) {
      return StructId{id};
    }
  }
  x.damaged("a pointer type whose target can't be read");
  return StructId();
}

PropValue readPointer(R &x)
{
  const io::FieldType pointerType = x.r.type();
  bool has[kPointerParts] = {};
  StableRef ref;
  const RefCell *row = nullptr;
  x.r.beginStruct();
  while (x.r.next()) {
    const int part = int(x.r.index());
    has[part] = true;
    switch (part) {
    case kBlock:
      row = x.row(x.r.readRef());
      break;
    case kOwner:
      ref.owner = OwnerKey::ofRuntime(x.nameId(IdDomain::Type, x.r.readString()));
      break;
    case kOwnerId: {
      const uint64_t id = x.r.readU64();
      ref.owner = OwnerKey::ofRuntime(id);
      if (id == 0) {
        x.damaged("a null id written as a raw one");
      }
      break;
    }
    case kKey: {
      const uint64_t n = x.r.beginArray();
      if (n > kMaxKeySegments) {
        x.damaged("a pointer whose key is too long", StatusCode::OutOfRange);
      } else if (x.charge(n * sizeof(KeySegment) * 3)) {
        while (x.r.next()) {
          x.r.beginStruct();
          int parts = 0;
          KeySegment s;
          while (x.r.next()) {
            parts++;
            const int which = int(x.r.index());
            if (which == kHandle) {
              const int64_t handle = x.r.readI64(); /* ofHandle asserts on a negative one */
              if (handle < 0) {
                x.damaged("a negative handle in a pointer's key");
              } else {
                s = KeySegment::ofHandle(handle);
              }
              continue;
            }
            const std::string_view text = x.r.readString();
            if (memchr(text.data(), 0, text.size())) {
              x.damaged("a NUL in a pointer's key");
              continue;
            }
            s = which == kMember ? KeySegment::member(text) : KeySegment::stringKey(text);
          }
          x.r.endStruct();
          if (parts != 1) {
            x.damaged("a key segment of other than one part");
          }
          ref.key.append(std::move(s));
        }
      }
      x.r.endArray();
      break;
    }
    case kType:
      ref.type.value = x.nameId(IdDomain::Struct, x.r.readString());
      break;
    case kTypeId:
      ref.type.value = x.r.readU64();
      break;
    }
  }
  x.r.endStruct();
  const int owners = int(has[kBlock]) + int(has[kOwner]) + int(has[kOwnerId]);
  if (owners > 1 || (owners == 0 && (has[kKey] || has[kType] || has[kTypeId])) ||
      (has[kType] && has[kTypeId]))
  {
    x.damaged("a pointer with parts that don't go together");
  }
  if (owners == 0 || x.r.failed()) {
    return PropValue();
  }
  if (has[kBlock]) {
    ref.owner = OwnerKey::ofBlock(row ? row->target : BlockId());
  }
  if (!has[kType] && !has[kTypeId]) {
    ref.type = fileTarget(x, pointerType); /* never the reader's own def's */
  }
  return PropValue::ofPointer(std::move(ref)); /* a row a save nulled: Undefined */
}

bool isInteger(std::string_view s)
{
  return !s.empty() && (s[0] == '-' || (s[0] >= '0' && s[0] <= '9'));
}

PropValue readString(R &x, const PropertyDef *def)
{
  const std::string_view s = x.r.readString();
  if (!x.charge(s.size())) {
    return PropValue();
  }
  if (memchr(s.data(), 0, s.size())) {
    x.bad = true;
    return PropValue();
  }
  const bool keys = def && (def->kind() == PropKind::Enum || def->kind() == PropKind::Flags);
  if (keys && isInteger(s)) {
    /* A dynamic def's value that had no item, written as its number. */
    int64_t n = 0;
    const auto end = std::from_chars(s.data(), s.data() + s.size(), n);
    if (end.ec == std::errc() && end.ptr == s.data() + s.size()) {
      return def->kind() == PropKind::Enum ? PropValue::ofEnum(n)
                                           : PropValue::ofFlags(uint64_t(n));
    }
  }
  return PropValue::ofString(s);
}

/* The def's static items, when they can be matched by key. */
const EnumMeta *staticItems(const PropertyDef *def)
{
  return def && def->enumMeta() && !itemsAtRunTime(*def) ? def->enumMeta() : nullptr;
}

PropValue readEnum(R &x, io::FieldType t, const PropertyDef *def)
{
  const io::EnumValue e = x.r.readEnum();
  if (!e.named) {
    return PropValue::ofEnum(e.value);
  }
  const std::string_view key = t.itemName(int(e.item));
  const EnumMeta *meta = staticItems(def);
  const EnumItem *item = meta ? meta->findKey(key) : nullptr;
  return item ? PropValue::ofEnum(item->value) : PropValue::ofString(key);
}

PropValue readFlags(R &x, io::FieldType t, const PropertyDef *def)
{
  const io::FlagsValue f = x.r.readFlags();
  const EnumMeta *meta = staticItems(def);
  uint64_t bits = f.unnamed;
  std::string keys;
  bool all = true;
  for (int i = 0; i < t.itemCount(); i++) {
    if (!(f.mask >> i & 1)) {
      continue;
    }
    const std::string_view key = t.itemName(i);
    keys += keys.empty() ? "" : "|";
    keys += key;
    const EnumItem *item = meta ? meta->findKey(key) : nullptr;
    all = all && item;
    bits |= item ? uint64_t(item->value) : 0;
  }
  if (all && (meta || f.mask == 0)) {
    return PropValue::ofFlags(bits);
  }
  if (f.unnamed == 0) {
    return PropValue::ofString(keys); /* the stored form; the def decides */
  }
  x.bad = true;
  return PropValue();
}

PropValue readValue(R &x, const PropertyDef *def, bool trusted);

PropValue readArray(R &x, io::FieldType t, const PropertyDef *def, bool trusted)
{
  const io::FieldType item = t.item();
  const bool asList = def && def->kind() == PropKind::List;
  const uint32_t n = t.fixedCount() ? t.count() : 0;
  if (!asList && t.fixedCount() && !t.itemsCanBeAbsent() &&
      item.kind() == io::FieldKind::F64 && (n == 2 || n == 3 || n == 4 || n == 16))
  {
    double comps[16] = {};
    x.r.beginArray();
    while (x.r.next()) {
      comps[x.r.index()] = x.r.readF64();
    }
    x.r.endArray();
    const PropValue::Type type = n == 2                                         ? PropValue::Type::Vec2
                                 : n == 3                                       ? PropValue::Type::Vec3
                                 : n == 16                                      ? PropValue::Type::Mat4
                                 : def && def->kind() == PropKind::Quat ? PropValue::Type::Quat
                                                                                : PropValue::Type::Vec4;
    return PropValue::ofComponents(type, comps);
  }
  const uint64_t count = x.r.beginArray();
  if (count > kListMaxItems) {
    x.bad = true;
    x.r.endArray();
    return PropValue();
  }
  if (!x.charge(count * sizeof(PropValue) * 2 + 256)) {
    return PropValue();
  }
  const PropertyDef *itemDef = asList ? def->listMeta()->item.get() : nullptr;
  Vector<PropValue> items;
  items.resize(size_t(count));
  while (x.r.next()) {
    items[int(x.r.index())] = readValue(x, itemDef, trusted);
  }
  x.r.endArray();
  if (x.r.failed() || x.bad) {
    return PropValue();
  }
  Result<PropValue> v = PropValue::makeList(std::move(items));
  x.bad = x.bad || !v.ok();
  return v.ok() ? std::move(*v) : PropValue();
}

PropValue readStruct(R &x, const PropertyDef *def, bool trusted)
{
  x.r.beginStruct();
  if (!x.charge(x.r.levelCount() * sizeof(PropValue::Field) * 2 + 512)) {
    return PropValue();
  }
  const StructMeta *meta = def ? def->structMeta() : nullptr;
  Vector<PropValue::Field> fields;
  while (x.r.next()) {
    const std::string_view name = x.r.field().name();
    if (!x.charge(name.size())) {
      return PropValue();
    }
    const PropertyDef *field = meta ? meta->find(name) : nullptr;
    PropValue v = readValue(x, field, trusted && field);
    if (memchr(name.data(), 0, name.size())) {
      x.bad = true;
    } else if (!v.isUndefined()) {
      fields.append(PropValue::Field{lsString(name), std::move(v)});
    }
  }
  x.r.endStruct();
  if (x.r.failed() || x.bad) {
    return PropValue();
  }
  Result<PropValue> v = PropValue::makeStruct(std::move(fields));
  x.bad = x.bad || !v.ok();
  return v.ok() ? std::move(*v) : PropValue();
}

/* The element under the cursor as the value a bag's entry of `def` would hold before
 * coercion: what the def takes is the def's to decide. `trusted`: the element's type is the
 * def's field type. */
PropValue readValue(R &x, const PropertyDef *def, bool trusted)
{
  const io::FieldType t = x.r.type();
  switch (t.kind()) {
  case io::FieldKind::Bool:
    return PropValue::ofBool(x.r.readBool());
  case io::FieldKind::I8:
    return PropValue::ofInt(x.r.readI8());
  case io::FieldKind::I16:
    return PropValue::ofInt(x.r.readI16());
  case io::FieldKind::I32:
    return PropValue::ofInt(x.r.readI32());
  case io::FieldKind::I64:
    return PropValue::ofInt(x.r.readI64());
  case io::FieldKind::U8:
    return PropValue::ofInt(x.r.readU8());
  case io::FieldKind::U16:
    return PropValue::ofInt(x.r.readU16());
  case io::FieldKind::U32:
    return PropValue::ofInt(x.r.readU32());
  case io::FieldKind::U64: {
    const uint64_t u = x.r.readU64();
    x.bad = x.bad || u > uint64_t(INT64_MAX);
    return PropValue::ofInt(int64_t(u));
  }
  case io::FieldKind::F32:
    return PropValue::ofFloat(x.r.readF32());
  case io::FieldKind::F64:
    return PropValue::ofFloat(x.r.readF64());
  case io::FieldKind::String:
    return readString(x, def);
  case io::FieldKind::Bytes: {
    const std::span<const uint8_t> b = x.r.readBytes();
    if (!x.charge(b.size())) {
      return PropValue();
    }
    Result<PropValue> v = PropValue::makeBytes(b);
    x.bad = x.bad || !v.ok();
    return v.ok() ? std::move(*v) : PropValue();
  }
  case io::FieldKind::Ref: {
    const RefCell *row = x.row(x.r.readRef());
    StableRef ref;
    ref.owner = OwnerKey::ofBlock(row ? row->target : BlockId());
    return PropValue::ofPointer(std::move(ref)); /* no type: the def's isn't the writer's */
  }
  case io::FieldKind::Enum:
    return readEnum(x, t, def);
  case io::FieldKind::Flags:
    return readFlags(x, t, def);
  case io::FieldKind::Array:
    return readArray(x, t, def, trusted);
  case io::FieldKind::Struct:
    if (trusted ? def && def->kind() == PropKind::Pointer : isPointer(x, t)) {
      return readPointer(x);
    }
    return readStruct(x, def, trusted);
  case io::FieldKind::Unknown:
    break;
  }
  x.r.skip(); /* planFields keeps such a field whole; inside a value it can't be one */
  x.bad = true;
  return PropValue();
}

/* A field the target didn't take, kept as its type and bytes with its rows; `absent`, one
 * the record leaves out, kept as its type alone (kKeptFieldTag's absent form). `typeOf`,
 * when given, holds the type's bytes once made. */
bool keepField(FieldRead &c,
               io::Field f,
               const io::Skipped &s,
               Vector<BlockEntry> &unread,
               Vector<uint8_t> *typeOf = nullptr,
               bool absent = false)
{
  if (s.firstRef + s.refs > c.rows.size()) {
    c.status = Status::error(StatusCode::InvalidArgument,
                             "a field's references past the block's ref table");
    return false;
  }
  io::RecordType type;
  std::span<const uint8_t> tb;
  if (typeOf && typeOf->size() > 0) {
    tb = std::span<const uint8_t>(typeOf->data(), typeOf->size());
  } else {
    io::TypeBuilder b("kept");
    b.field(f.name(), f.meta()).type(f.type());
    if (!b.finish(type)) {
      c.status = Status::error(StatusCode::InvalidArgument, "a field whose type can't be kept");
      return false;
    }
    tb = type.bytes();
    if (typeOf) {
      putBytes(*typeOf, tb);
    }
  }
  /* The most it takes at once: the entry three times over (a Vector growing by half holds
   * 2.5 times its count while it moves), its bytes, name and refs in blocks of their own
   * (each with the allocator's header), the type made here, which goes when it returns, and
   * the type kept for the load (keptTypes) with room for a copy. testLoadCost measures it. */
  constexpr uint64_t kBlock = 64;
  const uint64_t raw = 4 + tb.size() + s.bytes.size();
  if (!c.charge(3 * sizeof(BlockEntry) + raw + 3 * tb.size() + f.name().size() + 4 * kBlock +
                s.refs * sizeof(RefCell) * 2))
  {
    c.status = Status::error(StatusCode::OutOfRange, "the fields need more memory than allowed");
    return false;
  }
  BlockEntry e;
  e.name = lsString(f.name());
  e.unknownTag = kKeptFieldTag;
  e.value = PropValue::ofBool(!absent); /* isKeptField: no file's entry has a value and a tag */
  e.raw.reserve_exact(size_t(raw));
  putU32(e.raw, uint32_t(tb.size()));
  putBytes(e.raw, tb);
  putBytes(e.raw, s.bytes);
  e.refs.reserve_exact(size_t(s.refs));
  for (uint64_t i = 0; i < s.refs; i++) {
    const RefCell &from = c.rows[size_t(s.firstRef + i)];
    RefCell cell(from.kind);
    cell.target = from.target;
    e.refs.append(cell);
  }
  unread.append(std::move(e));
  return true;
}

/* A field of kEntryFieldTag: the entry it holds, offered as one. Whether it was taken. */
bool takeEntry(FieldRead &c, io::Field f, const io::Skipped &s, bool &taken)
{
  std::span<const uint8_t> body = s.bytes;
  uint64_t length = 0, refs = 0;
  if (!takeVarint(body, length) || !takeVarint(body, refs) || length != body.size() ||
      s.firstRef + s.refs > c.rows.size())
  {
    c.status = Status::error(StatusCode::InvalidArgument, "a damaged entry in a field");
    return false;
  }
  if (!c.charge(sizeof(BlockEntry) * 4 + s.refs * sizeof(RefCell) * 4)) {
    c.status = Status::error(StatusCode::OutOfRange, "the fields need more memory than allowed");
    return false;
  }
  BlockEntry e;
  e.name = lsString(f.name());
  for (uint64_t i = 0; i < s.refs; i++) {
    const RefCell &from = c.rows[size_t(s.firstRef + i)];
    RefCell cell(from.kind);
    cell.target = from.target;
    e.refs.append(cell);
  }
  const uint8_t tag = f.type().body()[0];
  if (!c.readEntry(e, tag, body)) {
    return false; /* the reader's failure says why */
  }
  taken = c.offerEntry(e, tag);
  return true;
}

} // namespace

bool readRecord(FieldRead &c,
                const FieldLayout &layout,
                const PayloadSchema &schema,
                const Vector<FieldPlan> *plans,
                std::span<const uint8_t> bytes,
                BlockReader::FieldTarget &target,
                Vector<BlockEntry> &unread,
                int *keptPrefix)
{
  const io::RecordType &type = schema.type();
  /* On the heap: a reader is 1.6 KB, and a command's undo reads payloads. */
  io::RecordReader *r = heapNew<io::RecordReader>(type, bytes);
  Vector<io::Skipped> spans; /* every field's, made the first time one is kept after a read */
  const auto spanOf = [&](int i) -> const io::Skipped & {
    if (spans.size() == 0) {
      spans.resize(size_t(type.fieldCount()));
      io::RecordReader *again = heapNew<io::RecordReader>(type, bytes);
      while (again->next()) {
        spans[int(again->index())] = again->skip();
      }
      litestl::alloc::Delete(again);
    }
    return spans[i];
  };
  R x{c, *r, layout};
  bool ok = true;
  /* Whether the fields kept are the schema's first ones, each of them. */
  int kept = 0;
  bool prefix = true;
  const auto keep = [&](int i, const io::Skipped &s, bool absent = false) {
    prefix = prefix && i == kept++;
    if (c.keptTypes && c.keptTypes->size() == 0) {
      c.keptTypes->resize(size_t(type.fieldCount()));
    }
    return keepField(
        c, type.field(i), s, unread, c.keptTypes ? &(*c.keptTypes)[i] : nullptr, absent);
  };
  /* With c.keepAbsent, the fields before `end` the record leaves out that no def takes:
   * kept as absent ones, so the schema written back has them where they were. */
  int nextField = 0;
  const auto keepAbsent = [&](int end) {
    for (; ok && c.keepAbsent && nextField < end; nextField++) {
      const FieldPlan p = plans ? (*plans)[nextField] : FieldPlan{nextField, true, 0};
      if (p.form != 0 || p.def < 0) {
        ok = keep(nextField, io::Skipped(), true);
      }
    }
  };
  while (ok && r->next()) {
    const int i = int(r->index());
    keepAbsent(i);
    nextField = i + 1;
    if (!ok) {
      break;
    }
    const FieldPlan p = plans ? (*plans)[i] : FieldPlan{i, true, 0};
    if (p.form != 0 || p.def < 0) {
      const io::Skipped s = r->skip();
      bool taken = false;
      ok = !r->failed() &&
           (p.form != 2 || takeEntry(c, type.field(i), s, taken)) &&
           (taken || keep(i, s));
      prefix = prefix && !taken;
      continue;
    }
    x.bad = false;
    const PropValue v = readValue(x, &layout.def(p.def), p.sameType);
    if (r->failed() || !c.status.ok()) {
      break;
    }
    if (x.bad || !target.take(p.def, v)) {
      ok = keep(i, spanOf(i));
    }
  }
  if (ok && c.status.ok() && !r->failed()) {
    keepAbsent(int(type.fieldCount()));
  }
  if (keptPrefix) {
    *keptPrefix = prefix ? kept : -1;
  }
  ok = ok && c.status.ok() && !r->failed() && r->finish();
  if (ok && r->refCount() != c.rows.size()) {
    c.status = Status::error(StatusCode::InvalidArgument,
                             ("the block's ref table has " + std::to_string(c.rows.size()) +
                              " rows, and its fields " + std::to_string(r->refCount()) + " Refs")
                                 .c_str());
    ok = false;
  }
  if (!ok && c.status.ok()) {
    c.status = Status::error(StatusCode::InvalidArgument,
                             r->error() ? r->error() : "a payload that doesn't fit its schema");
  }
  litestl::alloc::Delete(r);
  return ok;
}

/* ---- reading for a migrator ---- */

bool collectRecord(FieldRead &c,
                   const FieldLayout &layout,
                   const PayloadSchema &schema,
                   const Vector<FieldPlan> *plans,
                   std::span<const uint8_t> bytes,
                   Vector<Collected> &out,
                   Vector<io::Skipped> &spans)
{
  const io::RecordType &type = schema.type();
  io::RecordReader *r = heapNew<io::RecordReader>(type, bytes);
  R x{c, *r, layout};
  bool ok = true;
  while (ok && r->next()) {
    const int i = int(r->index());
    const FieldPlan p = plans ? (*plans)[i] : FieldPlan{i, true, 0};
    Collected got;
    got.field = i;
    got.def = p.def;
    got.name = lsString(type.field(i).name());
    if (p.form != 0) {
      const io::Skipped s = r->skip();
      bool taken = false;
      litestl::util::function<bool(BlockEntry &, uint8_t)> plain = c.offerEntry;
      c.offerEntry = [&](BlockEntry &e, uint8_t tag) {
        got.value = e.value;
        return plain(e, tag);
      };
      ok = !r->failed() && (p.form != 2 || takeEntry(c, type.field(i), s, taken));
      c.offerEntry = std::move(plain);
      got.role = taken ? Collected::Role::Offered : Collected::Role::Kept;
      if (!taken) {
        got.value = PropValue();
      }
      out.append(std::move(got));
      continue;
    }
    x.bad = false;
    got.value =
        readValue(x, p.def >= 0 ? &layout.def(p.def) : nullptr, p.def >= 0 && p.sameType);
    if (r->failed() || !c.status.ok()) {
      break;
    }
    got.role = x.bad ? Collected::Role::Kept : Collected::Role::Offered;
    if (x.bad) {
      got.value = PropValue();
    }
    out.append(std::move(got));
  }
  ok = ok && c.status.ok() && !r->failed() && r->finish();
  if (ok && r->refCount() != c.rows.size()) {
    c.status = Status::error(StatusCode::InvalidArgument,
                             "the block's ref table and its fields' Refs differ in number");
    ok = false;
  }
  if (!ok && c.status.ok()) {
    c.status = Status::error(StatusCode::InvalidArgument,
                             r->error() ? r->error() : "a payload that doesn't fit its schema");
  }
  litestl::alloc::Delete(r);
  if (!ok) {
    return false;
  }
  for (Collected &got : out) {
    got.asRead = got.value;
  }
  /* Each field's bytes and rows, now that the record is known to be whole. */
  spans.resize(size_t(type.fieldCount()));
  io::RecordReader *again = heapNew<io::RecordReader>(type, bytes);
  int k = 0;
  while (again->next()) {
    const int i = int(again->index());
    spans[i] = again->skip();
    for (uint64_t j = 0; j < spans[i].refs; j++) {
      const RefCell &from = c.rows[size_t(spans[i].firstRef + j)];
      RefCell cell(from.kind);
      cell.target = from.target;
      out[k].rows.append(cell);
    }
    k++;
  }
  litestl::alloc::Delete(again);
  return true;
}

bool keepRecordField(FieldRead &c,
                     const PayloadSchema &schema,
                     int i,
                     const io::Skipped &span,
                     Vector<BlockEntry> &unread)
{
  return keepField(c, schema.type().field(i), span, unread);
}

bool readRecordValues(FieldRead &c,
                      const FieldLayout &layout,
                      const PayloadSchema &schema,
                      std::span<const PropertyDef *const> defs,
                      std::span<const uint8_t> bytes,
                      Vector<PropValue> &out)
{
  const io::RecordType &type = schema.type();
  out.clear();
  out.resize(size_t(type.fieldCount()));
  io::RecordReader *r = heapNew<io::RecordReader>(type, bytes);
  R x{c, *r, layout};
  while (r->next()) {
    const int i = int(r->index());
    if (formOf(type.field(i).type()) != 0) {
      r->skip(); /* of a type this build can't read, or a named entry's bytes */
      continue;
    }
    x.bad = false;
    PropValue v = readValue(x, size_t(i) < defs.size() ? defs[size_t(i)] : nullptr, false);
    if (r->failed() || !c.status.ok()) {
      break;
    }
    if (!x.bad) {
      out[i] = std::move(v);
    }
  }
  bool ok = c.status.ok() && !r->failed() && r->finish();
  if (ok && r->refCount() != c.rows.size()) {
    c.status = Status::error(
        StatusCode::InvalidArgument,
        "the block's ref table doesn't have a row for each of its fields' Refs");
    ok = false;
  }
  if (!ok && c.status.ok()) {
    c.status = Status::error(StatusCode::InvalidArgument,
                             r->error() ? r->error() : "a payload that doesn't fit its schema");
  }
  litestl::alloc::Delete(r);
  return ok;
}

} // namespace coredcc::detail

namespace coredcc {

std::optional<PropValue> plainKeptValue(const BlockEntry &kept)
{
  namespace io = litestl::io;
  std::span<const uint8_t> typeBytes, value;
  io::RecordType t;
  if (!detail::isKeptField(kept) || !kept.value.asBool() || kept.refs.size() > 0 ||
      !detail::splitKept(std::span<const uint8_t>(kept.raw.data(), kept.raw.size()), typeBytes,
                         value) ||
      !io::RecordType::read(typeBytes, t) || t.fieldCount() != 1)
  {
    return std::nullopt;
  }
  const io::FieldType ft = t.field(0).type();
  const bool floats = ft.kind() == io::FieldKind::Array && ft.fixedCount() &&
                      !ft.itemsCanBeAbsent() && ft.item().kind() == io::FieldKind::F64 &&
                      (ft.count() == 2 || ft.count() == 3 || ft.count() == 4 || ft.count() == 16);
  switch (ft.kind()) {
  case io::FieldKind::Bool:
  case io::FieldKind::I64:
  case io::FieldKind::F64:
  case io::FieldKind::String:
  case io::FieldKind::Enum:
    break;
  default:
    if (!floats) {
      return std::nullopt;
    }
  }
  litestl::util::Vector<uint8_t> record; /* one field, present, then its value */
  record.reserve_exact(value.size() + 1);
  record.append(1);
  for (uint8_t b : value) {
    record.append(b);
  }
  io::RecordReader r(t, std::span<const uint8_t>(record.data(), record.size()));
  if (!r.next()) {
    return std::nullopt;
  }
  PropValue out;
  switch (ft.kind()) {
  case io::FieldKind::Bool:
    out = PropValue::ofBool(r.readBool());
    break;
  case io::FieldKind::I64:
    out = PropValue::ofInt(r.readI64());
    break;
  case io::FieldKind::F64:
    out = PropValue::ofFloat(r.readF64());
    break;
  case io::FieldKind::String: {
    const std::string_view str = r.readString();
    if (memchr(str.data(), 0, str.size())) {
      return std::nullopt;
    }
    out = PropValue::ofString(str);
    break;
  }
  case io::FieldKind::Enum: {
    const io::EnumValue e = r.readEnum();
    out = e.named ? PropValue::ofString(ft.itemName(int(e.item))) : PropValue::ofEnum(e.value);
    break;
  }
  default: {
    double comps[16] = {};
    r.beginArray();
    while (r.next()) {
      comps[r.index()] = r.readF64();
    }
    r.endArray();
    const uint32_t n = ft.count();
    out = PropValue::ofComponents(n == 2   ? PropValue::Type::Vec2
                                  : n == 3 ? PropValue::Type::Vec3
                                  : n == 4 ? PropValue::Type::Vec4
                                           : PropValue::Type::Mat4,
                                  comps);
  }
  }
  if (r.failed() || !r.finish()) {
    return std::nullopt;
  }
  return out;
}


Result<BlockEntry> renamedKeptField(const Runtime &rt, const BlockEntry &kept, std::string_view name)
{
  namespace io = litestl::io;
  std::span<const uint8_t> typeBytes, value;
  io::RecordType t;
  if (!detail::isKeptField(kept) ||
      !detail::splitKept(std::span<const uint8_t>(kept.raw.data(), kept.raw.size()), typeBytes,
                         value) ||
      !io::RecordType::read(typeBytes, t) || t.fieldCount() != 1)
  {
    return Status::error(StatusCode::InvalidArgument, "renamedKeptField: not a field kept whole");
  }
  if (name.empty() || name.size() > io::kMaxNameBytes || name.find('\0') != name.npos) {
    return Status::error(StatusCode::InvalidArgument, "renamedKeptField: a name a field can't have");
  }
  const io::Field f = t.field(0);
  /* The def's name part, replaced; anything else in the meta as it was. */
  litestl::util::Vector<uint8_t> meta;
  detail::putBytes(meta, f.meta());
  if (!f.meta().empty()) {
    Result<PropValue> def = defValueFromBytes(f.meta(), rt, nullptr);
    if (def.ok() && def->fieldIndex("name") >= 0) {
      litestl::util::Vector<PropValue::Field> parts;
      for (size_t i = 0; i < def->structSize(); i++) {
        PropValue v = std::string_view(def->structName(i).c_str()) == "name" ? PropValue::ofString(std::string(name).c_str())
                                                   : def->structValue(i);
        parts.append(PropValue::Field{def->structName(i), std::move(v)});
      }
      Result<PropValue> renamed = PropValue::makeStruct(std::move(parts));
      BytesWriter w;
      ValueCodec codec(rt, nullptr);
      if (renamed.ok()) {
        writeValue(w, *renamed, codec);
      }
      if (renamed.ok() && w.status().ok()) {
        meta = w.take();
      }
    }
  }
  io::TypeBuilder b("kept");
  b.field(name, std::span<const uint8_t>(meta.data(), meta.size())).type(f.type());
  io::RecordType made;
  if (!b.finish(made)) {
    return Status::error(StatusCode::InvalidArgument, "renamedKeptField: a type that can't be made");
  }
  BlockEntry out;
  out.name = lsString(name);
  out.unknownTag = kKeptFieldTag;
  out.value = kept.value;
  const std::span<const uint8_t> tb = made.bytes();
  out.raw.reserve_exact(size_t(4 + tb.size() + value.size()));
  detail::putU32(out.raw, uint32_t(tb.size()));
  detail::putBytes(out.raw, tb);
  detail::putBytes(out.raw, value);
  for (const RefCell &c : kept.refs) {
    out.refs.append(c);
  }
  return out;
}

} // namespace coredcc
