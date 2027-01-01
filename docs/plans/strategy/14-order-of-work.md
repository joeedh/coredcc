## 14. Order of work

### Spikes first
Each is short, and each can change this strategy.

| # | Question | Decides |
|---|---|---|
| S1 | NW.js or Electron? Can a native picture be shown in the page, and is it worth it over the page path? | §5 |
| S2 | Does Slang produce WGSL that Dawn accepts, for a PBR shader and a generated network module? How long does a compile take? | §9 |
| S3 | Does one image with all of coredcc, UberTopo and one litestl build as a `.node`, load under Node, and pass coredcc's suite under UberTopo's flags? | §5 |
| S4 | What of sculptcore's `gpu/` interface is worth keeping? | §8 |

S1 no longer blocks anything: the window has the page path to fall back on.

Spike S2 answered yes (2026-12-01; §9 has the result). Track C's step 2 needs no further spike. The owner
accepted its times, which settled the use of Slang and Dawn from the first day (§16, decided 7).

**S4 is answered, and the owner accepted its recommendation** (2026-12-01; forgedcc,
`docs/plans/2026-12-01-s4-sculptcore-gpu.md`, pressure-tested; §8 has the finding, §16 the decision). Track
C's step 2 needs only Dawn, and the page's recording layer is milestone 4's.

Spike S3 answered yes (2026-12-01; §5 has the result and the rules that S3 found). S3 changed neither the order of
work nor a decision in §16. It found a coupling between the pins, since loosened (§13).

### Four tracks
They run in parallel, in their own repositories, one session each (§13, "Sessions").

