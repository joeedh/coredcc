#pragma once

/** \file
 * Filling records with data read from payloads, for loads and for types that were
 * registered later.
 */

#include "coredcc/lib/attachment.h"
#include "coredcc/lib/io/library_io.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/registry.h"

namespace coredcc::detail {

/**
 * Turns MissingType placeholders into Live blocks, and opaque attachments into real ones,
 * in place. What can't be read stays as it is, with an issue.
 *
 * Providers run under the sweep's Busy rules (`Scope`). References are followed up
 * afterwards by makeMissing().
 */
class LibraryFiller {
public:
  /** `budget` is what BlockReader::entries may still allocate. */
  LibraryFiller(Library &lib, LoadReport &report, uint64_t budget, uint32_t maxBlocks)
      : lib_(lib), report_(report), budget_(budget), maxBlocks_(maxBlocks)
  {
  }
  /** Forgets what its load's blocks were charged once (BlockReader::chargeOnce). */
  ~LibraryFiller();
  LibraryFiller(const LibraryFiller &) = delete;
  LibraryFiller &operator=(const LibraryFiller &) = delete;

  /** While one lives, the library is busy and void mutations are deferred. */
  class Scope {
  public:
    /** `File`: it reads a file (a load, an append, placeholders filled from one), so
     * its end is an unnamed entry of the change log if the epoch moved. A duplicate's
     * changes are named instead. */
    enum class Reading { Other, File };
    /** Const, for a save: what the providers may do to the library is deferred, and a
     * Library is never a const object. They nest. */
    explicit Scope(const Library &lib, Reading reading = Reading::Other);
    ~Scope();
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;

  private:
    Library &lib_;
    bool before_;
    bool file_;
    uint64_t epoch_;
  };

  /* ---- before the Scope ---- */

  /** A record with the given flags and slots. With `refill`, an append's: it fills the
   * MissingBlock that has the id, if there is one. */
  Result<BlockHandle>
  addRecord(BlockId id, PlaceholderInfo info, BlockFlags flags, bool refill = false);
  void addSlot(BlockHandle h, TypeId ns, int64_t key, const RefCell &cell);
  /** False if the block has one of its type. */
  bool addOpaque(BlockHandle h, OpaqueAttachment attachment);
  void addAttachment(BlockHandle h, TypeId type, void *data);
  /** The references of these records changed in place (a duplicate's remap): they are
   * enumerated again at the relations index's next read. */
  void refsChanged(std::span<const BlockHandle> blocks);
  /** Copies the extension of the block's file record. */
  void setExtension(BlockHandle h, std::span<const uint8_t> bytes);
  /** Where a placeholder came from, for messages. A source that was stored stays. */
  void setSource(BlockHandle h, const litestl::util::string &source);

  /* ---- inside it ---- */

  /** Fills `h` if it is a MissingType placeholder. False if it stays one. */
  bool fill(BlockHandle h);
  /** Returns how many opaque attachments became real ones. */
  int fillAttachments(BlockHandle h);
  /** Notes `h`'s strong references to blocks without a record. */
  void noteMissing(BlockHandle h);

  /* ---- after it ---- */

  /** Makes a MissingBlock record for each block noteMissing found. */
  void makeMissing(const litestl::util::string &source = {});

  /** Ok when `lib` can be filled: not busy, not evaluating, no sticky error pending. */
  static Status ready(const Library &lib, const char *what);
  /** Destroys records that a failed call made. */
  void destroy(const litestl::util::Vector<BlockHandle> &blocks);
  /** What the type's `rekey` makes of a block that isn't a record yet: null without a
   * type, or a rekey. */
  static BlockId rekey(Library &lib,
                       BlockId id,
                       const PlaceholderInfo &info,
                       const RekeyContext &context);
  /** Makes `data` the record's, which is Live then. If `s` isn't ok, the provider
   * destroys it instead. */
  Status setData(BlockHandle h, void *data, Status s);
  /** readPayload without its checks: `h` is Live and has no data. With `filler`, the
   * read takes from its budget, which is then BlockReader::chargeOnce's load. */
  static Status read(Library &lib,
                     BlockHandle h,
                     const BlockTypeRegistry::Entry &type,
                     const BlockPayload &payload,
                     LibraryFiller *filler = nullptr);

private:
  Status why(const Datablock &b) const;
  Status readAttachment(BlockHandle h, Datablock &b, const OpaqueAttachment &from);

  Library &lib_;
  LoadReport &report_;
  uint64_t budget_;
  uint32_t maxBlocks_;
  litestl::util::Vector<BlockId> missing_;
};

} // namespace coredcc::detail
