/* Payloads with a schema in undo (plan A5, stage F1): a block snapshot keeps the schema
 * of each part, sees a change of schema when the bytes are equal, and restores it; an
 * opaque attachment that a detach keeps keeps its schema. */
#include "command_fixture.h"

#include "../lib/schema_fixture.h"

#include "coredcc/command/attachment_commands.h"
#include "coredcc/command/block_snapshot.h"
#include "coredcc/lib/block_io.h"

test_init;

namespace {

using schema_test::Rec;
using schema_test::RecTag;
using schema_test::schemaOf;

/* What test.reschema does to `block`: its schema and its tag's become these, and its
 * value grows by `add`. */
struct Script {
  BlockHandle block;
  SchemaPtr schema;
  SchemaPtr tagSchema;
  int64_t add = 0;
};
Script g_script;

struct Reschema {
  BlockSnapshot snap;
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    Library &lib = *ctx.library();
    CDCC_TRY(snap.willChange(ctx, g_script.block));
    Rec &r = *static_cast<Rec *>(lib.get(g_script.block)->clientData());
    r.schema = g_script.schema;
    r.value += g_script.add;
    if (auto *t = static_cast<RecTag *>(lib.attachment(g_script.block, schema_test::kRecTag)))
    {
      t->schema = g_script.tagSchema;
    }
    Status s = snap.end(ctx);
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
  static lbt::Struct<Reschema> *defineBindings()
  {
    auto *st = new lbt::Struct<Reschema>("test::Reschema", sizeof(Reschema));
    BIND_COMMAND_CORE(st);
    BIND_STRUCT_METHOD(st, redo, MARGS("ctx"));
    return st;
  }
};

struct S {
  Setup s;
  const CommandDef *reschema = nullptr;
  BlockHandle block;
  SchemaPtr a = schemaOf("A"), b = schemaOf("B");

  S()
  {
    Runtime &rt = s.w.rt;
    schema_test::registerRec(rt);
    schema_test::registerRecTag(rt);
    reschema = *addNativeCommand<Reschema>(rt, CommandDef("test.reschema"));
    Rec *r = litestl::alloc::New<Rec>("Rec");
    r->value = 7;
    r->schema = a;
    Result<BlockHandle> h = s.w.lib.create(schema_test::kRec, "rec", r);
    test_assert(h.ok());
    block = *h;
    RecTag *t = litestl::alloc::New<RecTag>("RecTag");
    t->schema = a;
    test_assert(s.w.lib.attach(block, schema_test::kRecTag, t).ok());
    g_script = Script();
    g_script.block = block;
  }
  Rec &rec()
  {
    return *static_cast<Rec *>(s.w.lib.get(block)->clientData());
  }
  RecTag &tag()
  {
    return *static_cast<RecTag *>(s.w.lib.attachment(block, schema_test::kRecTag));
  }
  Status run()
  {
    return s.ex.run(s.ctx, *reschema, reschema->newInputs()).status();
  }
};

} // namespace

/* Only a schema changes, the bytes stay: undo and redo still put it back. */
static void test_snapshot_schema()
{
  S t;
  g_script.schema = t.b;
  g_script.tagSchema = t.a;
  test_assert(t.run().ok() && t.rec().schema == t.b);
  test_assert(t.s.ex.undo(t.s.ctx).ok() && t.rec().schema == t.a && t.rec().value == 7);
  test_assert(t.s.ex.redo(t.s.ctx).ok() && t.rec().schema == t.b);
  /* The attachment's alone. */
  g_script.schema = t.b;
  g_script.tagSchema = nullptr;
  test_assert(t.run().ok() && !t.tag().schema);
  test_assert(t.s.ex.undo(t.s.ctx).ok() && t.tag().schema == t.a);
  test_assert(t.s.ex.redo(t.s.ctx).ok() && !t.tag().schema);
  /* To no schema, and back. */
  g_script.schema = nullptr;
  test_assert(t.run().ok() && !t.rec().schema);
  test_assert(t.s.ex.undo(t.s.ctx).ok() && t.rec().schema == t.b);
  /* Another object with the same bytes: undo puts back the object the block had. */
  g_script.schema = schemaOf("B");
  g_script.add = 1;
  test_assert(t.run().ok() && t.rec().value == 8);
  test_assert(t.s.ex.undo(t.s.ctx).ok() && t.rec().value == 7 && t.rec().schema == t.b);
  test_assert(t.s.w.lib.validate().ok() && !t.s.w.rt.hasStickyError());
}

/* A detach keeps an opaque attachment whole, its schema with it. */
static void test_detach_opaque()
{
  S t;
  Library &lib = t.s.w.lib;
  const BlockHandle h = t.s.w.scene.objects[0];
  OpaqueAttachment o;
  o.typeName = "x.Lost";
  o.payload.version = 4;
  o.payload.bytes.append(uint8_t(9));
  o.payload.schema = t.a;
  test_assert(lib.attachOpaque(h, std::move(o)).ok());
  const auto schemaNow = [&]() {
    SchemaPtr found;
    bool any = false;
    lib.forEachOpaqueAttachment(h, [&](const OpaqueAttachment &x) {
      found = x.payload.schema;
      any = true;
    });
    return any ? found : SchemaPtr(schemaOf("none"));
  };
  StableRef r;
  r.owner = OwnerKey::ofBlock(t.s.w.objectId(0));
  PropertyBag in = t.s.w.rt.ext<CommandRegistry>().find(kDetachBlockCommand)->newInputs();
  test_assert(in.set("block", PropValue::ofPointer(r)).ok());
  test_assert(in.set("type", PropValue::ofString("x.Lost")).ok());
  test_assert(t.s.ex.run(t.s.ctx, kDetachBlockCommand, std::move(in)).ok());
  test_assert(!lib.hasAttachment(h, TypeId::of("x.Lost")));
  test_assert(t.s.ex.undo(t.s.ctx).ok() && schemaNow() == t.a);
  test_assert(t.s.ex.redo(t.s.ctx).ok() && !lib.hasAttachment(h, TypeId::of("x.Lost")));
  test_assert(t.s.ex.undo(t.s.ctx).ok() && schemaNow() == t.a);
  test_assert(lib.validate().ok() && !t.s.w.rt.hasStickyError());
}

int main()
{
  test_snapshot_schema();
  test_detach_opaque();
  return test_end();
}
