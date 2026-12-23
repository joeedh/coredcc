## 9. Slang

### What it would be used for
1. **The shader language of the renderer and of generated network code.** One source for WGSL, SPIR-V and HLSL.
   - Modules replace shader text in template strings, and reflection replaces hand-kept binding and attribute
     tables. Both are marked stable.
   - The HLSL target is a way to take a network into an Unreal material later.
2. **Autodiff.** Fitting material or procedural parameters to a target image, and other inverse problems. It is
   the natural tool for an agent that must match a reference.

Evaluating a network on the CPU through the C++ target was a third use in the first draft. That target is
preliminary and compute-only, so it is not counted.

### Assessment
- **Use 1 is worth adopting from the renderer's first day.** The node library is written once, and moving it
  from WGSL to Slang later means rewriting it.
- **Use 2 is not needed by the first slice, and is marked experimental.** Nothing should depend on it yet.
  Writing node functions as plain functions of their inputs keeps them differentiable later at no cost.
- **Stay on the stable features:** `import`, structs, functions, reflection. Networks compile by generating a
  small module that imports the node library, which needs no link-time specialization and no interfaces.
- **Costs:** a 64 MB third-party compiler in the host, compile latency while editing a network, and a WGSL
  target that is tested against one WebGPU implementation. The "no third-party libraries" rule is coredcc's and
  UberTopo's, and Slang would be in neither.

### Verdict
Useful, and early integration is right, behind spike S2 and together with Dawn. If the spike fails, the
renderer starts on WGSL and the node library is written to be portable.

### Spike S2's result
**It passed** (forgedcc, `docs/plans/2026-12-01-s2-slang-wgsl-dawn.md`, "Outcome", 2026-12-01).
- A PBR shader and generated network modules compile to WGSL that Dawn accepts: 17 programs, on a software
  adapter and on a GPU. CI can run it, since GitHub's runner has the software adapter.
- Slang's reflection agrees with the WGSL it emits, and a test checks that, so an upgrade of Slang that changes
  bindings fails a test.
- Numbers match C++: bit for bit on the software adapter, within 4.7e-7 on the GPU.
- **Times:** an edited network is ready to draw in 84 ms, and a cold start takes 110 ms. The owner accepted
  both, 2026-12-01.
- **The WGSL target's limits, as rules the shader generator follows** (the plan's "Shader rules"):
  - a generated network samples textures only in uniform control flow: it evaluates every node and selects at
    the end, and never returns early before a sample;
  - no `bool` or `half` in uniform data;
  - shadows use `DepthTexture2D` with comparison samplers;
  - layouts are made per pipeline, not per program.
- Not checked: the same WGSL on the page's own WebGPU, under NW.js.
