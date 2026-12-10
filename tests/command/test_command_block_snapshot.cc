/* Block snapshot undo: the blocks a command lists with willChange, restored in place
 * (docs/plans/2026-12-02-block-snapshot-undo.md, stage S1). The built-in types' assign is
 * tested in tests/scene/test_scene_assign.cc and tests/graph/test_graph_assign.cc. */
#include "command_fixture.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/base/sip_hash.h"
#include "coredcc/command/block_snapshot.h"
#include "coredcc/lib/attachment.h"
#include "coredcc/lib/block_io.h"

#include "relations_watch.h"

#include <cstring>
#include <string>

test_init;

namespace {

/* ---- test.Note: a number and a reference, restorable in place ---- */

struct Note {
  int64_t value = 0;
  RefCell link{RefKind::OptStrong};
};

const TypeId kNoteType = TypeId::of("test.Note");
/* The name of the block whose assign fails, if any. */
std::string g_failAssign;
/* The name of a block whose assign works once, then fails. */
std::string g_failSecond;
int g_secondCalls = 0;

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
    return Status();
  }
  Status deserialize(const Datablock &, BlockReader &in)
  {
    Note *n = litestl::alloc::New<Note>("Note");
    n->value = in.bytes().i64();
    in.ref(n->link);
    in.setData(n);
    return Status();
  }
  Status assign(const Datablock &b, BlockReader &in)
  {
    const int64_t value = in.bytes().i64();
    RefCell link(RefKind::OptStrong);
    in.ref(link);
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
const TypeId kTagType = TypeId::of("test.Tag");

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
EditScript g_edit;

Note &noteOf(Library &lib, BlockHandle h)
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
BlockHandle g_bump;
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
BlockHandle g_relink;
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

} // namespace

/* The reference vector of SipHash-2-4-128: key 00..0f, the empty message. */
static void test_sip_hash()
{
  const LocalId key{0x0f0e0d0c0b0a0908ull, 0x0706050403020100ull};
  const Hash128 h = sipHash128(key, {});
  test_assert(h.lo == 0xe6a825ba047f81a3ull && h.hi == 0x930255c71472f66dull);
  /* 15 bytes 00..0e: the reference's 16th vector. */
  uint8_t bytes[15];
  for (int i = 0; i < 15; i++) {
    bytes[i] = uint8_t(i);
  }
  const Hash128 g = sipHash128(key, bytes);
  test_assert(!(g == h));
}

/* Equal bytes are one chunk; the last holder frees it, and the total follows. */
static void test_store()
{
  Runtime rt;
  SnapshotStore store(rt.secretKey());
  litestl::util::Vector<uint8_t> big;
  for (int i = 0; i < 4096; i++) {
    big.append(uint8_t(i % 7));
  }
  const std::span<const uint8_t> raw(big.data(), size_t(big.size()));
  Result<ChunkKey> k1 = store.put(raw);
  Result<ChunkKey> k2 = store.put(raw);
  test_assert(k1.ok() && k2.ok() && *k1 == *k2);
  test_assert(store.chunkCount() == 1 && store.holders(*k1) == 2);
  test_assert(store.sizeOf(*k1) < 4096); /* compressed */
  test_assert(store.total() == store.sizeOf(*k1) && store.validate().ok());
  litestl::util::Vector<uint8_t> back;
  test_assert(store.read(*k1, back).ok() && back.size() == big.size());
  test_assert(memcmp(back.data(), big.data(), size_t(big.size())) == 0);
  store.release(*k1);
  test_assert(store.chunkCount() == 1);
  store.release(*k2);
  test_assert(store.chunkCount() == 0 && store.total() == 0 && store.validate().ok());
  test_assert(store.read(*k1, back).code() == StatusCode::NotFound);
  /* The key is the Runtime's own: another Runtime's addresses differ. */
  Runtime other;
  SnapshotStore second(other.secretKey());
  Result<ChunkKey> k3 = second.put(raw);
  test_assert(k3.ok() && !(*k3 == *k1));
  second.release(*k3);
}

