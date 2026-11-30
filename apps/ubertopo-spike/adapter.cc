#include "adapter.h"

#include "coredcc/api/struct.h"
#include "coredcc/base/iface/owned.h"
#include "coredcc/base/iface/registry.h"
#include "coredcc/command/command.h"
#include "coredcc/lib/registry.h"

#include "litestl/binding/binding.h"
#include "litestl/util/alloc.h"

#include <optional>
#include <string>

namespace ubertopo_spike {

namespace lbt = litestl::binding::types;

namespace {

const StructId kComplexStruct = StructId::of(kComplexType);

struct ComplexProvider {
  void *data(const Datablock &b) const
  {
    return b.clientData();
  }
  void forEachRef(const Datablock &, RefVisitor &) const
  {
  }
  void destroy(const Datablock &b)
  {
    litestl::alloc::Delete(static_cast<ComplexData *>(b.clientData()));
  }
  static lbt::Struct<ComplexProvider> *defineBindings()
  {
    auto *st = new lbt::Struct<ComplexProvider>("ubertopo_spike::ComplexProvider",
                                                sizeof(ComplexProvider));
    BIND_STRUCT_METHOD(st, data, MARGS("block"));
    BIND_STRUCT_METHOD(st, forEachRef, MARGS("block", "visitor"));
    BIND_STRUCT_METHOD(st, destroy, MARGS("block"));
    return st;
  }
};

Status failed(const char *command, const char *what, ut::EditCode code)
{
  return Status::error(StatusCode::FailedPrecondition,
                       (std::string(command) + ": " + what + ": " +
                        ut::edit_code_name(code))
                           .c_str());
}

/*
 * The part every command shares: where its transaction landed, and the checks before an
 * undo and after a redo. `label` is empty for a barrier, which UberTopo labels itself.
 */
struct EditCommand {
  BlockId complex;
  bool has = false;      /* the commit pushed a transaction */
  std::string label;     /* its token, or empty for a barrier */
  uint32_t position = 0; /* undo_count() after it */
  uint64_t bytes = 0;

