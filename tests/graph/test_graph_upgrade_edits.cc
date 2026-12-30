/* GraphUpgrade's edits (graph/upgrade.h): what a replaced node keeps, what is refused and
 * then changes nothing, ids for new nodes and links, and the report. */
#include "upgrade_fixture.h"

#include "coredcc/graph/def_io.h"
#include "coredcc/graph/interior.h"

using namespace fixture;

test_init;

namespace {

constexpr int64_t kLast = (int64_t(1) << 52) - 1;

/* The graph's payload, without its table of references. */
Bytes bytesOf(const GraphUpgrade &u)
{
  BlockWriter out(*u.def().library());
  writeGraphDef(u.def(), out);
  Bytes b;
  for (uint8_t v : out.bytes().data()) {
    b.append(v);
  }
  return b;
}

struct EditDoc : ProcDoc {
  OldContent c;

  EditDoc() : ProcDoc(Program::Old), c(*this)
  {
  }
};

/* A document of the old program, read by one that has a function and the same types. */
struct Reader : ProcDoc {
  Reader() : ProcDoc(Program::New)
  {
  }
  /* Reads `h` again, upgrading with `fn`. */
  void read(BlockHandle h, std::function<void(GraphUpgrade &)> fn)
  {
    g_upgrade = std::move(fn);
    g_calls = 0;
    const Status s = assignPayload(lib, h, payload(h));
    if (!s.ok()) {
      printf("%s\n", s.toString().c_str());
    }
    test_assert(s.ok() && g_calls == 1);
    g_upgrade = nullptr;
    test_assert(graphDefOf(lib, h)->validate().ok() && lib.auditRelations().ok());
  }
};

/* A change that changes nothing, of every node. */
void testSame()
{
  EditDoc old;
  g_upgrade = nullptr;
  Reader d;
  d.load(old.save());
  const Graph main = d.named("main");
  GraphDef &m = *main.def;
  /* What the content hasn't: a link to itself, values of two types at one input, a broken
   * link, and a node of a type of another kind, as files can have them. */
  test_assert(
      m.insertLink(LinkState{LinkId{5}, old.c.num, "value", old.c.num, "a"}).ok());
  test_assert(
      m.insertLink(LinkState{LinkId{6}, old.c.num, "no", old.c.grid, "none"}).ok());
  NodeValues two;
  two.append(NodeValue{"a", PropValue::ofFloat(1)});
  two.append(NodeValue{"a", PropValue::ofInt(2)});
  test_assert(m.restoreValues(old.c.num, false, "a", two).ok());
  NodeState evaluated;
  evaluated.id = NodeId{7};
  evaluated.typeName = "math.float";
  test_assert(m.restoreNode(evaluated).ok());
  /* And one whose type isn't registered, with a weak reference. */
  NodeState unknown;
  unknown.id = NodeId{8};
  unknown.typeName = "t.unknown";
  unknown.typeVersion = 3;
  unknown.refs.append(NodeState::Ref{"far", d.named("pond").id, true});
  test_assert(m.restoreNode(unknown).ok());
  const Bytes before = d.save();
  d.read(main.h, [&](GraphUpgrade &u) {
    const Bytes bytes = bytesOf(u);
    for (const NodeId id : nodeIds(u.def())) {
      Result<GraphNodeChange> c = u.changeOf(id);
      test_assert(c.ok() && u.replace(*c).ok() && u.def().validate().ok());
      for (int i = 1; i < int(c->links.size()); i++) {
        test_assert(c->links[i - 1].id < c->links[i].id);
      }
    }
    test_assert(same(bytes, bytesOf(u)));
    test_assert(u.changeOf(NodeId{99}).status().code() == StatusCode::NotFound);
  });
  test_assert(same(before, d.save()));
  test_assert(m.upgradeReport().nodes == m.nodeCount());
  test_assert(m.node(unknown.id)->blockRefs()[0].cell.kind == RefKind::Weak);
  test_assert(d.lib.usersOf(d.named("hills").h).size() == 1);
}

/* Changes that would make a file nobody can read. */
void testRefused()
{
  EditDoc old;
  const OldContent &o = old.c;
  g_upgrade = nullptr;
  Reader d;
  d.load(old.save());
  const Bytes before = d.save();
  d.read(d.named("main").h, [&](GraphUpgrade &u) {
    const Bytes bytes = bytesOf(u);
    const std::shared_ptr<const GraphTopology> topo = u.def().topology();
    int tried = 0;
    const auto refused = [&](NodeId id,
                             const char *part,
                             const std::function<void(GraphNodeChange &)> &edit) {
      GraphNodeChange c = std::move(u.changeOf(id)).value();
      edit(c);
      const Status s = u.replace(c);
      if (s.ok() || !strstr(s.message(), part)) {
        printf("expected '%s', got %s\n", part, s.toString().c_str());
      }
      test_assert(!s.ok() && strstr(s.message(), part));
      test_assert(same(bytes, bytesOf(u)) && u.def().topology() == topo);
      tried++;
    };
    const auto adding = [&](int64_t id, const char *type = "t.num") {
      return [id, type](GraphNodeChange &c) {
        NodeState n;
        n.id = NodeId{id};
        n.typeName = type;
        c.added.append(n);
      };
    };
    const auto linking = [&](int64_t id, NodeId from, NodeId to, const char *in) {
      return [=](GraphNodeChange &c) {
        c.links.append(LinkState{LinkId{id}, from, "value", to, in});
      };
    };
    refused(o.sweep, "no node", [](GraphNodeChange &c) { c.node.id = NodeId{99}; });
    /* Ids: a node's, a link's, also one that goes, an interface socket's, none, too
     * large. */
    for (int64_t id :
         {o.sweep.value, o.num.value, o.numSweep.value, int64_t(0), kLast + 1})
    {
      refused(o.sweep, "a new node can't have", adding(id));
    }
    refused(o.sweep, "a new node can't have", [&](GraphNodeChange &c) {
      adding(71)(c);
      adding(71)(c);
    });
    for (int64_t id : {o.numSweep.value, o.num.value, int64_t(-3), kLast + 1}) {
      refused(o.group, "a link can't have", linking(id, o.group, o.num, "a"));
    }
    refused(o.group, "a link can't have", [&](GraphNodeChange &c) {
      adding(71)(c);
      linking(71, o.group, o.num, "a")(c);
    });
    refused(o.sweep, "a link can't have", [](GraphNodeChange &c) {
      LinkState twice = c.links[0];
      twice.toKey = "scale";
      c.links.append(twice);
    });
    /* Links. */
    refused(o.sweep, "which isn't there", linking(71, NodeId{98}, o.sweep, "scale"));
    refused(o.sweep, "two links", linking(71, o.num, o.sweep, "curve"));
    refused(o.num, "two links", linking(71, o.num, o.grid, "a"));
    /* Values, references, extras. */
    refused(o.grid, "param 'size' is there twice", [](GraphNodeChange &c) {
      c.node.params.append(c.node.params[0]);
    });
    refused(o.grid, "has no value", [](GraphNodeChange &c) {
      c.node.params[0].value = PropValue();
    });
    refused(o.grid, "holds a pointer", [&](GraphNodeChange &c) {
      c.node.params[0].value = pointerTo(o.hills);
    });
    refused(o.sweep, "is there twice", [](GraphNodeChange &c) {
      for (NodeValue &v : c.node.literals) {
        v.name = "path"; /* a renamed input, with something left at the new name */
      }
    });
    refused(o.grid, "reference 'near' is there twice", [](GraphNodeChange &c) {
      for (NodeState::Ref &r : c.node.refs) {
        r.name = "near";
      }
    });
    refused(o.sweep, "extra 'ui.width' is there twice", [](GraphNodeChange &c) {
      c.node.extras.append(c.node.extras[0]);
    });
    refused(o.sweep, "without a name", [](GraphNodeChange &c) {
      c.node.extras[0].name = "";
    });
    /* Also of a node that is added. */
    refused(o.sweep, "has no value", [&](GraphNodeChange &c) {
      adding(71)(c);
      c.added[0].params.append(NodeValue{"x", PropValue()});
    });
    /* Types. */
    refused(o.sweep, "without a type", [](GraphNodeChange &c) { c.node.typeName = ""; });
    refused(o.sweep, "the evaluated kind", [](GraphNodeChange &c) {
      c.node.typeName = "math.float";
    });
    refused(o.sweep, "at most one graph.output", [&](GraphNodeChange &c) {
      adding(71, kGraphOutputType)(c);
      adding(72, kGraphOutputType)(c);
    });
    test_assert(tried == 27);
    test_assert(u.def().upgradeReport().nodes == 0);
  });
  test_assert(same(before, d.save()));
  test_assert(d.named("main").def->upgradeReport().nodes == 0);

  /* A second output, where the graph has one. */
  d.read(d.named("inner").h, [&](GraphUpgrade &u) {
    GraphNodeChange c = std::move(u.changeOf(o.innerSweep)).value();
    c.node.typeName = kGraphOutputType;
    test_assert(strstr(u.replace(c).message(), "graph.output"));
    for (const NodeId id : nodeIds(u.def())) {
      if (isType(*u.def().node(id), kGraphOutputType)) {
        test_assert(u.replace(std::move(u.changeOf(id)).value()).ok());
      }
    }
  });
}

/* Links to sockets inside a group node are counted as an edit counts them. */
void testInterior()
{
  EditDoc old;
  const OldContent &o = old.c;
  g_upgrade = nullptr;
  Reader d;
  d.load(old.save());
  const std::string inside = "@" + std::to_string(o.innerSweep.value) + ".";
  d.read(d.named("main").h, [&](GraphUpgrade &u) {
    GraphNodeChange c = std::move(u.changeOf(o.num)).value();
    const int before = int(c.links.size());
    for (int i = 0; i <= GraphDef::kMaxInteriorLinks; i++) {
      c.links.append(LinkState{LinkId{100000 + i},
                               o.num,
                               "value",
                               o.group,
                               (inside + "i" + std::to_string(i)).c_str()});
    }
    test_assert(strstr(u.replace(c).message(), "too many links"));
    test_assert(u.def().node(o.group)->linksIn().size() == 1);
    c.links.pop_back();
    test_assert(u.replace(c).ok() && u.def().validate().ok());
    /* Full, and so it stays: they are replaced, not added to. */
    test_assert(u.replace(c).ok() && u.def().validate().ok());
    c.links.resize(before);
    test_assert(u.replace(c).ok() && u.def().validate().ok());
  });
}

void testEdits()
{
  EditDoc old;
  const OldContent &o = old.c;
  g_upgrade = nullptr;
  Reader d;
  d.load(old.save());
  const Graph main = d.named("main");
  GraphDef &m = *main.def;
  test_assert(m.unlink(o.sweepGone).ok());
  int heard = 0;
  const ScopedConnection listener =
      d.rt.ext<ChangeBus>().addListener([&](const OwnerKey *) { heard++; });
  d.read(main.h, [&](GraphUpgrade &u) {
    const uint64_t edit = d.rt.lastEdit();
    const auto topo = u.def().topology();
    test_assert(u.def().nodeAt(1)->id() == o.sweep && u.def().linkAt(0));
    /* Two inputs exchanged, the links' ids kept; and the output given away and back. */
    GraphNodeChange c = std::move(u.changeOf(o.sweep)).value();
    c.links.append(LinkState{LinkId{71}, o.num, "value", o.sweep, "scale"});
    test_assert(u.replace(c).ok() && u.def().topology() != topo);
    c = std::move(u.changeOf(o.sweep)).value();
    for (LinkState &l : c.links) {
      if (l.to == o.sweep) {
        l.toKey = eq(l.toKey, "scale") ? "path" : "scale";
      }
    }
    c.node.typeVersion = 0; /* the registered one */
    /* `after` doesn't count: new nodes come behind it, in order. */
    NodeState a, b;
    a.id = NodeId{72};
    b.id = NodeId{73};
    a.typeName = b.typeName = "t.num";
    a.after = NodeId();
    c.node.after = NodeId();
    c.added.append(a);
    c.added.append(b);
    test_assert(u.replace(c).ok());
    const GraphNode &n = *u.def().node(o.sweep);
    test_assert(n.typeVersion() == 2 && n.linkInto("scale")->id == o.numSweep &&
                n.linkInto("path")->id == LinkId{71});
    test_assert(u.def().nodeAt(0)->id() == o.num && u.def().nodeAt(1) == &n &&
                u.def().nodeAt(2)->id() == a.id && u.def().nodeAt(3)->id() == b.id &&
                u.def().nodeAt(4)->id() == o.grid);
    /* A node that was added isn't one of the file's. */
    test_assert(u.replace(std::move(u.changeOf(a.id)).value()).ok());

    /* Ids. */
    const int64_t free = u.freeId(500, c);
    test_assert(free == u.freeId(500, c) && free != u.freeId(501, c));
    test_assert(free > 0 && free <= kLast && !u.def().node(NodeId{free}));
    GraphNodeChange more = std::move(u.changeOf(o.grid)).value();
    more.links.append(LinkState{LinkId{free}, o.grid, "value", o.gone, "a"});
    const int64_t next = u.freeId(500, more);
    test_assert(next == free + 1);
    b.id = NodeId{next};
    more.added.append(b);
    test_assert(u.freeId(500, more) == free + 2 && u.replace(more).ok());
    test_assert(u.freeId(500, c) == free + 2); /* a node and a link of the graph's */
    for (const int64_t taken : {o.num.value, o.sweepGrid.value}) {
      test_assert(u.freeId(uint64_t(taken) - 1, c) != taken);
    }
    more.added.clear();
    b.id = NodeId{kLast};
    more.added.append(b);
    test_assert(u.freeId(uint64_t(kLast) - 1, c) == kLast);
    test_assert(u.freeId(uint64_t(kLast) - 1, more) == 1); /* around the end */
    test_assert(u.freeId(~uint64_t(0), c) > 0 && u.freeId(~uint64_t(0), c) <= kLast);

    u.warn(o.sweep, "one");
    u.fail(NodeId(), "two");
    u.warn(o.sweep, "three");
    test_assert(heard == 0 && d.rt.lastEdit() == edit);
    u.def().topology();
  });
  test_assert(heard > 0 && m.topology() && m.diagnostics().size() == 0);
  const GraphUpgradeReport &r = m.upgradeReport();
  test_assert(r.nodes == 2 && r.defaults == 0 && r.notes.size() == 3);
  test_assert(r.notes[1].node.isNull() && eq(r.notes[1].text, "two") &&
              r.notes[1].kind == GraphUpgradeNote::Kind::Failed);
  test_assert(r.notes[0].node == o.sweep && eq(r.notes[2].text, "three") &&
              r.notes[0].kind == GraphUpgradeNote::Kind::Warning);
}

void testDefaults()
{
  EditDoc old;
  const OldContent &o = old.c;
  g_upgrade = nullptr;
  Reader d;
  d.load(old.save());
  const Graph inner = d.named("inner");
  d.read(inner.h, [&](GraphUpgrade &u) {
    const PropValue more = PropValue::ofString("more");
    test_assert(u.setInterfaceDefault(99, more).code() == StatusCode::NotFound);
    test_assert(u.setInterfaceDefault(o.y, more).code() == StatusCode::NotFound);
    test_assert(u.setInterfaceDefault(o.innerSweep.value, more).code() ==
                StatusCode::NotFound);
    test_assert(u.setInterfaceDefault(o.mode, pointerTo(o.hills)).code() ==
                StatusCode::Unsupported);
    test_assert(u.setInterfaceDefault(o.mode, more).ok());
    test_assert(u.setInterfaceDefault(o.mode, PropValue()).ok());
    test_assert(u.setInterfaceDefault(o.x, PropValue::ofFloat(4)).ok());
  });
  test_assert(inner.def->upgradeReport().defaults == 2);
  test_assert(inner.def->interfaceSocket(o.mode)->defaultValue.isUndefined());
  test_assert(inner.def->interfaceSocket(o.x)->defaultValue == PropValue::ofFloat(4));

  const GraphKindRegistry &kinds = d.rt.ext<GraphKindRegistry>();
  test_assert(kinds.upgradeOf(kProc) == callUpgrade && !kinds.upgradeOf(""));
  test_assert(!kinds.upgradeOf("test.none"));
  test_assert(!d.rt.ext<GraphKindRegistry>().add(kProc).ok());
  test_assert(kinds.upgradeOf(kProc) == callUpgrade && kinds.validate().ok());
}

} // namespace

int main()
{
  testSame();
  testRefused();
  testInterior();
  testEdits();
  testDefaults();
  g_upgrade = nullptr;
  return test_end();
}
