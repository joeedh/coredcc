/* SnapshotAudit and an object that waits for its transform type: reading it resolves its
 * channels, which changes its payload, so the audit doesn't judge it
 * (docs/plans/2026-12-02-block-snapshot-undo.md §11.5). */
#include "object_state.h"

#include "coredcc/command/block_snapshot.h"
#include "coredcc/command/executor.h"
#include "coredcc/command/snapshot_audit.h"

#include <cstring>
#include <functional>

test_init;

using namespace scene_test;

static std::function<Status(Context &, BlockSnapshot &)> g_body;

struct Edit {
  BlockSnapshot snap;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    CDCC_TRY(g_body(ctx, snap));
    return snap.end(ctx);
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
    auto *st = new lbt::Struct<Edit>("test::AuditedEdit", sizeof(Edit));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};

int main()
{
  {
    IoDoc a, n;
    a.addEveryKind(0);
    Loaded w(n, fileOfA(a, 2.5));
    const CommandDef *edit =
        *addNativeCommand<Edit>(n.rt, CommandDef("test.auditedEdit"));
    CommandExecutor ex(&n.rt, nullptr);
    SnapshotAudit &audit = n.rt.ext<SnapshotAudit>();
    audit.setEnabled(true);
    int warned = 0;
    n.rt.setWarningHandler([&](std::string_view) { warned++; });
    /* The type arrives, of another build, which writes the object differently. It waits
     * until it is read. */
    n.addEveryKind(1);
    const BlockHandle odd = w.byName("odd"), scene = w.byName("Scene");
    test_assert(w.obj("odd").waiting());
    const auto run = [&] {
      w.ctx.setExecutor(nullptr);
      return ex.run(w.ctx, *edit, edit->newInputs()).status();
    };
    g_body = [&](Context &ctx, BlockSnapshot &snap) {
      CDCC_TRY(snap.willChange(ctx, scene));
      ObjectInfo info;
      ChannelBlock ch;
      w.obj("odd").read(info, ch);
      return Status();
    };
    const BlockPayload was = *writePayload(w.lib, odd);
    must(run());
    const BlockPayload now = *writePayload(w.lib, odd);
    test_assert(was.version != now.version || was.bytes.size() != now.bytes.size() ||
                memcmp(was.bytes.data(), now.bytes.data(), size_t(now.bytes.size())) !=
                    0);
    test_assert(!w.obj("odd").waiting() && audit.findings() == 0 && warned == 0);
    /* Resolved, it is judged as any other. */
    g_body = [&](Context &ctx, BlockSnapshot &snap) {
      CDCC_TRY(snap.willChange(ctx, scene));
      w.obj("odd").channels.set(0, 1);
      return Status();
    };
    must(run());
    test_assert(audit.findings() == 1 && warned == 1);
    n.rt.setWarningHandler({});
  }
  return test_end();
}