  ComplexData *data(Context &ctx) const
  {
    Library *lib = ctx.library();
    return lib ? complexOf(*lib, lib->find(complex)) : nullptr;
  }
  Status takeComplex(Context &ctx, const char *command)
  {
    const PropValue *v = ctx.inputs()->get("complex");
    const StableRef *r = v ? v->tryPointer() : nullptr;
    complex = r ? r->owner.block : BlockId();
    if (!data(ctx)) {
      return Status::error(StatusCode::InvalidArgument,
                           (std::string(command) + ": no complex").c_str());
    }
    return Status();
  }
  std::string newToken(ComplexData &d)
  {
    return "coredcc:" + std::to_string(++d.tokens);
  }
  /* After a commit: whether it pushed, and where. */
  void landed(ComplexData &d, uint32_t before)
  {
    has = d.j.undo_count() > before;
    position = d.j.undo_count();
    bytes = has ? txnBytes(d.j, position - 1) : 0;
  }
  bool isTop(const ComplexData &d) const
  {
    if (d.j.undo_count() != position || position == 0) {
      return false;
    }
    return label.empty() || d.j.txn(position - 1).label == label;
  }
  void undoTxn(Context &ctx, const char *command)
  {
    ComplexData *d = data(ctx);
    if (!has) {
      return;
    }
    if (!d || !isTop(*d)) {
      ctx.runtime().setStickyError(Status::error(
          StatusCode::FailedPrecondition,
          (std::string(command) + ": the journal's top isn't this command's transaction (" +
           (label.empty() ? "a barrier" : label) + " at " + std::to_string(position) + ")")
              .c_str()));
      return;
    }
    const ut::EditCode c = d->ed.undo();
    if (c != ut::EditCode::Ok) {
      ctx.runtime().setStickyError(failed(command, "undo", c));
    }
  }
  Status redoTxn(Context &ctx, const char *command)
  {
    ComplexData *d = data(ctx);
    if (!has) {
      return Status();
    }
    if (!d) {
      return Status::error(StatusCode::NotFound, (std::string(command) + ": no complex").c_str());
    }
    const ut::EditCode c = d->ed.redo();
    if (c != ut::EditCode::Ok) {
      return failed(command, "redo", c);
    }
    if (!isTop(*d)) {
      d->ed.undo(); /* someone else's */
      return Status::error(
          StatusCode::FailedPrecondition,
          (std::string(command) + ": the redone transaction isn't this command's").c_str());
    }
    return Status();
  }
};

double inputFloat(Context &ctx, const char *name)
{
  const PropValue *v = ctx.inputs()->get(name);
  std::optional<double> d = v ? v->tryFloat() : std::nullopt;
  return d ? *d : 0.0;
}
ubertopo::geom::Point<double> inputPoint(Context &ctx)
{
  return ubertopo::geom::Point<double>(inputFloat(ctx, "x"), inputFloat(ctx, "y"), inputFloat(ctx, "z"));
}

/* ubertopo.vertex.new(complex, x, y, z, id): an isolated vertex. */
struct VertexNew : EditCommand {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    CDCC_TRY(takeComplex(ctx, kVertexNew));
    ComplexData &d = *data(ctx);
    label = newToken(d);
    const uint32_t before = d.j.undo_count();
    ut::EditCode c = d.ed.begin(label);
    if (c != ut::EditCode::Ok) {
      return failed(kVertexNew, "begin", c);
    }
    const PropValue *id = ctx.inputs()->get("id");
    const uint64_t lo = uint64_t(id && id->tryInt() ? *id->tryInt() : 0);
    ut::VertRef v;
    c = d.ed.make_vertex(inputPoint(ctx), ubertopo::ident::PersistentId{lo, 0x5157}, &v);
    if (c != ut::EditCode::Ok) {
      d.ed.rollback();
      return failed(kVertexNew, "make_vertex", c);
    }
    c = d.ed.commit();
    if (c != ut::EditCode::Ok) {
      return failed(kVertexNew, "commit", c);
    }
    landed(d, before);
    ctx.outputs()->set("vertex", PropValue::ofInt(int64_t(v.i))).ignore();
    return Status();
  }
  void undo(Context &ctx)
  {
    undoTxn(ctx, kVertexNew);
  }
  Status redo(Context &ctx)
  {
    return redoTxn(ctx, kVertexNew);
  }
  uint64_t byteSize() const
  {
    return bytes;
  }
  void discard()
  {
  }
  static lbt::Struct<VertexNew> *defineBindings();
};

/*
 * ubertopo.vertex.move(complex, vertex), interactive (UberTopo's plan §3.4): exec opens the
 * outer transaction, each update replaces a savepoint, finishInteractive commits both and
 * checks depth() == 0, and a cancel rolls back to depth 0.
 */
struct VertexMove : EditCommand {
  bool open = false;
  uint32_t before = 0;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    CDCC_TRY(takeComplex(ctx, kVertexMove));
    ComplexData &d = *data(ctx);
    label = newToken(d);
    before = d.j.undo_count();
    const ut::EditCode c = d.ed.begin(label);
    if (c != ut::EditCode::Ok) {
      return failed(kVertexMove, "begin", c);
    }
    open = true;
    return Status();
  }
  /* A live edit: the vertex to (x, y, z), replacing the last one. */
  Status update(Context &ctx, double x, double y, double z)
  {
    ComplexData *d = data(ctx);
    if (!open || !d) {
      return Status::error(StatusCode::FailedPrecondition, "vertex.move: not open");
    }
    if (d->ed.depth() > 1) {
      d->ed.rollback();
    }
    ut::EditCode c = d->ed.begin();
    if (c == ut::EditCode::Ok) {
      const PropValue *v = ctx.inputs()->get("vertex");
      const uint32_t vi = uint32_t(v && v->tryInt() ? *v->tryInt() : 0);
      c = d->ed.set_position(ut::VertRef(vi), ubertopo::geom::Point<double>(x, y, z));
    }
    return c == ut::EditCode::Ok ? Status() : failed(kVertexMove, "set_position", c);
  }
  Status finishInteractive(Context &ctx)
  {
    ComplexData &d = *data(ctx);
    while (d.ed.depth() > 0) {
      const ut::EditCode c = d.ed.commit();
      if (c != ut::EditCode::Ok) {
        return failed(kVertexMove, "commit", c);
      }
    }
    open = false;
    landed(d, before);
    return Status();
  }
  void undo(Context &ctx)
  {
    if (open) { /* a cancel */
      ComplexData *d = data(ctx);
      while (d && d->ed.depth() > 0) {
        d->ed.rollback();
      }
      open = false;
      return;
    }
    undoTxn(ctx, kVertexMove);
  }
  Status redo(Context &ctx)
  {
    return redoTxn(ctx, kVertexMove);
  }
  uint64_t byteSize() const
  {
    return bytes;
  }
  void discard()
  {
  }
  static lbt::Struct<VertexMove> *defineBindings();
};

/* ubertopo.regions.rebuild(complex): a barrier, labelled by UberTopo. */
struct RegionsRebuild : EditCommand {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    CDCC_TRY(takeComplex(ctx, kRegionsRebuild));
    ComplexData &d = *data(ctx);
    const uint32_t before = d.j.undo_count();
    const ut::EditCode c = d.ed.rebuild_regions();
    if (c != ut::EditCode::Ok) {
      return failed(kRegionsRebuild, "rebuild_regions", c);
    }
    landed(d, before);
    label.clear(); /* by position only */
    return Status();
  }
  void undo(Context &ctx)
  {
    undoTxn(ctx, kRegionsRebuild);
  }
  Status redo(Context &ctx)
  {
    return redoTxn(ctx, kRegionsRebuild);
  }
  uint64_t byteSize() const
  {
    return bytes;
  }
  void discard()
  {
  }
  static lbt::Struct<RegionsRebuild> *defineBindings();
};

