## Pressure test record
One test, 2026-12-01, by a fresh agent that had the first draft and the five repositories, and not the
author's reasoning. It read code and documents and built nothing. Four of its findings were checked again in
the source before this revision: the fixed viewport cost, the Boolean model, free-byte payloads and the value
kinds.

### Survived
- coredcc: the file format's features, `OverrideProvider` covering object channels only, per-Runtime
  registries, `apiCatalog`, interfaces not crossing images, scripts not providing block types.
- Custom properties as an attachment: `attachments` is a datapath collection.
- `GraphDef` for shading: groups, pointer parameters as references, unknown node types kept, undoable edits,
  canonical bytes to hash, closure sockets as payload types.
- The render-world copy across threads: litestl's copy-on-write pages are atomically reference-counted.
  - Narrowed later by forgedcc's C2 plan: that covers reading the copy, and taking it writes to the source
    (§5, "Threads").
- UberTopo: three `Editor` instantiations, UTCX format 5, the `face_tess.h` quote, "WASM is not a target",
  DEC-005's open question, the ±2^26 range.
- litestl's `binfile.h` as described.
- faberforge: no GGX or image-based lighting, eight node types, group stubs, the P6b step 11 facts.
- Slang's version, maturity rows, and the WGSL and autodiff limits.
- Offscreen rendering with software adapters exists for `webgpu.h` implementations.

### Broke, and what changed
- **The performance case for a native renderer.** The 20 to 25 fps figure was fixed in faberforge the day it
  was measured. §5 now gives the reasons that remain and names the TypeScript alternative, and it is decision 1.
- **The viewport as the first risk.** With the page backend as the baseline, S1 blocks nothing. The native
  window options were found unpromising in NW.js; Electron's shared texture was added as an option.
- **"Boolean is a command on a complex."** UberTopo stores a CSG tree over immutable exact operands. §7 now
  starts from the vocabulary, with block types for trees and operands.
- **"A payload is a list of tagged values", and "no second type system".** Payloads are free bytes, and values
  have no lists. §6 now adds list, struct and bytes values first, and makes schemas an opt-in payload shape.
- **"Each operator is a command with no further work."** Not for sets. The same list values fix it.
- **Profiles made of coredcc things.** coredcc has no menus, keymaps or editor ids. §11 now splits a profile
  into a portable half and a host half.
- **"S3 is mostly done."** P6b built two modules with N-API off. S3 is restated in full, and the layout in §13
  is corrected: UberTopo supplies litestl.
- **"Merge the adapter."** The branch has an open follow-up plan that needs coredcc changes. Track A has them.
- **"Node type versions"** are a stored number with no hook. §8 lists it with five other `graph/` gaps.
- **Slang:** the package is 64 MB, not 30; the C++ target is preliminary and was dropped as a use; WGSL is
  tested against Tint only, which is now a reason for Dawn.
- **Materials in the host** fail the strategy's own rule when a forgedcc file is opened in Unreal. They are now
  neutral blocks in a portable addon.
- **Geometry as UberTopo only** left no place for an imported scan. The renderer now reads a capability.
- **Milestone order:** milestone 1 needed a light and a camera, the window needed path.ux changes that no
  track owned, and the adapter was scheduled beside the addon registration it should follow. All three fixed.
- **Smaller corrections in §2:** changes are pulled with `flushChanges`; path.ux is about 120k lines;
  faberforge enables addons at run time and has feature flags; `naming.md` defines neither "addon" nor
  "extension".

### Added from its omissions
- The shell choice (NW.js or Electron) as part of S1.
- Large data outside the library section, because a save is one buffer.
- One process per agent session, because the kernel aborts.
- How a watched agent reaches the window's document.
- The agent's catalog filtered by profile.
- path.ux's deeper coupling, and Track D.
- forgedcc not replacing faberforge's browser build.

### Checked by spike S3
- "One combined native image" holds: one litestl, UberTopo's flags on coredcc's whole suite, loaded under Node.
- Not predicted here: the pin coupling through UberTopo's tag (loosened the same day), the loss of coredcc's
  warnings-as-errors in UberTopo's layout, and that `/fp:precise` under clang-cl allows contraction.

### Still unverified
- Electron's shared-texture import, and whether Dawn's native output can feed it.
- Whether NW.js forbids external ArrayBuffers. faberforge's document reports the error; NW.js's V8 build file
  turns the sandbox off. It decides how many copies a readback costs.
- That one WGSL source serves the native Dawn backend and the page with no differences. S2 did not reach
  this step.
- Whether a derived CSG solid can be copied into an editable complex.
- The claims about Unreal, which rest on its documentation and the P4 and P6b spikes.
- The revision itself: the backend interface, list values in `props/` and neutral material blocks are new in
  draft 2 and have not been tested.
- Draft 3's two-layer serializer: that litestl's serializer can take a reference hook, budgets and returned
  errors without coredcc's concepts leaking into it. The plan for step A5 tests this.
