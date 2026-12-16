#pragma once

/* Shared by the block snapshot tests: the Note block type and the Tag attachment, both
 * restorable in place, the commands that edit them, and Snap (a Setup with all of it). */

#include "command_fixture.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/command/block_snapshot.h"
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/block_io.h"

#include <functional>
#include <string>

/* ---- test.Note: a number and a reference, restorable in place ---- */

struct Note {
  int64_t value = 0;
  RefCell link{RefKind::OptStrong};
  std::string text;
};

inline const TypeId kNoteType = TypeId::of("test.Note");
/* The name of the block whose assign fails, if any. */
inline std::string g_failAssign;
/* The name of a block whose assign works once, then fails. */
inline std::string g_failSecond;
inline int g_secondCalls = 0;

/* Any bytes, so a blob: BytesWriter::str stops at a NUL. */
inline std::string textOf(BlockReader &in)
{
  const std::span<const uint8_t> b = in.bytes().blob();
  return std::string(reinterpret_cast<const char *>(b.data()), b.size());
}

struct NoteProvider {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &b, RefVisitor &v) const
  {
    if (Note *n = static_cast<Note *>(b.clientData())) {
      v.visit(n->link);
    }
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<Note *>(b.clientData()));
  }
  Status serialize(const Datablock &b, BlockWriter &out) const
  {
    const Note &n = *static_cast<Note *>(b.clientData());
    out.bytes().i64(n.value);
    out.ref(n.link);
    out.bytes().blob(
        std::span(reinterpret_cast<const uint8_t *>(n.text.data()), n.text.size()));
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Note *n = litestl::alloc::New<Note>("Note");
    n->value = in.bytes().i64();
    in.ref(n->link);
    n->text = textOf(in);
    in.setData(n);
    return Status();
  }
  Status assign(const Datablock &b, BlockReader &in)
  {
    const int64_t value = in.bytes().i64();
    RefCell link(RefKind::OptStrong);
    in.ref(link);
    std::string text = textOf(in);
    CDCC_TRY(in.finished());
    if (g_failAssign == b.name().c_str()) {
      return Status::error(StatusCode::Internal, "assign refused");
    }
    if (g_failSecond == b.name().c_str() && ++g_secondCalls > 1) {
      return Status::error(StatusCode::Internal, "assign refused again");
    }
    Note &n = *static_cast<Note *>(b.clientData());
    n.value = value;
    n.link = link;
    n.text = std::move(text);
    return Status();
  }
  static lbt::Struct<NoteProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<NoteProvider>("test::NoteProvider", sizeof(NoteProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, assign, MARGS("block", "in"));
    return st;
  }
};

/* ---- test.Tag: a persistent attachment with assign ---- */

struct Tag {
  int64_t n = 0;
};
inline const TypeId kTagType = TypeId::of("test.Tag");

struct TagProvider {
  void destroy(void *data)
  {
    litestl::alloc::Delete(static_cast<Tag *>(data));
  }
  Status serialize(const Datablock &, const void *data, BlockWriter &out) const
  {
    out.bytes().i64(static_cast<const Tag *>(data)->n);
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Tag *t = litestl::alloc::New<Tag>("Tag");
    t->n = in.bytes().i64();
    in.setData(t);
    return Status();
  }
  Status assign(const Datablock &, void *data, BlockReader &in)
  {
    const int64_t n = in.bytes().i64();
    CDCC_TRY(in.finished());
    static_cast<Tag *>(data)->n = n;
    return Status();
  }
  static lbt::Struct<TagProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<TagProvider>("test::TagProvider", sizeof(TagProvider));
    BIND_STRUCT_METHOD(st, destroy, MARGS("data"));
    BIND_STRUCT_METHOD(st, serialize, MARGS("block", "data", "out"));
    BIND_STRUCT_METHOD(st, deserialize, MARGS("block", "in"));
    BIND_STRUCT_METHOD(st, assign, MARGS("block", "data", "in"));
    return st;
  }
};

/* ---- the commands ---- */

/* What the next test.edit exec does. */
struct EditScript {
  litestl::util::Vector<BlockHandle> blocks;
  int64_t add = 1;
  /* Each block's link is set to it, when it isn't null. */
  BlockHandle linkTo;
  /* Runs test.add before the willChange calls. */
  bool subBefore = false;
  /* A sub-command run after the edits, before end. */
  const CommandDef *after = nullptr;
  /* Fails after the edits. */
  bool fail = false;
};
inline EditScript g_edit;

inline Note &noteOf(Library &lib, BlockHandle h)
{
  return *static_cast<Note *>(lib.get(h)->clientData());
}

