#pragma once

/** \file
 * Which kit a block or attachment type comes from, as files say (the KITS chunk,
 * lib/io/format.h; docs/plans/2026-12-11-a5-schemas-and-custom-props.md §4.3), so that a
 * placeholder whose type no kit here registered says which kit it needs, and a save writes
 * that again.
 */

#include "coredcc/base/status.h"
#include "coredcc/lib/payload_kind.h"

#include "litestl/util/string.h"
#include "litestl/util/vector.h"

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace coredcc {

class Library;

/** What a type needs: a kit, by its id, at a least version. */
struct KitNeed {
  litestl::util::string kit;
  uint32_t version = 0;
};

/**
 * What the files a Library loaded or appended said of their types' kits, by type name. It
 * grows by a few entries a type, and a later file's entry for a type replaces an earlier
 * one's unless that named a higher version of the same kit. loadLibrary, which needs an
 * empty library, clears it first, so a reused Library doesn't keep an earlier file's.
 */
class FileKits {
public:
  const KitNeed *find(PayloadKind kind, std::string_view type) const;
  void note(PayloadKind kind, std::string_view type, std::string_view kit, uint32_t version);
  size_t size() const
  {
    return byType_.size();
  }
  void clear()
  {
    byType_.clear();
    sections_.clear();
  }

  /** A section of KITS of a kind this build doesn't know (a later build's kind of type),
   * kept as its bytes and written back unchanged at a save (lib/io/kits.h). */
  struct Section {
    uint8_t kind = 0;
    litestl::util::Vector<uint8_t> bytes;
  };
  /** Keeps a file's section of `kind`, replacing one of that kind kept from an earlier
   * file: later file wins, as note() has it for the kinds this build knows. A kept section
   * can't be merged, since this build can't read it. Kept sections are never pruned, and
   * only clear() (a fresh load) drops them. */
  void keepSection(uint8_t kind, std::span<const uint8_t> bytes);
  /** The kept sections, by kind ascending. */
  std::span<const Section> keptSections() const
  {
    return {sections_.data(), size_t(sections_.size())};
  }

private:
  std::map<std::pair<uint8_t, std::string>, KitNeed> byType_;
  litestl::util::Vector<Section> sections_;
};

/**
 * What a file said `type` needs (Library::fileKits). For a type the library's Runtime
 * registers, the Runtime's answer stands: only when the kit that registered it is the one
 * the file names (whose version the file may say is newer), so a file can't relabel a core
 * or host type, or a kit's. Null for none.
 */
const KitNeed *fileKitOf(const Library &lib, PayloadKind kind, std::string_view type);

/**
 * Which kit `type` needs, into `out`. For a type the library's Runtime registers, the kit
 * that registered it, and false when that is `core` (which every Runtime has) or nobody.
 * For one it doesn't, what a file said (fileKitOf). False for none.
 */
bool kitOfType(const Library &lib, PayloadKind kind, std::string_view type, KitNeed &out);

/**
 * `why` (a reason a block or attachment of `type` stayed unread), with the kit a file said
 * it needs, when one did: "... (from the kit 'x', version 2, which isn't loaded)", or "...,
 * of which version 1 is loaded".
 */
Status annotateWithKit(const Library &lib, PayloadKind kind, std::string_view type, Status why);

} // namespace coredcc
