/* The KITS chunk (lib/io/kits.h). */
#include "coredcc/lib/io/kits.h"

#include "coredcc/lib/library.h"
#include "coredcc/lib/type_names.h"

namespace coredcc::detail::libio {

using litestl::util::Vector;

void KitsWriter::note(FileTypeKind kind, std::string_view type)
{
  KitNeed need;
  if (type.empty() || !kitOfType(lib_, kind, type, need)) {
    return;
  }
  Kit &k = kits_[need.kit.c_str()];
  k.version = std::max(k.version, need.version);
  k.types.emplace(uint8_t(kind), std::string(type));
}

void KitsWriter::write(BytesWriter &out) const
{
  out.u32(uint32_t(kits_.size()));
  for (const auto &[id, kit] : kits_) {
    out.str(id);
    out.u32(kit.version);
    out.u32(uint32_t(kit.types.size()));
    for (const auto &[kind, name] : kit.types) {
      out.u8(kind);
      out.str(name);
    }
  }
}

uint64_t KitsWriter::loadCost() const
{
  uint64_t types = 0;
  for (const auto &entry : kits_) {
    types += entry.second.types.size();
  }
  return types * kKitTypeCost;
}

Status readKits(BytesReader &in, Budget &budget, Vector<ParsedKitType> &out)
{
  const auto damaged = [](const char *what) {
    return Status::error(StatusCode::InvalidArgument, what);
  };
  const uint32_t kits = in.count(kKitBytes);
  std::string_view lastKit;
  for (uint32_t k = 0; k < kits && in.ok(); k++) {
    const std::string_view id = in.str();
    const uint32_t version = in.u32();
    const uint32_t types = in.count(kKitTypeBytes);
    if (!in.ok()) {
      break;
    }
    if (id.empty() || (k > 0 && id <= lastKit)) {
      return damaged("kits out of order, repeated, or without an id");
    }
    lastKit = id;
    if (!budget.take(uint64_t(types) * kKitTypeCost)) {
      return Status::error(StatusCode::OutOfRange, "more kit entries than the load allows");
    }
    std::pair<uint8_t, std::string_view> last;
    for (uint32_t t = 0; t < types && in.ok(); t++) {
      const uint8_t kind = in.u8();
      const std::string_view name = in.str();
      if (!in.ok()) {
        break;
      }
      if (kind > uint8_t(FileTypeKind::Attachment)) {
        return damaged("a kind of type this build doesn't know");
      }
      const std::pair<uint8_t, std::string_view> key(kind, name);
      if (name.empty() || (t > 0 && key <= last)) {
        return damaged("types out of order, repeated, or without a name");
      }
      last = key;
      out.append(ParsedKitType{id, version, FileTypeKind(kind), name});
    }
  }
  return in.status();
}

void applyKits(Library &lib, const Vector<ParsedKitType> &kits)
{
  for (const ParsedKitType &k : kits) {
    const TypeNameKind kind =
        k.kind == FileTypeKind::Block ? TypeNameKind::Block : TypeNameKind::Attachment;
    lib.fileKits().note(k.kind, canonicalTypeName(lib.runtime(), kind, k.type), k.kit, k.version);
  }
}

} // namespace coredcc::detail::libio
