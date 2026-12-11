/* A payload's fields read without its provider (lib/read_fields.h). */
#include "coredcc/lib/read_fields.h"

#include "coredcc/base/text.h"

#include "coredcc/lib/attachment.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/field_layout.h"
#include "coredcc/lib/field_map.h"
#include "coredcc/lib/field_map/common.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/payload_access.h"
#include "coredcc/lib/payload_schema.h"
#include "coredcc/lib/type_names.h"
#include "coredcc/props/def_data.h"

#include <string>
#include <utility>

namespace coredcc {

using litestl::util::Vector;
namespace io = litestl::io;

namespace {

/* A def is 680 bytes, and a meta's value may be large: both off the stack. */
FieldDefInfo defOf(const Runtime &rt, io::Field f, NameTable *names)
{
  FieldDefInfo out;
  out.name = lsString(f.name());
  out.laterType = detail::fmap::formOf(f.type()) != 0;
  const std::span<const uint8_t> meta = f.meta();
  if (meta.empty()) {
    out.why = Status::error(StatusCode::NotFound,
                            ("'" + std::string(f.name()) + "' has no definition in its schema").c_str());
    return out;
  }
  Result<PropValue> v = defValueFromBytes(meta, rt, names);
  if (!v.ok()) {
    out.why = v.status();
    return out;
  }
  auto def = std::make_unique<Result<PropertyDef>>(
      defFromValue(*v, rt, names, &out.ignored, DefUse::Any));
  if (!def->ok()) {
    out.why = def->status();
    return out;
  }
  if (!((*def)->apiName() == out.name)) {
    out.why = Status::error(StatusCode::InvalidArgument,
                            ("'" + std::string(f.name()) + "': its definition is of another name").c_str());
    return out;
  }
  out.def = std::make_shared<const PropertyDef>(std::move(**def));
  return out;
}

Result<BlockPayload> blockPayload(Library &lib, BlockHandle h)
{
  const Datablock *b = lib.get(h);
  if (!b) {
    return Status::error(StatusCode::NotFound, "no such block");
  }
  if (b->state() == BlockState::Placeholder &&
      b->placeholderReason() == PlaceholderReason::MissingType)
  {
    return b->placeholderData();
  }
  if (b->state() == BlockState::Live && b->type()) {
    return writePayload(lib, h);
  }
  return Status::error(StatusCode::FailedPrecondition,
                       ("'" + std::string(b->name().c_str()) + "' has no payload to read").c_str());
}

Result<BlockPayload> attachmentPayload(Library &lib, BlockHandle h, std::string_view typeName)
{
  if (!lib.get(h)) {
    return Status::error(StatusCode::NotFound, "no such block");
  }
  const std::string_view current =
      canonicalTypeName(lib.runtime(), TypeNameKind::Attachment, typeName);
  const BlockPayload *opaque = nullptr;
  lib.forEachOpaqueAttachment(h, [&](const OpaqueAttachment &o) {
    if (std::string_view(o.typeName.c_str()) == current) {
      opaque = &o.payload;
    }
  });
  if (opaque) {
    return *opaque;
  }
  const AttachmentTypeRegistry &reg = lib.runtime().ext<AttachmentTypeRegistry>();
  const AttachmentTypeRegistry::Entry *e = reg.find(detail::typeNamed(current));
  void *data = nullptr;
  if (e) {
    lib.forEachAttachment(h, [&](TypeId type, void *d) {
      if (type == detail::typeNamed(current)) {
        data = d;
      }
    });
  }
  if (!data) {
    return Status::error(StatusCode::NotFound,
                         ("the block has no attachment '" + std::string(typeName) + "'").c_str());
  }
  return detail::PayloadAccess::writeAttachment(lib, h, *e, data);
}

/* Any layout gives readRecordValues the pointer's type, which is the same for all. */
Result<FieldLayout> pointerLayout(const Runtime &rt)
{
  Vector<PropertyDef> one;
  one.append(PropertyDef::boolProp("unused"));
  return FieldLayout::make(rt, "coredcc.readFields", std::move(one));
}

} // namespace

Vector<FieldDefInfo> fieldDefs(const Runtime &rt, const PayloadSchema &schema, NameTable *names)
{
  Vector<FieldDefInfo> out;
  const io::RecordType &type = schema.type();
  for (int i = 0; i < type.fieldCount(); i++) {
    out.append(defOf(rt, type.field(i), names));
  }
  return out;
}

Result<Vector<FieldDefInfo>> payloadFieldDefs(Library &lib, const BlockPayload &payload)
{
  if (!payload.schema) {
    return Status::error(StatusCode::Unsupported,
                         "the payload has no schema: it is named entries (BlockReader::entries)");
  }
  return fieldDefs(lib.runtime(), *payload.schema, &lib.fileNames());
}

Result<PropValue> readPayloadFields(Library &lib, const BlockPayload &payload, uint64_t budget)
{
  Result<Vector<FieldDefInfo>> defs = payloadFieldDefs(lib, payload);
  CDCC_TRY(defs.status());
  Result<FieldLayout> layout = pointerLayout(lib.runtime());
  CDCC_TRY(layout.status());
  Vector<const PropertyDef *> byIndex;
  for (const FieldDefInfo &d : *defs) {
    byIndex.append(d.def.get());
  }
  uint64_t left = budget;
  detail::FieldRead c{
      lib.runtime(),
      &lib.fileNames(),
      std::span<const RefCell>(payload.refs.data(), payload.refs.size()),
      [&left](uint64_t n) {
        if (n > left) {
          return false;
        }
        left -= n;
        return true;
      },
      [](BlockEntry &, uint8_t, std::span<const uint8_t>) { return true; },
      [](BlockEntry &, uint8_t) { return false; },
      Status()};
  Vector<PropValue> values;
  if (!detail::readRecordValues(c,
                                *layout,
                                *payload.schema,
                                std::span<const PropertyDef *const>(byIndex.data(), byIndex.size()),
                                std::span<const uint8_t>(payload.bytes.data(), payload.bytes.size()),
                                values))
  {
    return c.status;
  }
  Vector<PropValue::Field> fields;
  for (int i = 0; i < int(values.size()); i++) {
    if (values[i].isUndefined()) {
      continue;
    }
    PropValue v = std::move(values[i]);
    if (const PropertyDef *def = byIndex[i]) {
      Result<PropValue> typed = coerce(lib.runtime(), *def, v);
      if (typed.ok() && detail::keptValue(v, *typed)) {
        v = std::move(*typed);
      }
    }
    const litestl::util::string &name = (*defs)[i].name;
    int at = -1;
    for (int j = 0; j < int(fields.size()); j++) {
      at = fields[j].name == name ? j : at;
    }
    if (at >= 0) {
      fields[at].value = std::move(v); /* a name twice: the last */
    } else {
      fields.append(PropValue::Field{name, std::move(v)});
    }
  }
  Result<PropValue> out = PropValue::makeStruct(std::move(fields));
  if (!out.ok()) {
    return Status::error(StatusCode::InvalidArgument,
                         (std::string("the fields can't be a struct value: ") + out.status().message())
                             .c_str());
  }
  return out;
}

Result<Vector<FieldDefInfo>> fieldDefs(Library &lib, BlockHandle h)
{
  Result<BlockPayload> p = blockPayload(lib, h);
  CDCC_TRY(p.status());
  return payloadFieldDefs(lib, *p);
}

Result<Vector<FieldDefInfo>>
attachmentFieldDefs(Library &lib, BlockHandle h, std::string_view typeName)
{
  Result<BlockPayload> p = attachmentPayload(lib, h, typeName);
  CDCC_TRY(p.status());
  return payloadFieldDefs(lib, *p);
}

Result<PropValue> readFields(Library &lib, BlockHandle h, uint64_t budget)
{
  Result<BlockPayload> p = blockPayload(lib, h);
  CDCC_TRY(p.status());
  return readPayloadFields(lib, *p, budget);
}

Result<PropValue>
readAttachmentFields(Library &lib, BlockHandle h, std::string_view typeName, uint64_t budget)
{
  Result<BlockPayload> p = attachmentPayload(lib, h, typeName);
  CDCC_TRY(p.status());
  return readPayloadFields(lib, *p, budget);
}

Vector<FieldDefInfo> BlockReader::fieldDefs() const
{
  if (!payload_.schema) {
    return {};
  }
  return coredcc::fieldDefs(lib_.runtime(), *payload_.schema, &lib_.fileNames());
}

} // namespace coredcc
