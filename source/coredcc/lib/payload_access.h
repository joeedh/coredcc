#pragma once

#include "coredcc/lib/attachment.h"
#include "coredcc/lib/block_io.h"

namespace coredcc::detail {

/** The library's side of the payload classes: providers have no use for it. */
struct PayloadAccess {
  /** Takes what was written. The writer's failure, if it has one. */
  static Result<BlockPayload> take(BlockWriter &out, uint32_t version)
  {
    return out.take(version);
  }
  /** Bounds what entries() and bag() allocate: they take from `*left` (null: no bound),
   * and fail with OutOfRange when it runs out. `left` is a LibraryFiller's budget, the only
   * caller: BlockReader::chargeOnce keys its marks on it, and ~LibraryFiller forgets them,
   * so no other load meets them at a reused address. */
  static void setBudget(BlockReader &in, uint64_t *left)
  {
    in.codec_.budget = left;
  }
  static void *data(const BlockReader &in)
  {
    return in.data_;
  }
  /** What the reader reads for (plan A5 §4.6): the kind and type, and the version the type
   * registered. BlockReader::fields then runs the type's migrators. */
  static void setSubject(BlockReader &in, PayloadKind kind, TypeId type, uint32_t version)
  {
    in.subjectKind_ = kind;
    in.subjectType_ = type;
    in.subjectVersion_ = version;
  }
  /** The same for a writer: BlockWriter::fields then refuses what the reader would
   * (checkMigrators, lib/payload_migrate.h). */
  static void setSubject(BlockWriter &out, PayloadKind kind, TypeId type, uint32_t version)
  {
    out.subjectKind_ = kind;
    out.subjectType_ = type;
    out.subjectVersion_ = version;
  }
  /** The reader's bytes, without BlockReader::bytes's check that fields() hasn't run. */
  static const BytesReader &bytes(const BlockReader &in)
  {
    return in.bytes_;
  }
  /** BlockWriter::setSchema: a payload with a schema that fields() didn't write, which
   * only a test makes (one whose bytes don't fit it, say). */
  static void setSchema(BlockWriter &out, std::shared_ptr<const PayloadSchema> schema)
  {
    out.setSchema(std::move(schema));
  }
  static void *data(const BlockCopy &copy)
  {
    return copy.data_;
  }
  /** writePayload while the library is busy with a save: inside a LibraryFiller::Scope.
   * `repeated` is BlockWriter::repeated. */
  static Result<BlockPayload>
  write(const Library &lib, BlockHandle h, bool repeated = false);
  /** An attachment's payload, its references checked if the library audits. `type`
   * serializes. */
  static Result<BlockPayload> writeAttachment(const Library &lib,
                                              BlockHandle h,
                                              const AttachmentTypeRegistry::Entry &type,
                                              const void *data,
                                              bool repeated = false);
  /** checkPayloadRefs in a Scope, and its form for an attachment. */
  static Status checkRefs(const Library &lib, BlockHandle h, const BlockPayload &payload);
  static Status checkRefs(const Library &lib,
                          BlockHandle h,
                          const AttachmentTypeRegistry::Entry &type,
                          const void *data,
                          const BlockPayload &payload);
};

} // namespace coredcc::detail
