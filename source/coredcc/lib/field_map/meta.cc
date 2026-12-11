/* A field's meta: its def as data (lib/field_map/common.h, props/def_data.h). */
#include "coredcc/lib/field_map/common.h"

#include "coredcc/props/def_data.h"
#include "coredcc/props/value_io.h"

#include <memory>
#include <string>

namespace coredcc::detail::fmap {

namespace {

/* `data` read back as a def (off the stack: a def is 680 bytes): of `def`'s kind and name.
 * defFromValue adds the names it doesn't know to a table of its own here. */
Status checkData(const Runtime &rt, const PropertyDef &def, const PropValue &data)
{
  const std::string name = def.apiName().c_str();
  auto scratch = std::make_unique<NameTable>();
  bool ignored = false;
  auto read = std::make_unique<Result<PropertyDef>>(
      defFromValue(data, rt, scratch.get(), &ignored, DefUse::Any));
  if (!read->ok()) {
    return Status::error(StatusCode::InvalidArgument,
                         ("FieldLayout: '" + name + "': its data isn't a definition: " +
                          read->status().message())
                             .c_str());
  }
  if ((*read)->kind() != def.kind() || !((*read)->apiName() == def.apiName())) {
    return Status::error(StatusCode::InvalidArgument,
                         ("FieldLayout: '" + name + "': its data is the definition of " +
                          propKindName((*read)->kind()) + " '" + (*read)->apiName().c_str() +
                          "', not of this " + propKindName(def.kind()))
                             .c_str());
  }
  return Status();
}

} // namespace

Status fieldMeta(const Runtime &rt,
                 const NameTable *names,
                 const PropertyDef &def,
                 const PropValue &data,
                 Vector<uint8_t> &out)
{
  const std::string name = def.apiName().c_str();
  if (data.isUndefined()) {
    if (Status s = defToBytes(def, rt, names, out); !s.ok()) {
      return Status::error(StatusCode::InvalidArgument,
                           ("FieldLayout: '" + name + "': " + s.message()).c_str());
    }
  } else {
    CDCC_TRY(checkData(rt, def, data));
    BytesWriter w;
    ValueCodec codec(rt, const_cast<NameTable *>(names)); /* writing only looks names up */
    writeValue(w, data, codec);
    if (!w.status().ok()) {
      return Status::error(StatusCode::InvalidArgument,
                           ("FieldLayout: '" + name + "': its definition as data: " +
                            w.status().message())
                               .c_str());
    }
    out = w.take();
  }
  if (out.size() > io::kMaxMetaBytes) {
    return Status::error(StatusCode::InvalidArgument,
                         ("FieldLayout: '" + name + "': its definition as data is " +
                          std::to_string(out.size()) + " bytes, and a field's meta holds at most " +
                          std::to_string(io::kMaxMetaBytes) +
                          " (a long default, or many enum items, can pass it)")
                             .c_str());
  }
  return Status();
}

} // namespace coredcc::detail::fmap
