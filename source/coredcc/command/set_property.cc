#include "coredcc/command/set_property.h"

#include "coredcc/api/attachments.h"
#include "coredcc/api/change_bus.h"
#include "coredcc/api/resolve.h"
#include "coredcc/base/kit.h"
#include "coredcc/command/executor.h"
#include "coredcc/command/history_block.h"
#include "coredcc/lib/library.h"
#include "coredcc/lib/registry.h"
#include "coredcc/parse/path.h"
#include "coredcc/parse/path_cache.h"
#include "coredcc/props/pointer_walk.h"

#include "litestl/binding/binding.h"
#include "litestl/util/map.h"

#include <cstring>
#include <utility>

namespace coredcc {

namespace lbt = litestl::binding::types;

namespace {

/* The command behind setValueUndo. exec writes through the path as given (so component
 * and enum-key writes work); undo and redo write the whole member by canonical ref.
 * The values are the stored view (getStoredValue), and the blocks their pointers name,
 * at any depth, are pinned (history pins, §8a) until the discard. */
struct SetProperty {
  Path path;
  PropValue input;
  uint64_t gesture = 0;
  /* SetPropertyFlags::MemberMayBeMissing: a check passes a path it doesn't find. */
  bool mayBeMissing = false;
  StableRef ref;
  PropValue oldValue;
  PropValue newValue;
  /* With a ValueAccessor::save, instead of the values. */
  ValueAccessor::Stored oldStored;
  ValueAccessor::Stored newStored;
  /* With a PointerAccessor::cell: the linked ids, also of blocks that aren't Live (those
   * read as null). */
  bool hasCell = false;
  BlockId oldTarget;
  BlockId newTarget;
  /* Null when the Context had no Library. */
  LibraryRef lib;
  bool inLibrary = false;
  litestl::util::Vector<HistoryBlock> pins;
  /* The ids that are pinned, while pins are added: a list can name 100,000 blocks. The
   * record doesn't keep it. */
  using Pinned = litestl::util::Map<BlockId, bool>;

