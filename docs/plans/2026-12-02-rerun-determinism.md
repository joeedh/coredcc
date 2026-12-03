# Re-run determinism: per-record id streams and a locked context (2026-12-02)

- **Status:** draft v5. v3 and v4 tried reclaiming a re-run command's own ids; review 2 broke v3 (§9).
  The owner then decided OQ-R3 another way: a command that makes blocks needs undo and redo handlers (§4.6).
  The other open questions in §8 wait on the owner.
- **Origin:** OQ-D10 of UberTopo's `docs/plans/2026-11-30-datapath-undo.md`, handed to coredcc on 2026-11-30.
  That plan's D0–D5b are merged (coredcc master `82c9899`).
- **Verified against:** coredcc master `82c9899`. Line numbers are from that commit.

## 1. Problem

A **re-run command** is one without a `redo` slot. It is redone by discarding its sub-commands and running
`exec` again (`CommandRecord::redo`, `command/executor/record.cc:246`, the branch for no `redo` slot). That
happens:
- on an ordinary redo;
- during D5's roll-forward, which redoes a re-run sub-command through `redo` (OQ-D9).

The second run of `exec` sees two things the first run didn't control:
- **New ids.** Every `Runtime::newLocalId()` returns fresh OS randomness (`base/runtime.cc`,
  `osRandomLocalId`). A block the first run made gets another `BlockId` the second time. A later record that
  stored the first id (a `SetProperty` on that block, a pointer input) no longer resolves.
