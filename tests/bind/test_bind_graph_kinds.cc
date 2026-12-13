/* Kinds of graph for scripts, through a fake foreign host: a graph made with a kind, the
 * node types of a kind listed, the kinds listed, and a compiled type's kernel that a
 * script can't replace. */
#include "../graph/edit_fixture.h"
#include "fake_host.h"

#include "coredcc/bind/graph_facades.h"
#include "coredcc/graph/kind.h"

#include <new>
#include <string>

using namespace fixture;
namespace sc = coredcc::script;
using fakehost::Host;
using fakehost::Obj;
using litestl::util::string;

test_init;

namespace {

constexpr const char *kShader = "test.shader";

/* `shader.mix` (a, b to value) and `shader.out` (surface, no outputs), compiled. */
void addKind(Runtime &rt)
{
  test_assert(rt.ext<GraphKindRegistry>().add(kShader).ok());
  NodeTypeDef mix("shader.mix");
  mix.kind(kShader)
      .uiName("Mix")
      .input(PropertyDef::floatProp("a"))
      .input(PropertyDef::floatProp("b"))
      .output("value", "float");
  test_assert(rt.ext<NodeTypeRegistry>().add(std::move(mix)).ok());
  NodeTypeDef out("shader.out");
  out.kind(kShader).input(PropertyDef::floatProp("surface"));
  test_assert(rt.ext<NodeTypeRegistry>().add(std::move(out)).ok());
}

std::string text(const sc::StringResult &r)
{
  if (!r.status.ok()) {
    printf("%s\n", r.status.toString().c_str());
  }
  test_assert(r.status.ok());
  return r.value.c_str();
}

/* The object of node type `id` in a list, or "" when it isn't there. */
std::string entry(const std::string &list, const char *id)
{
  const size_t at = list.find("{\"id\":\"" + std::string(id) + "\"");
  return at == std::string::npos ? "" : list.substr(at, list.find('}', at) - at + 1);
}

/* Where node type `id` is in a list; npos when it isn't there. */
size_t at(const std::string &list, const char *id)
{
  return list.find("{\"id\":\"" + std::string(id) + "\"");
}

void testLists()
{
  Doc d;
  addKind(d.rt);
  const char *every[] = {kGraphInputType, kGraphOutputType, kGraphGroupType};

  /* What a compiled graph may hold: its own types, and the three of every kind. */
  const std::string shader = text(sc::nodeTypeList(d.ctx, kShader, true));
  test_assert(entry(shader, "shader.mix") ==
              "{\"id\":\"shader.mix\",\"uiName\":\"Mix\",\"kind\":\"test.shader\"}");
  test_assert(entry(shader, "shader.out").size() > 0);
  for (const char *id : every) {
    const std::string e = entry(shader, id);
    test_assert(e.find("\"kind\":\"\",\"everyKind\":true}") != std::string::npos);
  }
  test_assert(entry(shader, kGraphForeachType).empty() && entry(shader, "math.float").empty());

  /* What an evaluated one may hold. */
  const std::string evaluated = text(sc::nodeTypeList(d.ctx, "", true));
  for (const char *id : every) {
    test_assert(entry(evaluated, id).size() > 0);
  }
  test_assert(entry(evaluated, kGraphForeachType).size() > 0);
  test_assert(entry(evaluated, "math.float").size() > 0);
  test_assert(entry(evaluated, "shader.mix").empty() && entry(evaluated, "shader.out").empty());

  /* All of them, each with its kind, in the order registered. */
  const std::string all = text(sc::nodeTypeList(d.ctx, "", false));
  test_assert(all.size() > evaluated.size() && entry(all, "shader.mix") == entry(shader, "shader.mix"));
  test_assert(entry(all, kGraphForeachType).find("\"kind\":\"\"}") != std::string::npos);
  const size_t input = at(all, kGraphInputType), foreach = at(all, kGraphForeachType),
               mix = at(all, "shader.mix"), out = at(all, "shader.out");
  test_assert(out != std::string::npos && input < foreach && foreach < mix && mix < out);
  /* A kind that isn't asked about may be anything. */
  test_assert(text(sc::nodeTypeList(d.ctx, "no such kind", false)) == all);

  sc::StringResult typo = sc::nodeTypeList(d.ctx, "test.shadr", true);
  test_assert(hasCode(typo.status, StatusCode::NotFound));
  test_assert(typo.status.suggestions().size() > 0);

  test_assert(d.rt.ext<GraphKindRegistry>().add("test.later").ok());
  test_assert(text(sc::graphKindList(d.ctx)) == "[\"\",\"test.shader\",\"test.later\"]");
}

void testNewGraph()
{
  Doc d;
  addKind(d.rt);
  sc::ValueResult made = sc::newGraph(d.ctx, "sh", kShader);
  test_assert(made.status.ok() && made.value.tryPointer());
  test_assert(d.is("graphs[\"sh\"].kind", PropValue::ofString(kShader)));
  const char *sh = "graphs[\"sh\"]";
  test_assert(sc::graphAddNode(d.ctx, sh, "shader.mix", 0, 0).status.ok());
  test_assert(sc::graphAddNode(d.ctx, sh, kGraphOutputType, 0, 0).status.ok());
  test_assert(hasCode(sc::graphAddNode(d.ctx, sh, "math.float", 0, 0).status,
                      StatusCode::InvalidArgument));

  /* Without a kind, evaluated, as before; with one that isn't registered, nothing. */
  test_assert(sc::newGraph(d.ctx, "ev").status.ok());
  test_assert(sc::newGraph(d.ctx, "empty", "").status.ok());
  test_assert(d.is("graphs[\"ev\"].kind", PropValue::ofString("")));
  test_assert(d.is("graphs[\"empty\"].kind", PropValue::ofString("")));
  const int steps = d.history.size();
  test_assert(hasCode(sc::newGraph(d.ctx, "typo", "test.shadr").status, StatusCode::NotFound));
  test_assert(d.history.size() == steps && !d.get("graphs[\"typo\"].kind").ok());
}

/* A script object whose `evaluate` sets `value` to 1. */
Obj kernelObj()
{
  Obj o;
  o.methods["evaluate"] = [](void **args, void *ret, string *) {
    NodeExecContext &n = *static_cast<NodeExecContext *>(args[0]);
    new (ret) Status(sc::nodeSetOutput(n, "value", sc::makeFloat(1)));
    return true;
  };
  return o;
}

/* `shader.mix` as a script would say it, to replace its kernel: refused, since a compiled
 * type has none, and the handle is released. */
void testReplaceCompiled()
{
  Host host;
  {
    Doc d;
    addKind(d.rt);
    NodeTypeDef *def = sc::newNodeTypeDef("shader.mix");
    test_assert(sc::nodeTypeDefInput(*def, "a", sc::makeFloat(0)).ok());
    test_assert(sc::nodeTypeDefInput(*def, "b", sc::makeFloat(0)).ok());
    test_assert(sc::nodeTypeDefOutput(*def, "value", "float").ok());
    const NodeType *mix = d.rt.ext<NodeTypeRegistry>().find("shader.mix");
    const fakehost::lf::Handle h = host.add(kernelObj());
    test_assert(hasCode(sc::replaceForeignNodeType(d.ctx, *def, h, "evaluate"),
                        StatusCode::FailedPrecondition));
    test_assert(host.releasesOf(h) == 1 && !mix->kernel);

    /* A type a script defines is of the evaluated kind, with its kernel. */
    NodeTypeDef *own = sc::newNodeTypeDef("js.one");
    test_assert(sc::nodeTypeDefOutput(*own, "value", "float").ok());
    test_assert(sc::registerForeignNodeType(d.ctx, *own, host.add(kernelObj()), "evaluate")
                    .ok());
    const NodeType *one = d.rt.ext<NodeTypeRegistry>().find("js.one");
    test_assert(one && one->kind.size() == 0 && one->kernel);
    test_assert(entry(text(sc::nodeTypeList(d.ctx, "", true)), "js.one").size() > 0);
    test_assert(entry(text(sc::nodeTypeList(d.ctx, kShader, true)), "js.one").empty());
    litestl::alloc::Delete(def);
    litestl::alloc::Delete(own);
  }
  test_assert(host.live() == 0 && host.allReleasedOnce());
}

} // namespace

int main()
{
  testLists();
  testNewGraph();
  testReplaceCompiled();
  return test_end();
}
