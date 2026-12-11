/* Former names of a layout's defs (plan A5 §4.6, level 2): FieldLayout::formerly and
 * takerOf. A payload of fields applies them through planFields (field_map/types.cc), one
 * of named entries through takerOf (block_fields.cc's targets). */
#include "coredcc/lib/field_layout.h"

#include "coredcc/base/text.h"

#include <cstring>
#include <string>

namespace coredcc {

FieldLayout &FieldLayout::formerly(std::string_view field, std::string_view oldName)
{
  /* The names last: one may hold a NUL, which ends the message. */
  const std::string names =
      " ('" + std::string(field) + "', '" + std::string(oldName) + "')";
  const char *why = nullptr;
  if (indexOf(field) < 0) {
    why = "no def has that name";
  } else if (oldName.empty() || memchr(oldName.data(), 0, oldName.size())) {
    why = "a former name can't be empty or hold a NUL";
  } else if (indexOf(oldName) >= 0) {
    why = "a def has that name, and a field of a def's own name is that def's";
  } else {
    for (const Alias &a : aliases_) {
      if (oldName == a.formerly.c_str()) {
        why = "it is already a former name";
      }
    }
  }
  if (why) {
    if (status_.ok()) {
      status_ =
          Status::error(StatusCode::InvalidArgument,
                        (std::string("FieldLayout::formerly: ") + why + names).c_str());
    }
    return *this;
  }
  aliases_.append(Alias{lsString(field), lsString(oldName)});
  return *this;
}

int FieldLayout::takerOf(std::string_view name) const
{
  const int at = indexOf(name);
  if (at >= 0) {
    return at;
  }
  for (const Alias &a : aliases_) {
    if (name == a.formerly.c_str()) {
      return indexOf(a.field.c_str());
    }
  }
  return -1;
}

} // namespace coredcc
