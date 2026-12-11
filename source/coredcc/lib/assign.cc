/* Reading payloads into data that exists: what block snapshot undo restores through. */
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/io/fill.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/payload_access.h"

#include <string>

namespace coredcc {

using litestl::util::Vector;

Status BlockReader::finished() const
{
  if (!bytes_.ok()) {
    return bytes_.status();
  }
  if (!bytes_.atEnd()) {
    return Status::error(
        StatusCode::InvalidArgument,
        (std::to_string(bytes_.remaining()) + " bytes of the payload were left over")
            .c_str());
  }
  return Status();
}

namespace {

std::string quoted(const Datablock &b)
{
  return "'" + std::string(b.name().c_str()) + "'";
}

Status ready(const Library &lib, const char *what)
{
  if (lib.busy()) {
    return Status::error(StatusCode::Busy,
                         (std::string(what) + ": the library is busy").c_str());
  }
  if (lib.runtime().hasStickyError()) {
    return Status::error(
        StatusCode::FailedPrecondition,
        (std::string(what) + ": a sticky error is pending; take it first").c_str());
  }
  return Status();
}

/* The block, if it has data to read into or write from. */
Result<const Datablock *> withData(const Library &lib, BlockHandle h, const char *what)
{
  CDCC_TRY(ready(lib, what));
  const Datablock *b = lib.get(h);
  if (!b) {
    return Status::error(StatusCode::NotFound,
                         (std::string(what) + ": no such block").c_str());
  }
  if (b->dataState() != BlockState::Live || b->state() == BlockState::Doomed ||
      !b->clientData())
  {
    return Status::error(StatusCode::FailedPrecondition,
                         (std::string(what) + ": block " + quoted(*b) + " is " +
                          blockStateName(b->state()) + " and has no data")
                             .c_str());
  }
  return b;
}

const AttachmentTypeRegistry::Entry *attachmentType(const Library &lib, TypeId type)
{
  return lib.runtime().ext<AttachmentTypeRegistry>().find(type);
}

Status takeOutcome(const Library &lib, Status s)
{
  return lib.runtime().hasStickyError() ? lib.runtime().takeStickyError() : s;
}

/* After an assign that returned `s`: a reader that didn't finish breaks the contract. */
Status
assigned(const Library &lib, const BlockReader &in, Status s, const std::string &what)
{
  s = takeOutcome(lib, s);
  if (s.ok() && !in.finished().ok()) {
    return Status::error(
        StatusCode::Internal,
        (what + ": assign returned ok, but " + in.finished().message()).c_str());
  }
  return s.ok() ? s : Status::error(s.code(), (what + ": " + s.message()).c_str());
}

Status newer(const std::string &what)
{
  return Status::error(StatusCode::Unsupported,
                       (what + " was written by a newer version of its type").c_str());
}

} // namespace

Vector<TypeId> persistentAttachments(const Library &lib, BlockHandle h)
{
  Vector<TypeId> out;
  lib.forEachAttachment(h, [&](TypeId type, void *) {
    const AttachmentTypeRegistry::Entry *e = attachmentType(lib, type);
    if (e && e->info.storage == BlockStorage::Payload) {
      out.append(type);
    }
  });
  return out;
}

Status checkAssignable(const Library &lib, BlockHandle h)
{
  const Datablock *b = lib.get(h);
  if (!b) {
    return Status::error(StatusCode::NotFound, "no such block");
  }
  const BlockTypeRegistry::Entry *e =
      lib.runtime().ext<BlockTypeRegistry>().find(b->type());
  if (!e || e->info.storage != BlockStorage::Payload || !e->provider.get().hasAssign()) {
    const std::string type = e ? std::string(" (") + e->info.name.c_str() + ")" : "";
    return Status::error(StatusCode::Unsupported,
                         ("the type of " + quoted(*b) + type +
                          " can't be restored in place: it has no assign")
                             .c_str());
  }
  for (TypeId type : persistentAttachments(lib, h)) {
    const AttachmentTypeRegistry::Entry *a = attachmentType(lib, type);
    if (!a->provider.get().hasAssign()) {
      return Status::error(StatusCode::Unsupported,
                           ("the attachment '" + std::string(a->info.name.c_str()) +
                            "' of " + quoted(*b) +
                            " can't be restored in place: it has no assign")
                               .c_str());
    }
  }
  return Status();
}

Status assignPayload(Library &lib, BlockHandle h, const BlockPayload &payload)
{
  Result<const Datablock *> b = withData(lib, h, "assignPayload");
  if (!b.ok()) {
    return b.status();
  }
  CDCC_TRY(checkAssignable(lib, h));
  const BlockTypeRegistry::Entry &type =
      *lib.runtime().ext<BlockTypeRegistry>().find((*b)->type());
  const std::string what = "restoring " + quoted(**b);
  if (payload.version > type.info.payloadVersion) {
    return newer(what);
  }
  BlockReader in(lib, payload);
  detail::PayloadAccess::setSubject(in, TypeNameKind::Block, type.id, type.info.payloadVersion);
  lib.beginNoCollect();
  BlockProvider provider = type.provider.get();
  Status s = provider.assign(**b, in);
  lib.endNoCollect();
  return assigned(lib, in, s, what);
}

Result<BlockPayload>
writeAttachmentPayload(const Library &lib, BlockHandle h, TypeId type)
{
  Result<const Datablock *> b = withData(lib, h, "writeAttachmentPayload");
  if (!b.ok()) {
    return b.status();
  }
  const AttachmentTypeRegistry::Entry *e = attachmentType(lib, type);
  void *data = lib.attachment(h, type);
  if (!e || !data || e->info.storage != BlockStorage::Payload) {
    return Status::error(StatusCode::NotFound,
                         ("writeAttachmentPayload: " + quoted(**b) +
                          " has no persistent attachment of that type")
                             .c_str());
  }
  detail::LibraryFiller::Scope scope(lib);
  return detail::PayloadAccess::writeAttachment(lib, h, *e, data);
}

Status assignAttachmentPayload(Library &lib,
                               BlockHandle h,
                               TypeId type,
                               const BlockPayload &payload)
{
  Result<const Datablock *> b = withData(lib, h, "assignAttachmentPayload");
  if (!b.ok()) {
    return b.status();
  }
  const AttachmentTypeRegistry::Entry *e = attachmentType(lib, type);
  void *data = lib.attachment(h, type);
  if (!e || !data) {
    return Status::error(
        StatusCode::NotFound,
        ("assignAttachmentPayload: " + quoted(**b) + " has no attachment of that type")
            .c_str());
  }
  const std::string what = "restoring the attachment '" +
                           std::string(e->info.name.c_str()) + "' of " + quoted(**b);
  AttachmentProvider p = e->provider.get();
  if (!p.hasAssign()) {
    return Status::error(StatusCode::Unsupported, (what + ": it has no assign").c_str());
  }
  if (payload.version > e->info.payloadVersion) {
    return newer(what);
  }
  BlockReader in(lib, payload);
  detail::PayloadAccess::setSubject(in, TypeNameKind::Attachment, type, e->info.payloadVersion);
  lib.beginNoCollect();
  Status s = p.assign(**b, data, in);
  lib.endNoCollect();
  return assigned(lib, in, s, what);
}

} // namespace coredcc
