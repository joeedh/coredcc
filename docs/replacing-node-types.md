# Replacing and removing node types and structs
For code that is compiled and loaded again while the host runs, as a [C++ plugin](plugins.md) is.
[Commands](embedding.md#replacing-and-removing-commands) have the same for themselves. The plan is forgedcc's
`docs/plans/2026-12-31-plugin-graph-nodes.md`, stage 1.

## Node types of compiled kinds
`NodeTypeRegistry::replace(def)` and `remove(name)` (`graph/node_type.h`) work on types of a
[compiled kind](embedding.md) (`graph/kind.h`). `checkReplaceType(def)` and `checkRemove(name)` say what they would answer.
- **A type of the evaluated kind** can't be removed, and only its kernel can be replaced (`replaceKernel`), because graph instances keep
  state for each kernel.
- **Refused, changing nothing:**
  - `Busy` while a command runs, an undo group or an interactive command is open in any executor of the Runtime, or a graph evaluates;
  - `FailedPrecondition` unless the kit in scope owns the type ([kits](kits.md#who-owns-what)), for a type of the evaluated kind, and
    for a def of another kind than the type's. To change the kind, remove the type and add it again;
  - `NotFound` for a name that isn't registered, and what `add` says of the def.
- coredcc retires the old node type and keeps the old type at its address until the Runtime ends. Don't keep a
  `NodeType *` to work with later: look it up by its name.
- **Neither is an undo step.** Undoing an older step changes the document, never the types.
- **What follows by itself:** the registry's `stamp`, the Runtime's edit count and the ChangeBus's epoch move, so flat keys,
  evaluated scenes and watchers are made again.

### What nodes keep
A node keeps everything it has. It fits its new type by name, as a loaded graph does when its types are registered later.

| What the node has | Replaced | Removed |
| --- | --- | --- |
| a value whose param or input is still there | used | kept |
| a value whose param or input is gone, or doesn't take it | kept, not used | kept |
| an enum param, also one inside a list of structs | goes by the key of its item, so numbers may change | kept as the key |
| a link to a socket that is gone | kept, ignored, with a diagnostic | kept |
| the block of a pointer param | kept, and still in use if the reference is strong, even when the param is gone | kept |
| its sockets | the new type's | the old type's, as last known |

- A node without its type is saved, copied and loaded with all of this. The file is the same, byte for byte, as with the type.
- It gets a type again when one of that name is registered, by any kit, in this session or after the file was opened.

### Undo
- **A write by path to a param or an input** (`nodes[#1].params.scale`, also a part such as `params.stops[2].position`) is the command
  `core.graph.node.setValue` (`graph/set_value.h`). Its step names the graph's block, the node's id and the member, and has the member's
  stored values before and after. So it can be undone and redone while the type is gone or has no such member. The value then
  waits in the node.
- **Enums are stored by key** in every step that has params, those of deleted nodes included. Undoing brings back the item, not its old number.
- **An undo group may add or remove the node** that it also writes to: the step doesn't ask whether the node is there until it acts.
- **A command that is redone by running again** (`core.list.insert`) needs the path, so its redo is refused while the type is gone. The step
  stays, and works once the type is back.
- **Writes to a node's other members,** such as `label`, are still `core.property.set`, whose check needs the node. A group that
  adds or removes a node and also sets its label by path loses its history when it is undone or redone.

## API structs
`ApiRegistry::replace(struct)` and `remove(id)` (`api/struct.h`), with `checkReplace` and `checkRemove`. The registry of node types uses them for a
type's `params`, `inputs` and node structs, so call them only for structs of your own.
- **Refused, changing nothing:** `Busy` while a command runs or a graph evaluates, `FailedPrecondition` unless the kit in scope owns the
  struct, and for a replacement whatever `add` says of it. Also:
  - `replace` with another parent (`InvalidArgument`), and members that don't agree with those of the structs that inherit from it;
  - `remove` of a struct that another one has as its parent, or that is a runtime owner's (`FailedPrecondition`).
- coredcc retires the old struct and keeps that struct until the Runtime ends, so an `ApiMember *` that points
  into the old struct stays readable. The old member is out of date, so resolve your paths again.
- `ApiRegistry::changes()` goes up with each struct that is added, replaced or removed. `StaticResolver` goes by it.
- **A watcher** of a path through the struct is read again at the next flush. Its `meta` callback runs even if the member says the
  same as before.
