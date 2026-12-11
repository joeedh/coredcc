#pragma once

/** \file
 * Which kit a block or attachment type comes from, as files say (the KITS chunk,
 * lib/io/format.h; docs/plans/2026-12-11-a5-schemas-and-custom-props.md §4.3), so that a
 * placeholder whose type no kit here registered says which kit it needs, and a save writes
 * that again.
 */

#include "coredcc/base/status.h"

#include "litestl/util/string.h"

#include <cstdint>
#include <map>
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

/** Of a type in a file: a block type or an attachment type. The values are the format's. */
enum class FileTypeKind : uint8_t { Block = 0, Attachment = 1 };

/**
 * What the files a Library loaded or appended said of their types' kits, by type name. It
 * only grows, by a few entries a type, and a later file's entry for a type replaces an
 * earlier one's unless that named a higher version of the same kit.
 */
class FileKits {
public:
  const KitNeed *find(FileTypeKind kind, std::string_view type) const;
  void note(FileTypeKind kind, std::string_view type, std::string_view kit, uint32_t version);
  size_t size() const
  {
    return byType_.size();
  }

private:
  std::map<std::pair<uint8_t, std::string>, KitNeed> byType_;
};

/**
 * Which kit `type` needs, into `out`: the kit that registered it in the library's Runtime,
 * unless that is `core` (which every Runtime has) or nobody; else what a file said
 * (Library::fileKits). False for none.
 */
bool kitOfType(const Library &lib, FileTypeKind kind, std::string_view type, KitNeed &out);

/**
 * `why` (a reason a block or attachment of `type` stayed unread), with the kit a file said
 * it needs, when one did: "... (from the kit 'x', version 2, which isn't loaded)", or "...,
 * of which version 1 is loaded".
 */
Status withKit(const Library &lib, FileTypeKind kind, std::string_view type, Status why);

} // namespace coredcc