/* Lists g_edit.blocks, adds to their values and maybe sets their links. */
struct Edit {
  BlockSnapshot snap;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    Library &lib = *ctx.library();
    if (g_edit.subBefore) {
      CDCC_TRY(runSubOf(ctx, *ctx.runtime().ext<CommandRegistry>().find("test.add")));
    }
    for (BlockHandle h : g_edit.blocks) {
      CDCC_TRY(snap.willChange(ctx, h));
    }
    for (BlockHandle h : g_edit.blocks) {
      noteOf(lib, h).value += g_edit.add;
      if (g_edit.linkTo) {
        CDCC_TRY(lib.writeRef(h, noteOf(lib, h).link, lib.get(g_edit.linkTo)->id()));
      }
      ctx.runtime().ext<ChangeBus>().notify(OwnerKey::ofBlock(lib.get(h)->id()));
    }
    Status s = g_edit.after ? runSubOf(ctx, *g_edit.after) : Status();
    if (s.ok() && g_edit.fail) {
      s = Status::error(StatusCode::Internal, "edit failed");
    }
    if (s.ok()) {
      s = snap.end(ctx);
    }
    if (!s.ok()) {
      snap.rollback(ctx).ignore();
    }
    return s;
  }
  void undo(Context &ctx)
  {
    snap.undo(ctx);
  }
  Status redo(Context &ctx)
  {
    return snap.redo(ctx);
  }
  uint64_t byteSize() const
  {
    return snap.byteSize();
  }
  void discard()
  {
    snap.discard();
  }
  static lbt::Struct<Edit> *defineBindings()
  {
    auto *st = new lbt::Struct<Edit>("test::Edit", sizeof(Edit));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

/* Adds 10 to the value of the block g_bump names, relatively: undo takes 10 off. */
inline BlockHandle g_bump;
struct Bump {
  Library *lib = nullptr;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    lib = ctx.library();
    noteOf(*lib, g_bump).value += 10;
    return Status();
  }
  void undo(Context &)
  {
    noteOf(*lib, g_bump).value -= 10;
  }
  Status redo(Context &)
  {
    noteOf(*lib, g_bump).value += 10;
    return Status();
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  static lbt::Struct<Bump> *defineBindings()
  {
    auto *st = new lbt::Struct<Bump>("test::Bump", sizeof(Bump));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

/* Sets the link of g_bump to g_relink, without undo. */
inline BlockHandle g_relink;
struct Relink {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    Library &lib = *ctx.library();
    return lib.writeRef(g_bump, noteOf(lib, g_bump).link, lib.get(g_relink)->id());
  }
  void undo(Context &)
  {
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  static lbt::Struct<Relink> *defineBindings()
  {
    auto *st = new lbt::Struct<Relink>("test::Relink", sizeof(Relink));
    BIND_COMMAND_CORE(st);
    return st;
  }
};

struct Snap : Setup {
  const CommandDef *edit = nullptr;
  const CommandDef *bump = nullptr;
  const CommandDef *relink = nullptr;
  BlockHandle a, b, c;

  Snap()
  {
    g_edit = EditScript();
    g_failAssign.clear();
    g_failSecond.clear();
    g_secondCalls = 0;
    Runtime &rt = w.rt;
    const std::string impl = "test.Note#provider";
    test_assert((registerImpl<BlockProvider, NoteProvider>(rt, impl).ok()));
    Result<Owned<BlockProvider>> p =
        own<BlockProvider>(rt, impl, litestl::alloc::New<NoteProvider>("provider"));
    BlockTypeInfo info;
    info.name = "test.Note";
    info.client = ClientId::of(kCoredccClient);
    info.dataStruct = StructId::of("test.Note");
    test_assert(p.ok() &&
                rt.ext<BlockTypeRegistry>().add(info, std::move(p).value()).ok());

    const std::string tagImpl = "test.Tag#provider";
    test_assert((registerImpl<AttachmentProvider, TagProvider>(rt, tagImpl).ok()));
    Result<Owned<AttachmentProvider>> t = own<AttachmentProvider>(
        rt, tagImpl, litestl::alloc::New<TagProvider>("provider"));
    AttachmentTypeInfo tagInfo;
    tagInfo.name = "test.Tag";
    tagInfo.dataStruct = StructId::of("test.Tag");
    test_assert(t.ok() &&
                rt.ext<AttachmentTypeRegistry>().add(tagInfo, std::move(t).value()).ok());

    edit = *addNativeCommand<Edit>(rt, CommandDef("test.edit"));
    bump = *addNativeCommand<Bump>(rt, CommandDef("test.bump"));
    relink = *addNativeCommand<Relink>(
        rt, CommandDef("test.relink").flags(CommandFlags::NoUndo));
    a = note("A", 1);
    b = note("B", 2);
    c = note("C", 3);
  }
  BlockHandle note(const char *name, int64_t value)
  {
    Note *n = litestl::alloc::New<Note>("Note");
    n->value = value;
    Result<BlockHandle> h = w.lib.create(kNoteType, name, n);
    test_assert(h.ok());
    return *h;
  }
  int64_t value(BlockHandle h)
  {
    return noteOf(w.lib, h).value;
  }
  BlockId link(BlockHandle h)
  {
    return noteOf(w.lib, h).link.target;
  }
  BlockId id(BlockHandle h)
  {
    return w.lib.get(h)->id();
  }
  Status run(const CommandDef *def)
  {
    return ex.run(ctx, *def, def->newInputs()).status();
  }
};

/* Counts the notices of each block. */
struct Notices {
  litestl::util::Map<BlockId, int> count;
  ScopedConnection conn;
  explicit Notices(Runtime &rt)
  {
    conn = rt.ext<ChangeBus>().addChangeListener([this](const BusChange &c) {
      if (c.owner && c.owner->kind == OwnerKey::Kind::Block) {
        const int *n = count.lookup_ptr(c.owner->block);
        count.add_overwrite(c.owner->block, n ? *n + 1 : 1);
      }
    });
  }
  int of(const BlockId &id) const
  {
    const int *n = count.lookup_ptr(id);
    return n ? *n : 0;
  }
};
