#pragma once

/** \file
 * The KITS chunk: which kit each block and attachment type in the file comes from, and at
 * which version (docs/plans/2026-12-11-a5-schemas-and-custom-props.md §4.3).
 *
 * Its body, as BytesWriter writes it:
 *
 *     u32 kit count
 *     per kit, by id:          str id, u32 version, u32 type count
 *       per type, by (kind, name): u8 kind (FileTypeKind), str name
 *
 * It isn't critical: a build that doesn't know it loads the file with an issue, and a load
 * that finds it damaged adds an issue and goes on without it. A save writes it only when a
 * type it writes comes from a kit other than `core` (lib/file_kits.h), so a file of core
 * types alone is byte for byte what a build before it wrote.
 */

#include "coredcc/base/bytes.h"
#include "coredcc/lib/file_kits.h"
#include "coredcc/lib/io/format.h"
#include "coredcc/lib/io/pack.h"

#include "litestl/util/vector.h"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace coredcc {
class Library;
}

namespace coredcc::detail::libio {

inline constexpr uint32_t kTagKits = chunkTag('K', 'I', 'T', 'S');
/** The least a kit and a type take in KITS. */
inline constexpr size_t kKitBytes = 12;
inline constexpr size_t kKitTypeBytes = 5;
/** What a load charges per type, on top of its bytes. */
inline constexpr uint64_t kKitTypeCost = 160;

/** A type's entry in KITS, as read: views into the chunk's bytes. */
struct ParsedKitType {
  std::string_view kit;
  uint32_t version = 0;
  FileTypeKind kind = FileTypeKind::Block;
  std::string_view type;
};

/** Collects the kits of the types a save writes. */
class KitsWriter {
public:
  explicit KitsWriter(const Library &lib) : lib_(lib) {}

  void note(FileTypeKind kind, std::string_view type);
  bool empty() const
  {
    return kits_.empty();
  }
  void write(BytesWriter &out) const;
  /** What reading it charges, on top of the chunk's bytes. */
  uint64_t loadCost() const;

private:
  struct Kit {
    uint32_t version = 0;
    std::set<std::pair<uint8_t, std::string>> types;
  };
  const Library &lib_;
  std::map<std::string, Kit> kits_;
};

/**
 * KITS's body. InvalidArgument when damaged (a kit or type twice, out of order, a kind it
 * doesn't know, an empty name), OutOfRange past the budget.
 */
Status readKits(BytesReader &in, Budget &budget, litestl::util::Vector<ParsedKitType> &out);

/** Notes what `kits` say in lib.fileKits(), under the types' current names. */
void applyKits(Library &lib, const litestl::util::Vector<ParsedKitType> &kits);

} // namespace coredcc::detail::libio
