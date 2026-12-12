#include "coredcc/bind/field_facades.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/base/json_writer.h"
#include "coredcc/bind/detail.h"
#include "coredcc/bind/meta.h"
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/file_kits.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/read_fields.h"
#include "coredcc/lib/type_names.h"

#include <string>

namespace coredcc::script {

using detail::error;
using detail::failed;
using detail::ok;

namespace {

constexpr int64_t kMaxListed = 10000;

Status canRead(Context &ctx, const char *what)
{
  CDCC_TRY(detail::slotGate(ctx, what, {}));
  return ctx.library() ? Status()
                       : error(StatusCode::FailedPrecondition,
                               std::string(what) + ": the Context has no library");
}

Result<BlockHandle> blockOf(Context &ctx, const char *what, const string &text)
{
  Result<BlockId> id = parseBlockId(ctx.runtime(), std::string_view(text.c_str()));
  if (!id.ok()) {
    return Status::error(id.status().code(),
                         (std::string(what) + ": " + id.status().message()).c_str());
  }
  const BlockHandle h = ctx.library()->find(*id);
  if (!h) {
    return error(StatusCode::NotFound,
                 std::string(what) + ": no block " + std::string(text.c_str()));
  }
  return h;
}

void writeKit(JsonWriter &out, const Library &lib, PayloadKind kind, std::string_view type)
{
  const KitNeed *need = fileKitOf(lib, kind, type);
  if (need) {
    out.key("kit").string(need->kit.c_str());
    out.key("kitVersion").unsignedInteger(need->version);
  } else {
    out.key("kit").null();
    out.key("kitVersion").null();
  }
}

} // namespace

StringResult listPlaceholders(Context &ctx)
{
  if (Status s = canRead(ctx, "listPlaceholders"); !s.ok()) {
    return failed<StringResult>(std::move(s));
  }
  const Library &lib = *ctx.library();
  const AttachmentTypeRegistry &attachments = ctx.runtime().ext<AttachmentTypeRegistry>();
  JsonWriter out;
  out.beginObject();
  out.key("entries").beginArray();
  int64_t n = 0;
  lib.forEach([&](BlockHandle h, const Datablock &b) {
    const bool missing = b.state() == BlockState::Placeholder &&
                         b.placeholderReason() == PlaceholderReason::MissingType;
    bool opaque = false;
    lib.forEachOpaqueAttachment(h, [&](const OpaqueAttachment &o) {
      opaque |= attachments.find(coredcc::detail::typeNamed(o.typeName.c_str())) == nullptr;
    });
    if ((!missing && !opaque) || n++ >= kMaxListed) {
      return;
    }
    out.beginObject();
    out.key("block").string(formatBlockId(ctx.runtime(), b.id()));
    out.key("name").string(b.name().c_str());
    const char *type = missing ? b.placeholderType().c_str()
                               : ctx.runtime().nameOf(IdDomain::Type, b.type().value);
    out.key("type").string(type ? type : "");
    out.key("placeholder").boolean(missing);
    writeKit(out, lib, PayloadKind::Block, type ? type : "");
    out.key("attachments").beginArray();
    lib.forEachOpaqueAttachment(h, [&](const OpaqueAttachment &o) {
      if (attachments.find(coredcc::detail::typeNamed(o.typeName.c_str()))) {
        return;
      }
      out.beginObject();
      out.key("type").string(o.typeName.c_str());
      writeKit(out, lib, PayloadKind::Attachment, o.typeName.c_str());
      out.endObject();
    });
    out.endArray();
    out.endObject();
  });
  out.endArray();
  out.key("truncated").boolean(n > kMaxListed);
  out.endObject();
  return ok<StringResult>(string(out.take().c_str()));
}

ValueResult readFields(Context &ctx, const string &block, const string &attachment)
{
  if (Status s = canRead(ctx, "readFields"); !s.ok()) {
    return failed<ValueResult>(std::move(s));
  }
  Result<BlockHandle> h = blockOf(ctx, "readFields", block);
  if (!h.ok()) {
    return failed<ValueResult>(h.status());
  }
  Result<FieldValues> v = attachment.size() > 0
                              ? readAttachmentFields(*ctx.library(), *h, attachment.c_str())
                              : coredcc::readFields(*ctx.library(), *h);
  if (!v.ok()) {
    return failed<ValueResult>(v.status());
  }
  /* { fields, typed, byField }: typed has a Bool per member of fields. */
  litestl::util::Vector<PropValue::Field> typed;
  for (size_t i = 0; i < v->fields.structSize(); i++) {
    typed.append(PropValue::Field{v->fields.structName(i), PropValue::ofBool(v->typed[int(i)])});
  }
  Result<PropValue> marks = PropValue::makeStruct(std::move(typed));
  /* byField: per field of the schema, {value, typed}, value left out where there is none. */
  litestl::util::Vector<PropValue> perField;
  for (const FieldValues::Field &f : v->byField) {
    litestl::util::Vector<PropValue::Field> one;
    if (!f.value.isUndefined()) {
      one.append(PropValue::Field{string("value"), f.value});
    }
    one.append(PropValue::Field{string("typed"), PropValue::ofBool(f.typed)});
    Result<PropValue> made = PropValue::makeStruct(std::move(one));
    perField.append(made.ok() ? std::move(made).value() : PropValue());
  }
  Result<PropValue> byField = PropValue::makeList(std::move(perField));
  litestl::util::Vector<PropValue::Field> both;
  both.append(PropValue::Field{string("fields"), std::move(v->fields)});
  both.append(PropValue::Field{string("typed"), marks.ok() ? std::move(marks).value() : PropValue()});
  both.append(PropValue::Field{string("byField"), byField.ok() ? std::move(byField).value() : PropValue()});
  Result<PropValue> out = PropValue::makeStruct(std::move(both));
  if (!out.ok()) {
    return failed<ValueResult>(out.status());
  }
  return ok<ValueResult>(std::move(out).value());
}

StringResult fieldDefs(Context &ctx, const string &block, const string &attachment)
{
  if (Status s = canRead(ctx, "fieldDefs"); !s.ok()) {
    return failed<StringResult>(std::move(s));
  }
  Result<BlockHandle> h = blockOf(ctx, "fieldDefs", block);
  if (!h.ok()) {
    return failed<StringResult>(h.status());
  }
  Result<litestl::util::Vector<FieldDefInfo>> defs =
      attachment.size() > 0 ? attachmentFieldDefs(*ctx.library(), *h, attachment.c_str())
                            : coredcc::fieldDefs(*ctx.library(), *h);
  if (!defs.ok()) {
    return failed<StringResult>(defs.status());
  }
  JsonWriter out;
  out.beginArray();
  for (const FieldDefInfo &d : *defs) {
    out.beginObject();
    out.key("name").string(d.name.c_str());
    out.key("def");
    if (d.def) {
      out.beginObject();
      out.key("kind").string(propKindName(d.def->kind()));
      writePropertyMeta(out, ctx.runtime(), *d.def, d.names.get());
      out.endObject();
    } else {
      out.null();
    }
    out.key("why");
    if (d.why.ok()) {
      out.null();
    } else {
      out.beginObject();
      out.key("code").string(statusCodeName(d.why.code()));
      out.key("message").string(d.why.message());
      out.endObject();
    }
    out.key("ignored").boolean(d.ignored);
    out.key("isLaterType").boolean(d.isLaterType);
    out.key("isNamedEntry").boolean(d.isNamedEntry);
    out.endObject();
  }
  out.endArray();
  return ok<StringResult>(string(out.take().c_str()));
}

} // namespace coredcc::script
