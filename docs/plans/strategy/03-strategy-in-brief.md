## 3. The strategy in brief
1. **One rule decides where code goes:** what a workflow needs in both forgedcc and Unreal lives below the host,
   in coredcc, UberTopo or a portable kit. What Unreal already has (a renderer, a material system, a UI,
   asset files) lives in the host.
2. forgedcc does not define a datablock type of its own, and forgedcc uses coredcc's blocks as its datablocks. Schemas in library files,
   custom properties, animation and the kit registry are added to coredcc, on a serializer in litestl.
3. **forgedcc is its own repository:** a C++ host that links coredcc, UberTopo and its renderer into one native
   image, with a TypeScript shell on path.ux.
4. **It runs headless first.** A script edits a model, asks questions about it, renders it to an image and
   saves it. The window comes after that works.
5. **The renderer is written in C++ against webgpu.h.** Natively that is Dawn, which serves headless use. In
   the window, the page replays the WebGPU calls that C++ recorded, so the window does not depend on getting
   a native picture into NW.js. The recording layer is not built until the window is (§5).
6. **The first step in each repository is a small one that this draft's pressure test showed is missing:**
   list values in coredcc, and a modeling vocabulary that fits UberTopo's actual Boolean model.
7. **Slang is adopted early as the shader language** if a short spike passes. Its autodiff is not built on yet.
8. **Kits (the request's addons, §11 "Naming") are split in two:** code that registers things (portable, in
   coredcc), and profiles that decide what a workflow's frontend shows. Loading a kit never adds UI by
   itself, and that includes the list of commands an agent is given.
