/* PayloadMigrators and the struct helpers (lib/payload_migrators.h). The chain runs in
 * lib/payload_migrate.cc. */
#include "coredcc/lib/payload_migrators.h"

#include "coredcc/base/kit.h"
#include "coredcc/base/runtime.h"
#include "coredcc/base/text.h"

#include "litestl/util/alloc.h"

#include <cstring>
#include <string>
#include <utility>

namespace coredcc {

using litestl::util::Vector;

PayloadMigrators::~PayloadMigrators()
{
  for (Entry *e : entries_) {
    litestl::alloc::Delete(e);
  }
}

Status PayloadMigrators::add(PayloadKind kind,
                             std::string_view type,
                             uint32_t fromVersion,
                             Fn fn)
{
  const bool block = kind == PayloadKind::Block;
  const std::string name = std::string(block ? "block:" : "attachment:") +
                           std::string(type) + ":" + std::to_string(fromVersion);
  const std::string what = "payload migrator '" + name + "'";
  if (!block && kind != PayloadKind::Attachment) {
    return Status::error(StatusCode::InvalidArgument,
                         "payload migrator: the kind must be Block or Attachment");
  }
  if (type.empty() || memchr(type.data(), 0, type.size())) {
    return Status::error(StatusCode::InvalidArgument, (what + ": no type name").c_str());
  }
  if (fromVersion == 0 || fromVersion == UINT32_MAX) {
    return Status::error(
        StatusCode::InvalidArgument,
        (what + ": payload versions start at 1, and the last has no next").c_str());
  }
  if (!fn) {
    return Status::error(StatusCode::InvalidArgument, (what + ": no function").c_str());
  }
  CDCC_TRY(rt_.kits().checkOwner(kExtName, name));
  const TypeId id = TypeId::of(type);
  if (find(kind, id, fromVersion)) {
    return Status::error(StatusCode::AlreadyExists,
                         (what + " is already registered").c_str());
  }
  Entry *e = litestl::alloc::New<Entry>("coredcc::PayloadMigrators::Entry");
  e->kind = kind;
  e->type = id;
  e->from = fromVersion;
  e->fn = std::move(fn);
  entries_.append(e);
  rt_.kits().recordOwner(kExtName, name);
  return Status();
}

bool PayloadMigrators::has(PayloadKind kind, TypeId type) const
{
  for (const Entry *e : entries_) {
    if (e->kind == kind && e->type == type) {
      return true;
    }
  }
  return false;
}

uint32_t PayloadMigrators::lowest(PayloadKind kind, TypeId type) const
{
  uint32_t low = 0;
  for (const Entry *e : entries_) {
    if (e->kind == kind && e->type == type && (low == 0 || e->from < low)) {
      low = e->from;
    }
  }
  return low;
}

const PayloadMigrators::Fn *
PayloadMigrators::find(PayloadKind kind, TypeId type, uint32_t fromVersion) const
{
  for (const Entry *e : entries_) {
    if (e->kind == kind && e->type == type && e->from == fromVersion) {
      return &e->fn;
    }
  }
  return nullptr;
}

/* ---- struct helpers ---- */

namespace {

Status refuse(const char *why)
{
  return Status::error(StatusCode::InvalidArgument, why);
}

/* lsString checks for a NUL: a name from file data must be checked first. */
bool badName(std::string_view name)
{
  return name.empty() || name.find(char(0)) != std::string_view::npos;
}

/* The fields of `s`, a struct value or Undefined; false for anything else. */
bool fieldsOf(const PropValue &s, Vector<PropValue::Field> &out)
{
  if (!s.isUndefined() && s.type() != PropValue::Type::Struct) {
    return false;
  }
  for (size_t i = 0; !s.isUndefined() && i < s.structSize(); i++) {
    out.append(PropValue::Field{s.structName(i), s.structValue(i)});
  }
  return true;
}

/* makeStruct checks names and the count, so a migrator's edit never asserts. */
Status store(PropValue &fields, Vector<PropValue::Field> f)
{
  Result<PropValue> made = PropValue::makeStruct(std::move(f));
  if (!made.ok()) {
    return made.status();
  }
  fields = std::move(made).value();
  return Status();
}

} // namespace

namespace fieldedit {

Status setField(PropValue &fields, std::string_view name, const PropValue &value)
{
  Vector<PropValue::Field> f;
  if (!fieldsOf(fields, f)) {
    return refuse("setField: the fields aren't a struct value");
  }
  if (badName(name)) {
    return refuse("setField: a name that is empty or holds a NUL");
  }
  bool placed = false;
  Vector<PropValue::Field> out;
  for (PropValue::Field &x : f) {
    if (name == x.name.c_str()) {
      placed = true;
      if (!value.isUndefined()) {
        out.append(PropValue::Field{std::move(x.name), value});
      }
      continue;
    }
    out.append(std::move(x));
  }
  if (!placed && !value.isUndefined()) {
    out.append(PropValue::Field{lsString(name), value});
  }
  return store(fields, std::move(out));
}

Status removeField(PropValue &fields, std::string_view name)
{
  return setField(fields, name, PropValue());
}

Status renameField(PropValue &fields, std::string_view from, std::string_view to)
{
  Vector<PropValue::Field> f;
  if (!fieldsOf(fields, f)) {
    return refuse("renameField: the fields aren't a struct value");
  }
  if (badName(from) || badName(to)) {
    return refuse("renameField: a name that is empty or holds a NUL");
  }
  bool has = false;
  for (const PropValue::Field &x : f) {
    has = has || from == x.name.c_str();
  }
  if (!has || from == to) {
    return Status();
  }
  Vector<PropValue::Field> out;
  for (PropValue::Field &x : f) {
    if (to == x.name.c_str()) {
      continue;
    }
    out.append(from == x.name.c_str() ? PropValue::Field{lsString(to), std::move(x.value)}
                                      : std::move(x));
  }
  return store(fields, std::move(out));
}

} // namespace fieldedit

} // namespace coredcc
