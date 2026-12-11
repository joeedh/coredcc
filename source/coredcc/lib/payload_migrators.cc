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

Status PayloadMigrators::add(TypeNameKind kind,
                             std::string_view type,
                             uint32_t fromVersion,
                             Fn fn)
{
  const bool block = kind == TypeNameKind::Block;
  const std::string name = std::string(block ? "block:" : "attachment:") +
                           std::string(type) + ":" + std::to_string(fromVersion);
  const std::string what = "payload migrator '" + name + "'";
  if (!block && kind != TypeNameKind::Attachment) {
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

bool PayloadMigrators::has(TypeNameKind kind, TypeId type) const
{
  for (const Entry *e : entries_) {
    if (e->kind == kind && e->type == type) {
      return true;
    }
  }
  return false;
}

const PayloadMigrators::Fn *
PayloadMigrators::find(TypeNameKind kind, TypeId type, uint32_t fromVersion) const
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

Vector<PropValue::Field> fieldsOf(const PropValue &s)
{
  Vector<PropValue::Field> out;
  for (size_t i = 0; s.type() == PropValue::Type::Struct && i < s.structSize(); i++) {
    out.append(PropValue::Field{s.structName(i), s.structValue(i)});
  }
  return out;
}

} // namespace

PropValue
withField(const PropValue &fields, std::string_view name, const PropValue &value)
{
  Vector<PropValue::Field> f = fieldsOf(fields);
  Vector<PropValue::Field> out;
  bool placed = false;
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
  return PropValue::ofStruct(std::move(out));
}

PropValue withoutField(const PropValue &fields, std::string_view name)
{
  return withField(fields, name, PropValue());
}

PropValue
renamedField(const PropValue &fields, std::string_view from, std::string_view to)
{
  const std::optional<PropValue> v =
      fields.type() == PropValue::Type::Struct ? fields.field(from) : std::nullopt;
  if (!v || from == to) {
    return fields;
  }
  Vector<PropValue::Field> out;
  for (PropValue::Field &x : fieldsOf(fields)) {
    if (to == x.name.c_str()) {
      continue;
    }
    out.append(from == x.name.c_str() ? PropValue::Field{lsString(to), std::move(x.value)}
                                      : std::move(x));
  }
  return PropValue::ofStruct(std::move(out));
}

} // namespace coredcc
