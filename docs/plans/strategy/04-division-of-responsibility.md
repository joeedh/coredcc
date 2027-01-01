## 4. Division of responsibility

| Concern | Owner | State today |
|---|---|---|
| Containers, bindings, attribute columns, byte IO | litestl | exists |
| Blocks, references, files, placeholders | coredcc `lib/` | exists |
| List, struct and bytes values | coredcc `props/` | exists (step A2) |
| Schema serializer: field types, encoding, migration | litestl `io/record.h` | exists (step A5) |
| Schemas in library files: references, chunks, placeholders | coredcc `lib/io` | exists (step A5) |
| Custom properties on any block | coredcc | exists (step A5) |
| Properties, datapaths, commands, undo | coredcc | exists |
| Dependency graph, graph definitions | coredcc `graph/` | exists, with compiled kinds for shading (step A6); no upgrade hook |
| Objects, transforms, scenes, picking | coredcc `scene/` | exists |
| Render geometry as a capability | coredcc `scene/` | exists (step A3) |
| Drivers | coredcc `drive/` | exists, object channels only |
| Animation | coredcc, a new optional module | to build, later (§6) |
| Skeletons, poses and their animation curves | coredcc (decision 14) | to design, later (§6) |
| Deforming geometry by a pose | UberTopo, which takes the pose as plain data (decision 14) | to design, later |
| Tools, gizmos, overlay DrawList | coredcc `tool/`, `draw/` | exists |
| Property-sheet layouts | coredcc `layout/` | exists |
| Menus, keymaps, editor ids | coredcc `layout/` or the host (§11) | don't exist |
| Kit registry, manifests, profiles | coredcc | registry and manifests exist (step A1); profiles to build (§11) |
| Materials, lights, cameras as neutral blocks | a portable kit, `render` in forgedcc's `kits/renderkit` | exists (step C3) |
| Modeling kernel, exact Booleans | UberTopo | exists |
| Kernel as blocks and commands | UberTopo `dcc/` | exists on master, `double` only |
| Modeling operators and queries | UberTopo | first ones exist (§14, Track B step 4); most to build (§7) |
| Render tessellation of a complex | UberTopo | exists over its face triangulation; finer curved faces to build (§7) |
| Procedural authoring | UberTopo, with its own graph evaluator; graphs edited as coredcc `GraphDef`s (decisions 10, 11) | the evaluator, its bridge and the first generator, a simple building, are built (§7, "Procedural generators") |
| Patch surfaces, trimming, intersection edges | UberTopo | draft design, not approved (§7, "Patch surfaces") |
| Reading STEP and IGES | UberTopo, with its own readers; forgedcc's import commands call them | last step of the patch-surface work |
| Instances: the list of them, for any renderer | coredcc's render-geometry capability (decision 15) | exists: the list, shared meshes and picking (2026-12-24, [render-instances.md](../../render-instances.md)) |
| Drawing instances | each host's renderer | nothing exists; forgedcc needs a plan (§7) |
| Renderer on webgpu.h, PBR, the page's player | forgedcc | renderer exists, headless (§8); the player to build |
| Shading networks: node types, compiler | forgedcc | exists, with images and UV sets (C4, C4b) |
| Project file: the library, large data, host sections | forgedcc | to build |
| Import and export (glTF and others) | forgedcc | to build |
| Window, panels, editors | forgedcc, in TS on path.ux | to build (§12) |
| Loading kits, distributions | each host | to build |
| Headless mode with a remote protocol, later an MCP server | forgedcc | the headless mode exists; the MCP server to plan (§10) |
| The agent harness and its tasks | forgedcc | put off for now (§10) |

### Checking the rule against Unreal
An Unreal build replaces the host half and runs the same lower-half code as forgedcc:
- Unreal renders, owns materials, owns undo (`UnrealHistory`) and draws the UI.
- A workflow kit's portable part (block types, commands, graph nodes, tools, property sheets) runs unchanged.
- This is why the datablock, its serialization and the kit registry can't be forgedcc's: a kit that defines
  a block type in forgedcc terms could not load in Unreal.
- **It also applies to materials, lights and cameras.** If they were forgedcc's block types, a level made in
  forgedcc would open in Unreal with placeholders where its material slots point. So their identity and plain
  parameters are neutral blocks in a portable kit. forgedcc attaches a shading network to a material; the
  Unreal host maps the same block to a `UMaterial`.

### Two points where this differs from the request
- **"Faberforge would provide a datablock type."** It should not. coredcc's `lib/` is already that type, with
  a file format and tests, and the alternative in the request ("blocks support custom data and coredcc stores
  animation and drivers there") is what exists: attachments, and the `DriverList` block.
- **"The schema serializer lives in litestl."** It does, as a prototype (§2). Draft 2 proposed building the
  schema layer in coredcc instead. The owner decided otherwise: litestl's serializer is extended, or rewritten
  there if that is cleaner, and coredcc builds on it (§6).