  void pinTargets(Context &ctx, const PropValue &v, Pinned &pinned)
  {
    visitPointers(v, [&](const StableRef &r) {
      if (r.owner.kind == OwnerKey::Kind::Block) {
        pinBlock(ctx, r.owner.block, pinned);
      }
      return true;
    });
  }
  void pinBlock(Context &ctx, BlockId id, Pinned &pinned)
  {
    Library *l = ctx.library();
    if (!l || id.isNull() || pinned.lookup_ptr(id)) {
      return;
    }
    if (const BlockHandle h = l->find(id)) {
      pinned.add(id, true);
      pins.append(HistoryBlock(*l, h));
    }
  }
  /* Whether `ctx` is of the Library the value was set in. */
  Status sameLibrary(Context &ctx) const
  {
    return inLibrary ? detail::libraryOf(ctx, lib).status() : Status();
  }

  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    Result<ResolvedPath> rp = resolveForWrite(ctx, path);
    if (!rp.ok()) {
      return rp.status();
    }
    ref = rp->canonical;
    inLibrary = ctx.library() != nullptr;
    lib = inLibrary ? ctx.library()->ref() : LibraryRef();
    Result<PropValue> old = readWhole(ctx);
    if (!old.ok()) {
      return old.status();
    }
    oldValue = *old;
    if (const RefCell *cell = cellOf(ctx, *rp)) {
      hasCell = true;
      oldTarget = cell->target;
    }
    oldStored = stored(ctx, *rp);
    CDCC_TRY(setValue(ctx, *rp, input));
    newStored = stored(ctx, *rp);
    Result<PropValue> now = readWhole(ctx);
    if (!now.ok()) {
      return now.status();
    }
    newValue = *now;
    Pinned pinned;
    pinTargets(ctx, oldValue, pinned);
    pinTargets(ctx, newValue, pinned);
    if (hasCell) {
      const RefCell *cell = cellOf(ctx, *rp);
      newTarget = cell ? cell->target : BlockId();
      pinBlock(ctx, oldTarget, pinned);
    }
    return Status();
  }
  void undo(Context &ctx)
  {
    Status s = writeStatus(ctx, oldValue, oldTarget, oldStored.restore);
    if (!s.ok()) {
      ctx.runtime().setStickyError(std::move(s)); /* undo can't return a Status */
    }
  }
  Status redo(Context &ctx)
  {
    return writeStatus(ctx, newValue, newTarget, newStored.restore);
  }
  /* The preflight (Command::checkUndo): HistoryLost when the Library is gone, or the path
   * no longer resolves while its owner block is Live (a NoUndo rename of a keyed item);
   * a refusal for a Context of another Library, or a member read-only now (a dynamic
   * hook can change that); Ok when the owner isn't Live, since an earlier step of the
   * same undo may bring it back. */
  Status checkUndo(Context &ctx) const
  {
    return check(ctx, oldValue, oldTarget, oldStored.restore);
  }
  Status checkRedo(Context &ctx) const
  {
    return check(ctx, newValue, newTarget, newStored.restore);
  }
  Status check(Context &ctx,
               const PropValue &v,
               const BlockId &target,
               const ValueAccessor::RestoreFn &restore) const
  {
    if (Status s = sameLibrary(ctx); !s.ok()) {
      /* Gone for good, or only a Context of another document: that one can pass. */
      return inLibrary && !lib.get() ? Status::error(StatusCode::HistoryLost, s.message())
                                     : s;
    }
    if (!ownerLive(ctx)) {
      return Status();
    }
    Result<ResolvedPath> rp = resolve(ctx, ref);
    if (!rp.ok()) {
      if (rp.status().code() != StatusCode::NotFound) {
        return rp.status();
      }
      if (mayBeMissing) {
        return Status(); /* an earlier step may bring it back; the act fails if none does */
      }
      return Status::error(
          StatusCode::HistoryLost,
          (std::string("its path no longer resolves: ") + rp.status().message()).c_str());
    }
    /* What writeStatus would write through: only setValue checks read-only. */
    RefCell *cell = hasCell && !target.isNull() ? cellOf(ctx, *rp) : nullptr;
    if (restore || (cell && !isLiveTarget(*ctx.library(), v, target))) {
      return Status();
    }
    Result<PropertyDef> meta = getMeta(ctx, *rp);
    if (meta.ok() && meta->hasAccess(PropAccess::ReadOnly)) {
      return Status::error(
          StatusCode::FailedPrecondition,
          ("'" + std::string(rp->member->name()) + "' is read-only now").c_str());
    }
    return Status();
  }
  bool ownerLive(Context &ctx) const
  {
    if (ref.owner.kind != OwnerKey::Kind::Block) {
      return true;
    }
    const Library *l = ctx.library();
    const Datablock *b = l ? l->get(l->find(ref.owner.block)) : nullptr;
    return b && b->state() == BlockState::Live;
  }
  uint64_t byteSize() const
  {
    uint64_t n = sizeof(*this) + uint64_t(ref.key.size()) * 32 +
                 uint64_t(pins.size()) * sizeof(HistoryBlock) + oldStored.bytes +
                 newStored.bytes;
    for (const PropValue *v : {&oldValue, &newValue}) {
      if (v->type() == PropValue::Type::String) {
        n += uint64_t(v->asString().size());
      } else if (v->depth() > 0 || v->type() == PropValue::Type::Bytes) {
        /* Each record counts a payload it holds, though records may share one: a write
         * of one item leaves the old list held by the history alone. */
        n += uint64_t(v->deepBytes());
      }
    }
    return n;
  }
  void discard()
  {
    pins.clear();
  }
  uint64_t foldKey() const
  {
    if (gesture == 0) {
      return 0;
    }
    const uint64_t k = ref.computeHash() ^ (gesture * 0x9E3779B97F4A7C15ull);
    return k == 0 ? 1 : k;
  }
  bool foldFrom(Command next)
  {
    SetProperty *n = next.as<SetProperty>();
    if (!n || n->gesture != gesture || !(n->ref == ref)) {
      return false;
    }
    newValue = n->newValue;
    newTarget = n->newTarget;
    newStored = std::move(n->newStored);
    /* Only the pins this record doesn't have: a gesture's writes name the same blocks. */
    if (n->pins.size() > 0) {
      Pinned pinned;
      for (const HistoryBlock &p : pins) {
        pinned.add(p.id(), true);
      }
      for (HistoryBlock &p : n->pins) {
        if (pinned.add(p.id(), true)) {
          pins.append(std::move(p));
        }
      }
    }
    n->pins.clear();
    return true;
  }

