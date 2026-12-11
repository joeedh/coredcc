/* A field's meta: its def as data (lib/field_map/common.h, props/def_data.h). */
#include "coredcc/lib/field_map/common.h"

#include "coredcc/props/def_data.h"
#include "coredcc/props/value_io.h"

#include <string>

namespace coredcc::detail::fmap {

Status fieldMeta(const Runtime &rt, const PropertyDef &def, const PropValue &data, Vector<uint8_t> &out)
{
  const std::string name = def.apiName().c_str();
  if (data.isUndefined()) {
    if (Status s = defToBytes(def, rt, nullptr, out); !s.ok()) {
      return Status::error(StatusCode::InvalidArgument,
                           ("FieldLayout: '" + name + "': " + s.message()).c_str());
    }
  } else {
    BytesWriter w;
    ValueCodec codec(rt, nullptr);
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
