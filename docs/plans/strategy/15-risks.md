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
- **Five repositories share one litestl.** When forgedcc needs a litestl change, someone has to open a PR on litestl
  and then make two or three pin bumps.
- **A coredcc change can break UberTopo's adapter in forgedcc first** (§13), since forgedcc may run a newer
  coredcc than UberTopo has built against.
- **The floating-point rule is easy to break by accident:** one `/arch:` flag on the wrong target changes
  UberTopo's results without failing a build (§5). Only forgedcc's check guards it.
- **Crashes.** If the kernel aborts, the user loses the document that is open in the window.
- **From G2 on, a generator's output can't be seen whole** (§7) until its block gives its copies through `RenderInstances`, which
  is Track B's work. forgedcc draws such lists since 2026-12-26 (forgedcc#109, #111 and #113; its plan is
  `docs/plans/2026-12-25-draw-instances.md` there), also in the cut view (forgedcc#117). Bounced light leaves copies out until
  its stage 5.
- **A general surface intersector reverses UberTopo's own earlier research advice,** and what certifying an
  edge costs is not measured (its OI-NS-1). The parametric face changes what every reader of a face's
  triangulation sees.
