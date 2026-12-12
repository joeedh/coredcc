#pragma once

/** \file
 * The KITS chunk: which kit each block and attachment type in the file comes from, and at
 * which version (docs/plans/2026-12-11-a5-schemas-and-custom-props.md §4.3; byte by byte in
 * docs/file-format.md).
 *
 * Its body, as BytesWriter writes it (u32 little-endian; str a u32 length and the bytes):
 *
 *     u8 layout (kKitsLayout, 0)
 *     u32 section count
 *     per section, its kinds ascending, each once:   u8 kind, u32 length, that many bytes
 *       kind 0 (block types) or 1 (attachment types, PayloadKind):
 *         u32 kit count
 *         per kit, by id ascending:                   str id, u32 version, u32 type count
 *           per type, by name ascending:              str name
 *       any other kind: a later build's, kept as its bytes
 *
 * A later build adds a kind of type (node types, socket types) as a section of a new kind.
 * A build that doesn't know a kind keeps the section's bytes unread in Library::fileKits()
 * and writes them back, unchanged, at a save, after the sections it writes itself; it never
 * looks inside them. A layout byte other than 0 is a later layout: the chunk is an issue and
 * the file loads without it (so a KITS from before this layout, whose first byte is its kit
 * count, isn't read and isn't written back).
 *
 * It isn't critical: a build that doesn't know it loads the file with an issue, and a load
 * that finds it damaged adds an issue and goes on without it. A save writes it only when a
 * type it writes comes from a kit other than `core` (lib/file_kits.h), or a file's section
 * of a kind this build doesn't know is kept, so a file of core types alone is byte for byte
 * what a build before it wrote.
 */

#include "coredcc/base/bytes.h"
#include "coredcc/lib/file_kits.h"
#include "coredcc/lib/io/format.h"
#include "coredcc/lib/io/pack.h"

#include "litestl/util/vector.h"

#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace coredcc {
class Library;
}

namespace coredcc::detail::libio {

inline constexpr uint32_t kTagKits = chunkTag('K', 'I', 'T', 'S');
/** The layout byte this build writes and reads. */
inline constexpr uint8_t kKitsLayout = 0;
/** The least a section, a kit and a type take in KITS. */
inline constexpr size_t kKitSectionBytes = 5;
inline constexpr size_t kKitBytes = 12;
inline constexpr size_t kKitTypeBytes = 4;
/** What a load charges per type, on top of its bytes. */
inline constexpr uint64_t kKitTypeCost = 160;
/** What a load charges per kept section, on top of its bytes. */
inline constexpr uint64_t kKitSectionCost = 64;

/** A type's entry in KITS, as read: views into the chunk's bytes. */
struct ParsedKitType {
  std::string_view kit;
  uint32_t version = 0;
  PayloadKind kind = PayloadKind::Block;
  std::string_view type;
};

/** A section of a kind this build doesn't know, as read: a view into the chunk's bytes. */
struct ParsedKitSection {
  uint8_t kind = 0;
  std::span<const uint8_t> bytes;
};

/** Collects the kits of the types a save writes. */
class KitsWriter {
public:
  explicit KitsWriter(const Library &lib) : lib_(lib) {}

  void note(PayloadKind kind, std::string_view type);
  /** Whether there is nothing to write: no type of a kit, and no kept section. */
  bool empty() const;
  void write(BytesWriter &out) const;
  /** What reading it charges, on top of the chunk's bytes. */
  uint64_t loadCost() const;

private:
  struct Kit {
    uint32_t version = 0;
    std::set<std::string> types;
  };
  const Library &lib_;
  /* By kind, then kit id. */
  std::map<uint8_t, std::map<std::string, Kit>> kits_;
};

/**
 * KITS's body: the types of the kinds this build knows into `out`, and the sections of
 * other kinds into `kept`. InvalidArgument when damaged (a layout it doesn't know, a section
 * whose length passes the chunk, kinds out of order or twice, a kit or type twice or out of
 * order, an empty name), OutOfRange past the budget.
 *
 * With `damagedSections`, a known section damaged inside an intact frame (a kit or type
 * twice or out of order, an empty name, bytes after its kits) isn't a failure: its types are
 * dropped, its reason appended there, and the other sections, kept ones included, read on.
 */
Status readKits(BytesReader &in,
                Budget &budget,
                litestl::util::Vector<ParsedKitType> &out,
                litestl::util::Vector<ParsedKitSection> &kept,
                litestl::util::Vector<Status> *damagedSections = nullptr);

/** Notes what `kits` say in lib.fileKits(), under the types' current names, and keeps the
 * sections of kinds this build doesn't know there. */
void applyKits(Library &lib,
               const litestl::util::Vector<ParsedKitType> &kits,
               const litestl::util::Vector<ParsedKitSection> &kept);

} // namespace coredcc::detail::libio
