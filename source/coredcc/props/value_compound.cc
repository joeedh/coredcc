/** \file
 * PropValue's compound types: List, Struct and Bytes. Each keeps a counted, constant
 * payload that its copies share.
 */

#include "coredcc/props/value.h"

#include "coredcc/base/assert.h"
#include "coredcc/base/id.h"
#include "coredcc/base/text.h"

#include "litestl/util/alloc.h"

#include <algorithm>
#include <atomic>
#include <cstring>

namespace coredcc {

using litestl::util::string;
using litestl::util::Vector;

namespace {

/* What the three payloads start with. The count is atomic: values of one payload may be
 * copied and dropped on several threads. Nothing writes a payload after it is made. */
struct Payload {
  std::atomic<uint32_t> refs{1};
  uint8_t depth = 1;
  bool pointer = false;
  /* Items and fields at all depths. At most kValueMaxParts, so nothing that walks a
   * value, however its payloads are shared, has more than that to do. */
  uint64_t parts = 0;
};

struct ListPayload : Payload {
  Vector<PropValue> items;
};

struct StructPayload : Payload {
  Vector<PropValue::Field> fields;
};

struct BytesPayload : Payload {
  Vector<uint8_t> bytes;
};

const ListPayload &listOf(const void *p)
{
  return *static_cast<const ListPayload *>(p);
}

const StructPayload &structOf(const void *p)
{
  return *static_cast<const StructPayload *>(p);
}

const BytesPayload &bytesOf(const void *p)
{
  return *static_cast<const BytesPayload *>(p);
}

Status tooMany()
{
  return Status::error(StatusCode::OutOfRange,
                       "a value of more than 2^26 items and fields in all");
}

Status tooDeep()
{
  return Status::error(StatusCode::OutOfRange,
                       ("a value nested more than " + std::to_string(kValueMaxDepth) +
                        " levels")
                           .c_str());
}

/* How many items of a list, fields of a struct and bytes toString shows. */
constexpr int kShownItems = 64;
constexpr int kShownBytes = 32;

uint64_t mix(uint64_t h, uint64_t v)
{
  return detail::fnv1a64(std::string_view(reinterpret_cast<const char *>(&v), sizeof(v)),
                         h);
}

} // namespace

/* ---- makers ---- */

Result<PropValue> PropValue::makeList(Vector<PropValue> items)
{
  if (size_t(items.size()) > kListMaxItems) {
    return Status::error(StatusCode::OutOfRange, "a list of more than 2^24 items");
  }
  int depth = 0;
  bool pointer = false;
  uint64_t parts = uint64_t(items.size());
  for (const PropValue &item : items) {
    depth = std::max(depth, item.depth());
    pointer = pointer || item.holdsPointer();
    parts += item.partCount(); /* each at most the limit: no overflow in 2^24 of them */
  }
  if (depth + 1 > kValueMaxDepth) {
    return tooDeep();
  }
  if (parts > kValueMaxParts) {
    return tooMany();
  }
  ListPayload *p = litestl::alloc::New<ListPayload>("coredcc::PropValue list");
  p->depth = uint8_t(depth + 1);
  p->pointer = pointer;
  p->parts = parts;
  p->items = std::move(items);
  PropValue out;
  out.type_ = Type::List;
  out.heap_ = p;
  return out;
}

PropValue PropValue::ofList(Vector<PropValue> items)
{
  Result<PropValue> r = makeList(std::move(items));
  CDCC_CHECK(r.ok(), "ofList: too many items, or nested too deep");
  return std::move(r).value();
}

PropValue PropValue::ofNumbers(std::span<const double> numbers)
{
  Vector<PropValue> items;
  for (const double v : numbers) {
    items.append(ofFloat(v));
  }
  return ofList(std::move(items));
}

PropValue PropValue::ofInts(std::span<const int64_t> ints)
{
  Vector<PropValue> items;
  for (const int64_t v : ints) {
    items.append(ofInt(v));
  }
  return ofList(std::move(items));
}

Result<PropValue> PropValue::makeStruct(Vector<Field> fields)
{
  /* An absent field is left out, never held as Undefined: one form for ==, the hash and
   * the watchers. */
  for (int i = int(fields.size()) - 1; i >= 0; i--) {
    if (fields[i].value.isUndefined()) {
      fields.remove_at(i);
    }
  }
  const int n = int(fields.size());
  if (size_t(n) > kStructMaxFields) {
    return Status::error(StatusCode::OutOfRange, "a struct of more than 2^16 fields");
  }
  int depth = 0;
  bool pointer = false;
  uint64_t parts = uint64_t(n);
  for (const Field &f : fields) {
    const char *name = f.name.c_str();
    if (name[0] == 0 || strlen(name) != size_t(f.name.size())) {
      return Status::error(StatusCode::InvalidArgument,
                           "a struct field's name is empty or holds a NUL");
    }
    depth = std::max(depth, f.value.depth());
    pointer = pointer || f.value.holdsPointer();
    parts += f.value.partCount();
  }
  if (depth + 1 > kValueMaxDepth) {
    return tooDeep();
  }
  if (parts > kValueMaxParts) {
    return tooMany();
  }
  /* Two fields of one name: sorted, they are neighbours. */
  Vector<const char *> names;
  for (const Field &f : fields) {
    names.append(f.name.c_str());
  }
  std::sort(names.data(), names.data() + n, [](const char *a, const char *b) {
    return strcmp(a, b) < 0;
  });
  for (int i = 1; i < n; i++) {
    if (strcmp(names[i - 1], names[i]) == 0) {
      std::string msg = "a struct with two fields called ";
      appendQuoted(msg, names[i]);
      return Status::error(StatusCode::InvalidArgument, msg.c_str());
    }
  }
  StructPayload *p = litestl::alloc::New<StructPayload>("coredcc::PropValue struct");
  p->depth = uint8_t(depth + 1);
  p->pointer = pointer;
  p->parts = parts;
  p->fields = std::move(fields);
  PropValue out;
  out.type_ = Type::Struct;
  out.heap_ = p;
  return out;
}

PropValue PropValue::ofStruct(Vector<Field> fields)
{
  Result<PropValue> r = makeStruct(std::move(fields));
  CDCC_CHECK(r.ok(), "ofStruct: a bad field name, too many fields, or nested too deep");
  return std::move(r).value();
}

Result<PropValue> PropValue::makeBytes(std::span<const uint8_t> bytes)
{
  if (bytes.size() > kBytesMaxSize) {
    return Status::error(StatusCode::OutOfRange, "bytes of more than 64 MiB");
  }
  BytesPayload *p = litestl::alloc::New<BytesPayload>("coredcc::PropValue bytes");
  p->depth = 0;
  if (!bytes.empty()) {
    p->bytes.resize<false>(bytes.size());
    memcpy(p->bytes.data(), bytes.data(), bytes.size());
  }
  PropValue out;
  out.type_ = Type::Bytes;
  out.heap_ = p;
  return out;
}

PropValue PropValue::ofBytes(std::span<const uint8_t> bytes)
{
  Result<PropValue> r = makeBytes(bytes);
  CDCC_CHECK(r.ok(), "ofBytes: more than 64 MiB");
  return std::move(r).value();
}

/* ---- readers ---- */

size_t PropValue::listSize() const
{
  CDCC_CHECK(type_ == Type::List, "PropValue accessed as the wrong type");
  return size_t(listOf(heap_).items.size());
}

PropValue PropValue::listItem(size_t i) const
{
  CDCC_CHECK(i < listSize(), "PropValue list item out of range");
  return listOf(heap_).items[int(i)];
}

bool PropValue::listEachRaw(bool (*f)(void *, size_t, const PropValue &), void *fn) const
{
  CDCC_CHECK(type_ == Type::List, "PropValue accessed as the wrong type");
  size_t i = 0;
  for (const PropValue &item : listOf(heap_).items) {
    if (!f(fn, i++, item)) {
      return false;
    }
  }
  return true;
}

bool PropValue::listNumbers(std::span<double> out) const
{
  CDCC_CHECK(out.size() == listSize(), "listNumbers: one place for each item");
  size_t i = 0;
  for (const PropValue &item : listOf(heap_).items) {
    if (item.type_ == Type::Float) {
      out[i++] = item.d_[0];
    } else if (item.type_ == Type::Int) {
      out[i++] = double(item.i_);
    } else {
      return false;
    }
  }
  return true;
}

bool PropValue::listInts(std::span<int64_t> out) const
{
  CDCC_CHECK(out.size() == listSize(), "listInts: one place for each item");
  size_t i = 0;
  for (const PropValue &item : listOf(heap_).items) {
    if (item.type_ != Type::Int) {
      return false;
    }
    out[i++] = item.i_;
  }
  return true;
}

size_t PropValue::structSize() const
{
  CDCC_CHECK(type_ == Type::Struct, "PropValue accessed as the wrong type");
  return size_t(structOf(heap_).fields.size());
}

const string &PropValue::structName(size_t i) const
{
  CDCC_CHECK(i < structSize(), "PropValue struct field out of range");
  return structOf(heap_).fields[int(i)].name;
}

PropValue PropValue::structValue(size_t i) const
{
  CDCC_CHECK(i < structSize(), "PropValue struct field out of range");
  return structOf(heap_).fields[int(i)].value;
}

int PropValue::fieldIndex(std::string_view name) const
{
  CDCC_CHECK(type_ == Type::Struct, "PropValue accessed as the wrong type");
  const Vector<Field> &fields = structOf(heap_).fields;
  for (int i = 0; i < int(fields.size()); i++) {
    if (name == fields[i].name.c_str()) {
      return i;
    }
  }
  return -1;
}

std::optional<PropValue> PropValue::field(std::string_view name) const
{
  const int i = fieldIndex(name);
  return i < 0 ? std::nullopt : std::optional<PropValue>(structOf(heap_).fields[i].value);
}

std::span<const uint8_t> PropValue::asBytes() const
{
  CDCC_CHECK(type_ == Type::Bytes, "PropValue accessed as the wrong type");
  const Vector<uint8_t> &b = bytesOf(heap_).bytes;
  return {b.data(), size_t(b.size())};
}

std::optional<std::span<const uint8_t>> PropValue::tryBytes() const
{
  return type_ == Type::Bytes ? std::optional<std::span<const uint8_t>>(asBytes())
                              : std::nullopt;
}

int PropValue::depth() const
{
  return isCompound() ? static_cast<const Payload *>(heap_)->depth : 0;
}

bool PropValue::holdsPointer() const
{
  return type_ == Type::Pointer ||
         (isCompound() && static_cast<const Payload *>(heap_)->pointer);
}

uint64_t PropValue::partCount() const
{
  return type_ == Type::List || type_ == Type::Struct
             ? static_cast<const Payload *>(heap_)->parts
             : 0;
}

bool PropValue::sharesPayload(const PropValue &b) const
{
  return isCompound() && type_ == b.type_ && heap_ == b.heap_;
}

/* ---- the shared part of copy, drop, ==, hash and toString ---- */

void *PropValue::compoundShare() const
{
  static_cast<Payload *>(heap_)->refs.fetch_add(1, std::memory_order_relaxed);
  return heap_;
}

void PropValue::compoundRelease()
{
  Payload *p = static_cast<Payload *>(heap_);
  if (p->refs.fetch_sub(1, std::memory_order_acq_rel) != 1) {
    return;
  }
  if (type_ == Type::List) {
    litestl::alloc::Delete(static_cast<ListPayload *>(p));
  } else if (type_ == Type::Struct) {
    litestl::alloc::Delete(static_cast<StructPayload *>(p));
  } else {
    litestl::alloc::Delete(static_cast<BytesPayload *>(p));
  }
}

size_t PropValue::compoundHeapBytes() const
{
  return type_ == Type::List     ? sizeof(ListPayload)
         : type_ == Type::Struct ? sizeof(StructPayload)
                                 : sizeof(BytesPayload);
}

size_t PropValue::deepBytes() const
{
  size_t n = heapBytes();
  if (type_ == Type::String) {
    n += size_t(str().size());
  } else if (type_ == Type::List) {
    for (const PropValue &item : listOf(heap_).items) {
      n += sizeof(PropValue) + item.deepBytes();
    }
  } else if (type_ == Type::Struct) {
    for (const Field &f : structOf(heap_).fields) {
      n += sizeof(Field) + size_t(f.name.size()) + f.value.deepBytes();
    }
  } else if (type_ == Type::Bytes) {
    n += size_t(bytesOf(heap_).bytes.size());
  }
  return n;
}

bool PropValue::compoundEquals(const PropValue &b) const
{
  if (heap_ == b.heap_) {
    return true;
  }
  if (type_ == Type::List) {
    const Vector<PropValue> &x = listOf(heap_).items, &y = listOf(b.heap_).items;
    if (x.size() != y.size()) {
      return false;
    }
    for (int i = 0; i < int(x.size()); i++) {
      if (x[i] != y[i]) {
        return false;
      }
    }
    return true;
  }
  if (type_ == Type::Struct) {
    const Vector<Field> &x = structOf(heap_).fields, &y = structOf(b.heap_).fields;
    if (x.size() != y.size()) {
      return false;
    }
    for (int i = 0; i < int(x.size()); i++) {
      if (strcmp(x[i].name.c_str(), y[i].name.c_str()) != 0 || x[i].value != y[i].value) {
        return false;
      }
    }
    return true;
  }
  const Vector<uint8_t> &x = bytesOf(heap_).bytes, &y = bytesOf(b.heap_).bytes;
  return x.size() == y.size() &&
         (x.size() == 0 || memcmp(x.data(), y.data(), size_t(x.size())) == 0);
}

uint64_t PropValue::compoundHash() const
{
  uint64_t h = detail::fnv1a64("");
  if (type_ == Type::List) {
    const Vector<PropValue> &items = listOf(heap_).items;
    h = mix(h, uint64_t(items.size()));
    for (const PropValue &item : items) {
      h = mix(h, item.computeHash());
    }
  } else if (type_ == Type::Struct) {
    const Vector<Field> &fields = structOf(heap_).fields;
    h = mix(h, uint64_t(fields.size()));
    for (const Field &f : fields) {
      /* The name with its NUL, so "ab" + "c" and "a" + "bc" differ. */
      h = detail::fnv1a64(std::string_view(f.name.c_str(), size_t(f.name.size()) + 1), h);
      h = mix(h, f.value.computeHash());
    }
  } else {
    const Vector<uint8_t> &b = bytesOf(heap_).bytes;
    h = mix(h, uint64_t(b.size()));
    if (b.size() > 0) {
      h = detail::fnv1a64(
          std::string_view(reinterpret_cast<const char *>(b.data()), size_t(b.size())), h);
    }
  }
  return h;
}

void PropValue::compoundToString(std::string &out) const
{
  if (type_ == Type::List) {
    const Vector<PropValue> &items = listOf(heap_).items;
    out += '[';
    for (int i = 0; i < int(items.size()) && i < kShownItems; i++) {
      out += i ? ", " : "";
      out += items[i].toString();
    }
    if (int(items.size()) > kShownItems) {
      out += ", ... (" + std::to_string(items.size()) + " items)";
    }
    out += ']';
  } else if (type_ == Type::Struct) {
    const Vector<Field> &fields = structOf(heap_).fields;
    out += '{';
    for (int i = 0; i < int(fields.size()) && i < kShownItems; i++) {
      out += i ? " " : "";
      if (isIdentifier(fields[i].name.c_str())) {
        out += fields[i].name.c_str();
      } else {
        appendQuoted(out, fields[i].name.c_str());
      }
      out += '=';
      out += fields[i].value.toString();
    }
    if (int(fields.size()) > kShownItems) {
      out += " ... (" + std::to_string(fields.size()) + " fields)";
    }
    out += '}';
  } else {
    const Vector<uint8_t> &b = bytesOf(heap_).bytes;
    out += "x\"";
    appendHex(out, b.data(), size_t(std::min(int(b.size()), kShownBytes)));
    out += '"';
    if (int(b.size()) > kShownBytes) {
      out += "... (" + std::to_string(b.size()) + " bytes)";
    }
  }
}

} // namespace coredcc
