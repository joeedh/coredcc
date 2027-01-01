## 7. UberTopo as the kernel

### The vocabulary comes first
The first draft assumed "Boolean" is a command on a complex. It isn't (§2). An agent has two ways to model,
and the document must hold both:
- **Direct editing** of a complex through `Editor<C>`.
- **A CSG tree** over immutable exact operands, whose solid is derived.

What that means for the document:
- Block types for a complex in each coordinate type, for a CSG tree and for its operands, each with
  `serialize` over UberTopo's own formats.
- A derived solid is a result to show and to query. Editing it means copying it into a complex first, and
  whether that is supported is UberTopo's to say.
- A task such as "union a box with a cylinder tilted 30°, then extrude a face of the result" can't be done
  today: a leaf is placed by axis permutations only, and a result can't be edited in place.

So Track B starts by writing down what an agent can build with UberTopo as it is, and choosing the first
tasks from that, not from what a general modeler offers.

### Then, in order
1. **The adapter:** the `delegated-undo` branch finished and on master, with what its follow-up plan needs
   from coredcc. Generalized from `double` to the three coordinate types.
2. **Saving:** `serialize` for each block type.
3. **Capabilities:** `Spatial` for picking, and the render-geometry capability, through a tessellator that
   follows curved carriers to a tolerance and reports what changed.
4. **Operators and queries** as coredcc commands: primitive solids, the edits the first tasks need, and
   queries (counts, bounds, validity, measurements, regions and shells). Sets go in and out as list values.
5. **Procedural authoring** is evaluated by UberTopo's own graph evaluator, not by coredcc's (decision 10).
   - People edit its graphs as coredcc `GraphDef`s, and no second graph editor is built (decision 11). They are
     of a compiled kind, as shading networks are, and a bridge translates them for UberTopo's evaluator.
   - Running a generator works without coredcc: only authoring links it (decision 12).
   - It is not in the first slice. Its design is summarized under "Procedural generators" below.
6. **Patch surfaces:** B-spline and analytic surfaces, trimmed faces, and edges that are the intersection of
   two surfaces. See "Patch surfaces" below.

UberTopo needs no bindings of its own so far. Scripts reach it through commands and datapaths, the same surface
the UI uses. It may get a TS binding API if one becomes necessary (the owner, 2026-12-22). forgedcc found that
scripts' batch edits and bulk reads of complexes need none (forgedcc
`docs/research/2026-12-22-script-geometry-api-gaps.md`, §10).

### Procedural generators (UberTopo's design of 2026-12-20)
Read at UberTopo `a94828c`: `docs/design/procedural-generators.md`, `docs/design/procedural-core.md`,
`docs/procedural-decisions.md` (PD-001 to PD-009) and `docs/plans/procedural-tasklist.md`. The details below are from
UberTopo `9ebcf9f` (2026-12-24), and which plans are built is from `95522a9` (2026-12-28).

- **Status:** a draft. The owner accepted the set of generators and their order. The lists of nodes are
  proposals. Of the tasklist's eleven plans, the first eight are built and merged (2026-12-28), up to the vegetation
  stand (G4). The others aren't written.
- **Design the procedural system for general use.** Outdoor environments will use the system first. Do not let the
  system's nodes, evaluator or placement record assume an outdoor environment.
- **Decided by the owner** (2026-12-20, as UberTopo recorded it):
  - Five generators, in this order: a simple building (G1), barriers and power lines (G2), a terrain tile with
    one road (G3), a vegetation stand (G4), a small fenced site (G5). Then the straight skeleton, then water.
  - Generators build in `Lattice` coordinates, which keeps Booleans possible on what they make.
  - A group's randomness comes from a seed input, so equal group instances can share cached results.
  - A building's interior is empty, with one region per storey.
  - Fastening and mating are one op.
  - The skeletal system is coredcc's (decision 14, §6).
- **UberTopo's order of work** (its tasklist):
  1. Move the road builders out of `curves/`.
  2. The bridge spike: from a `GraphDef` to IR text to a result, then the same text run without coredcc. This
     is the first test of decisions 11 and 12.
  3. The evaluator's core, then the placement record (instances, assemblies and joints in one structure).
  4. G1 to G5, one plan each, then the straight skeleton and water.

