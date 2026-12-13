#pragma once

/* Edits the random worlds of random_edits.h don't make, which flattenGraph meets:
 * interior links, links to missing sockets, pass-through groups, groups without an output
 * node (test_graph_flat_random, test_graph_flat_key_random). */
#include "random_edits.h"

#include "coredcc/graph/interior.h"

namespace random_graph {

class Extra {
public:
  Extra(World &w, SplitMix64 &rng) : w_(w), rng_(rng)
  {
  }

  void edit()
  {
    Graph &g = w_.defs[rng_.below(kDefs)];
    if (!w_.live(g)) {
      return;
    }
    switch (rng_.below(6)) {
    case 0:
    case 1:
      return interiorLink(*g.def);
    case 2:
      return missingLink(*g.def);
    case 3:
      return passThrough(*g.def);
    case 4:
      return dropOutputNode(*g.def);
    default:
      return groupOf(*g.def);
    }
  }

private:
  const GraphNode *randomNode(const GraphDef &d)
  {
    return d.nodeCount() ? d.nodeAt(int(rng_.below(uint32_t(d.nodeCount())))) : nullptr;
  }
  bool randomKey(const GraphDef &d, const GraphNode &n, SocketSide side, std::string &out)
  {
    const auto &list = d.sockets(n, side);
    if (list.size() == 0) {
      return false;
    }
    out = list[int(rng_.below(uint32_t(list.size())))].key.c_str();
    return true;
  }
  /* An interior key of group node `n`, through up to two groups. */
  bool
  interiorKey(const GraphDef &d, const GraphNode &n, SocketSide side, std::string &out)
  {
    const GraphDef *in =
        n.type() && n.type()->role == NodeRole::Group ? d.groupTarget(n) : nullptr;
    std::string path = "@";
    for (int depth = 0; in && depth < 3; depth++) {
      const GraphNode *m = randomNode(*in);
      if (!m) {
        return false;
      }
      path += std::to_string(m->id().value);
      const GraphDef *next =
          m->type() && m->type()->role == NodeRole::Group ? in->groupTarget(*m) : nullptr;
      if (next && depth < 2 && rng_.below(2)) {
        path += "/";
        in = next;
        continue;
      }
      std::string key;
      if (!randomKey(*in, *m, side, key)) {
        return false;
      }
      out = path + "." + key;
      return true;
    }
    return false;
  }
  void insert(GraphDef &d,
              NodeId from,
              const std::string &fromKey,
              NodeId to,
              const std::string &toKey)
  {
    if (const GraphLink *old = d.node(to)->linkInto(toKey)) {
      test_assert(d.unlink(old->id).ok());
    }
    LinkState l;
    l.id = LinkId{d.newId()};
    l.from = from;
    l.fromKey = fromKey.c_str();
    l.to = to;
    l.toKey = toKey.c_str();
    test_assert(d.insertLink(l).ok());
  }
  /* From an interior output, or into an interior input; checked or not. */
  void interiorLink(GraphDef &d)
  {
    std::vector<const GraphNode *> groups;
    d.forEachNode([&](const GraphNode &n) {
      if (d.groupTarget(n)) {
        groups.push_back(&n);
      }
    });
    if (groups.empty()) {
      return;
    }
    const GraphNode *g = groups[rng_.below(uint32_t(groups.size()))];
    const bool out = rng_.below(2);
    const GraphNode *a = out ? g : randomNode(d), *b = out ? randomNode(d) : g;
    std::string from, to;
    if (out ? !interiorKey(d, *a, SocketSide::Output, from) ||
                  !randomKey(d, *b, SocketSide::Input, to)
            : !randomKey(d, *a, SocketSide::Output, from) ||
                  !interiorKey(d, *b, SocketSide::Input, to))
    {
      return;
    }
    if (rng_.below(3)) {
      d.link({a->id(), from}, {b->id(), to}).status().ignore();
    } else {
      insert(d, a->id(), from, b->id(), to);
    }
  }
  /* A link that names a socket nobody has. */
  void missingLink(GraphDef &d)
  {
    const GraphNode *a = randomNode(d), *b = randomNode(d);
    std::string from, to;
    if (!a || !b || !randomKey(d, *a, SocketSide::Output, from) ||
        !randomKey(d, *b, SocketSide::Input, to))
    {
      return;
    }
    if (rng_.below(2)) {
      from = "nothing";
    } else {
      to = rng_.below(2) ? "nothing" : "@1.nothing";
    }
    insert(d, a->id(), from, b->id(), to);
  }
  /* graph.input straight into graph.output: a group of this def passes a value through,
   * converted to the interface's types. */
  void passThrough(GraphDef &d)
  {
    NodeId in, out;
    d.forEachNode([&](const GraphNode &n) {
      const std::string t = n.typeName().c_str();
      in = t == "graph.input" ? n.id() : in;
      out = t == "graph.output" ? n.id() : out;
    });
    if (!in) {
      in = d.addNode("graph.input").value();
    }
    if (!out) {
      Result<NodeId> o = d.addNode("graph.output");
      if (!o.ok()) {
        return;
      }
      out = *o;
    }
    const auto &ins = d.interfaceSockets(SocketSide::Input);
    const auto &outs = d.interfaceSockets(SocketSide::Output);
    if (ins.size() == 0 || outs.size() == 0) {
      return;
    }
    const std::string from = ins[int(rng_.below(uint32_t(ins.size())))].key().c_str();
    const std::string to = outs[int(rng_.below(uint32_t(outs.size())))].key().c_str();
    d.link({in, from}, {out, to}).status().ignore(); /* refused without a conversion */
  }
  void dropOutputNode(GraphDef &d)
  {
    NodeId out;
    d.forEachNode([&](const GraphNode &n) {
      out = strcmp(n.typeName().c_str(), "graph.output") == 0 ? n.id() : out;
    });
    if (out && rng_.below(2)) {
      test_assert(d.removeNode(out).ok());
    }
  }
  /* A group node of another def, linked in at both ends. */
  void groupOf(GraphDef &d)
  {
    if (d.nodeCount() > 14) {
      return;
    }
    Result<NodeId> id = d.addNode("graph.group");
    test_assert(id.ok());
    d.setGroup(*id, w_.defs[rng_.below(kDefs)].id).ignore(); /* a recursion is refused */
    const GraphNode *a = randomNode(d), *b = randomNode(d);
    std::string from, to;
    if (a && randomKey(d, *a, SocketSide::Output, from) &&
        randomKey(d, *d.node(*id), SocketSide::Input, to))
    {
      d.link({a->id(), from}, {*id, to}).status().ignore();
    }
    if (b && randomKey(d, *d.node(*id), SocketSide::Output, from) &&
        randomKey(d, *b, SocketSide::Input, to))
    {
      d.link({*id, from}, {b->id(), to}).status().ignore();
    }
  }

  World &w_;
  SplitMix64 &rng_;
};

} // namespace random_graph