  Result<PropValue> readWhole(Context &ctx) const
  {
    Result<ResolvedPath> rp = resolve(ctx, ref);
    if (!rp.ok()) {
      return rp.status();
    }
    return getStoredValue(ctx, *rp);
  }
  static RefCell *cellOf(Context &ctx, const ResolvedPath &rp)
  {
    const bool has = rp.kind == ResolvedPath::Kind::Member &&
                     rp.member->kind() == MemberKind::Pointer &&
                     rp.member->pointer().cell && ctx.library();
    return has ? rp.member->pointer().cell(rp.ptr, ctx) : nullptr;
  }
  static ValueAccessor::Stored stored(Context &ctx, const ResolvedPath &rp)
  {
    const bool has =
        rp.member && rp.member->kind() == MemberKind::Value && rp.member->value().save;
    return has ? rp.member->value().save(rp.ptr, ctx) : ValueAccessor::Stored();
  }
  Status writeStatus(Context &ctx,
                     const PropValue &v,
                     const BlockId &target,
                     const ValueAccessor::RestoreFn &restore) const
  {
    CDCC_TRY(sameLibrary(ctx));
    Result<ResolvedPath> rp = resolve(ctx, ref);
    if (!rp.ok()) {
      return rp.status();
    }
    if (restore) {
      CDCC_TRY(restore(rp->ptr, ctx));
      written(ctx, *rp);
      return Status();
    }
    RefCell *cell = hasCell && !target.isNull() ? cellOf(ctx, *rp) : nullptr;
    if (!cell || isLiveTarget(*ctx.library(), v, target)) {
      /* What was read is put back: a link to a block that isn't Live too. */
      return setStoredValue(ctx, *rp, v);
    }
    /* A link to a block that isn't Live, or wasn't when it was read: the cell itself. */
    Library &in = *ctx.library();
    const OwnerKey &owner = rp->canonical.owner;
    const BlockHandle h =
        owner.kind == OwnerKey::Kind::Block ? in.find(owner.block) : BlockHandle();
    CDCC_TRY(in.writeRef(h, *cell, target));
    written(ctx, *rp);
    return Status();
  }
  /* What setValue does after a write. */
  static void written(Context &ctx, const ResolvedPath &rp)
  {
    ctx.runtime().ext<ChangeBus>().notify(
        rp.canonical.owner, rp.member->name(), rp.member->postedAspects());
    if (rp.member->updateFn()) {
      rp.member->updateFn()(rp.ptr, ctx);
    }
  }
  static bool isLiveTarget(const Library &l, const PropValue &v, const BlockId &target)
  {
    const StableRef *r = v.tryPointer();
    const Datablock *b = l.get(l.find(target));
    return r && r->owner.kind == OwnerKey::Kind::Block && b &&
           b->state() == BlockState::Live;
  }