**What it needs from coredcc**
- **Nothing before the bridge spike.** forgedcc's boundary report (§3, reviewed here on 2026-12-16) found the
  bridge possible on `graph/` as it is, by reading. `GraphDef::topology()` works for a
  compiled kind, which the report hadn't checked (coredcc `docs/embedding.md`, tested since 2026-12-16).
- **The bridge spike worked and needed nothing from coredcc** (UberTopo's
  `docs/plans/2026-12-23-bridge-spike-outcome.md`):
  - A test graph, a fence over three frames, gives the same body and state through a `GraphDef` and from its text in a
    program without coredcc, with gcc, clang and cl. This is what decisions 11 and 12 rest on.
  - The graphs of G2 and G3 can be written down and translated. They weren't run.
  - Moving nodes into or out of a group changes the ids of what they make, so an override that names an element by its id
    loses it.
  - It noted two things coredcc lacks and asked for neither: commands to copy, paste and group nodes, and enum sockets.
    coredcc's task list has them ("Tracked, without a plan yet"). Enum sockets are built since (below).
- On 2026-12-23 **the owner answered the spike's three questions,** and UberTopo recorded the answers as PD-010 to
  PD-012:
  - **Lists of records** (road lanes, profile corners) get list parameters. An entry that has a number linked to
    another node stays a node of its own. Built with the evaluator's core.
  - **An enum can be an input of a group.** coredcc has enum sockets since 2026-12-24 (§14, Track A). UberTopo's use of
    them is merged (UberTopo#14, 2026-12-24).
  - **The samples of large terrain are kept outside the text,** which names them by their hash. As text they reach the
    limit at about 350 × 350. Running such a graph then needs the data as well as the text. Built with the
    evaluator's core, up to 4,096 × 4,096 samples.
- **The evaluator's core is built** (merged 2026-12-24; UberTopo's `docs/plans/2026-12-23-evaluator-core-outcome.md`):
  - A graph that lays out the windows of a facade is made in a document and written as text. A program without coredcc
    reads the text and gets the same hash.
  - It adds list and grid parameters, tables of rows, `switch`, and a cache with a limit.
  - It asked two things of coredcc. Edits of a stored list that no longer fits its type are refused since coredcc
    `4a895c4`. Payload sockets registered by name at run time were built with the enum sockets.
- **The placement record is built** (plan 4, merged 2026-12-24 as UberTopo#13; its
  `docs/plans/2026-12-24-placement-record-outcome.md`):
  - A part is made once, as a prototype with named connectors, and placed many times. An instance is a row of a table.
  - A reader for hosts lists the instances with their matrices, and reports parts that no longer meet at their
    connectors.
  - An unchanged run with 1,000 poles in each of two lines takes under 0.2 ms. A changed run over 100,000 rows takes
    roughly 0.2 to 0.6 s for each op.
  - It needed no change in coredcc. What showing the instances needs is below ("Instances").
- **The simple building (G1) is built** (plan 5, merged 2026-12-24 as UberTopo#15; its
  `docs/plans/2026-12-24-simple-building-outcome.md`):
  - A graph turns an outline, a number of storeys and a few sizes into a finished body with walls, windows, a door and
    a roof. It runs from its text without coredcc, with an equal result.
  - With 3 storeys a first run takes 9 ms and an unchanged one 0.2 ms.
  - forgedcc shows it since 2026-12-25 (below). It asked nothing new of coredcc.
