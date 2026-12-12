/* The KITS chunk (lib/io/kits.h). */
#include "coredcc/lib/io/kits.h"

#include "coredcc/lib/library.h"
#include "coredcc/lib/type_names.h"

#include <string>

namespace coredcc::detail::libio {

using litestl::util::Vector;

void KitsWriter::note(PayloadKind kind, std::string_view type)
{
  KitNeed need;
  if (type.empty() || !kitOfType(lib_, kind, type, need)) {
    return;
  }
  Kit &k = kits_[uint8_t(kind)][need.kit.c_str()];
  k.version = std::max(k.version, need.version);
  k.types.emplace(type);
}

bool KitsWriter::empty() const
{
  return kits_.empty() && lib_.fileKits().keptSections().empty();
}

void KitsWriter::write(BytesWriter &out) const
{
  /* The kinds this build writes, then the kept ones, which are all of other kinds. */
  const std::span<const FileKits::Section> kept = lib_.fileKits().keptSections();
  out.u8(kKitsLayout);
  out.u32(uint32_t(kits_.size() + kept.size()));
  for (const auto &[kind, kits] : kits_) {
    out.u8(kind);
    const size_t section = out.beginSection();
    out.u32(uint32_t(kits.size()));
    for (const auto &[id, kit] : kits) {
      out.str(id);
      out.u32(kit.version);
      out.u32(uint32_t(kit.types.size()));
      for (const std::string &name : kit.types) {
        out.str(name);
      }
    }
    out.endSection(section);
  }
  for (const FileKits::Section &s : kept) {
    out.u8(s.kind);
    out.blob(std::span<const uint8_t>(s.bytes.data(), size_t(s.bytes.size())));
  }
}

uint64_t KitsWriter::loadCost() const
{
  uint64_t types = 0;
  for (const auto &[kind, kits] : kits_) {
    for (const auto &entry : kits) {
      types += entry.second.types.size();
    }
  }
  return types * kKitTypeCost + uint64_t(lib_.fileKits().keptSections().size()) * kKitSectionCost;
}

namespace {

Status damaged(const char *what)
{
  return Status::error(StatusCode::InvalidArgument, what);
}

/* A section of a kind this build knows. */
Status readTypes(BytesReader &in, PayloadKind kind, Budget &budget, Vector<ParsedKitType> &out)
{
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
    std::string_view last;
    for (uint32_t t = 0; t < types && in.ok(); t++) {
      const std::string_view name = in.str();
      if (!in.ok()) {
        break;
      }
      if (name.empty() || (t > 0 && name <= last)) {
        return damaged("types out of order, repeated, or without a name");
      }
      last = name;
      out.append(ParsedKitType{id, version, kind, name});
    }
  }
  CDCC_TRY(in.status());
  return in.atEnd() ? Status() : damaged("bytes after a section's kits");
}

} // namespace

Status readKits(BytesReader &in,
                Budget &budget,
                Vector<ParsedKitType> &out,
                Vector<ParsedKitSection> &kept,
                Vector<Status> *damagedSections)
{
  const uint8_t layout = in.u8();
  if (in.ok() && layout != kKitsLayout) {
    return damaged("a layout this build doesn't know (one from before sections, or a later one)");
  }
  const uint32_t sections = in.count(kKitSectionBytes);
  int lastKind = -1;
  for (uint32_t s = 0; s < sections && in.ok(); s++) {
    const uint8_t kind = in.u8();
    const std::span<const uint8_t> body = in.blob(); /* fails a length past the chunk */
    if (!in.ok()) {
      break;
    }
    if (int(kind) <= lastKind) {
      return damaged("sections out of order or twice");
    }
    lastKind = kind;
    if (kind > uint8_t(PayloadKind::Attachment)) {
      if (!budget.take(kKitSectionCost)) {
        return Status::error(StatusCode::OutOfRange, "more kit entries than the load allows");
      }
      kept.append(ParsedKitSection{kind, body});
      continue;
    }
    BytesReader section(body);
    const size_t before = size_t(out.size());
    Status r = readTypes(section, PayloadKind(kind), budget, out);
    if (!r.ok() && damagedSections && r.code() != StatusCode::OutOfRange) {
      out.resize(before); /* the section's types, none of the others' */
      damagedSections->append(Status::error(
          r.code(), ("the section of kind " + std::to_string(kind) + ": " + r.message()).c_str()));
      continue;
    }
    CDCC_TRY(r);
  }
  return in.status();
}

void applyKits(Library &lib, const Vector<ParsedKitType> &kits, const Vector<ParsedKitSection> &kept)
{
  for (const ParsedKitType &k : kits) {
    lib.fileKits().note(k.kind, canonicalTypeName(lib.runtime(), typeNameKindOf(k.kind), k.type), k.kit, k.version);
  }
  for (const ParsedKitSection &s : kept) {
    lib.fileKits().keepSection(s.kind, s.bytes);
  }
}

} // namespace coredcc::detail::libio
