/* Which kit a type comes from (lib/file_kits.h). */
#include "coredcc/lib/file_kits.h"

#include "coredcc/base/kit.h"
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/registry.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/type_names.h"

#include <string>

namespace coredcc {

const KitNeed *FileKits::find(PayloadKind kind, std::string_view type) const
{
  const auto at = byType_.find({uint8_t(kind), std::string(type)});
  return at == byType_.end() ? nullptr : &at->second;
}

void FileKits::note(PayloadKind kind,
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

void FileKits::keepSection(uint8_t kind, std::span<const uint8_t> bytes)
{
  int at = 0;
  while (at < int(sections_.size()) && sections_[at].kind < kind) {
    at++;
  }
  Section s;
  s.kind = kind;
  for (uint8_t b : bytes) {
    s.bytes.append(b);
  }
  if (at < int(sections_.size()) && sections_[at].kind == kind) {
    sections_[at] = std::move(s); /* the later file's, as note() keeps for a known kind */
    return;
  }
  sections_.append(std::move(s));
  for (int i = int(sections_.size()) - 1; i > at; i--) {
    std::swap(sections_[i], sections_[i - 1]);
  }
}

static bool typeRegistered(const Runtime &rt, PayloadKind kind, std::string_view type)
{
  const TypeId id = detail::typeNamed(type);
  if (kind == PayloadKind::Block) {
    const BlockTypeRegistry *types = rt.findExt<BlockTypeRegistry>();
    return types && types->find(id);
  }
  const AttachmentTypeRegistry *types = rt.findExt<AttachmentTypeRegistry>();
  return types && types->find(id);
}

/* The kit that registered `type` here, or null for none or core. */
static const Kit *ownerOf(const Runtime &rt, PayloadKind kind, std::string_view type)
{
  const KitRegistry &kits = rt.kits();
  const Kit *owner = kind == PayloadKind::Block ? kits.ownerOf<BlockTypeRegistry>(type)
                                                 : kits.ownerOf<AttachmentTypeRegistry>(type);
  return owner == kits.core() ? nullptr : owner;
}

const KitNeed *fileKitOf(const Library &lib, PayloadKind kind, std::string_view type)
{
  const KitNeed *need = lib.fileKits().find(kind, type);
  if (!need || !typeRegistered(lib.runtime(), kind, type)) {
    return need;
  }
  const Kit *owner = ownerOf(lib.runtime(), kind, type);
  return owner && std::string_view(owner->name().c_str()) == need->kit.c_str() ? need : nullptr;
}

bool kitOfType(const Library &lib, PayloadKind kind, std::string_view type, KitNeed &out)
{
  if (typeRegistered(lib.runtime(), kind, type)) {
    const Kit *owner = ownerOf(lib.runtime(), kind, type);
    if (!owner) {
      return false;
    }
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

Status annotateWithKit(const Library &lib, PayloadKind kind, std::string_view type, Status why)
{
  const KitNeed *need = fileKitOf(lib, kind, type);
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
