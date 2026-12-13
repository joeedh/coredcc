/* Kinds of graph through commands and datapaths: `core.graph.new` with a `kind`, its undo
 * and redo, what it remembers, and the read-only `kind` member of a graph. */
#include "edit_fixture.h"

#include "coredcc/command/last_used.h"
#include "coredcc/graph/kind.h"

using namespace fixture;

test_init;

namespace {

constexpr const char *kShader = "test.shader";

PropValue str(const char *s)
{
  return PropValue::ofString(s);
}

bool failsWith(const Status &s, StatusCode code, const char *part = nullptr)
{
  const bool ok = s.code() == code && (!part || strstr(s.message(), part));
  if (!ok) {
    printf("expected %d%s%s, got %s\n",
           int(code),
           part ? " with " : "",
           part ? part : "",
           s.toString().c_str());
  }
  return ok;
}
template <class T>
bool failsWith(const Result<T> &r, StatusCode code, const char *part = nullptr)
{
  return failsWith(r.status(), code, part);
}

/* `shader.mix`, a compiled type with an output. */
void addKind(Runtime &rt)
{
  test_assert(rt.ext<GraphKindRegistry>().add(kShader).ok());
  NodeTypeDef mix("shader.mix");
  mix.kind(kShader).input(PropertyDef::floatProp("a")).output("value", "float");
  test_assert(rt.ext<NodeTypeRegistry>().add(std::move(mix)).ok());
}

/* The live graph block called `name`, or null. */
GraphDef *graphNamed(Doc &d, const char *name)
{
  GraphDef *found = nullptr;
  d.lib.forEach([&](BlockHandle h, const Datablock &b) {
    if (b.state() == BlockState::Live && strcmp(b.name().c_str(), name) == 0) {
      found = graphDefOf(d.lib, h);
    }
  });
  return found;
}

int liveGraphs(Doc &d)
{
  int n = 0;
  d.lib.forEach([&](BlockHandle h, const Datablock &b) {
    n += b.state() == BlockState::Live && graphDefOf(d.lib, h) ? 1 : 0;
  });
  return n;
}

void testNewWithKind()
{
  Doc d;
  addKind(d.rt);
  Result<PropertyBag> made =
      d.run(kNewGraphCommand, {{"name", str("sh")}, {"kind", str(kShader)}});
  test_assert(made.ok());
  GraphDef *sh = graphNamed(d, "sh");
  test_assert(sh && strcmp(sh->kind().c_str(), kShader) == 0);
  test_assert(d.run(kAddGraphNodeCommand,
                    {{"graph", *made->get("graph")}, {"type", str("shader.mix")}})
                  .ok());
  test_assert(sh->nodeCount() == 1);

  /* Undo and redo keep the def, and with it the kind. */
  test_assert(d.undo().ok() && d.undo().ok() && !graphNamed(d, "sh"));
  test_assert(d.redo().ok() && graphNamed(d, "sh") == sh);
  test_assert(strcmp(sh->kind().c_str(), kShader) == 0);
  test_assert(d.is("graphs[\"sh\"].kind", str(kShader)));
  test_assert(d.redo().ok() && sh->nodeCount() == 1);

  /* Absent or empty: the evaluated kind. */
  test_assert(d.run(kNewGraphCommand, {{"name", str("ev")}}).ok());
  test_assert(d.run(kNewGraphCommand, {{"name", str("empty")}, {"kind", str("")}}).ok());
  test_assert(graphNamed(d, "ev")->kind().size() == 0);
  test_assert(graphNamed(d, "empty")->kind().size() == 0);
}

/* A kind that isn't registered: NotFound with suggestions, and nothing made or recorded. */
void testUnknownKind()
{
  Doc d;
  addKind(d.rt);
  const int steps = d.history.size(), graphs = liveGraphs(d);
  const uint64_t epoch = d.lib.epoch();
  Result<PropertyBag> typo =
      d.run(kNewGraphCommand, {{"name", str("t")}, {"kind", str("test.shadr")}});
  test_assert(failsWith(typo, StatusCode::NotFound, "test.shadr"));
  test_assert(typo.status().suggestions().size() > 0);
  test_assert(failsWith(d.run(kNewGraphCommand, {{"kind", str("Not a kind")}}),
                      StatusCode::NotFound));
  test_assert(d.history.size() == steps && liveGraphs(d) == graphs);
  test_assert(d.lib.epoch() == epoch);
  d.lib.forEach([&](BlockHandle, const Datablock &b) {
    test_assert(strcmp(b.name().c_str(), "t") != 0);
  });
}

/* A run with a kind doesn't make the next run without one compiled. */
void testNotRemembered()
{
  Doc d;
  addKind(d.rt);
  test_assert(invoke(d.ctx, "core.graph.new(name='a' kind='test.shader')").ok());
  test_assert(strcmp(graphNamed(d, "a")->kind().c_str(), kShader) == 0);
  const CommandDef *def = d.rt.ext<CommandRegistry>().find(kNewGraphCommand);
  const LastUsedStore &store = d.rt.ext<LastUsedStore>();
  test_assert(store.get(*def, "kind") == nullptr);
  test_assert(store.get(*def, "name") && *store.get(*def, "name") == str("a"));
  test_assert(invoke(d.ctx, "core.graph.new(name='b')").ok());
  test_assert(graphNamed(d, "b")->kind().size() == 0);
}

/* `kind` in datapaths: read on either kind, and never written. */
void testMember()
{
  Doc d;
  addKind(d.rt);
  const Graph ev = makeGraph(d.lib, "ev");
  Result<BlockHandle> h = newGraph(d.lib, "sh", kShader);
  test_assert(h.ok());
  test_assert(d.is("graphs[\"ev\"].kind", str("")));
  test_assert(d.is("graphs[\"sh\"].kind", str(kShader)));
  for (const char *path : {"graphs[\"ev\"].kind", "graphs[\"sh\"].kind"}) {
    test_assert(failsWith(d.set(path, str(kShader)), StatusCode::FailedPrecondition, "read-only"));
    test_assert(failsWith(setValue(d.ctx, path, str("")), StatusCode::FailedPrecondition));
  }
  test_assert(ev.def->kind().size() == 0);
  test_assert(strcmp(graphDefOf(d.lib, *h)->kind().c_str(), kShader) == 0);
  Result<PropertyDef> meta = getMeta(d.ctx, "graphs[\"sh\"].kind");
  test_assert(meta.ok() && meta->hasAccess(PropAccess::ReadOnly));
}

} // namespace

int main()
{
  testNewWithKind();
  testUnknownKind();
  testNotRemembered();
  testMember();
  return test_end();
}
