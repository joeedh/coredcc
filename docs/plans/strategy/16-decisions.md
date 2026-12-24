## 16. Decisions

### Decided (owner, 2026-12-01)
1. **The renderer is C++** (§5).
2. **Blocks, schemas in library files and the kit registry are coredcc's.** The serializer under them is
   litestl's, extended or rewritten there, with sculptcore migrated later if needed (§6).
3. **List, struct and bytes values go into coredcc's `props/`** (§6).
4. **A new repository, named forgedcc,** which is to replace faberforge eventually (§13).
5. **One session per repository, and no litestl session** (§13).
6. **The unit that registers things is a "kit",** not an addon (§11).
7. **Slang and Dawn from the renderer's first day** (§9). S2 passed, and the one thing left to judge was its
   times: 84 ms for an edited network, 110 ms from a cold start. The owner accepted them in forgedcc's
   session, which recorded it in its S2 plan. This was open decision 2.
8. **The renderer's GPU interface is webgpu.h itself** (§5, §8; spike S4). Natively it calls Dawn directly.
   For the page, a generated webgpu.h records the calls and a TypeScript player replays them, in milestone
   4. sculptcore's ideas move into the renderer, rewritten, and none of its code is copied. The owner
   accepted this in forgedcc's session, which recorded it in its S4 plan. This was open decision 7.
9. **Materials, lights and cameras are neutral blocks below the host** (§4), in a kit named `render`:
   `render.Material`, `render.Light`, `render.Camera`. Lights use photometric units (lux, candela, nits,
   EV100). A material is assigned on the object's slot, else on its data block's slot, through an attachment
   (`render.MaterialSlot`). The owner decided this in forgedcc's session on 2026-12-03, which recorded it in
   its C3 plan (forgedcc `docs/plans/2026-12-03-c3-neutral-blocks.md`) and told this session. This was open
   decision 1.
10. **The procedural graph evaluator lives in UberTopo** (§4, §7 step 5). The owner decided this on 2026-12-16,
    after forgedcc's boundary report (forgedcc `docs/research/2026-12-16-repository-boundaries.md`), and
    confirmed it to this session. coredcc's evaluator stays what it is, for the small graphs that drive a
    scene.
11. **coredcc's `GraphDef` is the only graph that people edit for procedural work** (§7 step 5). Owner,
    2026-12-16, in forgedcc's boundary-review session, and confirmed to this session. The report recommended it
    as a compiled kind, with one bridge to UberTopo's evaluator. The bridge was unproven then; the spike of
    2026-12-23 showed that it works (§7).
12. **Running a generator has to work without coredcc** (§7 step 5). Owner, 2026-12-16, the same way. Each
    procedural system has a run part, on litestl and UberTopo only, and an author part that links coredcc.
13. **UberTopo stays one repository for now.** Owner, 2026-12-16, the same way: to be looked at again after a
    few procedural generators are built.
14. **The skeletal system lives in coredcc, and the code that deforms geometry in UberTopo** (§6). Owner,
    2026-12-20, in UberTopo's session, which recorded it as PD-001 with the owner's words: "we'll design the
    exact system later." Read there, and the owner accepted this strategy's record of it on 2026-12-20.
15. **Instances live in coredcc's render-geometry capability,** as a list of transforms over a prototype's
    mesh, which forgedcc's renderer and Unreal both read (§7, "What it takes to see a generator's output").
    Owner, 2026-12-20, accepting this session's recommendation. This was open decision 8.
16. **The kernel milestones K1 to K4 run beside milestones 4 to 7** (§14). Owner, 2026-12-20, the same way.
    This was open decision 9.

### Open
Each has a recommendation, and the strategy above assumes it. The numbers stay as they were, so that
references from other documents still point at the right one.

1. Decided: see 9 above.
2. Decided: see 7 above.
3. **Headless before the window?** Recommended: yes (§14).
4. **One combined native image, UberTopo included?** Recommended: yes; it answers UberTopo's DEC-005 (§5).
5. **Menus and keymaps: portable in coredcc, or each host's?** Recommended: each host's for now (§11).
6. **Is animation after the window acceptable?** Recommended: yes (§6).
7. Decided: see 8 above.
8. Decided: see 15 above.
9. Decided: see 16 above.
