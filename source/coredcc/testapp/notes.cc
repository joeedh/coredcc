#include "coredcc/testapp/notes.h"

#include "coredcc/api/struct.h"
#include "coredcc/base/assert.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/block_io.h"
#include "coredcc/lib/library.h"
#include "coredcc/scene/object.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <string>

namespace testapp {

using namespace coredcc;
namespace lbt = litestl::binding::types;

namespace {

constexpr const char *kNoteType = "testapp.Note";

struct Note {
  std::string text;
  RefCell target{RefKind::OptStrong};
};

Note &noteOf(const PointerRef &p)
{
  return *static_cast<Note *>(p.data);
}

void read(Note &n, BlockReader &in)
{
  n.text = std::string(in.bytes().str());
  in.ref(n.target);
}

/* Saved with its block; restored in place by snapshot undo (`assign`). */
struct NoteProvider {
  void destroy(void *data)
  {
    litestl::alloc::Delete(static_cast<Note *>(data));
  }
  void *create(const Datablock &)
  {
    return litestl::alloc::New<Note>("testapp::Note");
  }
  Status serialize(const Datablock &, const void *data, BlockWriter &out) const
  {
    const Note &n = *static_cast<const Note *>(data);
    out.bytes().str(n.text);
    out.ref(n.target);
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Note *n = litestl::alloc::New<Note>("testapp::Note");
    read(*n, in);
    in.setData(n);
    return Status();
  }
  Status assign(const Datablock &, void *data, BlockReader &in)
  {
    Note got;
    read(got, in);
    CDCC_TRY(in.finished());
    Note &n = *static_cast<Note *>(data);
    n.text = std::move(got.text);
    n.target.target = got.target.target;
    return Status();
  }
  void forEachRef(const Datablock &, const void *data, RefVisitor &v) const
  {
    v.visit(const_cast<Note *>(static_cast<const Note *>(data))->target);
  }
  static lbt::Struct<NoteProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<NoteProvider>("testapp::NoteProvider", sizeof(NoteProvider));
    BIND_STRUCT_METHOD(st, destroy, MARGS("data"));
    BIND_STRUCT_METHOD(st, create, MARGS("block"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "data", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, assign, MARGS("block", "data", "in"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "data", "visitor"));
    return st;
  }
};

} // namespace

void registerNotes(Runtime &rt)
{
  const std::string impl = std::string(kNoteType) + "#provider";
  CDCC_CHECK((registerImpl<AttachmentProvider, NoteProvider>(rt, impl).ok()),
             "testapp: NoteProvider");
  Result<Owned<AttachmentProvider>> p = own<AttachmentProvider>(
      rt, impl, litestl::alloc::New<NoteProvider>("testapp::NoteProvider"));
  AttachmentTypeInfo info;
  info.name = kNoteType;
  info.dataStruct = StructId::of(kNoteType);
  info.storage = BlockStorage::Payload;
  CDCC_CHECK(p.ok() && rt.ext<AttachmentTypeRegistry>().add(info, std::move(p).value()).ok(),
             "testapp: registering the note type");

  ApiStruct s(kNoteType);
  s.uiName("Note").description("A text and an object, attached to a block.");
  ValueAccessor text;
  text.get = [](const PointerRef &p, Context &) {
    return PropValue::ofString(noteOf(p).text.c_str());
  };
  text.set = [](const PointerRef &p, Context &, const PropValue &v) {
    noteOf(p).text = v.asString().c_str();
    return Status();
  };
  s.add(PropertyDef::stringProp("text"), std::move(text));
  /* The block is the owner below `attachments`, so the owner form of writeRef. */
  PointerAccessor target;
  target.target = StructId::of(kSceneObjectStruct);
  target.get = [](const PointerRef &p, Context &ctx) {
    return coredcc::detail::blockRoot(ctx, ctx.library()->find(noteOf(p).target.target));
  };
  target.set = [](const PointerRef &p, Context &ctx, const PointerRef &to) {
    Library &lib = *ctx.library();
    const BlockHandle owner = p.owner.kind == OwnerKey::Kind::Block
                                  ? lib.find(p.owner.block)
                                  : BlockHandle();
    return lib.writeRef(owner, noteOf(p).target, to.isNull() ? BlockId() : to.owner.block);
  };
  target.cell = [](const PointerRef &p, Context &) { return &noteOf(p).target; };
  s.addPointer(PropertyDef::pointerProp("target", target.target).access(PropAccess::Optional),
               std::move(target));
  CDCC_CHECK(rt.ext<ApiRegistry>().add(std::move(s)).ok(), "testapp: registering testapp.Note");
}

} // namespace testapp
