## 5. Process architecture

### One native image
- coredcc, UberTopo, the renderer and every native kit are linked into one binary, `forgedcc.node`.
  - Interfaces don't cross binary images, so they can't be separate DLLs.
  - This settles UberTopo's open question in DEC-005 (its own addon or a combined one): combined.
- One litestl, and UberTopo's floating-point rules (`/fp:precise`, no fast-math).
- **Spike S3 built it** (forgedcc, `docs/plans/2026-12-01-s3-one-native-image.md`, 2026-12-01, clang-cl):
  - The layout: forgedcc's root adds UberTopo, which adds its litestl and then coredcc from forgedcc's submodule
    (`UBERTOPO_COREDCC_DIR`). coredcc's own `extern/litestl` stays uninitialized.
  - `forgedcc.node` loads under plain Node. A script builds a box with UberTopo, edits it through a datapath,
    and undoes it.
  - coredcc's suite and UberTopo's both pass under UberTopo's flags: 259 of 259 tests in RelWithDebInfo.
  - Exceptions and RTTI are off for the whole image. UberTopo had never been built that way, and nothing broke.
  - MSVC has not been run yet.
- **Rules for the image that S3 found:**
  - **No translation unit of coredcc or UberTopo may target FMA** (`/arch:AVX2`, `-mfma`, `-march`). clang-cl's
    `/fp:precise` allows contraction, so UberTopo's "no contraction" rule holds only while nothing targets FMA.
    The renderer's own files may, if they are compiled apart. forgedcc's build checks this on every run.
  - **The root's flags reach everything added under it,** third-party code included. Slang uses exceptions
    internally, so it and Dawn come in prebuilt, or as subdirectories with their own flags.
  - **S2 chose prebuilt DLLs with C interfaces:** Dawn in `forgedcc_dawn.dll`, behind webgpu.h, and Slang's
    compiler, with DXC beside them, all loaded by full path. The one-image rule is about C++ interfaces, and
    these are C. Dawn's DLL uses the release runtime, so a Debug build of the image needs no Debug Dawn.
  - **coredcc's warnings-as-errors did not hold in this layout,** because UberTopo's litestl is not a system
    include and its headers warn at `/W4`. coredcc's own targets now treat litestl's headers as system headers
    in any layout (`docs/embedding.md`, "Host build flags"), so a host can turn `COREDCC_WERROR` on.

### Ways to run it
| Mode | Process | Renders with | Used by |
|---|---|---|---|
| Headless | Node + `forgedcc.node` | the native backend, to image files | agents, tests, CI |
| Interactive | NW.js (or Electron) + `forgedcc.node` | see "The window" | people, and agents being watched |
| Embedded | Unreal + coredcc + portable kits | Unreal's renderer | workflows inside Unreal |

- Headless needs a GPU or a software adapter. CI uses the software one.
- WASM is not a target for forgedcc, because UberTopo rules it out. So forgedcc can replace faberforge's desktop
  application at most, not its browser build.

### Why a C++ renderer, stated honestly
The first draft argued from faberforge's measured viewport cost. The viewport cost was fixed in TypeScript (§2), so
the cost is no longer a reason. The reasons that remain:
- **One renderer for both modes.** Headless rendering needs no browser, so an agent run or a CI job is a Node
  process.
- **Render features don't grow the binding surface.** faberforge's fix was a cache layer that hides property
  reads across N-API; each new feature that reads C++ state from TypeScript needs the same care.
- The owner's request asks for this architecture.

The cheaper alternative is to keep rendering in TypeScript (write PBR there, on faberforge's render graph) and
run agents in headless NW.js, which P6b showed can draw and take a screenshot. It saves the GPU layer and
spike S1, and costs a browser in every agent run. The owner chose C++ (§16).

### The window
The renderer decides what is drawn, and talks to the GPU through webgpu.h and nothing of our own (spike S4;
the owner accepted it, §16). That header has two implementations:
- **Native:** Dawn, called directly, with a device in the process. Used headless.
- **Page:** a generated implementation of webgpu.h that records the calls, and a TypeScript player that
  replays them on the page's WebGPU device. It is built with the window, in milestone 4.
  - Nothing does this yet. faberforge's TypeScript reads sculptcore's C++ objects through bindings and
    caches what it read; no call is recorded.
  - Its 2 ms of main-thread time a frame came from four fixes together: that cache, uniforms written once per
    pipeline, render bundles and culling. It shows a page-side player can be cheap, not that a recorded
    stream is.
  - sculptcore's C++ backend does drive a browser's WebGPU, but as WASM, through emdawnwebgpu.
  - The page side is more than a thin executor: the asynchronous parts of WebGPU (mapping a buffer, errors,
    a lost device) have to behave on it as they do on Dawn.

So the window works with the page path, and showing a natively rendered picture is an optimization to
evaluate, not a requirement. The ways to do that, for spike S1:
- **Electron's shared-texture import** of a native texture into the page. Found by the pressure test's search,
  not checked here. It would mean Electron in place of NW.js; UberTopo's DEC-006 keeps Electron as a fallback.
- The application can read each rendered frame back and draw the frame into a canvas. Reading back works on every
  platform, but it has to copy the pixels.
- **A native window under or inside the NW.js window.** Unpromising: NW.js windows belong to the browser
  process, it has no API for the native handle, and transparent windows have open defects.

Both paths take the same shaders, because the native one is Dawn, which is the WebGPU implementation
Chromium uses. We chose Dawn over wgpu-native because Chromium uses Dawn and because Slang tests its
WGSL only against Dawn's compiler.

### Threads
- coredcc's API is single-threaded, on the JavaScript thread, and scripts can't be called from another.
- The renderer draws an extracted copy of the scene (§8), so a render thread never touches the Library.
  - **The copy is taken on the thread that owns the data.** Sharing UberTopo's columns
    (`PagedStore::share`) writes to the source: reference counts, and page checksums in builds with
    `LITESTL_ATTR_CHECKS`. Once taken, the copy can be read from another thread (found by C2's plan).
- Long kernel operations block the UI thread at first. Moving them off it is later work.

### What crosses the TS boundary
- UI reads and writes of properties, through datapaths, with one `flushChanges` a frame to learn what changed.
- Input events, one call each.
- Commands and queries from scripts and agents.
- In the window: a frame's recorded calls, and buffer contents when geometry changes.
