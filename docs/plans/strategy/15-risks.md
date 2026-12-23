## 15. Risks
- **Two young kernels.** UberTopo's data model is a draft, its Boolean model is narrower than a general
  modeler's, and an agent has only the first few operators (§14, Track B step 4).
- **coredcc's core changes.** List values and the `graph/` changes touch reviewed code with many users.
- **Exact coordinates have a range,** and conversions between coordinate types are per point only.
- **Schema design can drift from use.** A5 should be tested against the block types of tracks B and C.
- **path.ux coupling** is deeper than the P6b sheet exercised (§12).
- **Slang's WGSL output,** and compile latency. S2 made this concrete: the ways it fails are known, and each
  is avoided by a rule the generator follows (§9). A new Slang can add a way.
- **Dawn's binaries are unofficial nightly builds.** forgedcc pins one by hash.
- **The page's recording layer is unbuilt and unproven until milestone 4.** There is one renderer on one
  API, and the layer is generated, with a test that compares native and recorded images. The asynchronous
  parts of WebGPU are where it can differ from Dawn.
- **Linked-in native kits** make every product a build.
- **Five repositories and one litestl.** A litestl change that forgedcc needs goes through litestl's PRs and then
  two or three pin bumps.
- **A coredcc change can break UberTopo's adapter in forgedcc first** (§13), since forgedcc may run a newer
  coredcc than UberTopo has built against.
- **The floating-point rule is easy to break by accident:** one `/arch:` flag on the wrong target changes
  UberTopo's results without failing a build (§5). Only forgedcc's check guards it.
- **Crashes.** An abort in the kernel takes the window's document with it.
- **A generator's output can't be seen until three unplanned pieces exist** (§7): a block for a `Lattice`
  complex, render tessellation, and instances. The first two are UberTopo's. Instances need a plan in coredcc
  and drawing code in forgedcc.
- **The bridge from `GraphDef` to UberTopo's IR is a design on paper** until its spike runs (decision 11).
- **A general surface intersector reverses UberTopo's own earlier research advice,** and what certifying an
  edge costs is not measured (its OI-NS-1). The parametric face changes what every reader of a face's
  triangulation sees.