  static lbt::Struct<SetProperty> *defineBindings()
  {
    auto *st =
        new lbt::Struct<SetProperty>("coredcc::SetPropertyCommand", sizeof(SetProperty));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, checkUndo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, checkRedo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    BIND_STRUCT_METHOD(st, foldKey, MARGS());
    BIND_STRUCT_METHOD(st, foldFrom, MARGS("next"));
    return st;
  }
};

constexpr const char *kImpl = "core.property.set#impl";

/* The last gesture's id. */
struct Gestures {
  static constexpr const char *kExtName = "coredcc.Gestures";
  explicit Gestures(Runtime *)
  {
  }
  uint64_t last = 0;
};

Result<const CommandDef *> setPropertyDef(Runtime &rt)
{
  if (const CommandDef *d = rt.ext<CommandRegistry>().find(kSetPropertyCommand)) {
    if (d->implType() != TypeId::of(kImpl)) {
      return Status::error(StatusCode::AlreadyExists,
                           "core.property.set is registered with another implementation");
    }
    return d;
  }
  CommandDef def(kSetPropertyCommand);
  def.uiName("Set Property").flags(CommandFlags::Private | CommandFlags::RerunSafe);
  CoreKitScope scope(rt); /* registered on the first edit, in whatever scope that is */
  return addNativeCommand<SetProperty>(rt, std::move(def));
}

/* The undo handler of the path's owner block's type, or null. */
const SetUndoFn *blockTypeHandler(Context &ctx, const ResolvedPath &rp)
{
  const OwnerKey &owner = rp.canonical.owner;
  const Library *lib = ctx.library();
  if (owner.kind != OwnerKey::Kind::Block || !lib) {
    return nullptr;
  }
  const Datablock *b = lib->get(lib->find(owner.block));
  const BlockTypeRegistry::Entry *e =
      b ? ctx.runtime().ext<BlockTypeRegistry>().find(b->type()) : nullptr;
  return e && e->info.setUndo ? &e->info.setUndo : nullptr;
}

/* Whether the path goes through a block's `attachments` (addAttachments): its canonical
 * key starts there, and that member of the block's root struct is the collection whose
 * item struct only addAttachments names. A host root's own `attachments` isn't. */
bool throughAttachments(Context &ctx, const ResolvedPath &rp)
{
  const StableRef &ref = rp.canonical;
  const Library *lib = ctx.library();
  if (ref.owner.kind != OwnerKey::Kind::Block || !lib || ref.key.size() < 3 ||
      ref.key[0].kind != KeySegment::Kind::Member ||
      strcmp(ref.key[0].text.c_str(), kAttachmentsMember) != 0)
  {
    return false;
  }
  const Datablock *b = lib->get(lib->find(ref.owner.block));
  const BlockTypeRegistry::Entry *e =
      b ? ctx.runtime().ext<BlockTypeRegistry>().find(b->type()) : nullptr;
  const ApiMember *m =
      e ? ctx.runtime().ext<ApiRegistry>().findMember(e->info.dataStruct, kAttachmentsMember)
        : nullptr;
  return m && m->kind() == MemberKind::Collection &&
         m->collection().itemStruct == StructId::of(kAttachmentStruct);
}

/* Whether a sub-command of `rec`, at any depth, was run with the gesture. */
bool subHasGesture(const CommandRecord &rec, uint64_t gestureId)
{
  for (int i = 0; i < rec.subCount(); i++) {
    if (rec.sub(i).gesture() == gestureId || subHasGesture(rec.sub(i), gestureId)) {
      return true;
    }
  }
  return false;
}

} // namespace

Status
setValueUndo(Context &ctx, const Path &path, const PropValue &value, uint64_t gestureId)
{
  Result<ResolvedPath> rp = resolveForWrite(ctx, path);
  if (!rp.ok()) {
    return rp.status();
  }
  if (rp->member && rp->member->def().hasAccess(PropAccess::NoUndo)) {
    return setValue(ctx, *rp, value);
  }
  if (rp->member && rp->member->undoHandlerFn()) {
    return rp->member->undoHandlerFn()(ctx, *rp, path, value, gestureId);
  }
  if (throughAttachments(ctx, *rp)) {
    /* Not the block type's data; the attachment may come or go in the same group. */
    return runSetProperty(
        ctx, path, value, gestureId, SetPropertyFlags::MemberMayBeMissing);
  }
  if (const SetUndoFn *handler = blockTypeHandler(ctx, *rp)) {
    return (*handler)(ctx, *rp, path, value, gestureId);
  }
  return runSetProperty(ctx, path, value, gestureId);
}

