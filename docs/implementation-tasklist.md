# Implementation task list

The master list of plans and their state. The architecture plan
(`docs/plans/2026-11-19-architecture.md`) defines the phases. Each phase gets its own
implementation plan before work starts, and each plan is pressure-tested first (see
CLAUDE.md). `docs/index.md` lists all documentation.

States: `todo`, `planning`, `planned` (written and pressure-tested, waiting on the owner's answers), `pressure-tested`,
`in progress`, `done`, `reviewed`.

Plans marked done or reviewed were retired on 2026-12-23: their durable content is in `docs/` and the files are
deleted. Read one with `git log --diff-filter=D -- docs/plans/<name>.md`, then `git show <commit>^:docs/plans/<name>.md`.

## Plans

| # | Plan | Phase | Depends on | State | Feature report |
|---|---|---|---|---|---|
| 1 | [Architecture](plans/2026-11-19-architecture.md) | all | — | pressure-tested | — |
| 2 | [Integration test app](plans/2026-11-19-test-app.md) | TA0–TA4 | staged with P0–P6 | in progress (TA0-TA3 done; TA4 built in P6a) | — |
| 3 | P0 scaffold and interface system | P0 | 1, 4 | reviewed | [interfaces](reports/feature-report-interfaces-2026-11-20.md) |
| 4 | P0b litestl PRs | P0b | 1 | done (litestl #4 B, #5 A, #6 C1 merged; C2 moves to P1f) | — |
| 5 | P1 application spine: library, props, datapath, commands | P1 | 3 | reviewed | [props and parsers](reports/feature-report-props-parse-2026-11-21.md); [library and datapath](reports/feature-report-lib-api-2026-11-21.md); [commands and undo](reports/feature-report-command-2026-11-21.md); [script bindings](reports/feature-report-bind-2026-11-22.md); [TS spike](reports/feature-report-ts-spike-2026-11-22.md); [TA1](reports/feature-report-ta1-2026-11-23.md) |
| 6 | P2 library IO and layout | P2 | 5 | reviewed | [library IO](reports/feature-report-library-io-2026-11-24.md); [layout](reports/feature-report-layout-2026-11-25.md) |
| 7 | P3 objects, transforms and BVH | P3 | 5 | reviewed; timings to be confirmed on an idle machine | [objects and transforms](reports/feature-report-scene-2026-11-25.md); [BVH, View and picking](reports/feature-report-bvh-2026-11-25.md) |
| 8 | P4 tools, overlay rendering, Unreal spike | P4, P4b | 7 | reviewed | [tools and overlay](reports/feature-report-tools-overlay-2026-11-26.md) |
| 9 | P5 graph and instancing | P5 | 5 | reviewed | [graph](reports/feature-report-graph-2026-11-25.md) |
| 10 | P5c scene evaluator | P5c | 7, 9 | reviewed | [scene evaluator](reports/feature-report-scene-evaluator-2026-11-25.md) |
| 10b | Naming pass (audit: [naming](reports/naming-audit-2026-11-26.md)) | before P6 | 8, 10 | reviewed | [naming pass](reports/feature-report-naming-2026-11-26.md) |
| 11 | P6a N-API addon (risks: appendix) | P6a, TA4 | 8, 10, 10b | reviewed | [N-API addon](reports/feature-report-napi-2026-11-28.md) |
| 11b | [P6b integration spikes: faberforge, UberTopo, UnrealHistory](plans/2026-11-29-p6b-integration-spikes.md) (risks: [appendix](plans/2026-11-29-p6b-integration-spikes-risks.md)) | P6b | 11 | steps 1 to 11 done (2026-11-30); steps 1 to 5 reviewed; the UberTopo spike (steps 6 and 7) was retired on 2026-12-06, replaced by UberTopo's own `source/ubertopo/dcc/` | [API for script hosts](reports/feature-report-p6b-2026-11-30.md); integration |
| 12 | [DCC host integration strategy](plans/strategy/README.md) | after P6 | 11b | in progress; its §14 has the state of each track | — |
| 12a | A1: kits | Track A, step 1 | 12 | done | 2026-12-01 |
| 12b | A3: the render-geometry capability | Track A, step 3 (G1–G5) | 12 | reviewed (2026-12-03): G1 `973b2e0`, G2 `a765d18`, G3 `baa564b`, G5 `a30a48f`, G4 `423f82d`, the review's fixes `260977d` | [render geometry](reports/feature-report-render-geometry-2026-12-03.md) |
| 12d | A3b: active attributes | Track A, with step 3 (B1–B3) | 12b | reviewed (2026-12-04): B1 `2cd8c8c`, B2 `3fd8864`, B3 `89a26ad`, the review's fixes `a816a98` | [active attributes](reports/feature-report-active-attributes-2026-12-04.md) |
| 12e | A2: list, struct and bytes values | Track A, step 2 (V0–V5, P1, P2, V7) | P1 and P2 on 13 (O2); V0–V5 on the owner's answer (its §9) | done: V0 to V5a done (`aaab2b2`, `028713c`, `c10e3ac`, `d687486`, `7102b5e`, `1935864`) and V5b (`0d89e52`) done; V7's times (`419dcd1`) and feature review done (fixes `70abbb9`): reviewed; P1 was pressure-tested on 2026-12-06 and split (the plan's §13): P1a (a list of pointers that nothing stores) done (`801afeb`, 2026-12-06), and P2 (sets of blocks as lists; pressure-tested 2026-12-06, the plan's §14) done (`ef97608`, 2026-12-06); both were pushed with row 13's O3 on 2026-12-06, after forgedcc and UberTopo had built against them; P1b (pointers a block keeps) done (2026-12-08: K1 `f5e3fa3`, K2 `ab608ba`, then the times and documents; its plan, pressure-tested 2026-12-07); draft 3 after two pressure tests; the owner answered §9 on 2026-12-04 (yes to all) | — |
| 12f | A5: the serializer in litestl, schemas in library files, custom properties | Track A, step 5 (F0–F5, L1–L3, U1–U3) | 13 (O3), 16 (S1) | draft 4 after three pressure tests; the owner answered all of its §10 (2026-12-11). F0 done (`43ca120`, 2026-12-11; the plan's "F0 results" has the numbers). L1 done (litestl PR #46, merged 2026-12-11 as `b82601f`..`687fe3f`; coredcc pins `687fe3f`). U1 done (`e17299b`, 2026-12-11; "U1 results"). F1 done (`6f9ccc4`, 2026-12-11; "F1 results"). L2 done (litestl PR #47, merged 2026-12-11), with a fix to `Vector` found on the way (litestl PR #48). L3 done (litestl PR #49, merged 2026-12-11 as `1e467a4`, which coredcc pins; "L3 results"). F2 done (`d52ca10`, 2026-12-11; "F2 results": a payload with a schema is less than half the size of named entries and no slower, which was the bar for going on). F3 done (`d3ff2b6`, 2026-12-11; "F3 results"). F4 done (`5acf2a2`, 2026-12-11; "F4 results"). U2 done (`2611110`, 2026-12-11; "U2 results"): custom properties are kept by a save. U3 done (`7d1024a`, 2026-12-11; "U3 results"): custom pointers and lists of them, and a Pointer member that takes any block. F5's measures and documents done (`367dddc`, 2026-12-11; "F5 results", [schemas.md](schemas.md)); the feature review's fixes done (`c5a2bfc..c68f443`, litestl PR #50 at `319ba7d`, 2026-12-11; "Feature review fixes"): reviewed | [schemas and custom properties](reports/feature-report-schemas-custom-props-2026-12-11.md) |
| 12g | `coredcc.Object` with a schema | after Track A, step 5 (the owner, 2026-12-12) | 12f | done (`a72eae1`, 2026-12-12): an object's payload is fields of a schema, one layout for each transform type and version; objects saved before it stay placeholders (no reader for the old form, the owner's decision). Pressure-tested, then reviewed six times against master's behaviour (78 of 88 steps equal, 10 better, none worse); its results say what each review found | — |
| 12c | [A7: aspects of a datapath write](plans/2026-12-12-a7-write-aspects.md) | Track A, step 7 (W0–W3) | 13 (O2), done | plan (2026-12-12), pressure-tested: the waste it removes looks small (its "Pressure test"). The owner chose W0 (the measurement) and W1 (the mechanism, nothing tagged), 2026-12-12. **W0 and W1 done** (`b980fad`, 2026-12-12): `bench_aspects`, `kOtherAspect`, `ApiMember::posts`; no row W2 could change meets W0's bar with the cheap bounds (its "Results"); with costly bounds the shared block's row is over twice the `invalidateData(Selection)` row. W2 and W3 are put off until later (the owner, 2026-12-13) | — |
| 12h | [A6: what shading networks need of `graph/`](plans/2026-12-13-a6-compiled-graphs.md) | Track A, step 6 (G1–G6) | 12e, 14 (S1), done | plan (2026-12-13), pressure-tested and revised (its "Pressure test"); the owner answered its five questions as recommended and put G6 off (2026-12-13). **G1 done** (`097b10e`, 2026-12-13): kinds of graph, compiled node types, graph payload version 2. **G2 done** (`cb31dfd`, 2026-12-13): kinds for commands and scripts (`core.graph.new` with a kind, a graph's `kind` member, `nodeTypes` and `graphKinds`). **G3 done** (`76232d8`, 2026-12-13): the `color` socket type, one conversion table for every graph (bool, int, float, vec2, vec3, vec4 and color all convert to each other), the luminance weights as a setting. **G4 done** (`d287e7e`, 2026-12-13): `flattenGraph`, groups expanded as a compiler reads them, held to the evaluator by a comparison test. **G5 done** (`8fc24a4`, 2026-12-13): `valueParam`, a view's `structureKey`, `structureHash`, `values()` and `current`. **G6 done in a smaller form** (2026-12-30, approved by the owner that day): a kind's function that upgrades old graphs when they are read (`graph/upgrade.h`; the plan's §7) | — |
| 13 | Optional properties and one absence value (audit: [optional-audit.md](optional-audit.md)) | O1–O3 | — | O1 done (`1e9a175`, 2026-12-05; the plan's §10 has what building found). O2 done (`024f98d`, 2026-12-06; §10). O3 done (`24fe8bb`, 2026-12-06; §10), pushed with A2's P1a and P2 in one window (OQ-O13); UberTopo and forgedcc follow with their commits for it. v6 (2026-12-05) answers review 5, which found no blocker; v5 answered review 4 with the owner's decisions and built on A2 | — |
| 14 | Script inputs and `fromContext` | O5–O6 | 13 | O5 done (`e0d4ea7`, 2026-12-07; the plan's §10 has what building found). O6 done (`521e020`, 2026-12-08; §10). The re-run plan's C2 and C3 can start. v6 (2026-12-05) answers review 5 | — |
| 15 | Re-run commands: blocks under redo slots, a locked context | C1–C3; Track A, step 4 | C2 on 14 (O6) | C1 done (`3ba5424`, 2026-12-03). v7 after review 5 (2026-12-10). C2 done (`58321d2`, 2026-12-10; the plan's §10 has what building found). C3 done (2026-12-10; §10). The nine candidates it left are RerunSafe (2026-12-15; §11). G2, the one problem §11 left open, is fixed (2026-12-16; §12) | — |
| 16 | Block snapshot undo | S1–S4 | — | Done: S1 (`16e1958`, 2026-12-03), S2 to S4 (`34e9cfe` to `daf8c16`, 2026-12-16). The plan's §12 has S2 to S4 as built | — |
| 17 | Relations index | S0–S5 | — | draft 2 after one pressure test; OQ1 and OQ11 settled (2026-12-08). S0 done (`1b086bd`, 2026-12-08; the plan's §10 has the numbers). S1 done (`3e7890f`, 2026-12-09; §10). S2a done (`8f311aa`, 2026-12-09; §10). S2b done (`523e2a9`, 2026-12-10; §10; breaks Scene membership calls for hosts). S3 done (`943255b`, 2026-12-11; §10). The sticky-error fix done (`e740ba8`, 2026-12-11; §10). S4 done (`26b36ef`, 2026-12-13; §10). S5 done (`95f836b`, 2026-12-13; §10). Complete: one delete costs the same at 400 and 6400 objects; follow-ups in §10 (C13) | — |
| 18 | Evaluator: structural changes without a full lookup | S0–S6 (S4 optional) | 17 | v3 after two pressure tests; OQ1-OQ3, OQ13-OQ15 settled (2026-12-13). S0 done (`a71e164`, 2026-12-13; counters and bench cases; the plan's §11 has the numbers and the time targets). S1 done (`ed86dbb`, 2026-12-14; the change log, 1024 entries by the owner's choice; §11). S2 done (`f89289b`, 2026-12-14; lookups patched for named changes: a click 0.86 to 0.032 ms and a reparent 1.85 to 0.057 ms at 6400; a debug audit against full lookups; §11). S3 done (`fdd16c8`, 2026-12-15; stable places: deletes, undo and adds patch, an evaluated delete 1.44 to 0.084 ms at 6400; §11). S4 skipped by the owner (2026-12-15). S5 done (`eb443be`, 2026-12-16; child lists, depths and a dirty-driven walk: a patched delete, undo, reparent or click no longer grows with the scene; §11). S6 done (`42e8fae`, 2026-12-16; timed growth cases for an evaluated delete and reparent, docs, the bench beside S0). **The plan is finished** | — |
| 19 | Attachments on the datapath, and unit families for light | A1–A3, U1, U2 | — | plan (2026-12-16), written by an Opus agent, pressure-tested once and revised (its "Pressure test": two breaks, in the undo of a write grouped with an attach or detach and in a unit's name). The owner answered its six open questions as recommended (2026-12-16). A1 to A3, U1 and U2 are built and on master (2026-12-16; the plan's results sections) | — |
| 20 | What is wrong in a graph, without evaluating it | T1, T2 | — | plan (2026-12-16), written by an Opus agent; the planner's own suggestion, which no host asked for. Pressure-tested once and made smaller: `graphCycles`, a tested example of the other checks, and tests of `topology()` on compiled kinds, in place of a `graphProblems` list, which waits for its first reader. T1 and T2 are built and on master (2026-12-16; the plan's results sections) | — |
| 21 | [Script commands that fold](plans/2026-12-17-script-command-folding.md) | F1–F3 | 16 | v3 (2026-12-17): pressure-tested twice and revised; the owner chose the proposals of its §8. F1 to F3 built (2026-12-17) and on master; the plan's §10 has the planted faults | — |
| 22 | [C++ plugins](plans/2026-12-26-cpp-plugins.md) | stages 1 and 2 here, 3 in UberTopo, 4 and 5 in forgedcc | — | plan (2026-12-26), draft 2 after one pressure test; the owner approved it with all four recommendations (2026-12-26). All five stages are built (2026-12-26; the plan's §13 to §17; the guide is [plugins.md](plugins.md)), and a trial with a model worked (§18) | — |
| 23 | Graph nodes from C++ plugins (forgedcc's `docs/plans/2026-12-31-plugin-graph-nodes.md`) | stages 1 and 2 here | 22 | stage 1 is built (2026-12-31): [node types of compiled kinds and API structs](replacing-node-types.md) can be replaced and removed, and writes by path to params and inputs can be undone across it. Stage 2 is built (2026-12-31): a plugin can have [parts](plugins.md#parts) besides commands, which libraries of the host offer. UberTopo's nodes come next, there | — |

## Schedule of plans 13 to 16
Scheduled 2026-12-02 by the session that owns Track A, at the owner's request through the session that wrote
the plans. Each plan's §6 has what a stage lands and its tests.

### Order
| When | Stages | Why there |
|---|---|---|
| Now | C1 | Needs nothing else. |
| Now | S1, then S2, S3, S4 | Need nothing else. S4 needs only S1 to S3. |
| After review 5 of 13 and 14, which the owner calls | O1, then O2, then O3 | A chain. O3 breaks hosts, and is pushed with A2's P1a and P2 (plan 13's OQ-O13). |
| After O2 | O5 can start; A2's P1a, then P2 | O5's refusal tests need O3, so it lands after O3. P1a and P2 are built after O2 and pushed with O3. |
| After O3 | O6 | Needs O3's required check. |
| After O6 | C2, then C3 | C2 hashes the `fromContext` captures that O6 makes. |

- **C1 and S1 can run side by side** in two worktrees. Both edit `lib/library.cc` and the executor's record
  code, so the second to merge rebases.
- We should **land O1 to O3 early**. Milestone 1 of the strategy doesn't depend on O1 to O3. However, UberTopo
  and forgedcc will soon write many more command and property defs, and O3 changes what every host must put in
  those defs.
- **At most 4 worktrees at a time** (`tools/new-worktree.mjs`), counted across every coredcc session.

### O3 and the hosts
- O3 breaks UberTopo and forgedcc (`docs/optional-audit.md`, "Hosts: known cases"), and so do A2's P1a and P2. The
  three are pushed in one window, so the hosts change once (plan 13's OQ-O13, 2026-12-05). The session that
  lands them tells both hosts' sessions when O2 lands, and pushes once each has a commit ready.
- forgedcc builds against a coredcc that contains the commit UberTopo names, and UberTopo's adapter tests run in
  its build. So the order at O3 is:
  1. O3 lands on coredcc master.
  2. UberTopo fixes its cases and pins a coredcc with O3.
  3. forgedcc pins both and fixes its own defs. Until step 2, forgedcc stays on a coredcc from before O3.
- forgedcc's next step, the material, light and camera blocks (strategy step C3), makes Pointer properties and
  command inputs. They are written to the rules of plan 13 from the start, so O3 changes little there.

### Against Track A (strategy §14)
| Track A step | Order against these plans | Why |
|---|---|---|
| 2, list, struct and bytes values | V0–V5 and V7 before O1 (owner, 2026-12-04; done); P1 and P2 after O2, pushed with O3 | Both rewrite `props/def.cc`, `props/value.h`, `props/bag.cc` and `props/value_io.h`. Plan 13's v5 §4.5 covers the three kinds. |
| 3, render geometry | Any time | Shares no files with the four plans. It moves ahead of step 2. |
| 4, what UberTopo's datapath-undo plan needs | Done (2026-12-10): D0 to D5b and C1 to C3 are merged | The re-run plan answers that plan's OQ-D10. |
| 5, the serializer and schemas in files | After O3 and S1 | O1 changes how an absent Pointer is written, and schemas record Optional. S1 adds the `assign` slot, which the new serializer has to fill. |
| 6, what shading networks need of `graph/` | After S1 and step 2 | S1 changes how a graph definition is restored and invalidated. List-valued parameters need step 2. |
| 7, aspects of a datapath write | After O2, and before shading networks are edited from a window | It adds a field to property defs, in the files O1 and O2 rewrite. |

- **If the pressure test of 13 and 14 is not called before step 2's plan is ready,** the owner decides which
  goes first. Step 2 first means O2 has to cover three more kinds.
- **Kits:** a new `register*(Runtime &)` function in any of these stages opens a `CoreKitScope`
  ([kits.md](kits.md)). `test_bind_kits` fails for a registration of coredcc's that no kit owns.

Each plan file is created in `docs/plans/` when its phase starts, and its row is linked
then.

## Process

### Feature reviews
- When a major architectural feature is complete, a fresh agent reviews the feature's
  whole API surface. It gets the headers, the bindings and the generated TS, and the
  relevant plan section, but not the author's reasoning.
- It looks for: inconsistent naming and conventions, leaky or missing abstractions,
  ownership and lifetime traps, things the bindings or foreign implementations can't
  express, gaps against the plan, and APIs that will be hard to change later.
- Its findings are rewritten (not pasted) into
  `docs/reports/feature-report-<feature>-<YYYY-MM-DD>.md`, with each finding's
  resolution: fixed, deferred (with where it's tracked), or rejected (with why).
- The feature's row above links the report and moves to `reviewed`.
- The features to review are those named in the "Feature report" column.

### Where work happens
- **Serial phase: directly on `master`.** P0, P0b and P1 are a chain, so there is nothing
  to parallelize until P1 is done.
- **litestl changes** are made in coredcc's own submodule checkout (`extern/litestl`) on a
  branch, and go up as PRs against `joeedh/litestl`. Never in `C:\dev\litestl`.
  - The gitlink on master only points at litestl master commits. coredcc work that needs
    an unmerged PR waits on one local branch until the PR merges.
- **Parallel phase: worktrees, at most 4 at a time.** After P1, P2, P3 and P5 are
  independent. Then P4 (after P3) and P5c (after P3 and P5).
  - Worktrees are siblings of the repo: `C:\dev\coredcc-<branch>`.
  - Each branch is rebased onto master and merged with `git merge --ff-only`.
- **The remote** is https://github.com/joeedh/coredcc (public, since 2026-11-25). Master is pushed after each
  merge, once the pre-commit gate has passed. Worktree branches stay local.
- **Gates:** `node tools/gate.mjs pre-commit`, by hand, and CI (`.github/workflows/ci.yml`) for everything else,
  since 2026-11-25 (`docs/building.md`). After a push, its CI run is watched, and a failure is fixed first.

### Build cache for the parallel phase
- Done 2026-11-24: `retired plan 2026-11-23-build-cache-worktrees`. How to use it:
  `docs/debugging/build-cache.md`.
- The user's sccache fork (`C:\dev\sccache`) does the caching. Never run it without
  `SCCACHE_SERVER_PIPE`.

## Tracked, without a plan yet
- **Relations index follow-ups** (see [embedding.md](embedding.md), "References between blocks"): `scanLists`'s
  placeholder walk, `Scene::pruneRemoved`, the scene walk of `DuplicateObjects` with children, the sticky-error callers
  listed there, and the two-argument `writeRef` that hosts and tests still use.
- **Block snapshot undo:** no built-in command uses `BlockSnapshot` yet; building `SnapshotUndo` on `SnapshotStore` is
  undecided.
- **Tests on a shared library:** clean-build and ctest time on the DLL are unmeasured (litestl compiles twice), and
  `litestl/math/matrix_bindings.h:18` caches an `Enum *` per module.
- **What UberTopo's procedural generators may need of coredcc** (the host strategy's §7 and §14, 2026-12-20).
  None has a deadline:
  - what UberTopo's bridge spike finds missing in `graph/`. After its stage 2 (2026-12-23; UberTopo's
    `docs/plans/2026-12-23-bridge-spike-outcome.md`):
    - No command copies, pastes or duplicates nodes inside a graph, or moves nodes into a group. The parts to write one
      exist (`stateOf`, `newId`, `insertNode`, `insertLink`). For procedural graphs it should take both halves of a
      feedback pair or refuse.
    - **Built (2026-12-24), [the plan](plans/2026-12-24-enum-sockets.md):** sockets of an enum type, so that an enum such
      as a roof style can be an input of a group, and payload sockets registered by name at run time.
      UberTopo's part (the plan's section 6) is merged (UberTopo#14, 2026-12-24).
  - a group instance on a pinned version of its definition;
  - instances in the render-geometry capability (the strategy's decision 15, 2026-12-20); G2 is its first user.
    **Built (2026-12-24),** [the plan](plans/2026-12-24-render-instances.md) with both stages: the list and the
    meshes, and picking ([render-instances.md](render-instances.md));
  - several materials in one mesh of render geometry: a generated building has brick and glass (the strategy's K1).
    **Built (2026-12-24),** [the plan](plans/2026-12-24-mesh-materials.md) with both stages: meshes, then instances and
    scripts ([mesh-materials.md](mesh-materials.md));
  - the skeletal system, which the owner placed in coredcc and will design later (the strategy's decision 14).
- **An own field of an object from a writer that doesn't write its own fields present** (the object schema's
  last review, 2026-12-12). When a record has one field named like an own field (`flags`, `parent`) and no own
  field of that name, a read by name gives it to the own field, and an upgrade doesn't see it; master showed it
  to the upgrade and left the own field at its default. This build always writes the own field present when
  it keeps one of that name, so only a hand-built file or a foreign writer makes one
  ([file-format.md](file-format.md) says what a writer must do).
- **A kept field written as a named entry stays an entry when the read runs migrators** (A5's feature
  review, 2026-12-11; finding 30 of its report). A provider that went from `fields()` back to `bag()` writes
  a kept field as an entry with tag 0xFF. `fields()` reads it as the kept field again, but not when the type
  has a chain of migrators to run on that payload: then it is kept as an entry and no def is offered it.
- **The first read of a custom list of pointers after any change to the Library checks every item**
  (A5's U3, 2026-12-11; "U3 results"). The live view is kept until the Library's epoch moves or the slot is
  written, so later reads of `xs[0]` or `xs.length` are fast, but 100,000 items cost about 6 ms once per
  change. A read of one item alone would need an item accessor on `ValueAccessor`. A path also can't go
  on past a pointer inside a list (`value[0].name`), which is the datapath's rule for any list.
- **`testapp` and `testapp_napi` fail now and then** with "timed out waiting for the CDP port" when two NW.js runs
  overlap on one machine. (The entry about `esbuild-wasm` hanging in CI that stood here is closed, 2026-12-17: the
  script suites use the native `esbuild`; [debugging/ci-and-tests.md](debugging/ci-and-tests.md), "CI: `spike_ts`".)
- **`canRun` of the custom-property commands builds a definition set on every call** (A5's U2). A UI that
  polls it pays more than the old check of one def; not measured.
- **A pointer target with no name is written to a schema by its id** (A5's F4, 2026-12-11; "F4 results").
  That happens for a struct id that is never registered, for a layout made before its target's kit
  registers the name, and for an older file's def that gave the target by id. An id is a hash of the name
  (`base/id.h`), so a build that knows the type still matches it; a build that doesn't can't show its
  name. Refusing such a layout would break legitimate programs, so it stays. `FieldLayout::make` takes a
  source of names for the cases where a Library knows one.
- **Reading a def from script costs about 60 KB of stack at the nesting limit** (A5's F4, 2026-12-11):
  `fieldDefs` on a def nested 12 deep, native Debug; 46 KB in WASM Debug. `test_props_def_data` fails above
  128 KB. It adds to the thin margin of the entry below when called from deep inside nested commands.
- **Two limits of payload migration** (A5's F3, 2026-12-11; "F3 results"). A migrated read copies each
  value the chain is shown, to compare it afterwards, and that copy isn't charged to the load limit, so a
  migrated payload can use about twice its budget. And a null pointer stored under a name no def has can't
  be renamed by a migrator, which doesn't see nulls: it is written back under the old name for good.
- **Left by A5's feature review** (2026-12-11; the plan's "Feature review fixes"). Each was out of scope or
  needs a design decision:
  - **Editing a definition in place: built** (2026-12-17; the plan):
    `core.customProperty.edit` and `CustomProperties::edit`.
  - **A range can't exclude 0 for an Optional number or a list of numbers** (found 2026-12-17).
    `PropertyDef::validate` checks the default that the kind implies, also where nothing reads it, so `add` and
    `edit` refuse such a range.
  - **No C++ setter of a custom property other than by path.** C++ reads with `CustomProperties::stored`
    but writes through `setValue` on a datapath, which needs a `Context`.
  - **No warning when one type writes many schemas.** A default that differs per block gives each block a
    schema of its own (100,000 in F5's run), silently.
  - **A newer-version `CustomProperties` attachment is invisible to `listPlaceholders`.** It stays opaque
    with an issue, but the type is registered, so the listing skips it and `readFields` isn't offered.
  - **Scripts get the propertyMeta form of a definition; the add command is narrower than def data; Flags
    are capped at 63.** A script reads `meta(path)`, not def data; `core.customProperty.add` and
    `.edit` can't set every part def data holds (an item's UI name and description, length and count limits); a custom Flags has at most 63
    items where a field allows 64.
  - **A schema's identity includes UI text.** Two sets of definitions that differ only in a UI name or a
    description are two schemas, so a file holds both and a read goes through `matchFields`.
  - **`FieldLayout` has two error channels.** `make` returns a `Result`, but `formerly()` records its first
    refusal in `status()`, which a caller must remember to check.
  - **The sibling read functions are named unevenly:** `fieldDefs`/`readFields`,
    `attachmentFieldDefs`/`readAttachmentFields`, `payloadFieldDefs`/`readPayloadFields`, and
    `BlockReader::fieldDefs`.
- **Files with objects of both forms** (the object schema, 2026-12-12). A file opened with objects saved
  before 2026-12-12 keeps them as placeholders; given new objects and saved, it holds objects no single
  build reads all of. There is no migration of version-1 object payloads; the owner chose this.
- **A kept pointer field keeps its target alive for the object's life** (the object schema's second
  review, 2026-12-12), also while another transform type hides the field. Master let the target go with a
  change of type. Documented in `schemas.md` and `embedding.md`.
- **A waiting object keeps every field but its own whole** (the object schema). An own field of another
  kind in the file (`flags` as a pointer) is kept beside the one the object writes.
- **An object with a kept set of its own holds a schema of its own** (the object schema's third review):
  100,000 objects each with a distinct kept field hold about 3.6 KB of litestl heap each for their schemas
  and about 0.9 KB of std heap for the intern keys, and the first save takes 1.7 s against 0.45 s when
  they share one. Both go with the objects now, and `byteSize()` counts them.
- **A check of custom properties that no test can fail** (A5's U2, 2026-12-11; "U2 results"). The weak
  table that finds a set by its schema (`forSchema`) checks that an entry's schema is still alive, since a
  new schema can reuse a freed one's address. Removing the check was not caught: the Windows heap didn't
  reuse the address in `test_a_set_per_block`. A test needs a way to force the reuse.
- **The workaround for litestl's `Vector::contract()` can go** (A5's U1; `docs/debugging.md`). litestl
  fixed it in PR #48 (`e85a8a5`), which coredcc pins; `scene/custom/data.cc`'s `install` still avoids it.
- **litestl's record serializer was never built with a WASI sysroot or a sanitizer** (A5's L1 and L3).
  Both PRs say so; coredcc's WASM presets build and test it through coredcc only. One size check (a block
  against a 32-bit `size_t`) has no test, since a 64-bit build can't reach it.
- **The nested-command test had almost no stack to spare** (found 2026-12-11 building A5's U1). Closed
  2026-12-21 by the [stack guard plan](plans/2026-12-20-script-call-stack-guard.md): a level takes 17 KB
  where it took 43, two tests bound it, and a call into a script with too little stack left is refused.
  Still open from it: whether the smaller `PropertyBag` costs speed was not measurable on a busy machine
  (the plan's section 9).
- **A record that changes whether something exists and also writes to it loses its history** (found
  2026-12-11 by the A5 plan's third pressure test, by reading; no test shows it yet). A record checks every
  step before any acts, and `core.property.set`'s check answers `HistoryLost` for a path that doesn't
  resolve on a live block (`command/set_property.cc:152-163`, `command/executor/record.cc:120-134`). Custom
  properties get a flag for their own writes (A5, U1). A node added to a graph and written in one group had
  the same hole. Closed for a node's params and inputs (2026-12-31, `graph/set_value.h`,
  `tests/graph/test_graph_replace_undo.cc`). Still open for its other members, such as `label`.
- **A datapath write tells listeners that everything about its owner changed** (row 12c; the owner asked on
  2026-12-03 that this be scheduled).
  - `setValue` and `core.set` post to the ChangeBus with every aspect set (`api/resolve.cc:824`,
    `command/set_property.cc:266`).
  - So a write that touches no geometry costs as much as one that does. The scene evaluator drops the kept
    bounds of the block (`scene/evaluator.cc:722-733`), and every graph kernel that read the block runs again.
  - The results are right; the work is wasted. It will show once properties on a data block are written
    often: an active attribute, a material's settings, a custom property.
  - **The intended fix** is to let each property def list the aspects that a write to the property posts, so
    that a write posts only those aspects. A def that doesn't say keeps posting all of them, so nothing that
    works today changes.
  - **To settle in its plan:** a bit for "a property that isn't geometry", since bits 0 to 15 are coredcc's;
    what attachments' members post; and whether script-defined properties may say.
  - **W1 is built (2026-12-12):** a member says what a write posts (`ApiMember::posts`, `kOtherAspect`), and
    both write paths post it. No member in coredcc is tagged, so nothing behaves differently yet.

- **`attachments` on the datapath of `coredcc.Object`, `coredcc.Scene` and `coredcc.ObjectData`**
  (`addAttachments`). forgedcc's C3 plan asked on 2026-12-03 (its §9); it doesn't block C3.
  **Done** (2026-12-16): row 19, its plan, stages A1 to A3.
  - Without it `objects["Cube"].attachments["render.MaterialSlot"].material` isn't a path, so a material is
    assigned only through forgedcc's command, and an editor can't show the slot.
  - On `coredcc.ObjectData` every data type gets it, UberTopo's complex included.
  - It gives the active attributes (row 12d) a second address on every data block. Their members go by the
    owner, so both addresses behave alike; that plan's B1 has to test it.
- **Unit families for light:** illuminance (lux), luminous intensity (candela), luminance (nits) and exposure
  (EV), so that a property sheet shows and converts them as it does lengths. From the same plan; `props/units.h`
  is where they would go. **Done** (2026-12-16): row 19, the same plan's stages U1 and U2. EV is a
  label that converts to nothing.

- **`core.object.lookAt`.** forgedcc's kit has `render.lookAt`, one `core.object.applyDelta` sub-command
  from the object's evaluated frame. Every host's cameras and lights want it, so it may belong in coredcc
  (forgedcc's C3 plan, "Outcome", 2026-12-04).
- **Remembered inputs of a command that makes a block.** A second `render.material.new` took the first
  one's color: value inputs are remembered between runs unless they say `NotRemembered`. Either commands
  with a block output default to not remembering, or `docs/embedding.md` says to mark them (same source).
  The optional-properties plan's stage O3 is where input rules are being settled.

- **Take out the reading of block ids as text** (A2's stage P2, the plan's §3.10): `listLiteral` in
  `command/literal.cc` reads a quoted string given for a list of pointers as `formatBlockIds` text, so that
  layouts and agents' invocations written before P2 keep working.
  - **When:** one release after P2 is pushed, and once forgedcc's three test invocations by text are lists.
  - With it go its tests (`test_id_text` in `tests/command/test_command_pointer_lists.cc`, the end of
    `testOthers` in `tests/scene/test_scene_objects.cc`, "the objects input" in `tests/wasm/scene.test.ts`)
    and the lines about it in `docs/values.md`.
- **A smaller pointer in a list of blocks.** An item is 264 bytes, of which a pointer to a whole block needs
  the id's 16: a set of 100,000 objects is 26 MB in each record that holds it (the A2 plan's §12).
  - Either a ref without inline room for key segments, or a flat payload for a list whose items are all
    pointers to blocks. `PropValue::listEach` and `blockIdsOf` are how callers read such a list, so neither
    changes them.
  - **When:** if histories of bulk commands on large scenes run into the memory budget, which counts a
    record's inputs since P2.

## Current focus
- litestl #4-#6, #8-#11 and #14 merged; coredcc pins litestl master `e36c8fd` (2026-11-25).
- P1 on master:
  - P1a (props) and P1b (parsers) are done and reviewed. The review's findings are
    fixed or tracked in `docs/reports/feature-report-props-parse-2026-11-21.md`.
  - P1c (lib) and P1d (api: resolver, canonical paths, ChangeBus) are done and
    reviewed together: `docs/reports/feature-report-lib-api-2026-11-21.md`.
  - P1e (command: executor, LinearHistory, undoable sets, LastUsed, block commands) is
    done and reviewed: `docs/reports/feature-report-command-2026-11-21.md`.
  - P1f steps 1-2 (Emscripten toolchain, wasm-st/wasm-mt presets, the suite under
    node) are done.
  - P1f step 3, C2 (litestl foreign dispatch), is done: litestl #9, plus #10 (N-API
    keeps an already-pending exception).
  - P1f step 4, `bind/` (facades, script commands, the manager), is done and
    reviewed: `docs/reports/feature-report-bind-2026-11-22.md`.
  - P1f step 5, the TS spike, is done and reviewed:
    `docs/reports/feature-report-ts-spike-2026-11-22.md`. It is the wasm-st ctest
    `spike_ts` (`npm ci` in `tests/wasm` first, or it skips).
  - P1f step 6, TA1, is done: the test app loads the wasm-st module
    (`source/coredcc/testapp`) and drives the spike's steps over CDP. It is the wasm-st
    ctest `testapp` (`pnpm install` in `apps/testapp` first, or it skips). Reviewed:
    `docs/reports/feature-report-ta1-2026-11-23.md`.
  - The end of P1 (build cache, worktrees) is done (2026-11-24).
- P2, P3 and P5 are on master and reviewed (2026-11-25). P4 and P5c are next, in worktrees.
- P4 is done in its worktree (2026-11-26): tools, gizmos, element transforms, strokes, the DrawList and its
  WebGPU renderer (TA3), and the Unreal spike (feasible: 11 of 11 checks). Reviewed:
  `docs/reports/feature-report-tools-overlay-2026-11-26.md`; what it deferred is in the plan, "After the review".
  - Open from P4's review, not built (its plan's "After the review" lists them): a text input event (IME, composed characters) beside KeyDown; unregistering or replacing a tool, brush or gizmo kind, for hot reload; a redraw-needed signal and a cursor signal from the ToolManager to the host.
  - Deferred by decision 2 of P4's plan: element selection tools, keyboard-driven transforms (G, R, S), snapping to elements, proportional falloff.
- Follow-ups from the attachments plan, for forgedcc (not coredcc's to build): its slot setter should write `material` through `attachments` (the owner-less `writeRef` rebuilds the relations index on each write); `render.Camera.exposure` and `render.Material.emissionStrength` get unit families; `render.Light.intensity` splits into one member per kind (done, 2026-12-19); a `render.Material` that should list attachments calls `addAttachments`. Unchecked: whether forgedcc's renderer listens for member names or aspects when a slot is written by path.
- P5's benchmarks are recorded in its plan (step 11). Edits that the journal follows are within the target;
  verifying everything and structural edits are not.
- Open after P3:
  - Its timings on an idle machine. Provisional ones, on a busy machine, are under the targets but for
    unlinking and linking again (63 to 90 ms, target 80).
  - Whether the prefetch of channels (`b8e39eb`) stays: FBX is faster with it, but moving every root may
    cost 1 ms more.
  - wasm-mt-release: `test_base_id` fails, because `tests/support/node_env.js` uses `ENV`, which that
    build leaves out. All BVH and scene tests pass there.
- Test app TA0, TA1 and TA2 are done: build the wasm-st preset, then
  `cd apps/testapp && pnpm install && pnpm test`.

## Open items carried over from retired plans (2026-12-23)
- **P5c scene evaluator:** no test yet for a Scene made from a placeholder, for the foreach diagnostic, or for the
  list-command placeholder refusal; the wasm suites were not run with part B; a script cannot set an inner provider.
- **P3 objects and BVH:** the timings are still to be confirmed on an idle machine.
- **P2 library IO:** the plan says joined paths are limited to 1,024 bytes; the code has `kMaxJoinedBytes` = 2 MiB.
  Neither is documented; settle which is intended.