/* willChange, a change, undo and redo: bytes and references come back. */
static void test_undo_redo()
{
  Snap s;
  g_edit.blocks.append(s.a);
  g_edit.blocks.append(s.b);
  g_edit.linkTo = s.c;
  Notices notices(s.w.rt);
  const uint64_t epoch = s.w.lib.epoch();
  Note *address = &noteOf(s.w.lib, s.a);
  test_assert(s.run(s.edit).ok());
  test_assert(s.value(s.a) == 2 && s.value(s.b) == 3 && s.link(s.a) == s.id(s.c));
  test_assert(s.ex.undo(s.ctx).ok());
  test_assert(s.value(s.a) == 1 && s.value(s.b) == 2);
  test_assert(s.link(s.a).isNull() && s.link(s.b).isNull());
  test_assert(&noteOf(s.w.lib, s.a) == address); /* in place */
  test_assert(s.w.lib.epoch() > epoch);          /* the refs changed */
  test_assert(notices.of(s.id(s.a)) >= 2 && notices.of(s.id(s.b)) >= 2);
  test_assert(s.ex.redo(s.ctx).ok());
  test_assert(s.value(s.a) == 2 && s.value(s.b) == 3 && s.link(s.b) == s.id(s.c));
  test_assert(s.ex.undo(s.ctx).ok() && s.value(s.a) == 1);
  test_assert(!s.w.rt.hasStickyError());
}

/* A block whose images are the same is left out: its undo restores nothing. */
static void test_unchanged()
{
  Snap s;
  g_edit.blocks.append(s.a);
  g_edit.add = 0;
  test_assert(s.run(s.edit).ok());
  const Edit &cmd = *s.history.head()->command().as<Edit>();
  test_assert(cmd.snap.listed() == 1 && cmd.snap.size() == 0);
  Notices notices(s.w.rt);
  g_failAssign = "A"; /* it isn't restored, so it can't fail */
  test_assert(s.ex.undo(s.ctx).ok() && notices.of(s.id(s.a)) == 0);
  test_assert(s.ex.redo(s.ctx).ok());
}

/* One step's after image is the next one's before image: stored once. */
static void test_shared()
{
  Snap s;
  g_edit.blocks.append(s.a);
  test_assert(s.run(s.edit).ok());
  std::shared_ptr<SnapshotStore> store = s.history.snapshotStore(s.w.rt);
  test_assert(store->chunkCount() == 2);
  test_assert(s.run(s.edit).ok());
  test_assert(store->chunkCount() == 3); /* 1, 2, 3: the 2 is shared */
  test_assert(store->validate().ok());
  test_assert(s.ex.undo(s.ctx).ok() && s.ex.undo(s.ctx).ok() && s.value(s.a) == 1);
  s.history.clear();
  test_assert(store->chunkCount() == 0 && store->total() == 0);
}

/* A restore that fails part-way puts back what it restored, from the state before the
 * call: here a sub-command changed a listed block after the parent's edit, so the
 * parent's after image of it is stale. */
static void test_all_or_nothing()
{
  Snap s;
  g_edit.blocks.append(s.a);
  g_edit.blocks.append(s.b);
  g_edit.after = s.bump;
  g_bump = s.b;
  test_assert(s.run(s.edit).ok());
  test_assert(s.value(s.a) == 2 && s.value(s.b) == 13);
  /* Undo: the bump goes (B 3), B is restored (2), then A fails: B goes back to 3, and
   * the bump is redone (13). */
  g_failAssign = "A";
  Status u = s.ex.undo(s.ctx);
  test_assert(hasMsg(u, "assign refused"));
  test_assert(s.value(s.a) == 2 && s.value(s.b) == 13);
  test_assert(!s.w.rt.hasStickyError());
}

/* The same in a direct call: the error, and both blocks as before. Redo too. */
static void test_all_or_nothing_direct()
{
  Snap s;
  Context ctx = s.w.context(); /* no executor: the Runtime's store */
  BlockSnapshot snap;
  test_assert(snap.willChange(ctx, s.a).ok() && snap.willChange(ctx, s.b).ok());
  noteOf(s.w.lib, s.a).value = 10;
  noteOf(s.w.lib, s.b).value = 20;
  test_assert(snap.end(ctx).ok() && snap.size() == 2);
  g_failAssign = "A";
  snap.undo(ctx); /* B, then A */
  test_assert(s.w.rt.hasStickyError() && !ctx.leftPartial());
  test_assert(hasMsg(s.w.rt.takeStickyError(), "assign refused"));
  test_assert(s.value(s.a) == 10 && s.value(s.b) == 20);
  g_failAssign.clear();
  snap.undo(ctx);
  test_assert(s.value(s.a) == 1 && s.value(s.b) == 2);
  g_failAssign = "B";
  Status r = snap.redo(ctx); /* A, then B */
  test_assert(hasMsg(r, "assign refused") && s.value(s.a) == 1 && s.value(s.b) == 2);
  snap.discard();
  test_assert(s.w.rt.ext<detail::SharedSnapshotStore>().store()->chunkCount() == 0);
}

/* Putting back fails too: the slot says so, and the executor reports the record as
 * Partial, which drops it. */