#define SPIKE_COMMAND_BINDINGS(T, extra)                                                 \
  lbt::Struct<T> *T::defineBindings()                                                    \
  {                                                                                      \
    auto *st = new lbt::Struct<T>("ubertopo_spike::" #T, sizeof(T));                      \
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));                                        \
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));                                          \
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));                                          \
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));                                          \
    BIND_STRUCT_METHOD(st, byteSize, MARGS());                                           \
    BIND_STRUCT_METHOD(st, discard, MARGS());                                            \
    extra;                                                                               \
    return st;                                                                           \
  }
SPIKE_COMMAND_BINDINGS(VertexNew, (void)0)
SPIKE_COMMAND_BINDINGS(VertexMove,
                       BIND_STRUCT_METHOD(st, finishInteractive, MARGS("ctx")))
SPIKE_COMMAND_BINDINGS(RegionsRebuild, (void)0)

PropertyDef complexInput()
{
  return PropertyDef::pointerProp("complex", kComplexStruct);
}

} // namespace

uint64_t txnBytes(const ut::Journal<double> &j, uint32_t i)
{
  const ut::Txn<double> &t = j.txn(i);
  uint64_t n = sizeof(t) + t.label.size();
  n += uint64_t(t.log.rows.size()) * sizeof(ut::RowCapture);
  n += uint64_t(t.log.bytes.size());
  n += uint64_t(t.log.alloc.size()) * sizeof(ut::AllocEvent);
  n += uint64_t(t.ops.size()) * sizeof(t.ops[0]);
  n += uint64_t(t.lineage.size()) * sizeof(ubertopo::topo::Lineage);
  if (t.snapshot) {
    n += sizeof(ut::Complex<double>) + uint64_t(t.snapshot->verts.live_count()) * 64;
  }
  return n;
}

ComplexData *complexOf(Library &lib, BlockHandle h)
{
  const Datablock *b = lib.get(h);
  return b && b->type() == TypeId::of(kComplexType) &&
                 b->state() == BlockState::Live
             ? static_cast<ComplexData *>(b->clientData())
             : nullptr;
}

Result<BlockHandle> newComplex(Library &lib, std::string_view name)
{
  auto *d = litestl::alloc::New<ComplexData>("ubertopo_spike::ComplexData");
  Result<BlockHandle> h = lib.create(TypeId::of(kComplexType), name, d);
  if (!h.ok()) {
    litestl::alloc::Delete(d);
    return h;
  }
  lib.setFlag(*h, BlockFlags::Root, true);
  return h;
}

Status registerUberTopo(Runtime &rt)
{
  CDCC_TRY(rt.ext<ClientRegistry>().add("ubertopo").status());
  const char *impl = "ubertopo.Complex#provider";
  CDCC_TRY((registerImpl<BlockProvider, ComplexProvider>(rt, impl)));
  Result<Owned<BlockProvider>> p = own<BlockProvider>(
      rt, impl, litestl::alloc::New<ComplexProvider>("ubertopo_spike::ComplexProvider"));
  CDCC_TRY(p.status());
  CDCC_TRY(rt.ext<ApiRegistry>().add(ApiStruct(kComplexType)).status());
  BlockTypeInfo info;
  info.name = kComplexType;
  info.client = ClientId::of("ubertopo");
  info.dataStruct = kComplexStruct;
  info.storage = BlockStorage::Transient;
  CDCC_TRY(rt.ext<BlockTypeRegistry>().add(info, std::move(p).value()).status());

  CommandDef add(kVertexNew);
  add.input(complexInput())
      .input(PropertyDef::floatProp("x"))
      .input(PropertyDef::floatProp("y"))
      .input(PropertyDef::floatProp("z"))
      .input(PropertyDef::intProp("id"))
      .output(PropertyDef::intProp("vertex"));
  CDCC_TRY(addNativeCommand<VertexNew>(rt, std::move(add)).status());
  CommandDef move(kVertexMove);
  move.flags(CommandFlags::Interactive)
      .input(complexInput())
      .input(PropertyDef::intProp("vertex"));
  CDCC_TRY(addNativeCommand<VertexMove>(rt, std::move(move)).status());
  CommandDef rebuild(kRegionsRebuild);
  rebuild.input(complexInput());
  return addNativeCommand<RegionsRebuild>(rt, std::move(rebuild)).status();
}

Status updateMove(CommandExecutor &ex, Context &ctx, double x, double y, double z)
{
  return ex.updateInteractive(ctx, [&](Context &c, Command &cmd) {
    VertexMove *m = cmd.as<VertexMove>();
    return m ? m->update(c, x, y, z)
             : Status::error(StatusCode::FailedPrecondition, "not a vertex.move");
  });
}

} // namespace ubertopo_spike
