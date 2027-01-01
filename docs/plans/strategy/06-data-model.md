## 6. Data model

### Blocks
- Every persistent thing is a coredcc block.
- **A block counts as geometry if it implements the render-geometry capability** (§8). The block does not have to come
  from UberTopo. A complex, a plain triangle mesh (a 2M-triangle scan from glTF) and later a sculptcore mesh are all
  blocks that an object references as its data.
- **Materials, lights and cameras** are neutral blocks in a portable kit (§4).
- **Large data stays out of the library section.** A save is one buffer, and a load is bounded. Images and
  other large blobs are sections of the project file, or external files, that a block refers to. forgedcc's
  project file is a container around the library section.

### Values: lists, structs and bytes
`PropValue` has scalars and small vectors only. Three things in this strategy need more:
- commands that take or return a set (the faces to extrude, the shells of a complex);
- custom properties and node parameters that are lists (a color ramp's stops);
- schema fields that are arrays, nested structs or blobs.

**Built** (§14, Track A step 2). The rest of this section is the reasoning from before.

So an early coredcc step is to give `props/` list, struct and bytes values, through `coerce`, the wire tags
and the TS conversion. It is a change to the core. Until it lands, a command works on the current selection,
and a query returns text.

### Schemas in files
What exists already: bag payloads load by name and keep unknown entries. What a schema in the file adds:
- names are written once per type, not once per record;
- a block whose kit is missing can be read and listed by tools and agents, not only round-tripped;
- migrators can rewrite a generic tree of values before the type sees it.

The owner decided on 2026-12-01 to split the data model into **two layers:**

*litestl `io/`: the general serializer.* It knows nothing of blocks.
- Field types, the schema's own encoding, the packed data, and the generic tree of values that `binfile.h`
  already sketches (`StructData`).
- What the prototype lacks and coredcc needs:
  - dynamic arrays, which abort today, and blob fields;
  - names of any length, in place of 508 bytes each;
  - a hook for references. A pointer field is written as a raw address today. The client must say what a
    reference becomes in the file, since for coredcc it is an index into the payload's reference table;
  - comparing a file's schema with the program's, and the migration levels below;
  - errors returned, not `abort()`, and a budget for hostile input. coredcc's loader takes damaged files and
    bounds what they may allocate;
  - its own namespace. It is in `sculptcore::io` now.
- **Extend or rewrite** is decided in that step's plan. sculptcore calls only the header and primitive half
  of `BinFile`, and nothing but a test uses the schema half, so the schema half can be replaced without
  touching sculptcore. A wholly new system, with sculptcore migrated later, is allowed.
- The work is a litestl PR, made from the submodule checkout of the session that needs it (§14).

*coredcc `lib/io`: schemas in library files.*
- A schema chunk in `CDCCLIB`, which moves to version 2. Version 1 files still load.
- Block and attachment types declare a schema. A property bag maps onto one, so bag payloads get schemas with
  no change to their providers.
- **It is opt-in, a third payload shape** beside free bytes and bags. New types use it. Existing providers
  (`GraphDef` among them) keep their format until someone moves them; their payloads stay opaque to tools.
- References, type aliases and placeholders stay coredcc's.

**Two type systems result, and that is accepted:** litestl's field types for storage, and coredcc's
`PropValue` for the API. coredcc maps one onto the other in one place. Draft 2 tried to avoid this by
making a schema a table of property definitions, which would have kept the serializer out of litestl.

**Shared by both layers:**
- **A blob field** (a UTCX complex, a CSG tree) carries its own format tag and versioning. UberTopo keeps
  migrating its own formats.
- **Migration, tried in order:**
  1. By name, with no code: a new field takes its default, an unknown one is kept, a changed numeric type is
     converted when nothing is lost.
  2. Aliases for renamed fields, next to coredcc's `TypeAliases` for renamed types.
  3. Migrators registered per type and version, over the generic tree. Kits register their own.
  4. A missing type becomes a coredcc placeholder that keeps its schema and bytes.
- **The schema is declared separately from the datapath struct.** Datapath members are an API, with computed
  members and setters with side effects, and reshaping the API must not change files.

### Custom data, drivers, animation
- **Custom properties:** a built-in attachment type that holds a property bag, reached by a datapath. A bag's
  definitions come from code today, so user-defined ones are stored with it, which the schema chunk gives.
- **Kit data on blocks:** attachments, which exist.
- **Per-element data:** attribute columns, which UberTopo has and saves.
- **Drivers:** exist for object channels.
- **Animation:** a new optional coredcc module, an `OverrideProvider` asked before drivers.
  - Optional, because in Unreal Sequencer owns animation.
  - The real design work is driving any property by datapath, not only object channels. Materials and lights
    need that, and so do drivers.
  - Animation is not a first priority, and nothing in the first slice waits for animation.
- coredcc also owns **the skeletal system**, and UberTopo owns the code that deforms geometry (decision 14). The owner
  said the exact system is designed later.
  - UberTopo reads "skeletal system" as skeletons, poses, animation curves and their editing. The owner did not say
    this; UberTopo interpreted the term that way.
  - UberTopo's deformation code can't link coredcc (decision 12), so a pose reaches it as plain data: joint
    transforms and weights, say.
  - A procedural assembly takes its joint motion as an input of a run (§7). The skeletal system is one thing
    that supplies it, and a simulation is another.
  - This strategy places it with milestone 6, since it needs animation curves. The owner hasn't said when.

### Undo
UberTopo's `datapath-undo` plan asks coredcc for undo modes per member, undo groups, preflight slots,
roll-forward and an interactive write slot. That was coredcc work on Track A, and it is done (§14, step 4).