Status runSetProperty(Context &ctx,
                      const Path &path,
                      const PropValue &value,
                      uint64_t gestureId,
                      SetPropertyFlags flags)
{
  CommandExecutor *ex = ctx.executor();
  if (!ex) {
    return Status::error(StatusCode::FailedPrecondition,
                         "setValueUndo: the Context has no executor");
  }
  Result<const CommandDef *> def = setPropertyDef(ctx.runtime());
  if (!def.ok()) {
    return def.status();
  }
  SetProperty *impl = litestl::alloc::New<SetProperty>("coredcc::SetPropertyCommand");
  impl->path = path;
  impl->input = value;
  impl->gesture = gestureId;
  impl->mayBeMissing = hasFlag(flags, SetPropertyFlags::MemberMayBeMissing);
  Result<Owned<Command>> cmd = own<Command>(ctx.runtime(), kImpl, impl);
  if (!cmd.ok()) {
    return cmd.status();
  }
  Result<PropertyBag> out =
      ex->runUndoable(ctx, **def, std::move(cmd).value(), gestureId, (*def)->newInputs());
  return out.ok() ? Status() : out.status();
}

Result<PropertyBag> runUndoable(Context &ctx,
                                const CommandDef &def,
                                Owned<Command> cmd,
                                uint64_t gestureId,
                                PropertyBag inputs)
{
  CommandExecutor *ex = ctx.executor();
  if (!ex) {
    return Status::error(StatusCode::FailedPrecondition,
                         "runUndoable: the Context has no executor");
  }
  return ex->runUndoable(ctx, def, std::move(cmd), gestureId, std::move(inputs));
}

Status writeInteractive(Context &ctx, std::string_view path, const PropValue &value)
{
  CommandExecutor *ex = ctx.executor();
  if (!ex) {
    return Status::error(StatusCode::FailedPrecondition,
                         "writeInteractive: the Context has no executor");
  }
  return ex->updateInteractive(ctx, [&](Context &c, Command &cmd) {
    if (cmd.hasWriteInteractive()) {
      return cmd.writeInteractive(c, litestl::util::string(std::string(path)), value);
    }
    Result<ResolvedPath> rp = resolveForWrite(c, path);
    if (!rp.ok()) {
      return rp.status();
    }
    if (keepsPointers(*rp)) {
      /* No record owns this write, and what it replaces can hold links nobody read. */
      return Status::error(
          StatusCode::Unsupported,
          ("writeInteractive: '" + std::string(path) +
           "' keeps pointers in a list or struct, and the command has no "
           "writeInteractive slot to record the write")
              .c_str());
    }
    return setValue(c, *rp, value);
  });
}

uint64_t beginGesture(Runtime &rt)
{
  return ++rt.ext<Gestures>().last;
}

bool isGesture(const Runtime &rt, uint64_t gestureId)
{
  const Gestures *g = rt.findExt<Gestures>();
  return g && gestureId > 0 && gestureId <= g->last;
}

Status cancelGesture(Context &ctx, uint64_t gestureId)
{
  if (!isGesture(ctx.runtime(), gestureId)) {
    return Status::error(StatusCode::InvalidArgument,
                         "cancelGesture: not beginGesture's id");
  }
  if (!ctx.executor()) {
    return Status::error(StatusCode::FailedPrecondition,
                         "cancelGesture: the Context has no executor");
  }
  if (const CommandRecord *head = ctx.executor()->revertTarget()) {
    if (head->gesture() != gestureId && subHasGesture(*head, gestureId)) {
      const std::string where = head->isGroup()
                                    ? std::string("a group")
                                    : "'" + std::string(head->def().name().c_str()) + "'";
      return Status::error(
          StatusCode::FailedPrecondition,
          ("cancelGesture: the gesture's records are inside " + where).c_str());
    }
  }
  return ctx.executor()->revertHead(
      ctx, [gestureId](CommandRecord &rec) { return rec.gesture() == gestureId; });
}

Status setValueUndo(Context &ctx,
                    std::string_view path,
                    const PropValue &value,
                    uint64_t gestureId)
{
  Result<PathPtr> p = ctx.runtime().ext<PathCache>().get(path);
  if (!p.ok()) {
    return p.status();
  }
  return setValueUndo(ctx, **p, value, gestureId);
}

} // namespace coredcc