- **Whatever context exists now.** The active scene, and host-held state the exec reads through the root
  (an `.active` item, a selection, the document's `lastUsed` and `toolSettings`), may have changed between the
  first run and the redo. Undo doesn't restore them.

So today:
- **Block-making commands can't be `RerunSafe`** (`CommandFlags::RerunSafe`, `command/command.h:158-177`). A
  re-run command, such as a TS command without `redo`, that runs one as a sub-command is refused by
  `CommandExecutor::checkRerun` (`command/executor/executor.cc:112`).
- **A re-run command's redo is only as faithful as its exec's reads.** A TS command that reads
  `scene.objects.active` in exec acts on whatever is active at redo time. Today a later record that named the
  first run's new block then fails loudly. With fixed ids alone, it would silently edit the wrong block
  (§9, scenario C), so ids and context have to be solved together.

## 2. Goal and non-goals

**Goal:** a re-run of a record's exec, after undo has restored the document, makes the same ids and reads
the same context as the first run, or fails the redo when it can't. Then:
- block-making commands whose exec reads only their inputs and the document can be `RerunSafe`;
- a script command without `redo` can make blocks through sub-commands, and its redo gives back the same
  blocks.

**Non-goals:**
- **Ids of other clients.** UberTopo's operator-derived ids, and other clients' `LocalId`s, don't come from
  `newLocalId()`. Those clients keep their own determinism (UberTopo uses persistent ids).
- **Replaying host reads.** §4.4 explains why a recording resolver is rejected.
- **Saving seeds in files.** Records aren't saved, and neither are their seeds.
- **Threads.** The executor runs on one thread; the stream stack (§4.1) is the Runtime's, on that thread, and
  asserts it.

## 3. What exists today

- **Id sources:** these five call `Runtime::newLocalId()`, and nothing else in `source/` does:
  - `Library::create` (`lib/library.cc:115-131`): draws an id, and retries up to 4 times if it is in use.
  - Duplicate (`lib/duplicate.cc:73-82`, `freshId`): the same retry.
  - Append's id plan (`lib/io/plan_ids.cc:158`).
  - A graph provider's block (`graph/provider.cc:93`): it goes through `createWithId`, which has no retry.
  - Graph node and link ids (`graph/def.cc:524-532`, `GraphDef::newId`): the low 52 bits, retried until free.
- **Keys that must stay secret, from the same source:**
  - Library's `BlockIdHasher` key (`lib/library.cc:58`).
  - The block reader's hasher (`lib/block_io.cc:395`), which duplicate's payload comparison also reaches.
- **The source is a host GUID function or OS randomness, "never a seeded PRNG: ids must not repeat across
  sessions"** (`base/runtime.h:112-120`, and the architecture's "Ids and identity"). Tests set a GUID source
  for deterministic ids (`tests/lib/test_duplicate.cc` and others).
- **Redo of a block-making command with a `redo` slot already keeps identity.** `CreatedBlocks` undo marks the
  block deleted (InHistory), and redo restores it (`command/block_commands.cc:172-215`). Only the re-run path
  loses it.
- **Discarding an undone create destroys the block and frees its id** (`CreatedBlocks::discard`,
  `command/block_commands.cc:219-230`, through `destroyDeleted`).
  - A `HistoryDestroysScope` defers this (`history.cc:49`, `:102`, `:247`, `groups.cc:177`: clear,
    truncation, eviction and a discarded group). The re-run path is not inside one.
  - The destroy is refused when a Live block holds a Strong ref to the deleted one (`lib/lifetime.cc:170-176`).
    The block then stays InHistory with its id, and the sticky error fails the redo.
- **What a Context carries** (`api/context.h`): the Runtime, the Library, the root struct, the executor, the
  tools, the active scene, the path prefix and the command bags.
  - **The prefix is already locked.** `CommandExecutor::start` canonicalizes it to a `StableRef`
    (`executor.cc:157-170`), and `BagScope` re-applies it around every slot (`executor/internal.h:15`).
  - **Pointer inputs from an invocation are already canonical.** The datapath is resolved at the invocation
    (`inputsFromInvocation`, `command/executor.h:738-741`) and stored as a `StableRef`. Path *strings* are
    resolved inside exec instead: SetProperty's path (`command/set_property.cc:77`), graph paths.
  - **The active scene is not locked,** and a script's exec may change it: `setScene` is allowed in `exec`
    (`bind/scene_facades.cc:83-98`). `Context::setScene` bumps the ChangeBus's structural epoch
    (`api/context.h:104-108`).
  - **Host state is not locked.** A collection's `.active` step calls the host's accessor
    (`api/resolve.cc:274-294`). Inputs filled from `LastUsedStore` (`runAt` with `lastUsed`,
    `bind/run_facades.cc:115-118`) aren't undone either.
- **`start` also runs for `canRun`** (`executor.cc:346`), which UIs poll.
- **Folding swaps only the bags** (`CommandRecord::adoptBags`, `record.cc:316-320`).

## 4. Design

### 4.1 Id streams on the Runtime

- **`IdStreamScope(rt, seed)`**, a RAII scope: while it is the innermost one, `newLocalId()` returns
  `PRF(seed, "id", j)` for `j = 0, 1, …` instead of calling the GUID source.
  - The PRF is keyed SipHash, with a 128-bit output; coredcc already has SipHash. A null output is skipped.
  - Scopes nest. Nothing binds them, so a script can't leak a push. `execFrame` asserts that the depth is the
    same before and after.
- **A seed is 128 random bits from the unstreamed source** (§4.2), so ids from different streams collide no
  more often than random ids do, and never repeat across sessions. The architecture's "never a seeded PRNG"
  becomes "never a PRNG with a predictable seed".
- **`Runtime::secretKey()`** always reads OS randomness, ignoring streams and the GUID source. The two hasher
  keys (§3) use it.
- **Inside a stream the host's GUID function isn't called;** it still supplies the top-level seeds. A host that
  encodes structure in its GUIDs loses that for ids made inside commands. (OQ-R1.)

### 4.2 Seeds per record

- **Where a seed comes from:**
  - **A top-level record** (this executor's stack is empty) draws its seed from the unstreamed source: the
    host's GUID function, else OS randomness. Never from an enclosing stream: a command run on another
    document's executor from inside an exec would otherwise get the same seed on every re-run, while its first
    run's blocks are still there (§9, scenario E).
  - **A sub-command's seed** is `PRF(parentSeed, "sub", k)`, where `k` counts the sub-commands this run of the
    parent's exec has started. Direct draws and sub seeds don't share a counter, so one extra or missing
    direct draw doesn't shift every later sub's seed (§9, scenario A).
- **When:** at the record's first exec, not in `start`, so `canRun` costs nothing (§9, scenario G). A re-run
  keeps the seed it has; a sub-command made again by a re-run gets the same `k`, so the same seed.
- **`CommandRecord::exec` pushes the record's stream** around the `exec` slot. That covers:
  - the first run (`execFrame`);
  - the re-run in `CommandRecord::redo`, both through `execFrame` and the fallback for a Context without an
    executor;
  - D5's roll-forward of a re-run sub-command, which goes through `redo`.
- **Not around `undo` or `redo` slots:** they restore identities (`reviveAs`, `restoreFromHistory`) rather than
  draw them. Interactive commands always have a `redo` slot (`command/command.cc:163`) and are never re-run.
- **Folding:** `adoptBags` swaps the seed with the bags, so a folded head re-runs with the seed its inputs ran
  with (§9, scenario F).
- **Order:** the re-run path discards the old sub-commands before running `exec` again, which frees their
  blocks' ids, so the re-run's `create` gets the same ids at the same calls.
  - **A command that makes blocks in its own exec** needs a `redo` slot, so it is never re-run (§4.6).
  - **When a create still finds its id taken** (a refused destroy, §3), it fails instead of drawing the next
    one (§4.6, strict draws), so the re-run can't shift onto another block's id.
- **`newGraph`** (`graph/provider.cc:93`) gets `create`'s collision check: a retry outside a stream, a failure
  inside one.

### 4.3 The scene

- **Locked at the first exec.** The record keeps the active scene's `BlockId`. Around a re-run's `exec`, a
  `SceneScope` sets the Context's scene to it if the Context has another.
- **An exec may change the scene on purpose** (`setScene` in a script). `SceneScope` restores the outer scene
  only if the field still holds what it set. If the exec changed it, the exec's choice stands, as it did on the
  first run (§9, scenario B).
- **Setting it without the epoch bump.** `SceneScope` writes the field directly and restores it, without
  bumping the structural epoch, unless the exec changed it. Evaluation inside the exec (`evaluateScene`,
  `pick`) sees the locked scene, which is the one intended.
- **The recorded scene is gone** (the host deleted it outside the history): the re-run fails with NotFound,
  "the scene '<id>' it ran in is gone", and D5 rolls it back.
- **`rerunHead`** runs the new record with the old record's scene, as it already does with its prefix
  (`executor.cc:521-527`).

### 4.4 The rest of the context: bound inputs and a drift check

- **Context-bound inputs** (path.ux's locked context, done as inputs): `PropertyDef::fromContext(path)` on a
  Pointer input. When a run doesn't give that input, `start` resolves `path` in the run's context, stores the
  `StableRef`, and marks the input as set, so `conformInputs` and `rerunLast` keep it
  (`executor.cc:32`, `bind/run_facades.cc:338-345`). `exec` reads the input, not the context. TS input defs get
  the same option. (OQ-R5.)
  - For a sub-command, `start` runs again on every re-run, in the redo-time context. The drift check below
    covers that.
- **A drift check, in every build.** While a record's exec runs, the resolver adds each of these to a running
  hash kept on the outermost record being run:
  - the canonical result (`StableRef`) of each `.active` step;
  - each `fromContext` resolution;
  - each input filled from `LastUsedStore`;
  - each read of the document's `lastUsed` and `toolSettings`.
  
  A re-run computes the same hash and compares. A difference fails the redo with "redo of 'X' diverged: what
  it read from the context changed", which D5 rolls back (RolledBack, or Partial during a roll-forward). Debug
  builds also keep the list, and name the first step that differs.
  - It costs one hash per step, so it can stay on in release, and debug and release histories don't differ
    (§9, scenario H).
  - It sees only reads through coredcc. A C++ command that reads host state directly, `ctx.tools()`, or a
    script's own JS state can still drift. Such commands shouldn't be `RerunSafe` and should have a `redo`
    slot.
- **Rejected: a recording resolver that replays the first run's answers.** It depends on call order, reaches
  into host accessors, and when the document has changed its replayed answer can name something gone. The
  check catches the commands that should use `fromContext`, without the replay's failure modes.

### 4.5 Which commands become `RerunSafe`

- **The contract**, rewritten in `CommandFlags::RerunSafe`'s doc comment (`command/command.h:158-177`), which
  now excludes every command that makes blocks or ids:
  - its exec reads only its inputs, the document and the drift-checked context;
  - its ids come from `newLocalId()`;
  - the provider and attachment hooks it calls (a provider's `duplicate`, an attachment's `copy`) are
    deterministic for the same input. That becomes a written rule in `docs/embedding.md`, because those hooks
    are host or script code.
- **Each block-making built-in gets a decision and a test in R4:**
  - `core.block.duplicate` (`lib/duplicate.cc`): its inputs are a `StableRef` and a string, in a deterministic
    order (`duplicate.cc:52-62`). Candidate.
  - `core.library.append`: reads a file, which may change between the run and the redo. Stays without it.
  - `core.scene.new` and `core.object.new` (`scene/commands.h:39`, `:53`), object and scene duplicate,
    `core.graph.new` (`graph/commands.h:28`), and the driver list that driver add makes.
- **Scripts can mark their own commands `RerunSafe`** (`bind/foreign_command.cc:283-289`). The contract applies
  to them too; the drift check catches context reads, but not their own JS state.

### 4.6 Commands that make blocks (OQ-R3, decided 2026-12-02)

**The owner's rule:** a command that makes blocks in its own `exec` must have undo and redo handlers, that is,
a `redo` slot. Re-running `exec` is never how such a command is redone.
- **Which handlers:**
  - **Blocks it made:** `CreatedBlocks`. Undo moves them to the history and redo brings them back, with the
    same ids, without serializing them.
  - **Blocks it changed but didn't make:** its own undo, or a snapshot of only those blocks. That snapshot is
    the subject of a separate plan, which shares the unchanged state between undo steps, as Blender's memfile
    undo does.
- **Enforced on the first run, not at redo.** A record without a `redo` slot whose own stream draws an id for
  a block fails the run: FailedPrecondition, "'X' makes blocks in its own exec: give it a redo slot, or make
  them through a sub-command".
  - The block-making draws are `Library::create`, duplicate's `freshId`, append's id plan and `newGraph`. They
    tell the stream that the draw is for a block.
  - Graph node and link ids aren't blocks, and stay allowed.
  - Scripts already make blocks through sub-commands (`bind/scene_facades.cc:60-80`,
    `bind/graph_facades.cc:469-478`), and every native built-in that makes blocks has a `redo` slot. So the
    rule meets only a host's or plugin's own C++ command without `redo`. Today such a command gets new ids
    on every redo.
- **Strict draws.** Under a stream, a taken id fails instead of retrying. This applies to `create`,
  `freshId`, the append plan, `newGraph` and `GraphDef::newId`, which return FailedPrecondition, "id <id> is in
  use: a re-run diverged".
  - On a first run, a taken id means a 128-bit collision (52 bits for graph ids).
  - On a re-run, it means the run diverged. A retry would quietly shift every later draw onto a sibling's
    freed id, and a later record would edit the wrong block (§9, review 2, S1).
  - Outside a stream, the retries stay as they are.
- **Rejected: reclaiming the ids** (v3 and v4 of this section). Before the re-run, the record would destroy
  the blocks its own undo had moved to the history, so the re-run could make them again with the same ids.
  - Review 2 broke v3 (§9).
  - v4's repair needed a lot of machinery for commands that don't exist yet:
    - an opt-in flag;
    - a per-record draw log;
    - checks in the redo preflight;
    - a destroy mode without weak-lost notices;
    - a refusal inside D5's roll-forward;
    - three rules for command authors.
  - A `redo` slot with `CreatedBlocks` does the same job with none of that.
- **Also rejected:**
  - refusing such commands at registration, which can't know what `exec` will do;
  - recreating the command instance on every re-run, which relies on the command's discard;
  - remapping references in later records, which hold ids in opaque command state.

## 5. Edge cases

1. **Nested re-run commands:** each sub's seed is derived from its parent's and its `k`, so the whole tree
   repeats.
2. **Roll-forward of a re-run sub** (D5): `CommandRecord::undo` redoes it through `redo`, which re-runs `exec`
   under the sub's own seed.
3. **A Partial `rollBackSubs`** leaves some blocks Live. The record is then dropped (D5), so nothing re-runs it.
4. **`rerunHead`** keeps the old record until the new run succeeds (`executor.cc:523-545`), so the old run's
   ids are still taken. The new record gets a fresh seed. (OQ-R4.)
5. **Groups:** the group record has a `redo` slot and is never re-run. Its subs keep their own seeds.
6. **Graph ids** (`GraphDef::newId`) come from the stream too, and keep their retry loop.
7. **Iteration order.** A re-run makes its subs in the same order only if exec walks things in the same order.
   `HandlePool` reuses freed slots last-in first-out, so `Library::forEach` can visit recreated blocks in
   another order. No script-facing listing walks pool order today. The drift check doesn't see this; R2
   documents it for C++ commands.
8. **Hosts and tests that count GUID calls** see one per top-level record, and none inside it.

## 6. Stages

| Stage | What | Tests |
|---|---|---|
| R1 | `IdStreamScope`, the PRF, `secretKey()`, used by the two hasher keys; `newGraph`'s retry | Same seed, same ids; nested scopes; never null; `secretKey` ignores a stream and the GUID source; `newGraph` retries |
| R2 | Seeds on records (top-level from the source, subs by `k`, at the first exec), pushed around `exec`; `adoptBags` swaps the seed | A re-run parent whose RerunSafe test sub makes a block: undo and redo give the same `BlockId`, and a later `SetProperty` on that block redoes; the same through D5's roll-forward; nested parents; an extra direct draw doesn't move a later sub's ids; a top-level command run on another executor from inside exec gets a fresh seed; `canRun` draws nothing; a folded head re-runs with its seed; the depth assertion |
| R2b | §4.6: strict draws under a stream; the first-run refusal of a block draw by a record without `redo` | A C++ command without `redo` that calls `Library::create` fails its first run with the message, and changes nothing; the same command running `core.block.duplicate` as a sub passes; a graph node id drawn by such a command passes; a re-run whose sub draws one id more fails instead of shifting a later block's id; outside a stream a taken id still retries |
| R3 | `SceneScope`, `fromContext` (C++, and TS per OQ-R5), the drift check | A redo in another scene runs in the recorded one; an exec's own `setScene` stands; a gone scene fails the redo; a `fromContext` input is stored and marked set; an `.active` change, a sub's `fromContext`, and a LastUsed change each fail the redo and roll back, in a release build too |
| R4 | The `RerunSafe` contract and doc comment; each block-making built-in decided; `docs/embedding.md`'s hook rule; the architecture's id section | A TS command without `redo` duplicates a block; undo and redo keep its id; a reference from a later record still resolves; each decision's test |

## 7. Claims this design depends on

1. The five id sources in §3 are the only callers of `newLocalId()`.
2. The re-run path frees the old subs' ids before exec runs again (no `HistoryDestroysScope` around it).
3. Only `exec` draws ids; `undo` and `redo` slots revive them.
4. Every context read that can change between a run and its redo, and that coredcc resolves, goes through one
   of the four kinds the drift check hashes.
5. Nothing outside the exec observes the scene field while `SceneScope` holds it.
6. Every id-drawing call that can make a block is one of `create`, `freshId`, the append plan and `newGraph`,
   so §4.6's first-run refusal sees every block a command makes itself.

## 8. Open questions

- **OQ-R1:** inside a stream, should a host's GUID function still be called for each id? (Proposed: no; it
  supplies top-level seeds.)
- **OQ-R2:** lock the scene by switching it around the re-run (proposed), or refuse a redo whose Context has
  another scene?
- **OQ-R3 (decided 2026-12-02: undo and redo handlers):** a command that makes blocks in its own exec must
  have a `redo` slot: `CreatedBlocks` for the blocks it made, its own undo or a snapshot for the blocks it
  changed. A command without one fails its first run (§4.6). Reclaiming ids was tried and rejected.
- **OQ-R4:** should `rerunHead` reuse the old record's seed? Only once it can free the old run's ids first.
- **OQ-R5:** expose `fromContext` to TS in R3, or wait for a script that needs it?
- **OQ-R6:** the drift check fails a redo the user may have expected to work (they changed the active object,
  then pressed redo). Is failing better than redoing against the new context? (Proposed: yes; a command that
  wants the new context should take it as an input.)

## 9. Pressure test record

### Review 1 (2026-12-02, of v1; fresh-context agent; read the code, no experiments)

The author checked the main findings against the code (`setScene` in exec, `canRun` through `start`,
`adoptBags`) before applying them. All findings were accepted.

**Claims that held:**
- The five id sources are the only `newLocalId()` callers.
- The two secret keys are the only secret uses.
- Interactive commands always have a `redo` slot.
- The prefix is locked.
- Roll-forward re-runs through `redo`.
- The re-run path is outside any `HistoryDestroysScope`.
- `rerunHead` keeps the old record until the new run succeeds.
- Ids don't repeat across sessions.

**Claims that broke, or held only in part:**
- **"Discard frees the ids before the re-run"** fails when a Live Strong ref refuses the destroy, and after a
  Partial roll-back. → §3, §4.2, §5.3.
- **"A sub's seed is the same on every run of its parent"** failed in scenarios A, E and F. → §4.2.
- **"Pointer inputs are canonical"** holds for invocations, not for path strings resolved in exec. → §3, and
  the drift check covers them.
- **"Duplicate reads only its inputs and the Library"** misses the provider and attachment hooks. → §4.5's
  contract.
- **`fromContext` locks only the top-level record,** and the input must be marked as set. → §4.4.
- **The v1 debug-only `.active` check** missed `lastUsed`, `toolSettings`, LastUsed-filled inputs and subs'
  `fromContext`. → §4.4.
- **"Nothing can observe the scene field during a slot"** is broken: an exec may call `setScene`, and may
  evaluate. → §4.3.
- **Two line numbers were wrong** (the `RerunSafe` comment, `inputsFromInvocation`). Fixed.

**Failure scenarios, and how v2 answers them:**
- **A (important):** a direct draw in exec shifts every later sub's seed. → Sub seeds are derived by `k`,
  apart from direct draws.
- **B (important):** an exec's own `setScene` conflicts with the scene lock. → `SceneScope` restores only
  what it set.
- **C (important):** fixed ids turn a loud redo failure into a silent edit of the wrong block when the
  context drifted (for example duplicating `scene.objects.active`, then a later rename). → The drift check
  is on in every build.
- **D:** a sub's `fromContext` resolves in the redo-time context. → The drift check covers it.
- **E (important):** a top-level command on another document's executor, run from inside exec, gets the same
  seed on every re-run. → Top-level seeds come from the unstreamed source.
- **F (minor):** folding mixes one run's seed with another's inputs. → `adoptBags` swaps the seed.
- **G (minor):** a seed drawn in `start` costs a GUID call on every `canRun`. → Drawn at the first exec.
- **H (minor):** a debug-only drift check makes debug and release histories differ. → The check runs in every
  build.
- **I (minor, latent):** `HandlePool`'s slot reuse can reorder a `forEach`. → §5.7.
- **J (minor):** `rerunHead` ran in the current scene. → It uses the old record's scene.
- **K:** the host GUID function's structure is lost inside streams. → OQ-R1.

**Gaps the review named, now covered:**
- the other block-making built-ins (§4.5);
- script-marked `RerunSafe` (§4.5);
- a recorded scene that is gone (§4.3);
- where the drift log lives: on the outermost record being run (§4.4);
- threads (§2);
- hosts and tests that count GUID calls (§5.8).

### Review 2 (2026-12-02, of §4.6 in v3; fresh-context agent; read the code, no experiments)

The author checked the main findings against the code before applying them: `checkRerun` doesn't read
`RerunSafe` for a command without `redo` (`executor.cc:114`), a destroy sends the weak-lost notice
(`lifetime.cc:197`, `gc.cc:174`), `ClientRegistry` can't list its clients, and a RolledBack redo keeps the
redo side (`history.cc:229-233`). All findings were accepted, and v4 rewrote §4.6; the arrows below are
v4's answers. The owner then chose undo and redo handlers instead (OQ-R3), so v5 dropped reclaiming. Strict
draws, S1's answer, stayed.

**Claims that held:**
- `destroyFromHistory` frees the id at once, Host pins or not (`lifetime.cc:199-205`, `gc.cc:252`).
- Only this record can bring the blocks back, in one linear history: `reviveAs` refuses InHistory records.
- `CreatedBlocks` can be reset, but nothing enforced it.

**Claims that broke, or held only in part:**
- **"Nothing else needs a reclaimed block":** the destroy notifies its weak users, including undone newer
  records' blocks, and a provider changes their data. → The destroy skips the notice (§4.6, step 2).
- **"Every newer record has been undone":** not inside D5's roll-forward, where the parent's own effects stay
  applied. → A `ReclaimsIds` record fails inside a roll-forward.
- **"The refusal changes nothing":** the old subs were already discarded. → The checks moved to the preflight.
- **"Draw j can be recomputed":** every retry consumes a draw, and freeing all ids up front lets a later block
  take a sibling's freed id. → Strict draws, and a log instead of a count.
- **"`Library::find` with each known client":** `ClientRegistry` can't list them, and clients read from files
  aren't registered. → The log records each block's id and Library.
- **"Such a command can be `RerunSafe`":** that flag doesn't gate commands without `redo`. → `ReclaimsIds`.
- **"Ids for another Library: the next one is drawn, as before":** that retry is what shifts the stream. →
  Logged and reclaimed like the rest.
- **The cost:** a re-run does Library-wide passes that call providers. → Stated in §4.6.
- **§4.2 said the drift check catches a taken id;** the drift hash covers only context reads. → §4.2 now
  points to strict draws.

**Failure scenarios, and how v4 answered them:**
- **S1 (blocking):** a draw count that changes (a retry in another Library, a graph id, a host-state branch)
  moves every later block onto a sibling's freed id, and a later record silently edits the wrong block. →
  Strict draws, and the re-run check (step 4).
- **S2 (important):** a child with a Weak ref to a reclaimed parent gets `onWeakTargetLost` and changes. →
  No notice unless the id isn't made again.
- **S3 (important):** in a roll-forward, re-made blocks lose the parent's later edits, or a Strong ref makes it
  Partial where a `redo` slot would pass. → Refused inside a roll-forward.
- **S4 (important):** a permanent refusal kept the redo side, so every redo failed. → HistoryLost from the
  preflight drops it.
- **S5 (minor):** a redo through another document's Context reclaimed in the wrong Library. → The record's
  Library is checked.
- **S6 (minor):** a nested `ReclaimsIds` sub is discarded, not reclaimed, so its discard must free its ids. →
  A rule for the flag.
- **S7 (minor):** a folded head re-runs with ids it never reclaims. → No folding with logged draws.
- **S8 (minor):** exec ran after a failed discard, leaving blocks Live on a RolledBack record. → Stop first.