- **G2, G3 and G4 are built and merged:** barriers and power lines (2026-12-25, UberTopo#18), a terrain tile with a road
  (2026-12-26, UberTopo#28), and a vegetation stand (2026-12-28, UberTopo#43). Each has an outcome in UberTopo's `docs/plans/`.
  forgedcc draws what they make, with repeated parts as copies. The small fenced site (G5, plan 9) is next.
- **Known additive work, with no date:** a group instance that stays on a pinned version of its definition.
  Today an instance always follows the latest one. G5 is the first generator that calls groups.
- **Old graphs are upgraded when they are read.** A graph kind can have a function for that (coredcc#33, 2026-12-30;
  `docs/embedding.md`, "Upgrading old graphs"). It takes the place of A6's stage G6, which had one for each node type.
  UberTopo is its first user (UberTopo#86, 2026-12-30; plan `2026-12-30-graph-migrations.md`). So an op in saved graphs
  can change now, with a higher version and, for most changes other than additions, a short step. UberTopo's guide is
  `docs/design/procedural-migrations.md`. Only documents are migrated, not graph texts. forgedcc's part, telling how many
  nodes were changed, comes with the first op that changes.
  An old graph may give another result, but it still has to load (the owner, 2026-12-30).
- **Not coredcc's:** iteration over elements. `graph.foreach` doesn't belong to compiled kinds, so UberTopo has
  a node of its own (`group.map`).

**What it takes to see a generator's output**
UberTopo's tasklist lists the work of showing that output as later and not approved. The tasklist wants the work done
before anyone can look at G1 in forgedcc. Three pieces were missing when each was checked in code on 2026-12-20, and a
fourth was found on 2026-12-24. Since then the second was built, as far as straight edges need, and coredcc's parts of
the third and the fourth:
1. **A block that holds a `Lattice` complex.** UberTopo's adapter registers the `double` complex only
   (`dcc/complex_api.h`: "Only C = double"). Track B's step 2 already asks for the three coordinate types.
   - Output is derived and stays in the evaluator's store. No tree or road segment is ever a block (the boundary report).
   - **Decided by the owner** (2026-12-24, UberTopo's PD-031 to PD-034; its plan `2026-12-24-generated-output.md`):
     - One saved block for each generated object. The file holds only its recipe: which graph, and which output.
     - The boundary report had a Transient block here, and gave no reason for it. After a load, the object would point to
       a block that isn't there.
     - The first building is drawn as one mesh. Instances come later, in the same block.
     - A graph that fails shows nothing, and the block says which node failed and why.
     - **Built** (2026-12-25): UberTopo#21 and forgedcc#101 are merged (forgedcc's
       `docs/plans/2026-12-25-generated-output.md`). It needed nothing new from coredcc.
     - **Open:** what shows the tiles of a large world.
   - The session `forgedcc-procedural` made **two requests of coredcc** on 2026-12-25. The two requests can wait, and
     they have no plan yet:
     - A function that a host sets and coredcc calls before it evaluates a scene. Without it, a script that picks after an
       edit gets the answer for the last update, and the block's state says so.
     - Calls for graphs that take a group's inputs by name. A script has to use numbers now.
2. **Render tessellation (B3).** Its first half is built (UberTopo `0ae8701`, its plan
   `2026-12-20-b3-render-geometry.md`), and is enough for a building with straight edges.
   - The second half, a finer tessellation of curved faces, has no plan.
3. **Instances.** G2 onward makes placement records: a prototype, a transform, a mirrored flag and attributes.
   G4 makes them in large numbers.
   - forgedcc's renderer plan of 2026-12-17 doesn't mention instances.
   - **Decided** (decision 15): instances reach a renderer through coredcc's capability, as a list of
     transforms over a prototype's mesh. By §3's rule this belongs below the host, since Unreal draws
     instances too and would read the same list. A mirrored instance reverses winding, which the list has to
     say.
   - **coredcc's part is built** (2026-12-24, [its plan](../2026-12-24-render-instances.md); how to use it is in
     [render-instances.md](../../render-instances.md)):
     - A block gives a few meshes, and a list of transforms over them. Blocks that use the same part share its mesh.
     - Each instance has a key of 128 bits, which stays the same when its place in the list shifts. A click or a box
       selection gives that key.
     - A matrix is enough for mirroring, so there is no flag.
     - Attributes for each instance are left out until a material can read them.
   - **What is left** (section 8 of that plan): UberTopo's block for generated output gives its placements through it,
     and forgedcc needs a plan for drawing them.
   - **What forgedcc's renderer session said** (2026-12-20, from reading its code; nothing measured):
     - Nothing in the renderer's design blocks instances. Objects already share meshes, and the shaders read
       each object's record from one buffer by instance index.
     - It takes a transform's mirroring from the determinant's sign, so it doesn't depend on a mirrored flag.
     - Large numbers need work there: each object has its own CPU record, id, draw item and shadow-caster
       entry. The cut view works object by object.
     - forgedcc's renderer session asked for three things in the plan for the instances capability. Each instance can
       be picked by itself, and keys show what changed. A material can't read attributes per instance yet.
4. **Several materials in one mesh.** A building has brick, glass and a roof, and G1's bodies keep a material for each face.
   - **coredcc's part is built** (2026-12-24, [its plan](../2026-12-24-mesh-materials.md); how to use it is in
     [mesh-materials.md](../../mesh-materials.md)): each triangle has a material number, and the block names the numbers
     (`brick`, `glass`). `GeometryBuffers` gives a renderer the triangles sorted by material. The mesh of an instance
     can have several materials too, and scripts can give them.
   - **The host decides which material a name refers to** (the owner, 2026-12-24). A generator needs no document, and
     a building gets other materials without being made again.
   - **forgedcc's part is built** (2026-12-25, its `docs/plans/2026-12-24-object-materials.md`; the guide is its
     `docs/materials.md`). A name means the first of these that exists: the material given for it on the object, the one given
     on the object's data, the document's only material with that name, the object's or its data's single material.
   - **What is left:** UberTopo's block for generated output gives its bodies' numbers and names. Complexes modelled by hand
     have no names yet, and nothing is planned for them.

