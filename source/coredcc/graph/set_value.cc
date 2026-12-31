#include "coredcc/graph/set_value.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/api/resolve.h"
#include "coredcc/api/struct.h"
#include "coredcc/base/kit.h"
#include "coredcc/command/executor.h"
#include "coredcc/command/set_property.h"
#include "coredcc/graph/ops.h"
#include "coredcc/graph/provider.h"
#include "coredcc/lib/library.h"
#include "coredcc/parse/path.h"

#include "litestl/binding/binding.h"

#include <functional>
#include <utility>

namespace coredcc {

namespace lbt = litestl::binding::types;

namespace {

struct SetNodeValue {
  /* What exec writes, and where. Released once written: the record has it. */
  Path path;
  PropValue input;
  uint64_t gesture = 0;
  BlockId graph;
  NodeId node;
  bool param = false;
  std::string name;
  /* What the write posts to change listeners, which undo and redo post again. */
  ChangeAspects aspects = kAllAspects;
  GraphEditRecord record;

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
    Result<GraphEdit> edit = GraphEdit::begin(ctx, graph, record);
    if (!edit.ok()) {
      return edit.status();
    }
    aspects = rp->member->postedAspects();
    CDCC_TRY(
        edit->writeValue(node, param, name, [&]() { return setValue(ctx, *rp, input); }));
    path = Path();
    input = PropValue();
    return Status();
  }
  void undo(Context &ctx)
  {
    record.undo(ctx);
    if (!ctx.runtime().hasStickyError()) { /* how a failure is told */
      written(ctx);
    }
  }
  Status redo(Context &ctx)
  {
    CDCC_TRY(record.redo(ctx));
    written(ctx);
    return Status();
  }
  /* Whether the graph, the node, its type or the member is there isn't asked: a record
   * checks all its steps before any acts, and an earlier one may bring them back. */
  Status checkUndo(Context &ctx) const
  {
    Library *lib = record.block().library();
    const Status s = detail::libraryOf(ctx, lib).status();
    return lib || s.ok() ? s : Status::error(StatusCode::HistoryLost, s.message());
  }
  Status checkRedo(Context &ctx) const
  {
    return checkUndo(ctx);
  }
  uint64_t byteSize() const
  {
    return sizeof(*this) + uint64_t(path.segments.size()) * sizeof(PathSegment) +
           memSizeOf(input) + record.byteSize();
  }
  void discard()
  {
    record.discard();
  }
  uint64_t foldKey() const
  {
    if (gesture == 0) {
      return 0;
    }
    uint64_t k = OwnerKey::ofBlock(graph).computeHash();
    k = (k ^ uint64_t(node.value)) * 0x9E3779B97F4A7C15ull;
    k = (k ^ std::hash<std::string>()(name) ^ uint64_t(param)) * 0x9E3779B97F4A7C15ull;
    k ^= gesture * 0x9E3779B97F4A7C15ull;
    return k == 0 ? 1 : k;
  }
  bool foldFrom(Command next)
  {
    SetNodeValue *n = next.as<SetNodeValue>();
    return n && n->gesture == gesture && record.foldValue(n->record);
  }
  /* What setValue does after a write. */
  void written(Context &ctx) const
  {
    ctx.runtime().ext<ChangeBus>().notify(OwnerKey::ofBlock(graph), name, aspects);
  }

  static lbt::Struct<SetNodeValue> *defineBindings()
  {
    auto *st = new lbt::Struct<SetNodeValue>("coredcc::SetNodeValueCommand",
                                             sizeof(SetNodeValue));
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

constexpr const char *kImpl = "core.graph.node.setValue#impl";

Result<const CommandDef *> commandDef(Runtime &rt)
{
  if (const CommandDef *d = rt.ext<CommandRegistry>().find(kSetGraphNodeValueCommand)) {
    if (d->implType() != TypeId::of(kImpl)) {
      return Status::error(
          StatusCode::AlreadyExists,
          "core.graph.node.setValue is registered with another implementation");
    }
    return d;
  }
  CommandDef def(kSetGraphNodeValueCommand);
  def.uiName("Set Property").flags(CommandFlags::Private | CommandFlags::RerunSafe);
  CoreKitScope scope(rt); /* registered on the first edit, in whatever scope that is */
  return addNativeCommand<SetNodeValue>(rt, std::move(def));
}

} // namespace

Status detail::setNodeValueUndo(Context &ctx,
                                const ResolvedPath &rp,
                                const Path &path,
                                bool param,
                                const std::string &name,
                                const PropValue &value,
                                uint64_t gestureId)
{
  const GraphNode &node = *static_cast<const GraphNode *>(rp.ptr.data);
  const OwnerKey &owner = rp.canonical.owner;
  const Library *lib = ctx.library();
  if (!lib || owner.kind != OwnerKey::Kind::Block ||
      graphDefOf(*lib, lib->find(owner.block)) != &node.def())
  {
    return runSetProperty(
        ctx, path, value, gestureId, SetPropertyFlags::MemberMayBeMissing);
  }
  if (!ctx.executor()) {
    return Status::error(StatusCode::FailedPrecondition,
                         "setValueUndo: the Context has no executor");
  }
  Result<const CommandDef *> def = commandDef(ctx.runtime());
  if (!def.ok()) {
    return def.status();
  }
  SetNodeValue *impl = litestl::alloc::New<SetNodeValue>("coredcc::SetNodeValueCommand");
  impl->path = path;
  impl->input = value;
  impl->gesture = gestureId;
  impl->graph = owner.block;
  impl->node = node.id();
  impl->param = param;
  impl->name = name;
  Result<Owned<Command>> cmd = own<Command>(ctx.runtime(), kImpl, impl);
  if (!cmd.ok()) {
    return cmd.status();
  }
  return runUndoable(ctx, **def, std::move(cmd).value(), gestureId, (*def)->newInputs())
      .status();
}

} // namespace coredcc