static void test_partial()
{
  Snap s;
  g_edit.blocks.append(s.a);
  g_edit.blocks.append(s.b);
  test_assert(s.run(s.edit).ok() && s.history.size() == 1);
  g_failAssign = "A";
  g_failSecond = "B"; /* B is restored, A fails, B can't be put back */
  Status u = s.ex.undo(s.ctx);
  test_assert(hasMsg(u, "assign refused") && hasMsg(u, "failed too"));
  test_assert(hasMsg(u, "assign refused again"));
  test_assert(s.history.size() == 0 && !s.history.canUndo());
  test_assert(!s.w.rt.hasStickyError());

  Context ctx = s.w.context();
  BlockSnapshot snap;
  test_assert(snap.willChange(ctx, s.a).ok() && snap.willChange(ctx, s.b).ok());
  noteOf(s.w.lib, s.a).value = 10;
  noteOf(s.w.lib, s.b).value = 20;
  test_assert(snap.end(ctx).ok());
  g_secondCalls = 0;
  snap.undo(ctx);
  test_assert(ctx.leftPartial() &&
              s.w.rt.takeStickyError().code() == StatusCode::Internal);
  snap.discard();
}

/* Best effort (a cancel): each block on its own, the errors gathered. */
static void test_best_effort()
{
  Snap s;
  Context ctx = s.w.context();
  BlockSnapshot snap;
  test_assert(snap.willChange(ctx, s.a).ok() && snap.willChange(ctx, s.b).ok());
  noteOf(s.w.lib, s.a).value = 10;
  noteOf(s.w.lib, s.b).value = 20;
  test_assert(snap.end(ctx).ok());
  Notices notices(s.w.rt);
  g_failAssign = "B";
  ctx.setUndoMode(UndoMode::BestEffort);
  snap.undo(ctx);
  test_assert(hasMsg(s.w.rt.takeStickyError(), "assign refused"));
  test_assert(s.value(s.a) == 1 && s.value(s.b) == 20);
  test_assert(notices.of(s.id(s.a)) == 1 && notices.of(s.id(s.b)) == 0);
  snap.discard();
}

/* Exec fails after its willChange calls: rollback restores, and again at the discard. */
static void test_rollback()
{
  Snap s;
  g_edit.blocks.append(s.a);
  g_edit.after = s.bump;
  g_bump = s.a;
  g_edit.fail = true;
  Status r = s.run(s.edit);
  test_assert(hasMsg(r, "edit failed"));
  test_assert(s.value(s.a) == 1 && s.history.size() == 0 && !s.w.rt.hasStickyError());
}

/* A willChange after the running record's first sub-command is refused. */
static void test_after_sub()
{
  Snap s;
  g_edit.blocks.append(s.a);
  g_edit.subBefore = true;
  const int64_t count0 = s.w.tool.count;
  Status r = s.run(s.edit);
  test_assert(r.code() == StatusCode::FailedPrecondition);
  test_assert(hasMsg(r, "call willChange for every block before running sub-commands"));
  test_assert(s.value(s.a) == 1 && s.w.tool.count == count0);
}

/* A listed block is pinned: a purge keeps it while it is InHistory, and a restore goes
 * into it there. */
static void test_in_history()
{
  Snap s;
  Context ctx = s.w.context();
  BlockSnapshot snap;
  test_assert(snap.willChange(ctx, s.b).ok());
  noteOf(s.w.lib, s.b).value = 50;
  test_assert(snap.end(ctx).ok());
  test_assert(s.w.lib.markDeleted(s.b).ok());
  test_assert(s.w.lib.collect().ok());
  test_assert(s.w.lib.get(s.b) && s.w.lib.get(s.b)->state() == BlockState::InHistory);
  snap.undo(ctx);
  test_assert(!s.w.rt.hasStickyError());
  test_assert(static_cast<Note *>(s.w.lib.get(s.b)->clientData())->value == 2);
  test_assert(snap.redo(ctx).ok());
  test_assert(static_cast<Note *>(s.w.lib.get(s.b)->clientData())->value == 50);
  test_assert(s.w.lib.restoreFromHistory(s.b).ok() && s.value(s.b) == 50);
  snap.discard();
}

/* A restore that can't act still notifies what it changed; one that fails before any
 * change notifies nothing. */
