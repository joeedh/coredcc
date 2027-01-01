## 10. Agents
- **Same surface as the UI.** An agent calls commands and reads datapaths. Nothing is agent-only, so everything
  an agent does is undoable, saved and visible in the UI.
- **Self-description.** `apiCatalog` lists every command with its inputs, outputs, ranges and descriptions.
  Tool descriptions for a model are generated from it.
  - It lists everything in the Runtime. It must be filtered by profile (§11), or an agent in a product with
    several workflows is given all of their commands.
- **A text form.** The invocation syntax (`object.add(name="x")`) is a compact way for a model to write calls.
- **Feedback an agent can act on:**
  - errors as `Status`, which carries suggestions;
  - query commands, which need list values (§6);
  - renders from chosen views, with depth, normal and id images;
  - undo, to back out of a bad step;
  - UberTopo's validation, and its content hash to compare results exactly. The commands
    `ubertopo.complex.validate` and `contentHash` give an agent both (UberTopo PR #5, merged 2026-12-23).
- **Two runs produce the same content but different bytes.** UberTopo's content hash is deterministic. Block ids are
  random, so two runs save different files. The harness compares hashes and queries.
- **One process per session.** UberTopo aborts on a broken invariant, which ends the process and the document.
  The harness treats that as a result, and a session saves often.
- **A watched agent** drives the window's document from inside the page or over CDP, as faberforge's tests do.
  A second process can't share the document.
- **First, a headless mode driven by a remote protocol** (the owner, 2026-12-23): a simple mode in which forgedcc runs
  without a window and another process drives it. The protocol will eventually become an MCP server. The session
  forgedcc-agent-harness built it (§13, "Sessions").
  - It is on forgedcc's master (PR #66, 2026-12-23). The guide is forgedcc's `docs/headless.md`, and the plan is
    `docs/plans/2026-12-23-headless-mode.md`. The MCP server is built too (forgedcc `docs/plans/2026-12-24-mcp-server.md`).
  - Clients can run scripts through the protocol (the owner, 2026-12-23, in that session).
  - Clients will also be able to invoke C++ plugins once that system exists (the owner, the same day, there).
- **On the same day the owner decided not to build the full harness yet.** It is a set of modeling tasks with
  geometric acceptance checks, run headless.

### C++ plugins (before the window)
The owner's, on 2026-12-22. The system is designed and built at some point before the frontend shell (§14, milestone 4).
The plan is [C++ plugins](../2026-12-26-cpp-plugins.md); all five stages
are built: replacing commands, and building and loading plugins (coredcc#25 and #26), UberTopo's build handler (UberTopo#26), forgedcc as a
host (forgedcc#114), and the methods of the headless mode and the MCP server (forgedcc#116). The guide for clients is forgedcc's
`docs/plugins.md`. A trial with a model worked (2026-12-26): two fresh sessions each wrote a working command, a corner cut and a
Catmull-Clark subdivision, and forgedcc#118 corrects the guide by what misled them. The owner approved the plan on 2026-12-26: only commands at first, only on a machine that built the host, loaded again by
each session, and compiled by coredcc's TypeScript library. "Only commands" ended on 2026-12-31:
- **Plugins can add more than commands** (the owner, 2026-12-31; forgedcc `docs/plans/2026-12-31-plugin-graph-nodes.md`).
  - coredcc's part is built (coredcc#35). A library can give plugins something of its own to register, a *part* (`docs/plugins.md`), and coredcc needs to know nothing about it.
  - Node types can be replaced and removed at run time, for graphs of compiled kinds only (`docs/replacing-node-types.md`). A graph keeps its values and links
    while a type is missing.
  - Plugins can add nodes to UberTopo's procedural graphs, and replace or remove them, while the host runs (UberTopo#101, forgedcc#187). The guide is forgedcc's
    `docs/plugins/graph-nodes.md`. What is left is a trial in which a model writes a node from the guide alone.
  - **A saved document may need a plugin.** Without it, the document still opens and saves without losing anything, but the object shows an error that names
    the missing node type. The document doesn't contain the plugin's source, because opening a file would then run native code from it.
- **What they are for:**
  - Agents implement missing functionality quickly, when they need it. What proves useful can then be added to
    UberTopo's API.
  - Agents manipulate a mesh directly, at a very low level. Scripts don't do fine-grained topology editing (forgedcc
    `docs/research/2026-12-22-script-geometry-api-gaps.md`, §7, "The owner's answers"), so plugins are where that
    work goes.
- **How they are built:**
  - coredcc gets an API that takes a path to a plugin's sources and compiles them.
  - It compiles them with the compiler that built the host. A plugin then uses the host's C++ API directly, and no
    intermediate C API is needed.
  - Kits register build handlers with that API, UberTopo's for example, for plugins built against them.
- **Lifetime:** a plugin can be unloaded or replaced.
- **Permission:** models don't have to ask before they use plugins (the owner, 2026-12-25, in `forgedcc-agent-harness`).
  The headless mode and the MCP server get no approval step.
- **Left for its design,** in the owner's example: how coredcc finds compilers, CMake and the rest. This session
  adds one: what becomes of the commands, types and undo records a plugin registered when it is unloaded or
  replaced.
- **An experiment shows that it works** (2026-12-25, forgedcc#105, `docs/research/2026-12-25-cpp-plugin-experiment.md`). An UberTopo
  operator was compiled, loaded into a running forgedcc and replaced, and the steps of both versions were undone and redone.
  - Its answer to the question above: the code of an unloaded plugin stays in the process (about 220 KB a load), because undoing one of
    its steps crashes without it.
  - coredcc would need a way to replace and remove a command. Last-used values also have to survive a command whose inputs changed.
  - Compiling takes 6 to 12 seconds for one plugin, and is the slow part. Loading takes milliseconds.
  - Not tried: MSVC, Debug builds, types of blocks or nodes from a plugin, and loading through the headless mode.
- **From the headless mode's plan, for that design:** a plugin's commands work through the remote protocol without a
  change to it. After a crash the plugins have to be loaded again before the document is.
- **What already fits it:** an UberTopo operator is a plain C++ function with a thin command (UberTopo
  `docs/procedural-decisions.md`, PD-005). That is also the shape a plugin adds, and the shape its work keeps when
  it moves into UberTopo.
