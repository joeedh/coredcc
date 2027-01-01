## 11. Kits

### The problem
Unrelated workflows share a great deal of code and must not share a frontend. Some run in forgedcc and in Unreal.

### Three separate ideas
1. **A kit is code that registers things.** It has a manifest (id, version, what it depends on, what it
   needs from a host) and a registration function.
   - It registers into the per-Runtime registries: block types, attachment types, commands, tools, node types,
     structs, property sheets, schemas and migrators.
   - Each registration is tagged with its kit's id. Files record which kits their blocks came from, so a
     load can name the kit that is missing.
2. **A kit has parts.** A portable part, and parts for a host: for forgedcc (render passes, shader nodes,
   editors in TS), for Unreal (actor adapters, panels). A host loads the parts it can serve.
   - What a part needs from the host is declared, a GPU device for example. sculptcore's brushes run as GPU
     compute, so that part of a sculpting kit is a forgedcc part.
3. A **profile** defines the content of a workflow's frontend. The profile names the kits it uses and which commands, tools and
   property sheets appear. The catalog an agent sees is filtered by it too.

### The rule that prevents clutter
**Loading a kit adds no UI.** UI appears only through a profile that names it.
- A *library* kit (UberTopo's procedural authoring, say) has no profile. Others build on it.
- A *workflow* kit (the level editor, the test-environment tool, the modeling tool) depends on library
  kits and supplies a profile.
- Data is never filtered: a file made in another workflow loads, with placeholders for what isn't installed.

### Two levels of selection
- **Distribution, at build time:** which kits a product ships. faberforge's `distributions/` does this now.
- **Profile, at run time:** which workflow the window shows, within a distribution.

### Where it lives
- **coredcc** provides the registry, the manifests, the ownership tags and the coredcc part of a profile (the kit
  set and the visibility of commands, tools and property sheets).
- **Each host, for now:** menus, keymaps, editors and screen layouts. coredcc has no registry for any of them.
  - Moving menus and keymaps into coredcc, so that they are portable too, is a design question of its own.
    `menu` is a reserved layout node, and nothing is planned for keymaps.
  - Until then a profile has a portable half and a host half, and a workflow in Unreal brings its own menus.
- **Each host:** finding and loading kits. forgedcc maps a profile to path.ux screens; Unreal maps it to an
  editor mode.

### Limits to accept at the start
- **Native kits are linked in,** because interfaces don't cross binary images. A distribution is a build.
- **Script kits load at run time,** in script hosts only. Today a script can't provide a block or attachment
  type.
- **A renderer is not portable.** A workflow that needs rendered images in both hosts (a drone's camera) uses
  each host's renderer through its own part.
- **Unloading is deferred.**

### When
The registration function, the manifest and the ownership tag are the first thing built, before UberTopo's
adapter or forgedcc register anything. They are small. Retrofitting ownership onto registries that are already
full is the expensive order. Profiles come with the window.

### Naming
The unit is a **kit** (owner, 2026-12-01): `Kit`, `KitDef` for its manifest, a kit id. The request called it an
addon. The plan is A1: kits (retired plan 2026-12-01-a1-kits), built on 2026-12-01; [kits.md](../../kits.md) describes
what exists: loading, owners, strict mode and kits in scripts. Profiles and a file's list of kits don't yet.
- "Addon" stays what coredcc's documents already use it for: the N-API `.node` file.
- "Extension" stays the Runtime's (`Runtime::ext`).
- `docs/naming.md` records all three.