static void test_notices_on_failure()
{
  Snap s;
  Context ctx = s.w.context();
  BlockSnapshot snap;
  test_assert(snap.willChange(ctx, s.a).ok() && snap.willChange(ctx, s.b).ok());
  noteOf(s.w.lib, s.a).value = 10;
  noteOf(s.w.lib, s.b).value = 20;
  test_assert(snap.end(ctx).ok());
  Notices notices(s.w.rt);
  g_failAssign = "A"; /* B is restored and put back */
  snap.undo(ctx);
  test_assert(s.w.rt.takeStickyError().code() == StatusCode::Internal);
  test_assert(notices.of(s.id(s.b)) == 1 && notices.of(s.id(s.a)) == 0);
  snap.discard();
}

/* The relations index hears of each restored block: a rescan of each, no full build. */
static void test_relations()
{
  Snap s;
  s.w.lib.setAuditRelations(true);
  g_edit.blocks.append(s.a);
  g_edit.blocks.append(s.b);
  g_edit.linkTo = s.c;
  coredcc_test::RelationsWatch watch(s.w.lib);
  test_assert(s.run(s.edit).ok());
  watch.check("the edit", 2, 0);
  test_assert(s.w.lib.usersOf(s.c).size() == 2);
  test_assert(s.ex.undo(s.ctx).ok());
  watch.check("undo", 0, 2);
  test_assert(s.w.lib.usersOf(s.c).size() == 0);
  test_assert(s.ex.redo(s.ctx).ok());
  watch.check("redo", 0, 2);
  test_assert(s.w.lib.usersOf(s.c).size() == 2);
  /* Changed outside the history, then undone. */
  g_bump = s.a;
  g_relink = s.b;
  test_assert(s.run(s.relink).ok());
  watch.check("a relink", 1, 0);
  test_assert(s.ex.undo(s.ctx).ok());
  watch.check("undo after it", 0, 2);
  test_assert(s.w.lib.usersOf(s.b).size() == 0 && s.w.lib.usersOf(s.c).size() == 0);
}

/* A NoUndo command changed a listed block's reference between steps: the undo compares
 * with the live block, not with the other image, so the epoch moves. */
static void test_refs_changed_outside()
{
  Snap s;
  g_edit.blocks.append(s.a);
  test_assert(s.run(s.edit).ok()); /* the value only */
  g_bump = s.a;
  g_relink = s.c;
  test_assert(s.run(s.relink).ok() && s.link(s.a) == s.id(s.c));
  const uint64_t epoch = s.w.lib.epoch();
  test_assert(s.ex.undo(s.ctx).ok());
  test_assert(s.value(s.a) == 1 && s.link(s.a).isNull());
  test_assert(s.w.lib.epoch() > epoch);
}

/* Persistent attachments are part of the image; a changed set of them refuses. */
static void test_attachments()
{
  Snap s;
  Context ctx = s.w.context();
  Tag *tag = litestl::alloc::New<Tag>("Tag");
  tag->n = 5;
  test_assert(s.w.lib.attach(s.a, kTagType, tag).ok());
  BlockSnapshot snap;
  test_assert(snap.willChange(ctx, s.a).ok());
  tag->n = 6;
  noteOf(s.w.lib, s.a).value = 7;
  test_assert(snap.end(ctx).ok());
  snap.undo(ctx);
  test_assert(!s.w.rt.hasStickyError() && tag->n == 5 && s.value(s.a) == 1);
  test_assert(snap.redo(ctx).ok() && tag->n == 6 && s.value(s.a) == 7);
  Result<void *> gone = s.w.lib.detach(s.a, kTagType);
  test_assert(gone.ok());
  snap.undo(ctx);
  test_assert(
      hasMsg(s.w.rt.takeStickyError(), "attachments changed outside the history"));
  test_assert(s.value(s.a) == 7);
  litestl::alloc::Delete(static_cast<Tag *>(*gone));
  snap.discard();
}

/* A type without assign can't be listed. */
static void test_unsupported()
{
  Snap s;
  Context ctx = s.w.context();
  BlockSnapshot snap;
  Status r = snap.willChange(ctx, s.w.meshes[0]);
  test_assert(r.code() == StatusCode::Unsupported && hasMsg(r, "has no assign"));
  test_assert(snap.listed() == 0);
  test_assert(snap.willChange(ctx, s.a).ok() && snap.willChange(ctx, s.a).ok());
  test_assert(snap.listed() == 1);
  snap.discard();
}

int main()
{
  test_sip_hash();
  test_store();
  test_undo_redo();
  test_relations();
  test_unchanged();
  test_shared();
  test_all_or_nothing();
  test_all_or_nothing_direct();
  test_partial();
  test_best_effort();
  test_rollback();
  test_after_sub();
  test_in_history();
  test_notices_on_failure();
  test_refs_changed_outside();
  test_attachments();
  test_unsupported();
  return test_end();
}
