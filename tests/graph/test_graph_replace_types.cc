/* Replacing and removing node types of compiled kinds: what the nodes keep, files without
 * the type, what is refused, and what watchers and resolvers see. */
#include "replace_types_fixture.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/api/static_resolve.h"
#include "coredcc/base/kit.h"
#include "coredcc/graph/instance.h"

using namespace fixture;

test_init;

namespace {

/* Values for all of the first version's members, and links to and from the node. */
void fill(MatDoc &d, BlockHandle image, BlockHandle hint)
{
  GraphDef &def = *d.g.def;
  test_assert(def.setLiteral(d.n, "a", num(4)).ok());
  test_assert(def.setLiteral(d.n, "old", num(6)).ok());
  test_assert(def.setParam(d.n, "mode", str("CROSS")).ok());
  test_assert(def.setParam(d.n, "count", PropValue::ofInt(7)).ok());
  test_assert(
      def.setParam(d.n, "stops", stopsOf({stopOf(0, "NEGATE"), stopOf(1, "KEEP")})).ok());
  test_assert(def.setParam(d.n, "image", pointerTo(idOf(d.lib, image), kImage)).ok());
  test_assert(def.setParam(d.n, "hint", pointerTo(idOf(d.lib, hint), kImage)).ok());
  connect(def, d.n, "value", d.sum, "a");
  connect(def, d.n, "gone", d.sum, "b");
}

void testReplace()
{
  MatDoc d;
  d.makeNodes();
  const BlockHandle image = newImage(d.lib, "image", false),
                    hint = newImage(d.lib, "hint");
  fill(d, image, hint);
  GraphDef &def = *d.g.def;
  const NodeType *v1 = d.types().find(kMat);
  const int count = d.types().size();
  const uint64_t stamp = d.types().stamp();
  const std::string before = d.text();
  const FileBytes file = d.save();
  test_assert(def.diagnostics().size() == 0);

  d.replaceBrick(brickV2());
  const NodeType *v2 = d.types().find(kMat);
  test_assert(v2 != v1 && v2->version == 2 && d.types().size() == count);
  test_assert(d.types().stamp() > stamp && v2->stamp == d.types().stamp());
  test_assert(v1->params.size() == 6); /* the old one is still there to read */
  test_assert(d.node().type() == v2 && d.rt.validateAll().ok());

  /* Enums by their keys, also in a list; an input by its name, not its place. */
  test_assert(def.paramValue(d.node(), "mode") == PropValue::ofEnum(1));
  test_assert(d.is(d.path("params.mode"), PropValue::ofEnum(1)));
  test_assert(d.is(d.path("params.stops[0].op"), PropValue::ofEnum(1)));
  test_assert(d.is(d.path("params.stops[1].op"), PropValue::ofEnum(4)));
  test_assert(d.is(d.path("params.extra"), num(3)));
  test_assert(d.is(d.path("inputs.a"), num(4)) && d.is(d.path("inputs.b"), num(5)));
  /* What went has no path, and stays in the node. */
  test_assert(!d.get(d.path("params.count")).ok() && !d.get(d.path("inputs.old")).ok());
  test_assert(d.stored(true, "count") == PropValue::ofInt(7));
  test_assert(d.stored(false, "old") == num(6));
  test_assert(d.node().blockTarget("image") == idOf(d.lib, image));
  test_assert(d.node().blockTarget("hint") == idOf(d.lib, hint));
  test_assert(d.lib.collect().ok() && d.lib.get(image)); /* the reference keeps it */
  test_assert(def.linkCount() == 2 && def.diagnostics().size() == 1);

  /* The first version again: all is as it was. */
  d.replaceBrick(brickV1());
  test_assert(d.text() == before && def.diagnostics().size() == 0);
  test_assert(sameBytes(d.save(), file));
  test_assert(d.is(d.path("params.count"), PropValue::ofInt(7)));
}

void testRemove()
{
  MatDoc d;
  d.makeNodes();
  const BlockHandle image = newImage(d.lib, "image", false),
                    hint = newImage(d.lib, "hint");
  fill(d, image, hint);
  GraphDef &def = *d.g.def;
  const std::string before = d.text();
  const FileBytes file = d.save();
  const int count = d.types().size();
  const uint64_t stamp = d.types().stamp();

  d.removeBrick();
  test_assert(d.types().size() == count - 1 && d.types().stamp() > stamp);
  for (int i = 0; i < d.types().size(); i++) {
    test_assert(strcmp(d.types().at(i).name.c_str(), kMat) != 0);
  }
  test_assert(!d.node().type() && d.rt.validateAll().ok());
  test_assert(def.sockets(d.node(), SocketSide::Input).size() == 2 &&
              def.sockets(d.node(), SocketSide::Output).size() == 2);
  test_assert(!d.get(d.path("params.count")).ok() && d.get(d.path("label")).ok());
  test_assert(d.text() == before && def.linkCount() == 2);
  test_assert(d.node().blockTarget("hint") == idOf(d.lib, hint));
  test_assert(d.lib.collect().ok() && d.lib.get(image));
  test_assert(hasCode(def.addNode(kMat), StatusCode::NotFound));
  /* The same file as with the type. */
  test_assert(sameBytes(d.save(), file));
  /* Gone types are gone for replace and remove too. */
  test_assert(hasCode(d.types().replace(brickV1()), StatusCode::NotFound));
  test_assert(hasCode(d.types().remove(kMat), StatusCode::NotFound));

  /* The weak reference doesn't keep its block. */
  d.lib.setFlag(hint, BlockFlags::Root, false);
  test_assert(d.lib.collect().ok() && !d.lib.find(d.node().blockTarget("hint")));
  test_assert(d.node().blockTarget("image") == idOf(d.lib, image));

  /* Another version, under the name again. */
  test_assert(d.types().add(brickV2()).ok());
  test_assert(d.is(d.path("params.mode"), PropValue::ofEnum(1)));
  test_assert(d.stored(true, "count") == PropValue::ofInt(7));
}

/* Saved, opened and saved again without the type, which then comes. */
void testFiles()
{
  MatDoc a;
  a.makeNodes();
  const BlockHandle image = newImage(a.lib, "image", false),
                    hint = newImage(a.lib, "hint");
  fill(a, image, hint);
  const std::string filled = a.text();
  a.removeBrick();
  const FileBytes first = a.save();
  MatDoc b(false);
  b.load(first, a.n, a.sum);
  test_assert(!b.node().type() && b.g.def->linkCount() == 2);
  /* Both references, the weak one too, to the blocks of this file. */
  const auto named = [](MatDoc &d, const char *param, const char *want) {
    const Datablock *t = d.lib.get(d.lib.find(d.node().blockTarget(param)));
    return t && strcmp(t->name().c_str(), want) == 0;
  };
  test_assert(named(b, "image", "image") && named(b, "hint", "hint"));
  const FileBytes second = b.save();
  test_assert(sameBytes(first, second));
  MatDoc c(false);
  c.load(second, a.n, a.sum);
  test_assert(c.types().add(brickV2()).ok() && c.rt.validateAll().ok());
  test_assert(c.is(c.path("params.mode"), PropValue::ofEnum(1)));
  test_assert(c.is(c.path("params.stops[0].op"), PropValue::ofEnum(1)));
  test_assert(c.stored(true, "count") == PropValue::ofInt(7));
  test_assert(c.stored(false, "old") == num(6) && c.is(c.path("inputs.a"), num(4)));
  test_assert(named(c, "image", "image") && named(c, "hint", "hint"));
  /* And the first version, as if it had been there all the time. */
  c.replaceBrick(brickV1());
  test_assert(c.is(c.path("params.count"), PropValue::ofInt(7)));
  test_assert(sameBytes(c.save(), first) && c.g.def->diagnostics().size() == 0);
  test_assert(a.types().add(brickV1()).ok() && a.text() == filled);
}

/* ---- what is refused ---- */

NodeTypeRegistry *g_types = nullptr;
Status g_replaced, g_removed;

Status meddlingKernel(NodeExecContext &ctx)
{
  g_replaced = g_types->replace(brickV2()).status();
  g_removed = g_types->remove(kMat);
  return ctx.setOutput(0, GraphValue::ofFloat(1));
}

/* Tries to replace the type from its exec. */
struct Meddler {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &)
  {
    g_replaced = g_types->replace(brickV2()).status();
    g_removed = g_types->remove(kMat);
    return Status();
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
  static lbt::Struct<Meddler> *defineBindings()
  {
    auto *st = new lbt::Struct<Meddler>("test::Meddler", sizeof(Meddler));
    BIND_STRUCT_METHOD(st, canRun, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, exec, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, undo, MARGS("ctx"));
    BIND_STRUCT_METHOD(st, byteSize, MARGS());
    BIND_STRUCT_METHOD(st, discard, MARGS());
    return st;
  }
};

void testRefused()
{
  MatDoc d;
  d.makeNodes();
  NodeTypeRegistry &types = d.types();
  g_types = &types;
  test_assert(d.g.def->setParam(d.n, "mode", str("CROSS")).ok());
  test_assert(d.rt.ext<GraphKindRegistry>().add("test.other").ok());
  NodeTypeDef meddle("t.meddle");
  meddle.output("value", "float");
  addType<meddlingKernel>(d.rt, meddle, "t.meddle");
  test_assert(addNativeCommand<Meddler>(d.rt, CommandDef("test.meddle")).ok());
  const NodeType *v1 = types.find(kMat);
  const uint64_t stamp = types.stamp();
  const PropValue mode = d.node().params()[0].value;
  const std::string before = d.text();

  /* A type of the evaluated kind, and names and defs that are wrong. */
  test_assert(hasCode(types.remove("t.meddle"), StatusCode::FailedPrecondition));
  const auto refuses = [&](NodeTypeDef def, StatusCode code) {
    const Status asked = types.checkReplaceType(def);
    return hasCode(asked, code) && hasCode(types.replace(std::move(def)), code);
  };
  NodeTypeDef evaluated("t.meddle"), otherKind = brickV2(), socket = brickV2(),
                                     twice = brickV2(), runs = brickV2();
  evaluated.output("value", "float");
  test_assert(refuses(std::move(evaluated), StatusCode::FailedPrecondition));
  test_assert(hasCode(types.remove("mat.none"), StatusCode::NotFound));
  otherKind.kind("test.other");
  test_assert(refuses(std::move(otherKind), StatusCode::FailedPrecondition));
  socket.output("x", "no.such");
  test_assert(refuses(std::move(socket), StatusCode::NotFound));
  twice.param(PropertyDef::floatProp("extra"));
  test_assert(refuses(std::move(twice), StatusCode::InvalidArgument));
  Result<Owned<GraphKernel>> kernel =
      makeKernel<FnKernel<meddlingKernel>>(d.rt, "mat.brick#kernel");
  test_assert(kernel.ok());
  runs.kernel(std::move(kernel).value());
  test_assert(refuses(std::move(runs), StatusCode::InvalidArgument));

  /* While a graph evaluates, a command runs, or an undo group is open. */
  const Graph eval = makeGraph(d.lib, "eval");
  const NodeId m = add(*eval.def, "t.meddle");
  GraphInstance inst(&d.rt, &d.lib, eval.id);
  test_assert(inst.evaluate(SocketPath::of(m, "value")).ok());
  test_assert(hasCode(g_replaced, StatusCode::Busy) &&
              hasCode(g_removed, StatusCode::Busy));
  g_replaced = g_removed = Status();
  test_assert(d.run("test.meddle", {}).ok());
  test_assert(hasCode(g_replaced, StatusCode::Busy) &&
              hasCode(g_removed, StatusCode::Busy));
  {
    UndoGroup group(d.ctx, "group");
    test_assert(group.status().ok());
    test_assert(hasCode(types.replace(brickV2()), StatusCode::Busy));
    test_assert(hasCode(types.checkRemove(kMat), StatusCode::Busy));
    test_assert(group.end().ok());
  }

  /* None of them changed a thing, nor did the calls that only ask. */
  test_assert(types.checkReplaceType(brickV2()).ok() && types.checkRemove(kMat).ok());
  test_assert(types.find(kMat) == v1 && types.stamp() == stamp);
  test_assert(d.node().type() == v1 && d.node().params()[0].value == mode);
  test_assert(d.text() == before);
  d.replaceBrick(brickV2());
  g_types = nullptr;
  g_replaced = g_removed = Status(); /* test_end looks for leaks */
}

/* A type belongs to its kit until it is removed. */
void testOwner()
{
  MatDoc d(false);
  const auto kit = [&](const char *name) {
    KitDef def(name);
    def.registerFn([](Runtime &) { return Status(); });
    Result<const Kit *> k = d.rt.kits().add(std::move(def));
    test_assert(k.ok());
    return *k;
  };
  const Kit *one = kit("test.one"), *two = kit("test.two");
  NodeTypeRegistry &types = d.types();
  {
    KitScope scope(d.rt, one);
    test_assert(types.add(brickV1()).ok());
  }
  test_assert(hasCode(types.replace(brickV2()), StatusCode::FailedPrecondition));
  test_assert(hasCode(types.remove(kMat), StatusCode::FailedPrecondition));
  {
    KitScope scope(d.rt, two);
    test_assert(hasCode(types.replace(brickV2()), StatusCode::FailedPrecondition));
    test_assert(hasCode(types.remove(kMat), StatusCode::FailedPrecondition));
  }
  const KitRegistry &kits = d.rt.kits();
  {
    KitScope scope(d.rt, one);
    d.replaceBrick(brickV2());
    test_assert(kits.ownerOf<NodeTypeRegistry>(kMat) == one);
    d.removeBrick();
  }
  test_assert(!kits.ownerOf<NodeTypeRegistry>(kMat));
  {
    KitScope scope(d.rt, two);
    test_assert(types.add(brickV1()).ok());
  }
  test_assert(kits.ownerOf<NodeTypeRegistry>(kMat) == two);
}

/* What was made from the types is made again. */
void testSeen()
{
  MatDoc d;
  d.makeNodes();
  test_assert(d.g.def->setParam(d.n, "mode", str("CROSS")).ok());
  ChangeBus &bus = d.rt.ext<ChangeBus>();
  int modes = 0, counts = 0;
  Status last;
  Result<ScopedConnection> mode = bus.watch(
      d.ctx, d.path("params.mode"), [&](const PropValue &, const Status &) { modes++; });
  Result<ScopedConnection> count =
      bus.watch(d.ctx, d.path("params.count"), [&](const PropValue &, const Status &s) {
        counts++;
        last = s;
      });
  test_assert(mode.ok() && count.ok());
  StaticResolver paths(d.rt);
  const StructId doc = StructId::of("Doc");
  const std::string member = "graphs[\"g\"].nodes[#1].params.count";
  test_assert(paths.resolve(doc, member).ok());
  bus.flush();

  d.replaceBrick(brickV2());
  bus.flush();
  test_assert(modes == 1 && counts == 1 && !last.ok());
  test_assert(!paths.resolve(doc, member).ok());
  test_assert(paths.resolve(doc, "graphs[\"g\"].nodes[#1].params.extra").ok());
  d.removeBrick();
  test_assert(!paths.resolve(doc, "graphs[\"g\"].nodes[#1].params.extra").ok());
  test_assert(d.types().add(brickV1()).ok());
  test_assert(paths.resolve(doc, member).ok());
  bus.flush();
  test_assert(counts == 2 && last.ok());
  test_assert(d.rt.ext<ApiRegistry>().validate().ok());
}

} // namespace

int main()
{
  testReplace();
  testRemove();
  testFiles();
  testRefused();
  testOwner();
  testSeen();
  return test_end();
}
