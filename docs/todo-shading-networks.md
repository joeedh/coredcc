# Shading networks: what is left

Written 2026-12-17, from forgedcc's C4 plan (`docs/plans/2026-12-13-c4-shading-networks.md` in forgedcc, at
`70679c1`) and coredcc's [A6 plan](plans/2026-12-13-a6-compiled-graphs.md). Milestone 3 of the
[host strategy](plans/strategy/README.md), "shading networks, edited from scripts", was
reached on 2026-12-14. This lists what that left out. None of it is scheduled.

Each item names the repository that would do the work. Tick an item when it is on that repository's master.

## Images (C4b, forgedcc)
No plan is written. It is the main gap for real materials.
- [ ] An image block with a color-space field (forgedcc's `docs/color.md`).
- [ ] Texture upload in the renderer.
- [ ] UV sets from the geometry source, read by a network.
- [ ] An Image Texture node type in the `render` kit.

## Surface inputs C4 left out (forgedcc)
- [ ] Normal and bump inputs.
- [ ] Displacement.
- [ ] Alpha and transparency. C4 left the prepass and the shadow pass as they were.
- [ ] Volumes.
- [ ] A material's own parameters exposed from the network's interface. A root `graph.input` takes its defaults
      today.
- [ ] A function per group in the generated code. coredcc's view expands groups.

## Node types that change between versions (coredcc)
- [x] A6's stage G6, the upgrade hook. Put off by the owner on 2026-12-13; a smaller form was approved and built on
      2026-12-30: `GraphKindRegistry::add` takes a function that upgrades old graphs (`graph/upgrade.h`).
- [ ] Such a function for `forge.shader`, once a shading node gets a second version (forgedcc).

## Waiting for the window (milestone 4, put off by the owner on 2026-12-17)
- [ ] A node editor for networks (forgedcc, on path.ux's node editor).
- [ ] Compiling a network off the script's thread (forgedcc).
- [ ] An active node for graphs, if the editor needs one (coredcc). C4's active output would move to it.

## Rough edges (forgedcc)
- [ ] A network with no output is compiled again every frame, at the cost of a walk of its nodes.
- [ ] A structural edit takes 200 to 229 ms on the GPU against the plan's goal of about 100 ms. Slang is 60 to
      75 ms of it; the rest is making the pipeline. The time was reported, not a gate.

## Not checked (forgedcc's plan says so)
- [ ] Slang's memory for 64 modules in one session, and the time to replace a session.

## Waiting for a first reader (coredcc)
- [ ] One list of everything wrong in a graph (`graphProblems`), and a script facade for `graphCycles`. See the
      graph validity plan. forgedcc's compiler needs neither.
