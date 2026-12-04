#include "coredcc/bind/value_facades.h"

#include "coredcc/bind/checked.h"
#include "coredcc/bind/detail.h"

#include "litestl/binding/binding.h"
#include "litestl/binding/manager.h"
#include "litestl/util/alloc.h"

#include <cmath>
#include <cstring>
#include <string>

namespace coredcc::script {

using detail::error;
using detail::failed;
using detail::ok;
using detail::view;
using litestl::util::Vector;

struct ValueParts::Core {
  Vector<PropValue::Field> parts;
};

ValueParts::ValueParts() : core_(std::make_shared<Core>())
{
}

const litestl::binding::types::Struct<ValueParts> *ValueParts::defineBindings()
{
  static litestl::binding::types::Struct<ValueParts> *st = nullptr;
  if (!st) {
    litestl::alloc::PermanentGuard guard;
    st = new litestl::binding::types::Struct<ValueParts>("coredcc::ValueParts",
                                                         sizeof(ValueParts));
    BIND_STRUCT_COPY_CONSTRUCTOR(st);
  }
  return st;
}

namespace {

/* 2^53: every integer up to it, either way, is a double. */
constexpr double kExact = 9007199254740992.0;

Status wrongType(const PropValue &v, const char *want)
{
  return error(StatusCode::InvalidArgument,
               std::string("a ") + propValueTypeName(v.type()) + " value isn't " + want);
}

ValueResult made(Result<PropValue> v)
{
  return v.ok() ? ok<ValueResult>(std::move(*v)) : failed<ValueResult>(v.status());
}

} // namespace

ValueParts newValueParts()
{
  return ValueParts();
}

Status valuePartsAdd(const ValueParts &parts, const string &name, const PropValue &value)
{
  Vector<PropValue::Field> &all = parts.core().parts;
  if (size_t(all.size()) >= kListMaxItems) {
    return error(StatusCode::OutOfRange, "more than 2^24 parts");
  }
  all.append({name, value});
  return Status();
}

ValueResult valueListMake(const ValueParts &parts)
{
  Vector<PropValue::Field> taken = std::move(parts.core().parts);
  parts.core().parts = Vector<PropValue::Field>();
  Vector<PropValue> items;
  for (PropValue::Field &f : taken) {
    items.append(std::move(f.value));
  }
  return made(PropValue::makeList(std::move(items)));
}

ValueResult valueStructMake(const ValueParts &parts)
{
  Vector<PropValue::Field> taken = std::move(parts.core().parts);
  parts.core().parts = Vector<PropValue::Field>();
  return made(PropValue::makeStruct(std::move(taken)));
}

ValueResult valueListOfNumbers(std::span<const double> numbers)
{
  if (numbers.size() > kListMaxItems) {
    return failed<ValueResult>(error(StatusCode::OutOfRange, "a list of more than 2^24"));
  }
  return ok<ValueResult>(PropValue::ofNumbers(numbers));
}

ValueResult valueListOfInts(std::span<const double> numbers)
{
  if (numbers.size() > kListMaxItems) {
    return failed<ValueResult>(error(StatusCode::OutOfRange, "a list of more than 2^24"));
  }
  Vector<PropValue> items;
  for (const double d : numbers) {
    if (!(std::fabs(d) <= kExact) || std::trunc(d) != d) {
      return failed<ValueResult>(
          error(StatusCode::InvalidArgument, "a number that isn't a whole one within 2^53"));
    }
    items.append(PropValue::ofInt(int64_t(d)));
  }
  return made(PropValue::makeList(std::move(items)));
}

ValueResult valueBytesMake(std::span<const uint8_t> bytes)
{
  return made(PropValue::makeBytes(bytes));
}

IntResult valueListSize(const PropValue &v)
{
  if (v.type() != PropValue::Type::List) {
    return failed<IntResult>(wrongType(v, "a List"));
  }
  return ok<IntResult>(int64_t(v.listSize()));
}

ValueResult valueListItem(const PropValue &v, int32_t i)
{
  if (v.type() != PropValue::Type::List) {
    return failed<ValueResult>(wrongType(v, "a List"));
  }
  if (i < 0 || size_t(i) >= v.listSize()) {
    return failed<ValueResult>(error(StatusCode::OutOfRange, "past the list's end"));
  }
  return ok<ValueResult>(v.listItem(size_t(i)));
}

IntResult valueListNumberKind(const PropValue &v)
{
  if (v.type() != PropValue::Type::List) {
    return failed<IntResult>(wrongType(v, "a List"));
  }
  bool floats = true, ints = true;
  for (size_t i = 0; i < v.listSize() && (floats || ints); i++) {
    const PropValue item = v.listItem(i);
    const std::optional<int64_t> n = item.tryInt();
    floats = floats && item.type() == PropValue::Type::Float;
    ints = ints && n && std::fabs(double(*n)) <= kExact && int64_t(double(*n)) == *n;
  }
  return ok<IntResult>(int64_t(floats ? 1 : (ints ? 2 : 0)));
}

Status valueListNumbers(const PropValue &v, std::span<double> out)
{
  const IntResult kind = valueListNumberKind(v);
  if (!kind.status.ok()) {
    return kind.status;
  }
  if (kind.value == 0 || out.size() != v.listSize() || !v.listNumbers(out)) {
    return error(StatusCode::InvalidArgument,
                 kind.value == 0 ? "the list isn't of Floats, or of Ints within 2^53"
                                 : "one place for each item is needed");
  }
  return Status();
}

IntResult valueStructSize(const PropValue &v)
{
  if (v.type() != PropValue::Type::Struct) {
    return failed<IntResult>(wrongType(v, "a Struct"));
  }
  return ok<IntResult>(int64_t(v.structSize()));
}

StringResult valueStructName(const PropValue &v, int32_t i)
{
  if (v.type() != PropValue::Type::Struct) {
    return failed<StringResult>(wrongType(v, "a Struct"));
  }
  if (i < 0 || size_t(i) >= v.structSize()) {
    return failed<StringResult>(error(StatusCode::OutOfRange, "past the last field"));
  }
  return ok<StringResult>(v.structName(size_t(i)));
}

ValueResult valueStructValue(const PropValue &v, int32_t i)
{
  if (v.type() != PropValue::Type::Struct) {
    return failed<ValueResult>(wrongType(v, "a Struct"));
  }
  if (i < 0 || size_t(i) >= v.structSize()) {
    return failed<ValueResult>(error(StatusCode::OutOfRange, "past the last field"));
  }
  return ok<ValueResult>(v.structValue(size_t(i)));
}

IntResult valueBytesSize(const PropValue &v)
{
  const std::optional<std::span<const uint8_t>> bytes = v.tryBytes();
  return bytes ? ok<IntResult>(int64_t(bytes->size()))
               : failed<IntResult>(wrongType(v, "Bytes"));
}

Status valueBytesRead(const PropValue &v, std::span<uint8_t> out)
{
  const std::optional<std::span<const uint8_t>> bytes = v.tryBytes();
  if (!bytes) {
    return wrongType(v, "Bytes");
  }
  if (out.size() != bytes->size()) {
    return error(StatusCode::InvalidArgument, "one place for each byte is needed");
  }
  if (!bytes->empty()) {
    memcpy(out.data(), bytes->data(), bytes->size());
  }
  return Status();
}

void addValueBindings(litestl::binding::BindingManager *mgr)
{
  using litestl::binding::Bind;
  litestl::alloc::PermanentGuard guard;
  mgr->add(Bind<ValueParts>());
  BIND_FACADE(mgr, "coredcc::newValueParts", script::newValueParts, MARGS());
  BIND_FACADE(mgr,
              "coredcc::valuePartsAdd",
              script::valuePartsAdd,
              MARGS("parts", "name", "value"));
  BIND_FACADE(mgr, "coredcc::valueListMake", script::valueListMake, MARGS("parts"));
  BIND_FACADE(mgr, "coredcc::valueStructMake", script::valueStructMake, MARGS("parts"));
  BIND_FACADE(mgr,
              "coredcc::valueListOfNumbers",
              script::valueListOfNumbers,
              MARGS("numbers"));
  BIND_FACADE(mgr, "coredcc::valueListOfInts", script::valueListOfInts, MARGS("numbers"));
  BIND_FACADE(mgr, "coredcc::valueBytesMake", script::valueBytesMake, MARGS("bytes"));
  BIND_FACADE(mgr, "coredcc::valueListSize", script::valueListSize, MARGS("v"));
  BIND_FACADE(mgr, "coredcc::valueListItem", script::valueListItem, MARGS("v", "i"));
  BIND_FACADE(mgr,
              "coredcc::valueListNumberKind",
              script::valueListNumberKind,
              MARGS("v"));
  BIND_FACADE(mgr,
              "coredcc::valueListNumbers",
              script::valueListNumbers,
              MARGS("v", "out"));
  BIND_FACADE(mgr, "coredcc::valueStructSize", script::valueStructSize, MARGS("v"));
  BIND_FACADE(mgr, "coredcc::valueStructName", script::valueStructName, MARGS("v", "i"));
  BIND_FACADE(mgr,
              "coredcc::valueStructValue",
              script::valueStructValue,
              MARGS("v", "i"));
  BIND_FACADE(mgr, "coredcc::valueBytesSize", script::valueBytesSize, MARGS("v"));
  BIND_FACADE(mgr, "coredcc::valueBytesRead", script::valueBytesRead, MARGS("v", "out"));
}

} // namespace coredcc::script