**What else follows**
- **An agent authors a generator as it does a shading network** (milestone 3): it edits a `GraphDef` from a
  script and runs a command. No new script surface is planned.
- **Input from the document** (a curve someone drew, a complex) goes into a run as a snapshot with its content
  hash, not as a block id (the boundary report, §3).
- **Parameters are inputs of a run,** not part of the IR, so dragging one translates nothing again.
  `structureVersion` and `contentVersion` already tell the two kinds of edit apart.

### Patch surfaces (UberTopo's draft of 2026-12-20)
Read at UberTopo `a94828c`: `docs/design/nurbs-surfaces.md` (draft v0.1) and
`docs/research/surface-intersection.md`.

- **Status:** a design, not reviewed by a fresh agent and not yet approved as a whole. The owner's direction
  and three acceptances in it are recorded there.
- **The owner's direction** (2026-12-20, as UberTopo recorded it):
  - An edge between two trimmed patches stores which branches and cuts of the intersection it is. Its curve is
    evaluated on demand, to a precision the user chooses. No high-degree polynomial is stored.
  - Importing NURBS is likely: STEP and IGES, with UberTopo's own readers, at the end.
  - Intersection is needed for later procedural work.
- **What the design adds:**
  - B-spline surfaces (non-rational first), and cylinder, cone, sphere, torus and surface of revolution as
    kinds of their own.
  - A third class of face, "parametric", for a face that projects onto no axis. It is the largest change.
  - The intersection edge, tolerant edges for faces that only nearly meet, and the operators intersect,
    imprint and trim.
  - The design returns a refusal as data. The data is a status that holds a named reason, the place where the operator
    refused and how close the operator came to succeeding. Generators and agents can act on it.
- **Not in it:** curved Booleans. Booleans stay polyhedral (UberTopo's DEC-022), so the example above of a
  tilted cylinder as a Boolean operand still can't be done.
- **Its order of work:** analytic pairs; a plane against a heightfield; B-spline surfaces and parametric faces;
  intersection of patches that cross cleanly, with imprint and trim; declared tangent contacts; singular cases
  and rational surfaces; the STEP and IGES readers.
- **The patch surface design meets the procedural work at water** (the tasklist's plan 11). Water needs shorelines,
  and the second step in the design's order of work (a plane against a heightfield) provides them. Nothing in G1 to G5
  needs it. Which generators need intersection first is open there (OI-NS-6).

**What it means outside UberTopo**
- **UberTopo's design asks nothing of coredcc.** The whole design works without coredcc. As this session reads it, the
  render-geometry capability already carries what a curved face needs: positions, normals, the `face` role and changed
  runs.
- **§8's "coarse stand-in" needs another look** when the parametric face is planned. Its triangulation is
  refined until a certified bound is met, so it is no longer coarse. B3 is still what gives a renderer a mesh.
- **The agent's vocabulary** (Track B's step 1) grows by trimmed surfaces. A command returns a refusal as a
  value, and list and struct values (A2) can carry it.
- **forgedcc** gets import commands for STEP and IGES that call UberTopo's readers, and a setting for the
  precision. §4 had all import in forgedcc; these two readers are UberTopo's by the owner's direction.
- UberTopo may add interval arithmetic to **litestl** (UberTopo's OI-NS-3). That change would need a litestl PR, and
  every host would have to bump its pin.
