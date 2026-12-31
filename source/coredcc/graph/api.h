#pragma once

/** \file
 * Graphs in datapaths.
 *
 * A graph block's data struct is `coredcc.GraphDef`: `name`, and the collections `nodes`
 * (by `[#id]`, or by a label only one node has), `links`, `inputs` and `outputs` (the
 * interface, by `[#id]` or name).
 *
 * A node is a `coredcc.GraphNode:<type>`: `id`, `type`, `label`, `position`, and
 * - for a type with a kernel, `params` and `inputs` (the literals of unlinked inputs),
 * with one member per param and per input that has a literal;
 * - for `graph.group`, the settable pointer `group`;
 * - for `graph.group` and `graph.output`, the collection `sockets` of inputs. A socket's
 *   `value` is read-only, and shows the default, until `isSet` is true. Setting `isSet`
 * to false keeps the value for the next time. Both are read-only while the group isn't
 * there.
 *
 * A node whose type isn't registered, or was removed, is a plain `coredcc.GraphNode`: its
 * params and inputs have no paths until the type is there. Undo and redo of writes to
 * them work all the same (graph/set_value.h).
 *
 * Everything here goes through GraphDef's setters. Nodes, links and the interface are
 * edited by commands (graph/commands.h).
 */

#include "coredcc/base/id.h"
#include "coredcc/base/status.h"

#include <string_view>

namespace coredcc {

class GraphNode;
class Runtime;
struct NodeType;
struct SocketType;

inline constexpr const char *kGraphNodeStruct = "coredcc.GraphNode";
inline constexpr const char *kGraphParamsStruct = "coredcc.GraphParams";
inline constexpr const char *kGraphInputsStruct = "coredcc.GraphInputs";

/** The struct a node shows as. */
StructId graphNodeStruct(const GraphNode &node);

namespace detail {
/** The structs that don't depend on node types, with those of the socket types there
 * are. */
void addGraphStructs(Runtime &rt);
/** AlreadyExists if a struct that addNodeStructs would add is there. */
Status checkNodeStructs(Runtime &rt, std::string_view type);
Status addNodeStructs(Runtime &rt, const NodeType &type);
/** What would stand in the way of replaceNodeStructs, which can't fail after it. Both are
 * for a type with the role Kernel, which has all three structs. */
Status checkReplaceNodeStructs(Runtime &rt, const NodeType &type);
/** Puts the structs of `type` in the place of those registered for its name. */
void replaceNodeStructs(Runtime &rt, const NodeType &type);
/** The same two for removing them. */
Status checkRemoveNodeStructs(Runtime &rt, std::string_view type);
void removeNodeStructs(Runtime &rt, std::string_view type);
/** AlreadyExists if a struct that addSocketStructs would add is there. */
Status checkSocketStructs(Runtime &rt, std::string_view type);
/** The structs that a socket of the type shows as, on a node and in an interface. For a
 * type with a literal; a payload's sockets show as the structs that every socket has. */
Status addSocketStructs(Runtime &rt, const SocketType &type);
} // namespace detail

} // namespace coredcc
