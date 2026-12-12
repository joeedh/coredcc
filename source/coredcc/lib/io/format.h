#pragma once

/** \file
 * The library section's layout, version 2. Little-endian. docs/file-format.md is the
 * reference, byte for byte; this is the summary the code works from.
 *
 *   "CDCCLIB\n"  u32 version  u32 minReader  u64 totalBytes  u32 chunkCount
 *   chunk:       u32 tag  u32 flags  u64 raw  u64 stored  bytes
 *   u64 fnv1a64 of everything before it
 *
 *   NAME  u32 count, then: u8 form, and str text (form 0) or the u64 id (form 1)
 *   SCHM  u32 count, then schemas, each u32-length-prefixed: a litestl record type's bytes
 *         (litestl/io/record.h). Only in a file that has a payload with a schema. In the
 *         order payloads first use them: by record, the block's payload, then its
 *         attachments' in the record's order. Each once, by its bytes.
 *   BLCK  u32 count, then records, each u32-length-prefixed:
 *           client, u64 hi, u64 lo, type, str name, u32 flags, u8 storage,
 *           u32 payloadVersion, source, rows,
 *           u32 count of slots (namespace, i64 key, row),
 *           u32 count of attachments (type, u32 version, blob, rows), blob,
 *           extension
 *   DATA  u32 count, then blobs: u8 lz4, u64 raw, u64 stored, bytes
 *   KITS  not critical: u8 layout (0), u32 count, then sections, kinds ascending: u8 kind,
 *         u32 length, body. Kinds 0 and 1 list block and attachment types by kit; a later
 *         kind is kept and written back (lib/io/kits.h).

 *
 *   rows: u32 count, then rows; a row: u8 kind, client, u64 hi, u64 lo
 *   client, type, source, namespace: u32, 0 for none, else an index into NAME plus 1
 *   blob: u32, 0 for no bytes, else an index into DATA plus 1; each is used at most once
 *   extension: u32 length, and fields: u32 tag, u32 length, bytes; the tags ascend
 *
 * The extension is for what later versions add to a record. A build keeps the fields it
 * doesn't know and writes them back, so those hold no indices into the file. A field whose
 * tag has the top bit is critical: a build that doesn't know it doesn't read the block's
 * data.
 *
 * One field holds indices: kFieldSchemas (version 2), which every build that can open a
 * file with it knows, since the file's minReader is 2 then. A load reads it into the
 * payloads and never keeps it with the record's other fields; a save writes it anew.
 *
 *   kFieldSchemas  u32 for the block's payload, then u32 for each attachment, in the
 *                  record's order: 0 for no schema, else an index into SCHM plus 1. Written
 *                  only when one isn't 0. A record without a payload has 0 first.
 *
 * Chunks are found by their tags, so a reader takes them in any order; a save writes the
 * order above. A reader also takes a SCHM with no schemas, or with schemas that no payload
 * names (each is charged to the load's budget all the same). A save writes neither: it
 * writes only the schemas its payloads have, and no SCHM when there are none.
 *
 * Versions: a file without a schema is version 2 with minReader 1, and no SCHM: what
 * version 1 wrote but for the version number. A file with one has minReader 2. A file
 * whose minReader is 1 and that has SCHM or kFieldSchemas is damaged.
 *
 * Integer and tag values here are the file format: they never change meaning.
 */

#include "coredcc/base/bytes.h"
#include "coredcc/lib/block.h"
#include "coredcc/lib/io/pack.h"

#include "litestl/util/vector.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace coredcc::detail::libio {

inline constexpr uint8_t kMagic[8] = {'C', 'D', 'C', 'C', 'L', 'I', 'B', '\n'};
/** What this build writes, and the newest it knows everything about. */
inline constexpr uint32_t kVersion = 2;
/** The oldest reader that can read what this build writes: of a file without a schema,
 * and of one with a schema. */
inline constexpr uint32_t kMinReader = 1;
inline constexpr uint32_t kMinReaderSchemas = 2;
inline constexpr size_t kHeaderBytes = 28;
inline constexpr uint32_t kMaxChunks = 16;

constexpr uint32_t chunkTag(char a, char b, char c, char d)
{
  return uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 |
         uint32_t(uint8_t(d)) << 24;
}
inline constexpr uint32_t kTagName = chunkTag('N', 'A', 'M', 'E');
inline constexpr uint32_t kTagBlocks = chunkTag('B', 'L', 'C', 'K');
inline constexpr uint32_t kTagData = chunkTag('D', 'A', 'T', 'A');
inline constexpr uint32_t kTagSchemas = chunkTag('S', 'C', 'H', 'M');

inline constexpr uint32_t kChunkCritical = 1;
inline constexpr uint32_t kChunkLz4 = 2;

enum class NameForm : uint8_t { Text = 0, RawId = 1 };
/** How a record's data is stored. */
enum class StoredAs : uint8_t {
  /** A placeholder's payload too, so a build without the type writes what it read. */
  Payload = 0,
  /** No data: host-owned, or never there. */
  NoPayload = 1,
};

inline constexpr uint32_t kFieldCritical = 1u << 31;
/** Which schema each of a record's payloads has (above). */
inline constexpr uint32_t kFieldSchemas = kFieldCritical | 1;

inline constexpr uint8_t kRowStrong = 0;
inline constexpr uint8_t kRowOptStrong = 1;
inline constexpr uint8_t kRowWeak = 2;

inline constexpr uint32_t kFlagRoot = 1;
inline constexpr uint32_t kFlagFakeUser = 2;

inline constexpr size_t kRowBytes = 21;
inline constexpr size_t kSlotBytes = 12 + kRowBytes;
inline constexpr size_t kAttachmentBytes = 16;
/** The least a record takes, its length included. */
inline constexpr size_t kRecordBytes = 65;
inline constexpr size_t kNameBytes = 5;
inline constexpr size_t kBlobBytes = 17;

/** What a load charges per item against LoadLimits::maxBytes, on top of the item's bytes.
 */
inline constexpr uint64_t kRecordCost = sizeof(Datablock) + 640;
inline constexpr uint64_t kAttachmentCost = sizeof(OpaqueAttachment) * 2 + 128;
inline constexpr uint64_t kRowCost = sizeof(RefCell) * 7;
inline constexpr uint64_t kSlotCost = sizeof(RefCell) * 8;
inline constexpr uint64_t kNameCost = 128;
/** A schema's, on top of its bytes and what litestl charges to read it. */
inline constexpr uint64_t kSchemaCost = 192;
/** The least a schema takes in SCHM, its length included. */
inline constexpr size_t kSchemaBytes = 8;

/** A Vector's items as pointers, which std's algorithms need. */
template <class T, int N> T *first(litestl::util::Vector<T, N> &v)
{
  return v.data();
}
template <class T, int N> T *last(litestl::util::Vector<T, N> &v)
{
  return v.data() + v.size();
}

/** Whether a record's kept extension, which was checked, has a critical field this build
 * doesn't know: any, since the one it knows (kFieldSchemas) is never kept. */
bool hasCriticalField(std::span<const uint8_t> extension);
/** Reads the fields. Fails `in` for damaged ones. */
void readExtension(BytesReader &in, bool &critical);

} // namespace coredcc::detail::libio