**Track A, coredcc**
1. The kit registration function, manifest and ownership tags. **Done** (2026-12-01, `docs/kits.md`).
2. List, struct and bytes values. **Done** (reviewed 2026-12-04; pointers inside values since,
   `docs/values.md`, `retired plan 2026-12-04-a2-list-struct-bytes-values`): the three types and their defs, the text
   and file forms, scripts, struct members, paths into a value, and commands that edit a list.
   - **Left, both after the optional-properties plan's O2:** a pointer inside a list or struct (its stage
     P1), and with it the change of the inputs that take block ids as text into lists of blocks (P2). The
     owner agreed to P2's break of C++ callers on 2026-12-04.
   - **P1 and P2 are pushed in one window with the optional-properties plan's O3** (the owner, 2026-12-05,
     that plan's OQ-O13), so the hosts change once. The hosts were told on 2026-12-06, when O2 landed:
     UberTopo has nothing to change, and forgedcc has one call in its render kit and three test invocations.
   - We split step P1 into P1a and P1b after the pressure test of P1 (2026-12-06, the A2 plan's §13). P1a, a list of pointers as a
     command's input or output or a computed member, is what P2 needs and is being built. P1b, a list of
     pointers that a block keeps (cells, files, undo), is where the test's breaks were.
   - **P1b is built** (2026-12-08, `retired plan 2026-12-07-a2-p1b-kept-pointers`, after a pressure test of its own).
     It breaks no host. A block type keeps such a list in a bag with a `BagRefs`: `docs/values.md`,
     "Pointers a block keeps", and `docs/embedding.md`, "Lists of pointers that a block keeps".
3. The render-geometry capability (§8 lists what the renderer needs of it). **Done and reviewed**
   (2026-12-03, `docs/render-geometry.md`): full fills, changed runs, script object types, computed tangents
   and timings (`retired plan 2026-12-03-a3-render-geometry`). Active attributes, which say what a bare `uv` means
   for a block, are done and reviewed beside it (2026-12-04, `retired plan 2026-12-03-a3b-active-attributes`).
4. What UberTopo's `datapath-undo` plan needs. **Done** (2026-12-10). Its stages D0 to D5b are merged, and
   so is the re-run plan (`retired plan 2026-12-02-rerun-determinism`): C1 `3ba5424`, C2 `58321d2`, C3 `e8fbb5a`.
   - **What a host sees:** a redo runs in the scene it was recorded in. When the context a command read has
     changed since its first run, the redo proceeds in the new context and warns.
   - **Where the warning goes:** `Runtime::warn`, which a host redirects with `setWarningHandler` (stderr by
     default), and the history's `lastNotice()` and the script `historyNotice`.
   - **Since:** the nine built-ins that plan's §10 left as candidates are `RerunSafe` and tested under a
     re-run parent (2026-12-15, its §11). A redo now discards the old run's sub-commands after its exec, so a
     purge inside the exec spares what the first run's did (2026-12-16, its §12).
5. The serializer in litestl, as a PR from coredcc's submodule checkout. Then schemas in library files, and
   the custom-properties attachment.
   **Done and reviewed** (2026-12-11, `retired plan 2026-12-11-a5-schemas-and-custom-props`; the feature report is
   `docs/reports/feature-report-schemas-custom-props-2026-12-11.md`).
   - **Where a host starts:** `docs/schemas.md` (fields, migrators, reading without the kit, with seven
     walkthroughs that are tests), `docs/file-format.md` (the file byte by byte), and
     `docs/custom-properties.md`.
   - **What a kit does:** a provider that writes with `bag()` keeps working and gets no schema. Moving to
     `fields()` with a `FieldLayout` is two calls, and makes the payload about half the size (the plan's
     "F5 results"). A rename is `formerly()` for a type without migrators, and a migrator for a type with
     them. A missing kit's fields can be read and listed (`readFields`, `fieldDefs`).
   - **What differs from §6 above:** a provider changes two calls to get a schema, where §6 said none; a
     field holds at most 64 MiB, so a UTCX complex stays free bytes; custom properties are a collection of
     the block's struct (`custom["name"].value`), not members of the attachment.
   - **What a host changes to build against it:** listed in the feature report. Neither forgedcc nor
     UberTopo used a changed name on 2026-12-11.
   - **`coredcc.Object` has a schema too** (2026-12-12, `retired plan 2026-12-12-object-schema`; the owner's decision
     after the plan's "F5 results"). A file of objects is about half the size, and loads and saves no slower.
     Objects saved before it are not read: they stay placeholders with a message, and are saved back as they
     were. Every file with an object needs file format 2.
   - **Left open:** `coredcc.Scene`, `coredcc.GraphDef` and `coredcc.DriverList` keep their payloads. The
     rest is in `docs/implementation-tasklist.md`, "Tracked, without a plan yet".
6. What shading networks need of `graph/` (§8). **Done but for the upgrade hook, which the owner put
   off:** its plan is `2026-12-13-a6-compiled-graphs.md`, in five stages, all built (2026-12-13): kinds of graph
   and node types that are compiled and never evaluated; kinds for commands and scripts; the `color` socket
   type with one conversion table for every graph, where a color's luminance is a weighted mean whose
   weights are a setting; `flattenGraph`, the view of a network with its groups expanded that a compiler
   reads, so forgedcc's C4 can start; a view's structure key and hash, equal for two networks that compile
   to one program, its list of values, and whether it is still current. Every graph is
   saved at payload version 2 from the first on, which a build from before can't read.
7. Aspects of a datapath write: a property def says which aspects a write to it posts to the ChangeBus.
   Today every write posts all of them, so a write that touches no geometry makes the scene evaluator and
   graph kernels redo work (`docs/implementation-tasklist.md`, "Tracked, without a plan yet"). After the
   optional-properties plan's stage O2, and before milestone 4.
   - **Partly done (2026-12-12):** [its plan](../2026-12-12-a7-write-aspects.md). coredcc now has the mechanism: a
     member declares which aspects a write to the member posts (`ApiMember::posts`, `kOtherAspect`), and both
     write paths post those aspects. Nothing in coredcc is tagged, so nothing behaves differently.
   - **Measured first:** a lock or custom-property write costs the scene evaluator 0 to 39 µs over an
     evaluation with no write, below the plan's bar of 100 µs. The evaluator's rule and the tags (the
     plan's W2 and W3) are not built; the owner put them off until later (2026-12-13).

From UberTopo's designs of 2026-12-20 (§7). Each gets a plan when its first user is near:
- Enum sockets, so that an enum can be an input of a group. The owner wanted them before UberTopo's G2 is built
  (2026-12-23; §7). **Built (2026-12-24):** [its plan](../2026-12-24-enum-sockets.md), which also covers payload sockets
  registered by name at run time, which UberTopo asked for.
- Commands to copy, paste and group nodes. The bridge spike found them missing and didn't need them.
- A group instance on a pinned version of its definition.
- Two things that generated objects would like (§7): a call to the host before a scene is evaluated, and a group's inputs
  by name.
- Instances in the render-geometry capability (decision 15). G2 is its first user. **Built (2026-12-24):**
  [its plan](../2026-12-24-render-instances.md).
- Several materials in one mesh of render geometry (§7). K1 is its first user. **Built (2026-12-24):**
  [its plan](../2026-12-24-mesh-materials.md).
- The skeletal system (decision 14), designed with milestone 6.

Four coredcc plans of 2026-12-02 from outside this strategy change the order (optional properties, script
inputs, re-run commands, block snapshot undo; `docs/implementation-tasklist.md`, "Schedule of plans 13 to 16"):
- **Step 3 was built before step 2.** Step 2 rewrites the same files in `props/` as the optional-properties
  plan. Its stages without pointers went first, before that plan's O1 (the owner, 2026-12-04); its two
  pointer stages follow O2. Step 3 shares no files with any of the four.
- **Step 5 follows the optional-properties plan and the block snapshot's first stage,** and step 6 follows
  that first stage too.
- **The optional-properties plan's last stage, O3, breaks hosts, and so do step 2's P1 and P2.** The three
  are pushed in one window, once forgedcc and UberTopo each have a commit ready for all three
  (`docs/optional-audit.md`, "Hosts: known cases"). forgedcc's step C3 is written to the new rules from
  the start.

**Track B, UberTopo**
1. The vocabulary: what an agent can build today, and the first tasks.
2. The adapter on master, in three coordinate types, with block types for CSG. **Partly done:** it is on master
   (`source/ubertopo/dcc/`) for `double` complexes only.
3. `serialize`, `Spatial`, render tessellation.
   - `serialize` on the complex is what milestone 1's "saves it" waited for: forgedcc reported, after
     building C3, that no document with geometry could be saved, since coredcc's save refuses a block type
     that neither serializes nor says it is Transient.
   - **`serialize` is done** (UberTopo `b54d580`, 2026-12-03, its plan `2026-12-03-complex-serialize.md`): the
     complex is saved and loaded by `saveLibrary` and `loadLibrary`, and coredcc saves its active attribute
     names with it. A load charges what it allocates to a read budget (UberTopo `c30e43b`, litestl `3e9bbb9`,
     2026-12-04), so a crafted file can't make it allocate far more than its size. `Spatial` and render
     tessellation are as UberTopo's task list says.
   - UberTopo builds coredcc `c78209c` since its `d73ffd3`, and litestl `3e9bbb9`, one commit past coredcc's
     pin. That commit is in litestl's `attr/`, which coredcc doesn't use.
4. The first operators and queries. **Started:** commands to make a complex from arrays, set positions and edit
   columns; `box`, `prism`, `extrude` and `cutHole` (2026-12-23, UberTopo `10dd070`); clearance and wall thickness
   (2026-12-22). Overlap between solids is an outline in UberTopo's
   `docs/plans/2026-12-22-clearance-overlap-thickness.md`, and needs a review of its own first.
   - **Bending, twisting and smoothing a finished mesh: done** (2026-12-28; UberTopo's plans `2026-12-27-bent-faces.md` and
     `2026-12-27-mesh-bands.md`). `cutBands` gives a mesh corners where it should bend, `setPositions` with `split` moves them, and
     `triangulate` splits faces. The guide is forgedcc's `docs/scripting-geometry.md`, "Bending, twisting and smoothing".
     In the procedural graph, `shape.twist` and `shape.bend` do this to a shape and cut their own bands (2026-12-29; UberTopo's plan
     `2026-12-29-graph-bending.md`), and `place.twist` and `place.bend` let placed parts follow it (2026-12-30). forgedcc has all four
     nodes (forgedcc#167); its guide is `docs/scripting/procedural-graphs.md`.
     `curve.chords` lets `sweep` follow a bend, for barriers, curbs and pipes (UberTopo#82, 2026-12-30). forgedcc has it
     (forgedcc#172), with a crash barrier in a bend as the example in its guide.
   - **How such meshes are drawn: done** (2026-12-28; forgedcc's plan `2026-12-28-shading-bent-meshes.md`). Outlines and cavity follow the
     real edges of bent faces (forgedcc#146). An object can ask for averaged normals, with `shadeSmooth` or `render.object.setSmoothNormals`,
     and is drawn flat without that (forgedcc#147; the guide is its `docs/rendering/smooth-shading.md`).
   - **A command can report that it changed nothing,** and then adds no undo step and keeps redo (2026-12-28, coredcc#29; coredcc's
     `docs/embedding.md`, "Runs that changed nothing"). `cutBands`, `triangulate`, `setOccupancy` and `setOccupancyAt` do (UberTopo#44,
     forgedcc#145).
   - **Moving many corners at once is several times faster** (2026-12-28, UberTopo#48; UberTopo's plan `2026-12-28-faster-set-positions.md`).
     A temporary search tree for large edits is built too (UberTopo#53). It is used when at least half of the mesh moves, and helps narrow bands most.
   - **Sheets that cross each other on purpose,** such as leaves and cloth: approved by the owner on 2026-12-28, built and merged on 2026-12-29
     (UberTopo's plan `2026-12-28-crossing-sheets.md`, and forgedcc's part, `2026-12-29-crossing-sheets.md`). Faces get a mark that allows it, and unmarked ones
     are still refused.
     - Making a mesh warns about faces that cross (UberTopo#65), and forgedcc passes the warning on to scripts (forgedcc#162).
     - Put off: sheets that cross solids in the same mesh.
     - Known limit: the cut view fills separate sheets of one mesh whose edges enclose a space exactly.
5. The procedural systems, in the order of its `docs/plans/procedural-tasklist.md` (§7, "Procedural
   generators"). Its first nine plans are done, up to G5, a small fenced site (by forgedcc-procedural; merged from 2026-12-23
   to 2026-12-28, the last as UberTopo#47 and forgedcc#149).
6. Patch surfaces, in the order of its design (§7, "Patch surfaces"), once the owner approves that design.
   Its second step is wanted before the tasklist's water plan.

Asked by forgedcc, ahead of step 5. The owner agreed to both on 2026-12-20 in forgedcc's session, as its C4b
plan records (forgedcc branch `image-textures-4-plan`, `e396175`, `docs/plans/2026-12-20-c4b-image-textures.md`,
§6). The owner confirmed this record to this session the same day. forgedcc sent both to ubertopo-1. **Both are
built** (2026-12-21): the layout commands, and the first half of B3 (UberTopo `0ae8701`). What was asked:
- **Commands for UV layouts:** one that unwraps a complex into a named layout as one undo step, and ones that
  list, delete and rename layouts. forgedcc's materials can't read a mesh's own UVs until the first exists.
  - Until the complex carries render geometry, forgedcc reads layouts itself, for straight-edged faces, and a
    material names its UV set. coredcc's active set refuses a block with no render geometry, and stays so.
  - A layout is named `uv:<layout name>` on both sides.
- **Then a plan for the first half of B3:** the complex as a source of coredcc's render geometry over its face
  triangulation, with layouts as `uv:<name>` and face numbers as `face`. The plan leaves out the second half of B3 (tessellating curved
  faces) because nobody has asked for tessellation.
  - Four things wait on the first half: a bare `uv` on a complex, face numbers through coredcc (UberTopo's
    accepted host request), K1, and removing forgedcc's temporary extractor.
- coredcc does not ask UberTopo for a UV for points inside a curved face. Such a UV belongs in the patch-surface design.
- coredcc is asked for nothing.

**Track C, forgedcc**
1. The repository, the build and the single native image (S3) are **done.**
2. The offscreen PBR renderer on webgpu.h, with Dawn (S2, S4). **Done** (2026-12-02; §8, "What C2 built").
3. The neutral material, light and camera blocks, as a portable kit. Their UI names and descriptions follow
   §12, "Visual design". **Done** (2026-12-04, forgedcc `1537b7d`; its plan
   `docs/plans/2026-12-03-c3-neutral-blocks.md`, "Outcome").
4. Shading networks. **Done** (2026-12-14, forgedcc's plan `docs/plans/2026-12-13-c4-shading-networks.md`,
   "Results", N1 to N7). Image textures, UV sets and the image block are C4b, **done** too (2026-12-21,
   `docs/plans/2026-12-20-c4b-image-textures.md`).
   - **Normal and height maps: done** (2026-12-26, forgedcc#123, #127 and #128, by the session `forgedcc-normal-maps`; its plan is
     `docs/plans/2026-12-26-normal-and-height-maps.md`). The nodes Normal Map and Bump bend the normal and don't move the surface.
     Relief smaller than a pixel makes a surface with a Normal Map rougher. The guide is `docs/rendering/surfaces.md`. Displacement isn't
     planned. The owner's texture sets are forgedcc's submodule `extern/pbr-materials` (forgedcc#119).
5. The renderer's pipeline, which forgedcc calls C5: passes, effects, lights, accumulated frames, the cut view and
   subsurface scattering (§8, "Framebuffer effects"). **Done** (2026-12-22).

From UberTopo's designs of 2026-12-20 (§7). The first is done, and the others aren't scheduled:
- Several materials in one object: what a material's name means, and drawing them (§7). K1 needs it, and coredcc's part is
  built. **Done** (2026-12-25, forgedcc PRs #92, #93, #94 and #99).
- Drawing instances, from G2 on. coredcc's part is built (§7). forgedcc draws them, says which copy
  is at a pixel, and cuts them in the cut view (2026-12-26, forgedcc#109, #111, #113 and #117).
  Copies block, get and give bounced light, and always share their mesh there (2026-12-26, forgedcc#129).
- Import commands for STEP and IGES, when UberTopo's readers exist.
- Shorter builds. litestl's `string.h` pulled `<regex>` and `<format>` into nearly every file; litestl#57 took them out, and
  16 files compiled in 34 s in place of 59 (2026-12-28). How to measure is in forgedcc's `docs/build-profiling.md` (forgedcc#150).
  - Next candidate, nobody has decided on it: `Eigen/Core`, which comes in through litestl's `math/matrix.h`, about 9% of the compile time of coredcc's scene library.
    Matrices multiply and invert through Eigen, so a change needs a plan and proof that every result stays the same to the last bit (UberTopo's floating-point rules).

**Open forgedcc items** (handed out 2026-12-22). forgedcc-1 set eight items aside while building C5 and
scattering, and listed them in forgedcc's `docs/plans/2026-12-22-open-items.md` (PR #57). The owner approved
this split in this session on 2026-12-22. forgedcc-1 asks the owner before starting each of its own.

| # | Item | Session | When |
|---|---|---|---|
| 1 | The active UV set: `uv` with no name | forgedcc-1 | **Built** (2026-12-22, forgedcc PR #59) |
| 2 | Geometry from script objects (§8) | forgedcc-2, across the three repositories; forgedcc-1 for the drawing half | **Built** (2026-12-23, forgedcc PR #64 and the script geometry plan) |
| 3 | Outlines on a coarse curved face | forge-planner | **Built** (2026-12-28, forgedcc PR #146) |
| 4 | Watching CI for `scene_area_soft` | forgedcc-ci-monitor | Now |
| 5 | C3's items for the next coredcc pin | forgedcc-1 | Due: the pin has moved. Two are left (below) |
| 6 | The overlay API's plan (§8, "Custom overlays") | forgedcc-1 | Unscheduled; when the owner says |
| 7 | Clearance, overlap and wall thickness queries | ubertopo-1 | Clearance and thickness **built** (2026-12-22); overlap is an outline (Track B, step 4) |
| 8 | Fewer draws per cube face, and faster cube reference tests | forgedcc-2 | **Built** (2026-12-22, forgedcc PRs #62 and #63) |

- forgedcc-2 took item 8 the same day. Its plan, forgedcc's `docs/plans/2026-12-22-cube-shadow-speed.md`
  (PR #58), and both parts are merged: #62, the cube tests 4 to 7 times faster with the same results, and
  #63, a cube face drawing only the casters it sees.
- **What is left of item 5** (read in forgedcc at `8310f37`, 2026-12-23; its `docs/tasklist.md`, "For the next coredcc
  pin", has the details):
  - The property setters of the material slot and of a material's network call `writeRef` without the owner
    (`kits/renderkit/src/slot.cc:224`, `material.cc:310`), so each such write rebuilds the relations index.
  - The camera's exposure and the material's emission strength have no unit family.

**Track D, path.ux** (done by the forgedcc session, from its path.ux submodule, as PRs)
1. The model hook, drag signals and unit text (§12). **Done** (2026-12-16, forgedcc's D1).

### Milestones
1. **Headless agent slice.** A script under Node builds a model with commands, queries it, renders it and
   saves it; the harness runs a first set of tasks. Needs A1 to A4, B1 to B4, C1 to C3, with one fixed
   material. No window, no path.ux, no shading network.
   - **Where it stands** (2026-12-23): a script under Node builds a house with commands, renders it, and saves and
     loads documents. A simple headless mode driven by a remote protocol is on
     forgedcc's master (§10; PR #66). The harness and its tasks are put off for
     now (the owner, the same day).
2. **Durable files.** A5 lands, and files carry schemas. Files saved in milestone 1 are test data, not
   documents to keep.
3. **Shading networks.** A6 and C4, edited from scripts. **Reached** (2026-12-14): a script under Node builds a
   network, assigns it to a material and renders it; a value edit compiles nothing. C4b's images are done
   too. A6's upgrade hook is left.
4. **The window.** The shell (S1), path.ux with Track D, the recording webgpu.h and its player (or a native
   picture), the first editors, coredcc's tools and gizmos. Work on the window starts with the application's design plan
   (§12, "Visual design"). The owner postponed the window (2026-12-17). The window work has not started, and
   agents must wait for the owner's permission before starting the window work. Track D's step 1 (forgedcc's D1) is done. C++ plugins (§10) are designed and built before
   it (the owner, 2026-12-22).
5. **Profiles and a second workflow.** Proven by two workflows that share a library kit and show different
   frontends and different agent catalogs. Each profile's frontend is designed as §12 says.
6. This step adds **animation** and also adds drivers for any property.
7. **Unreal:** one workflow kit's portable part, and a file with neutral materials, in the Unreal plugin.

**Kernel milestones** (added 2026-12-20 from UberTopo's designs, §7). They are Track B's, run beside the
numbered ones and wait on none of 4 to 7. The wording and the split are this session's, and the owner accepted
them on 2026-12-20 (decision 16):
- **K1. A generated building. Reached** (2026-12-25). G1 is authored as a `GraphDef` from a script, runs from IR text without coredcc
  with an equal result, and shows in a forgedcc render.
  - **G1 itself is done** (2026-12-24), and gives the same building from its text without coredcc.
  - **The rest is built** (2026-12-25): a script makes the building in a forgedcc document, and it is drawn with its
    materials (UberTopo#21, forgedcc#101).
  - **Lasting names for faces, and rooms in the cut view:** **built** (2026-12-26; UberTopo#24, forgedcc#108).
  - One building needs one placement, so K1 does without instances; G2 can't.
  - **For drawing copies** (forgedcc's `docs/plans/2026-12-25-draw-instances.md`; stages 1 to 4, the renderer, reading lists from documents,
    which copy is at a pixel, the cut view and bounced light, are built: forgedcc#109, #111, #113, #117 and #129), from Track B on 2026-12-26:
    - A generated face's key is `PLACEMENT/FACE`. So a face picked on a copy can be named from the copy's key. Stage 3 gives the copy's key
      but not the face. UberTopo adds a function for it (`generated_copy_face_ref`), which forgedcc calls, in its plan
      `docs/plans/2026-12-26-bodies-as-copies.md` (approved by the owner on 2026-12-26, its PD-040; not built yet).
      A general capability in coredcc that turns a hit into a reference isn't needed for that. It is worth a plan when a second type of block
      has both copies and named faces.
    - `generated_spaces()` counts faces through all placements. A cut of copies would need the spaces of each prototype. forgedcc's cut can use them
      since stage 4, but `RenderInstances` has no place for them. The same approved plan leaves that for later: a body with a space that is
      stated empty stays in the object's mesh, so its rooms stay open in a cut. It comes back if a street of equal buildings is ever slow.
      Region 0, the outside, is the only region that copies share.
    - The sides of a face are stated in the body's own space. They hold for a mirrored copy only if the renderer keeps its fronts as fronts.
    - A body that says nothing about solid and empty is `NotStated` alone, and `Unknown` in the block's list if another body states
      something. The cut has to treat the two alike.
- **K2. The whole minimum set,** G1 to G5, with instances drawn. Then the straight skeleton and water.
  - **Sizes to plan with** (Track B, 2026-12-26): a 2 km tile has about 323,000 triangles on smooth hills and 773,000 on bumpy ground.
    forgedcc's shadows from the sun suit a tile that size since forgedcc#131 (§8).
- **K3. A trimmed patch.** Two B-spline patches are intersected, imprinted and trimmed, saved, loaded and
  rendered. That is the first four steps of the patch-surface design, after the owner approves it.
- **K4. An imported STEP or IGES file,** which is that design's last step.

**Not scheduled** (owner, 2026-12-17; each gets a plan later):
- an API for custom overlays, in forgedcc (§8, "Custom overlays");
- a render request any host answers, in coredcc (§8, "A render request any host answers").

Milestone 1 is larger than in the first draft: it came to wait on four coredcc steps and on UberTopo's
vocabulary. Those additions show how much work the goal "agents build models" really needs.
- coredcc finished its four steps for milestone 1, A1 to A4 (2026-12-10). The work that milestone 1 still waits for
  is outside coredcc.
