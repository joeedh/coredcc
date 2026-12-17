/* GraphDef::topology on defs of a compiled kind, and of a kind that isn't registered:
 * what a reader that translates compiled defs one at a time meets (graph validity plan,
 * T1). */
#include "compiled_doc.h"

#include "coredcc/graph/topology.h"

using namespace flat_fixture;

test_init;

namespace {

using Topology = std::shared_ptr<const GraphTopology>;

bool same(const litestl::util::string &a, std::string_view b)
{
  return std::string_view(a.c_str()) == b;
}

const GraphTopology::Input &inputOf(const GraphTopology &t, NodeId node, const char *key)
{
  const GraphTopology::Node &n = t.nodes[t.find(node)];
  const int i = t.inputIndex(n, key);
  test_assert(i >= 0);
  return t.inputs[n.inBegin + i];
}

void testCompiledDef()
{
  World w;
  CompiledDoc doc(w);
  const GraphDef &d = *doc.root.def;
  const Topology tp = d.topology();
  const GraphTopology &t = *tp;

  /* Nodes in node order, each with its type and role. */
  test_assert(int(t.nodes.size()) == d.nodeCount() && d.nodeCount() == 7);
  for (int i = 0; i < d.nodeCount(); i++) {
    const GraphTopology::Node &n = t.nodes[i];
    test_assert(n.id == d.nodeAt(i)->id() && n.node == d.nodeAt(i));
    test_assert(n.type != nullptr && n.type == d.nodeAt(i)->type());
    test_assert(n.role == n.type->role && t.find(n.id) == i);
  }
  test_assert(t.nodes[t.find(doc.input)].role == NodeRole::Input);
  test_assert(t.nodes[t.find(doc.group)].role == NodeRole::Group);
  test_assert(t.nodes[t.find(doc.mix1)].role == NodeRole::Kernel);
  test_assert(t.nodes[t.find(doc.out)].role == NodeRole::Kernel);

  /* A node type with no outputs. */
  const int out = t.find(doc.out), mix1 = t.find(doc.mix1);
  test_assert(t.nodes[out].outCount == 0 && t.nodes[out].inCount == 1);
  const GraphTopology::Input &surface = inputOf(t, doc.out, "surface");
  test_assert(surface.fromNode == mix1 && surface.fromOutput == 0);
  test_assert(surface.node == out && surface.type != nullptr);

  /* Fed by graph.input: listed, with the index in the interface as its output. */
  const GraphTopology::Node &m1 = t.nodes[mix1];
  test_assert(t.fromInterface.size() == 1 && t.fromInterface[0] == m1.inBegin);
  test_assert(t.inputs[m1.inBegin].fromNode == t.find(doc.input));
  test_assert(t.inputs[m1.inBegin].fromOutput == 0);
  test_assert(t.nodes[t.find(doc.input)].outCount == 1);

  /* The group: its def's interface, then the interior output a link uses. */
  const GraphTopology::Node &g = t.nodes[t.find(doc.group)];
  test_assert(t.groups.size() == 1 && g.group == 0);
  const GraphTopology::Group &entry = t.groups[0];
  const GraphDef &inner = *doc.inner.def;
  test_assert(entry.node == g.node && entry.index == t.find(doc.group));
  test_assert(entry.targetInterface == inner.interfaceVersion());
  test_assert(g.interfaceIns == 1 && g.interfaceOuts == 1);
  test_assert(same(t.inputs[g.inBegin].key, key(doc.i)));
  test_assert(same(t.outputs[g.outBegin].key, key(doc.o)));
  test_assert(entry.interior.size() == 1 && entry.interiorOuts.size() == 1);
  const GraphTopology::Interior &interior = entry.interior[0];
  test_assert(interior.found && interior.side == SocketSide::Output);
  test_assert(interior.index == g.interfaceOuts && g.outCount == 2);
  test_assert(interior.key.toString() == interiorKey(doc.innerMix, "value"));
  test_assert(&entry.interiorOutput(g, interior.index) == &interior);
  const GraphTopology::Input &a2 = inputOf(t, doc.mix2, "a");
  const GraphTopology::Input &a3 = inputOf(t, doc.mix3, "a");
  test_assert(a2.fromNode == entry.index && a2.fromOutput == 0);
  test_assert(a3.fromNode == entry.index && a3.fromOutput == interior.index);
  test_assert(inputOf(t, doc.group, key(doc.i).c_str()).fromNode == mix1);

  /* graph.output: none in the root, one in the group's def. */
  test_assert(t.outputNode == -1);
  test_assert(inner.topology()->outputNode == inner.topology()->find(doc.innerOut));

  test_assert(d.diagnostics().size() == 0 && inner.diagnostics().size() == 0);
  const std::shared_ptr<const GraphReach> reach = graphReach(inner);
  test_assert(reach->inputs.size() == 1 && reach->inputs[0].size() == 1);
  test_assert(reach->inputs[0][0] == 0);

  /* A link that closes a cycle through the group. */
  test_assert(hasCode(doc.root.def->link({doc.mix2, "value"}, {doc.mix1, "b"}),
                      StatusCode::InvalidArgument));
  test_assert(hasCode(doc.root.def->link({doc.mix3, "value"}, {doc.mix1, "b"}),
                      StatusCode::InvalidArgument));
  test_assert(d.topology() == tp);
}

void testUnregisteredKind()
{
  World w;
  GraphDef other(&w.rt, &w.lib, BlockId(), "late.kind");
  NodeState state;
  state.id = NodeId{other.newId()};
  state.typeName = "late.unknown";
  state.inputs.append(SocketInfo{"a", "A", "float"});
  state.inputs.append(SocketInfo{"m", "M", "late.type"});
  state.outputs.append(SocketInfo{"value", "Value", "vec3"});
  test_assert(other.insertNode(state).ok());
  const NodeId group = add(other, kGraphGroupType);
  const NodeId in = add(other, kGraphInputType);

  const Topology t = other.topology();
  test_assert(t->nodes.size() == 3 && t->groups.size() == 1);
  const GraphTopology::Node &n = t->nodes[t->find(state.id)];
  test_assert(!n.type && n.role == NodeRole::Kernel && n.group == -1);
  test_assert(n.inCount == 2 && n.outCount == 1);
  const SocketTypeRegistry &types = w.rt.ext<SocketTypeRegistry>();
  test_assert(same(t->inputs[n.inBegin].key, "a") &&
              t->inputs[n.inBegin].type == types.find("float"));
  test_assert(same(t->inputs[n.inBegin + 1].key, "m") && !t->inputs[n.inBegin + 1].type);
  test_assert(t->outputs[n.outBegin].type == types.find("vec3"));
  test_assert(t->nodes[t->find(group)].role == NodeRole::Group);
  test_assert(t->groups[0].targetInterface == 0);
  test_assert(t->nodes[t->find(in)].outCount == 0);
  test_assert(t->outputNode == -1);
  test_assert(other.diagnostics().size() == 0 && other.validate().ok());
}

void testRebuilding()
{
  World w;
  CompiledDoc doc(w);
  GraphDef &d = *doc.root.def;
  GraphDef &inner = *doc.inner.def;
  Topology t = d.topology();

  /* Params and literals keep it. */
  must(d.setParam(doc.image, "mode", PropValue::ofInt(2)));
  test_assert(d.topology() == t);
  must(d.setLiteral(doc.mix2, "b", PropValue::ofFloat(0.5)));
  test_assert(d.topology() == t);

  /* A link. */
  connect(d, doc.mix2, "value", doc.mix3, "b");
  test_assert(d.topology() != t);
  t = d.topology();

  /* An interface socket of the group's def. */
  addSocket(inner, SocketSide::Input, "j", "float");
  const Topology rebuilt = d.topology();
  test_assert(rebuilt != t &&
              rebuilt->groups[0].targetInterface == inner.interfaceVersion());
  test_assert(rebuilt->nodes[rebuilt->find(doc.group)].interfaceIns == 2);
  t = rebuilt;

  /* A node type registered. */
  NodeTypeDef late("shader.late");
  late.kind(kShader).output("value", "float");
  test_assert(w.rt.ext<NodeTypeRegistry>().add(std::move(late)).ok());
  test_assert(d.topology() != t);
  t = d.topology();

  /* The interior output stops being found, and is found again. */
  const NodeState mix = inner.stateOf(*inner.node(doc.innerMix));
  test_assert(inner.removeNode(doc.innerMix).ok());
  const Topology gone = d.topology();
  test_assert(gone != t && !gone->groups[0].interior[0].found);
  test_assert(gone->groups[0].interior[0].index == -1);
  test_assert(inputOf(*gone, doc.mix3, "a").fromNode == -1);
  test_assert(inner.insertNode(mix).ok());
  const Topology back = d.topology();
  test_assert(back != gone && back->groups[0].interior[0].found);
  test_assert(inputOf(*back, doc.mix3, "a").fromNode == back->find(doc.group));
  test_assert(d.topology() == back);
}

} // namespace

int main()
{
  testCompiledDef();
  testUnregisteredKind();
  testRebuilding();
  return test_end();
}
