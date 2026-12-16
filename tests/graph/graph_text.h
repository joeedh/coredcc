#pragma once

/* A graph as text, for comparing one before and after an edit. */

#include "coredcc/graph/def.h"

#include <map>
#include <string>

namespace fixture {

using namespace coredcc;

/* What an edit must put back, as text: nodes and links by id, the nodes' order, and
 * sockets in order. */
inline std::string describe(const GraphDef &def)
{
  std::map<int64_t, std::string> parts;
  std::string order = "order";
  auto values = [](const NodeValues &list) {
    std::string s;
    for (const NodeValue &v : list) {
      s += std::string(v.name.c_str()) + (v.off ? "~" : "=") +
           v.value.toString().c_str() + ",";
    }
    return s;
  };
  def.forEachNode([&](const GraphNode &n) {
    const NodeState s = def.stateOf(n);
    std::string t = std::string(s.typeName.c_str()) + " '" + s.label.c_str() + "' " +
                    std::to_string(s.pos[0]) + "," + std::to_string(s.pos[1]) + " " +
                    values(s.params) + " " + values(s.literals) + " ";
    for (const NodeState::Ref &r : s.refs) {
      t += std::string(r.name.c_str()) + (r.weak ? "~" : "=") +
           std::to_string(r.target.local.lo) + ",";
    }
    parts[s.id.value] = t + " " + std::to_string(s.group.local.lo);
    order += " " + std::to_string(s.id.value);
  });
  def.forEachLink([&](const GraphLink &l) {
    const LinkState s = GraphDef::stateOf(l);
    parts[s.id.value] = std::to_string(s.from.value) + "." + s.fromKey.c_str() + ">" +
                        std::to_string(s.to.value) + "." + s.toKey.c_str();
  });
  std::string out = order + "\n";
  for (const auto &[id, text] : parts) {
    out += std::to_string(id) + ": " + text + "\n";
  }
  for (SocketSide side : {SocketSide::Input, SocketSide::Output}) {
    out += "|";
    for (const InterfaceSocket &s : def.interfaceSockets(side)) {
      out += std::to_string(s.id) + " " + s.name.c_str() + " " + s.typeName.c_str() +
             " " + s.defaultValue.toString().c_str() + ";";
    }
  }
  return out;
}

} // namespace fixture
