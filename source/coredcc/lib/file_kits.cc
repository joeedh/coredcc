/* Which kit a type comes from (lib/file_kits.h). */
#include "coredcc/lib/file_kits.h"

#include "coredcc/base/kit.h"
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/library.h"

#include <string>

namespace coredcc {

const KitNeed *FileKits::find(FileTypeKind kind, std::string_view type) const
{
  const auto at = byType_.find({uint8_t(kind), std::string(type)});
  return at == byType_.end() ? nullptr : &at->second;
}

void FileKits::note(FileTypeKind kind,
                    std::string_view type,
                    std::string_view kit,
                    uint32_t version)
{
  KitNeed &n = byType_[{uint8_t(kind), std::string(type)}];
  if (n.kit == litestl::util::string(std::string(kit).c_str()) && n.version > version) {
    return;
  }
  n.kit = litestl::util::string(std::string(kit).c_str());
  n.version = version;
}

bool kitOfType(const Library &lib, FileTypeKind kind, std::string_view type, KitNeed &out)
{
  const KitRegistry &kits = lib.runtime().kits();
  const Kit *owner = kind == FileTypeKind::Block
                         ? kits.ownerOf<BlockTypeRegistry>(type)
                         : kits.ownerOf<AttachmentTypeRegistry>(type);
  if (owner && owner != kits.core()) {
    out.kit = owner->name();
    out.version = owner->def().versionNumber();
    return true;
  }
  if (const KitNeed *need = lib.fileKits().find(kind, type)) {
    out = *need;
    return true;
  }
  return false;
}

Status withKit(const Library &lib, FileTypeKind kind, std::string_view type, Status why)
{
  const KitNeed *need = lib.fileKits().find(kind, type);
  if (!need || why.ok()) {
    return why;
  }
  const Kit *have = lib.runtime().kits().find(need->kit.c_str());
  std::string text = std::string(why.message()) + " (from the kit '" + need->kit.c_str() +
                     "', version " + std::to_string(need->version);
  if (!have) {
    text += ", which isn't loaded)";
  } else if (have->def().versionNumber() < need->version) {
    text += ", of which version " + std::to_string(have->def().versionNumber()) +
            " is loaded)";
  } else {
    text += ")";
  }
  Status out = Status::error(why.code(), text.c_str());
  for (const litestl::util::string &s : why.suggestions()) {
    out.suggest(s.c_str());
  }
  return out;
}

} // namespace coredcc
