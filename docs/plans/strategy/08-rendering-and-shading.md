## 8. Rendering and shading networks

### Render geometry
- The renderer reads geometry through a capability that any block may implement: triangles, normals and the
  attribute layers a material asks for, with a report of what changed. coredcc's architecture plan defers this
  as `Triangles` and `Attributes`; this strategy needs it early.
- It sits below the host because UberTopo implements it, and a portable kit may too.
- **What the renderer needs of it** (forgedcc's C2 plan, "For forge-planner"; step A3 starts from this list):
  - triangles as `uint32` indices into per-corner or per-point arrays;
  - positions and normals in the block's own space;
  - attribute layers asked for by name, with a default fill where a block has no such layer;
  - local bounds;
  - a version per block, and the ranges that changed since a given version, or "all";
  - callable on the JavaScript thread. The renderer copies what it needs.
- **The renderer uses it** since 2026-12-21 (forgedcc `docs/plans/2026-12-21-render-geometry-source.md`): it draws
  any data block that gives render geometry. C2's own triangulation of UberTopo's complex is gone.
- **UberTopo plans one shared cache of face triangulations** (`topo::TessCache`; its UV plan,
  `docs/plans/2026-12-02-uv-generation.md` §4.3 and §14, at UberTopo `3b6b760`; built since, as `topo/tess_cache.h`).
  UberTopo's implementation of the capability reads it. This is the plan after A3's requests of 2026-12-02
  and a review in UberTopo:
  - **One cache, one owner** (the owner decided UberTopo's OI-UV-5, 2026-12-02). In `dcc/` the block owns it
    and is its only updater. Its spatial index, the render source and `FaceBvh` read it. `FaceBvh` keeps the
    per-tree bounds, tree count and bounds-changed signal coredcc uses.
    - **The owner revised this on 2026-12-04** (UberTopo `b34ad0e`, the UV plan's §4.3, W1c and §13). By default there
      is one shared cache. A plan that makes a second copy of a face's triangles has to state a reason. `FaceGrid`
      moves to the cache too, and UberTopo deletes the copy that the frozen caches kept. The type is
      `topo/tess_cache.h`; the editor owns the instance, which in `dcc/` is the block's one cache.
    - `changed_since` and the per-face box and normal (W1b), and the readers' move (W1c), are scheduled in
      UV phase 3, before the UV API, and wait on nothing.
    - **W1c is built** (UberTopo `6ff65fd`, 2026-12-04, as that session reported): `FaceBvh::bounds()` and
      `BvhUpdate::bounds_changed`. coredcc's `Spatial` needs no more than these: it asks a block for one box,
      `localBounds()`, and asks again only after `invalidateData` names positions or topology.
    - Nothing A3 asked for changes.
  - **One owning thread,** which runs every update and takes every copy: the thread coredcc calls the
    block's slots from. A copy, once taken, is never disturbed by a later update.
  - **An entry per face,** found through a per-face table: its corner positions, its triangles as `uint32`
    corner indices local to the face, and a corner-to-coedge map for straight-edged faces.
  - **No stored block-wide offsets.** A face whose corner count changes would shift every later face's
    offset. The cache numbers faces on demand, and a consumer that keeps a numbering (an index buffer) learns
    which faces' counts changed.
  - **"Changed since"** takes a generation the reader keeps, so several readers can ask. It lists rebuilt,
    new and deleted faces, and only real changes: an attribute write reports nothing.
    - It answers "all" after a full rebuild or drop (a Boolean, a tolerance change, compaction). An ordinary
      undo gives an exact list.
    - It is a later work item (W1b) than the cache. Until it is built, a reader is told "all" each time.
  - **The cache's stamps do not cover attribute columns,** so after a UV edit a reader re-sends one layer and no
    indices.
  - **Curved and surfaced faces** keep their straight triangulation, flagged as a coarse stand-in. B3's
    tessellation is a second layer beside it, read where it exists.
- **What this means for A3:**
  - The capability's changed ranges are in block-wide arrays, and a face that changes its corner count moves
    everything after it. The capability must let an implementation report "from here to the end", or "all".
  - Choosing between B3's layer and the stand-in happens inside UberTopo's implementation. The renderer
    sees one mesh.
  - A straight-edged face's render mesh is exactly its triangulation, the same on every machine. UV quality
    is judged on those triangles, so what is judged is what is drawn.

### Renderer
- **The renderer uses webgpu.h as its GPU interface,** and Dawn implements that interface (§5, "The window"). We don't
  have to design an interface of our own first.
- **The renderer takes ideas from sculptcore's `gpu/` layer and copies none of its code** (spike S4; the owner
  accepted this, §16). Its backend is wgpu-native and has no texture layer yet.
  - The ideas: retained draw lists with an id and a version, bundles built from them, dirty-range uploads,
    bindings grouped by how often they change, and attribute requests by name.
  - They are rewritten in the renderer, above webgpu.h.
- **Offscreen first.** The first target is an image file.
- **A render world:** the renderer draws an extracted copy of the scene (evaluated transforms, render geometry,
  materials, lights). UberTopo's copy-on-write columns are atomically reference-counted, so the mesh side of that copy
  is cheap, and safe to read across threads once it is taken. The thread that owns the scene takes the copy (§5,
  "Threads").
- **Basic PBR:** metallic-roughness with GGX, sun and point lights, one shadowed sun, image-based lighting,
  tone mapping.
- **Extra outputs:** depth, normals and ids, for picking and for agents (§10).
- **Overlays:** coredcc's DrawList. The test app's TypeScript renderer is the reference.

### What C2 built
The offscreen renderer exists (forgedcc `7b9635d`, 2026-12-02; its record is forgedcc's
`docs/plans/2026-12-01-c2-offscreen-pbr.md`, "Outcome"). The figures below are that session's, not checked here.
- **From a script:** under plain Node, a script builds a document and calls `forgedcc::render(host, settings)`.
  - It writes the picture (PNG), depth and normals (PFM), and the ids (raw `uint32`, with a PNG to look at).
  - It returns an id table that names each object as pointer text, with counts, times and warnings.
  - It uses the software adapter (WARP) by default, and the GPU with `FORGEDCC_ADAPTER=hardware`.
  - The camera and lights come from the call's settings until C3's blocks exist.
- **forgedcc has built all of the PBR features listed above.** The renderer also does 4x MSAA and draws up to 16 point
  lights. Shadows are one sun's, not cascaded. The optional HDR picture isn't written.
- **Ownership:** one renderer and one device for the process, made on the first render and never destroyed.
  Each document owns its extractor, render world and GPU cache, and drops them first.
- **Render world:** the extractor reads the evaluated scene's visible members through a `GeometrySource`
  interface shaped like the render-geometry capability. Its only source tessellates UberTopo's complex, keyed
  on `Complex::version()`, which the UberTopo session confirmed is safe until B3.
- **Draw lists** are one per material program and culled whole by their union bounds, so a list with one
  object in view draws all of its objects.
- **The rules hold, counted:** an unchanged frame writes 0 bytes and encodes no render bundle (it is still
  drawn and read back); one moved object writes 176 bytes; a mesh edit sends its changed range.
- **Times at 1024 by 1024, for 1 to 1,000 boxes:**

  | | Software adapter | RTX 5050 |
  |---|---|---|
  | First frame | about 1.1 s | 0.7 to 1.6 s |
  | Later frames | 31 to 82 ms | 7 to 16 ms |

  Most of a first frame is the renderer starting. C2's plan listed the software adapter's speed as a risk;
  it didn't happen.

### Framebuffer effects
What the owner asked for on 2026-12-17. This section states the owner's requirement. A forgedcc plan holds the design.

**Built** (by 2026-12-22): every stage of that plan, the cut view and subsurface scattering, as forgedcc's
`docs/tasklist.md` records under C5. forgedcc's `docs/rendering.md` is the guide for scripts. The voxel radiance
field is still for later. The rest of this section and the next is the record from before the work.
- **The owner wants a single plan for the configurable pipeline and for custom overlays** (2026-12-17). The plan
  covers the pipeline, point light shadows, area lights and a frame accumulator. The session forgedcc-1 was asked to
  write the plan the same day.
  - **The plan:** forgedcc `docs/plans/2026-12-17-renderer-pipeline.md`, which the owner approved on
    2026-12-17.
  - It adds ten proposals the owner didn't ask for, mostly for what a CAD agent needs of a render, and five
    open questions.
  - **The owner's answers, as forgedcc-1 reported them** (2026-12-17; given in forgedcc's session, not this
    one): all ten proposals are in; an area light's brightness is the user's choice of candela or nits,
    candela by default; scattering waits for C4b's image textures; accumulation stays inside one call until
    there is a window. Whether the default picture stays as it is was still open.
  - **Of coredcc it asks one thing,** for its face ids: a standard attribute name in the render-geometry
    capability for the face a vertex belongs to.
    - **The role `face`** (owner confirmed, 2026-12-17; forgedcc-1 agreed the same day): one float for each
      render vertex, a whole number from 0, with the fill −1 for "no face". A triangle's three vertices carry
      the same number, so a block whose faces share vertices doesn't answer it and isn't asked to split them.
    - The block that supplies a face number defines what the number means, and the meaning holds for the geometry
      version that came with the number. coredcc has no method that turns a face number into the face's datapath.
      forgedcc and UberTopo arrange that mapping between themselves.
    - **Built** (coredcc `c5b229e`, 2026-12-17, CI green), after the owner approved the renderer plan in
      forgedcc's session (forgedcc `3da3559`). The largest number is 16,777,215, and a given value that
      isn't a face number is refused. `docs/render-geometry.md` has the rules.
- **Its steps:**
  1. a high-level plan;
  2. a pressure test against two goals, basic PBR workflows and the rendering a CAD LLM agent might need;
  3. the results folded back in;
  4. the owner's review.
- **After the owner approves it,** an implementation plan is written and pressure-tested. Nothing is built
  before that.
- **The renderer needs a pipeline of passes that can be configured,** in place of the one fixed post pass.
- **At the least it serves:**
  - screen-space ambient occlusion, with its low-resolution pass, upsampling and denoising;
  - the passes subsurface scattering needs;
  - for CAD work, a cavity pass and a sharpening filter.
- **Later:** a system that computes a voxel radiance field.
- **What existed before the work** (read in forgedcc at `70679c1`, 2026-12-17):
  - One post pass: exposure, a tone map and sRGB encoding (`render/shaders/post.slang`). It is one pipeline
    that reads the resolved radiance, with no chain and no intermediate targets.
  - A prepass that writes linear view depth, world normals and object ids. Nothing on the GPU reads them: they
    are outputs read back for picking and agents, and the prepass runs only when one is asked for.
  - The prepass always has one sample a pixel. The main pass has one or four (`FrameSettings::samples`, four by
    default), resolved before post. An effect that reads both must handle the difference.
  - The frame's order: the sun's shadow map, the prepass, the main pass with the background drawn at its end,
    then post. forgedcc-1 confirmed this list on 2026-12-17.
  - §11 says a kit's forgedcc part can bring render passes. Nothing registers one yet.
- **Shadows were one sun's,** from one orthographic map (2048 square by default) fitted to the receivers in view
  and filtered by 3×3 taps. No cascades, and no shadows from point lights.
  - **Large objects had too coarse a map. Fixed** (2026-12-26, forgedcc#131, `docs/plans/2026-12-26-sun-shadows-on-large-objects.md`): where a
    texel would be too long on the ground, the one map is split into four of 1024 by distance, in the same memory. The setting `sunShadowSplit`
    is "auto", "always" or "never". With 10,000 objects a frame takes about 4 ms more than with one map (10 before forgedcc#134). The plan is done.
  - **Open:** the four maps aren't blended where they meet, so a shadow's soft edge can widen there in one step.

### Shadows and accumulated frames
Also the owner's, on 2026-12-17. The plan named under "Framebuffer effects" covers it.
- **Point lights cast shadows,** from shadow maps of their own. A point light already has `castShadows`, on
  by default, which the renderer ignored until then.
- **A picture can be accumulated from many samples when the user wants it,** as Blender's EEVEE does: each
  sample changes something at random and the frames are averaged.
  - The owner's example: on an area light, each sample moves the shadow map's origin to a random point of the
    light, so the average is a soft shadow of the right width.
  - It is optional. A single frame stays a complete picture.
- At `70679c1`, forgedcc did not yet have **the following features that an accumulated picture needs.** forgedcc has
  built all of these features since then.
  - Area lights. The `render` kit's `LightKind` is sun, point or environment, and a light has no size.
  - A target that keeps the running average, and a count of samples that resets when anything the picture
    depends on changes. forgedcc's plan keeps the average inside one render call until there is a window,
    and asks the owner whether that is enough (its open question 5).
  - A source of random numbers for a sample that passes can read. The configurable pipeline should give its
    passes the sample's number, since ambient occlusion and the anti-aliasing of the main pass can use the
    same accumulation.

### Custom overlays (unscheduled)
The owner's, on 2026-12-17: at some point there is to be an API for custom overlays, for visualization of
several kinds. No plan is written, and it has no place in the order of work yet; its plan comes later.
- **What it is for,** in the owner's examples: debugging, and engineering data such as strain maps and the
  state of a finite element analysis.
- **Who would use it** isn't decided. Kits and scripts are the likely callers, as agents are for the
  renderer's other outputs (§10).
- **What exists to start from:**
  - coredcc's DrawList (`docs/drawlist-format.md`): lines, points, triangles with a color per corner, and
    shapes, with depth modes. It is what tools and gizmos draw. forgedcc doesn't draw it yet; C2 put that
    with the window.
  - The render-geometry capability's named attributes (A3), which is how a value per vertex or per corner
    reaches the renderer today.
- forge-planner asked the owner two questions about overlays before any others. On 2026-12-17 the owner replied to
  forge-planner with the words "both, configurable".
  - **An overlay's author chooses whether it takes part in the material system.** A field over a surface,
    such as a strain map, can be drawn over the picture or can shade the object itself.
  - **Users and agents choose which overlays are rendered,** offscreen and in a window alike.
  - **One overlay can be rendered on its own,** through the API. An agent either combines overlays in an
    ordinary render or renders them one at a time, as it wants. Nothing about overlays is saved separately:
    this replaced "save them independently" when forge-planner asked what that meant.
- **forgedcc provides the overlay API** (owner, 2026-12-17). An overlay written against it runs on forgedcc's
  renderer, and not in Unreal. What a kit's portable part can ask of any host is the next section's.

### A render request any host answers (unscheduled)
The owner's decision on 2026-12-17, on forge-planner's recommendation: a narrow interface in coredcc, as an
item of its own, with no plan and no place in the order of work yet.
- **Why:** coredcc says what a renderer reads (render geometry, the DrawList, the evaluated scene, graphs for
  shading) and nothing about how one is asked to render. `forgedcc::render` is forgedcc's API, so a kit's
  portable part or an agent can't ask for a picture without knowing its host (§11, "A renderer is not
  portable").
- **What it is:** a request (a camera, a size, and which outputs and overlays are wanted, by name) and a
  result (images and an id table), which each host's renderer implements.
- **The request and result do not include** passes, shaders, effects' settings or GPU resources. Those stay each
  host's.
- **When:** not before forgedcc's renderer plan is approved, since that plan decides the names of the outputs
  and several of its proposals (readable data, named views, comparing two renders) are requests of this kind.

### Geometry from script objects
**Done** (2026-12-23). It was set aside by forgedcc on 2026-12-21 and handed out on 2026-12-22 (§14, "Open forgedcc
items"). A script can put geometry in a document in two ways:
- **UberTopo complexes, for geometry that is shared and saved.** forgedcc-2 built this across forgedcc, UberTopo and
  coredcc as one task. Its plan is forgedcc's `docs/plans/2026-12-22-script-geometry.md`, and the guide is forgedcc's
  `docs/scripting-geometry.md`.
  - Scripts make a complex from arrays, move its vertices, read and write its columns, walk its topology, and use the
    first operators: `box`, `prism`, `extrude` and `cutHole`.
  - It is merged as UberTopo `943f5e7` and coredcc `ee1aa47`.
- **A script's own object types** (`defineObjectType`) that carry render geometry. forgedcc draws them (forgedcc PR
  #64). A script's error skips only its own object, and a render or an edit started from inside its slots is
  refused.

**What coredcc built for it** (`docs/script-hosts.md`, `docs/render-geometry.md`):
- `script::hostGate`, by which a host refuses a render or a command started from inside a script's slot (`ccb1696`);
- `geometryVersion(rt, g)`, which gives a script's failure as a Status, and a table of what a failed read gives a
  host (`ccb1696`);
- saving and loading a script's object types (`a336552`). A type needs `save` and `load` slots; without them a save
  still refuses the document;
- undo groups for scripts, `cdcc.undoGroup` (`1004d87`).

**Not built, by choice:**
- Data block types defined by a script. The owner chose complexes for shared, saved geometry instead.
- Generic geometry reads for scripts (`readGeometry`, typed arrays as lists).

**Settled on the way:**
- A pick is turned into an element's key by a forgedcc helper, `pickKey`, and not by a new slot on coredcc's
  `Spatial`.
- Fine-grained topology editing is left to C++ plugins (§10).
- The owner's answers from coredcc's deleted plan are in coredcc's history, at `eb3656f`,
  `docs/plans/2026-12-22-script-ubertopo-geometry.md`, §9.

### Shading networks
- A network is a coredcc `GraphDef` block. That gives it serialization, groups and instancing, undoable edits,
  pointer parameters as references, canonical bytes to hash, and the TS graph API.
- forgedcc registers shader node types and a compiler that walks the definition and emits shader code.
- **`graph/` refused several things a shading network needs.** These were coredcc changes on Track A, and all but
  the upgrade hook are built (§14, step 6):
  - a node type with no outputs (a material output);
  - a node type with no kernel, since these are compiled and never evaluated;
  - list-valued parameters (a color ramp), which the list values of §6 allow;
  - a literal socket type of the host's own (color);
  - a kind on a definition, so a shading network can't be put in the driver list;
  - a hook to upgrade a node when its type's version changes. Today the version is only stored.
  - **Implicit conversion that a compiler can use** (added 2026-12-13). A link between two socket types is
    allowed when a conversion is registered, but a conversion is a C++ function over run-time values
    (`SocketTypeRegistry::addConversion`), which a compiler of nodes that are never evaluated can't call.
    - **The owner's choice (2026-12-13): Blender's implicit casting.** Value sockets convert without a node:
      float, int and bool to each other, a float to a vector or color, a vector or color to a float, a
      vector to a color and back.
    - **A shader closure socket converts to nothing and from nothing:** a closure links only to a closure.
      A socket type with no registered conversion already behaves so.
    - **One rule for every graph (the owner, 2026-12-13):** the same conversions hold in evaluated graphs,
      drivers included, as Blender has one rule for every node tree. Some links a driver graph refuses
      today (a vector into a float) become legal.
- None of forgedcc's node types is registered in Unreal.
