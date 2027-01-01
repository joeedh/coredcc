# A stack guard for calls into scripts, and smaller frames on the command path

- Status: draft 2, 2026-12-20, after one pressure test (section 8). Not built.
- Asked for by the owner on 2026-12-20: "do #2 also include #3", after the investigation recorded in
  [debugging/test-app.md](../debugging/test-app.md), "Nested script commands fail with 'Maximum call stack size exceeded' on
  N-API".
- Worktree: `C:\dev\coredcc-a1-stack-flake`, branch `a1-stack-flake`. It holds the investigation's probe and
  the pressure test's prototype of the guard as uncommitted `CLAUDENOTE` edits.

## 1. The problem
- Under N-API, a script command that runs commands 20-odd levels deep ends in one of two ways:
  - a clean `RangeError: Maximum call stack size exceeded`, in about 96% of runs;
  - an abort of the whole process, in about 4% (3 of 80 runs of `native-clang-release`).
- The abort is V8's `Check failed: IsOnCentralStack().` in `Isolate::Throw` (V8 14.9, NW.js 0.112).
  - L below is V8's stack limit: the stack's top minus 984 KB by default.
  - V8 throws only while the stack pointer is above L minus 40 KB, **the abort line**.
  - V8 checks L only on entry to a JS function. coredcc runs about 42 KB of C++ between two such checks on
    the command path, which is more than the 40 KB.
  - Where the thread's stack starts differs by up to about 1.9 KB from run to run, which decides the outcome.
- It fails `testapp_napi`'s case "A1: a command that runs itself fails at the nesting cap" now and then, in
  coredcc's gate and in forgedcc's.
- It is a product fault too: a script can abort the host where it should get an error.

## 2. What is built
1. **Smaller frames** (the report's fix 3): each nesting level of commands uses less stack. Section 3.
2. litestl's N-API host gets a floor and a safety guard, so that the host never calls into V8 below the
   address L. Section 4 describes both.
3. **A guard with a reserve in coredcc** (the report's fix 2): coredcc refuses to call a script when less
   than 64 KB is left above L, and returns a Status. Section 5.

Not in scope:
- C++ that runs out of stack without calling a script.
- Hosts that aren't N-API. WASM keeps coredcc's frames in linear memory, and reaches the cap of 32 today.
- Changing `CommandExecutor::kMaxNesting`.

## 3. Smaller frames (coredcc)

### 3.1 What is large
- One level of a script command that runs itself takes about 43 KB (clang RelWithDebInfo).
- `PropertyBag` is 3,200 bytes: its `litestl::util::Vector<Entry>` keeps four entries inline, and an entry
  holds a `PropertyDef` of 680 bytes.
- The `script::invoke` facade's frame is 17.2 KB, the largest on the path. `CommandExecutor::subRun` is about
  10 KB and `start` about 7.7 KB. All hold bags by value.

### 3.2 The change
- **`PropertyBag` keeps one entry inline, not four** (`Vector<Entry, 1>` in `props/bag.h`).
  - The pressure test built it: a level fell from 43,056 to 16,912 bytes, the `invoke` facade from 17,216
    to 5,344, and all 32 levels fit at each of 111 stack offsets tried.
  - Zero doesn't build: MSVC refuses the zero-length array with C4815 under `/W4 /WX`.
- **Cost:** a heap allocation for each bag with two to four entries. Measured with `tools/bench.mjs` on the
  command benchmarks, before and after, each run three times. A slowdown above 5% on any of them is reported
  to the owner before the change is kept.
- Nothing else is changed unless a level is still above 24 KB in RelWithDebInfo afterwards. Debug has no
  target; its figure is measured and written down.

### 3.3 Tests that keep them small
- **Native:** a C++ command that runs itself records its frame address at each level. The test asserts the
  spacing is under a bound: the measured value plus a quarter, per configuration and compiler.
- **Test app:** a test-only function of the addon returns the current stack address. A script command reads
  it at each of five levels, and the case asserts the spacing is under a bound set the same way.
- Both fail with a message that names this plan and says what to look at.

## 4. Adding the floor and the safety guard to litestl in one PR
The fault belongs to litestl's N-API runtime: any of its users with deep C++ under a script call can meet it.
And the pressure test found calls into V8 that coredcc's own code never sees (section 8).

### 4.1 The floor
- The floor is the lowest stack address at which V8 still runs JS on this thread: L, give or take a few
  hundred bytes.
- litestl's N-API foreign host measures it when it is installed, and keeps it with the host, which is per
  `napi_env` and so per thread. coredcc gets no global of its own.
- **How it is measured:**
  1. A script (`napi_run_script`) recurses in plain JS until V8 throws RangeError.
  2. The deepest frame that survives calls a native function once, which records its frame address.
  3. The script sets `Error.stackTraceLimit` to 0 while it runs and puts it back.
  - The pressure test measured this form at 0.18 to 0.62 ms, and the floor 193 to 241 bytes below L.
- **It must fail safe:**
  - **A limit beyond the real stack.** Under `node --stack-size=9000` the recursion runs off the real stack
    and the process dies. So the recursion is bounded by the thread's real stack
    (`GetCurrentThreadStackLimits`, the pthread calls elsewhere), checked by a native call every so many
    frames. If it gets within 64 KB of the real end with no RangeError, it stops, and that address is the
    floor.
  - If a platform gives no way to find the bounds of the real stack, litestl does not measure, records no floor
    and turns the guards off.
  - **Too little stack to measure** (an addon loaded deep in a call stack): the first call into the script
    throws, its outer catch records a floor about 2 KB below the measuring frame. Where nothing was
    recorded there is no floor. (Changed after a review, section 9; the draft said "the address at install".)
- **Side effect:** the thread's committed stack grows from about 90 KB to about 988 KB for good.
- `foreign::stackFloor()` in `binding/foreign.h` returns it, or null where the host has none (WASM, no host).
  A host can also set it, which is how tests drive the guards.

### 4.2 The safety guard
- **`foreign::call` refuses below the floor** and fails with a message. No reserve: above the floor V8 either
  runs the call or throws cleanly.
- **`release` skips its `WeakMap.delete` below the floor.** It is reached from destructors at any depth, and
  the stale entry is harmless (`registerObject` tolerates one; to be confirmed in the PR).
- **The other entries into V8** (`registerObject`, the view factory, getter and `then` lookups, reading a
  pending exception, `napi_throw_*`) run next to a call or in a facade's own frame. Those other entries are safe as long as the
  calling frame plus the runtime frames below the calling frame use much less than 40 KB of stack. Section 3 brings the largest facade to 5.3 KB,
  and its test keeps it there.
- Frame addresses come from `_AddressOfReturnAddress()` or `__builtin_frame_address(0)`, not from a local,
  which a sanitizer may move off the stack.

### 4.3 Tests (litestl)
- Its N-API tests under Node: the floor is within 1 KB of the stack's top minus V8's limit; a call below a
  floor set by the test fails cleanly; a release below it doesn't call into JS; the measuring survives
  `--stack-size` above the real stack, and an install with little stack left.
- A worker thread gets a floor of its own.

## 5. The guard with a reserve (coredcc)

### 5.1 Where
- In `ForeignBindings::call` (`bind/foreign_command.cc`), before litestl's `foreign::call`:
  - no floor: call as today;
  - the frame address is below `floor + reserve`: return a Status and don't call;
  - otherwise call.
- It covers commands, script objects, transforms and tools with one check.

### 5.2 The reserve
- 64 KB (`kScriptStackReserve`), for every slot but cleanup ones.
- The reserve does not prevent the abort. The floor and the guard in section 4 prevent the abort, and the pressure test saw no crash at reserve 0 in
  452 trials.
- The reserve makes the script receive coredcc's error, because V8 does not raise its own error first:
  - V8 refuses to compile a function it hasn't run yet within about 42 KB above L;
  - about 11 KB of JS runs under a call site before the script's own code.
  - So about 53 KB of the 64 is spoken for, and it doesn't shrink when the frames do. With 64 KB and with
    48 KB the pressure test got coredcc's error in 166 of 166 runs; with 32 KB, V8's in 48 of 166.
- It costs about one level today, and about four after section 3.
- **Cleanup slots get no reserve:** `discard`, and any other slot whose failure the caller can't act on
  (listed in stage 3). Otherwise a native command that worked reports failure: the pressure test ran a script
  command, undid it, recursed in JS to within 64 KB of the floor and ran `core.property.set`, whose history
  push drops the script record. The guard refused `discard`, and the set, which had taken effect, returned
  an error.

### 5.3 The error
- `OutOfRange`: "too little stack left to call into a script (N calls deep)".
- What the outermost caller sees varies: N is 20 or 21, and an outer level wraps the message ("the command
  factory failed: ..."). Tests match the phrase "too little stack left" only.

### 5.4 Tests
After section 3 all 32 levels fit, so A1 meets the cap and no longer reaches the guard. The guard gets tests
of its own:
- **A1 in `ta1.test.ts`** accepts the cap's error or the guard's, and no longer V8's RangeError.
- **Deep JS first:** the page recurses in plain JS by a number of pad frames and then runs a script command
  that nests. Swept over pad counts that span 64 KB. Every run ends in the guard's error or V8's RangeError,
  never in a lost process, and at least one ends in the guard's. With the guard off this scenario crashed at
  41 of 121 offsets, so it catches a regression.
- **Cleanup at low stack:** the `discard` scenario of 5.2 returns ok across the sweep.
- **A second script path:** a script object or transform that calls back into script, refused the same way.
- **Native:** a unit test sets the floor through litestl and drives `ForeignBindings::call` above and below
  the reserve, for an ordinary slot and a cleanup slot.
- **Once, for the record:** the A1 nesting sweep and the deep-JS sweep with the guard on and off, in clang
  RelWithDebInfo and Debug, and the nesting sweep in MSVC Debug, whose frames are the largest and weren't
  measured.

## 6. Stages
Each coredcc stage ends with `node tools/gate.mjs pre-commit` and `node tools/gate.mjs ci --only
native-msvc-debug`. The litestl stage follows that repository's rules for PRs.

| Stage | Where | What | Shows |
|---|---|---|---|
| 1 | coredcc | Section 3: the bag's inline size, the two frame tests, benchmarks before and after. A1 accepts the cap's error on native | bytes per level before and after; A1 no longer flakes |
| 2 | litestl | Section 4 as one PR from the worktree's `extern/litestl`, branch `coredcc/stack-floor` | the floor is right, cheap and fails safe |
| 3 | coredcc | The pin moves to litestl master with stage 2. Section 5: the guard, the error, its tests, the sweeps for the record | no lost process in any sweep |
| 4 | coredcc | Docs: debugging.md's entry gets its fix; `script-hosts.md` gets the guard, the floor and the committed stack; the task list's entry "The nested-command test has almost no stack to spare" is closed. No `CLAUDENOTE` code is left | |

Stage 1 doesn't wait for litestl, and by itself it ends the flake in A1.

## 7. What the plan depends on
1. Nothing calls or throws into V8 more than 40 KB below L. The entries are: `foreign::call`, `release`,
   `registerObject`, the view factory, getter and `then` lookups, reading a pending exception, and
   `napi_throw_*` (`extern/litestl/binding/napi/napi_foreign.cc`, `napi_runtime.cc`).
2. V8's limit doesn't move after the host is installed. Held on the main thread in every measurement. Not
   checked: an embedder that calls `Isolate::SetStackLimit`.
3. The measuring overflows cleanly at default sizes, and is bounded where the limit lies beyond the real
   stack.
4. `napi_run_script` and a native callback work at install, in Node and in NW.js's page. Held.
5. An address comparison is a valid depth test: the stack grows down on every N-API target.
6. One inline entry in a bag costs little time, and nothing keeps a pointer to an entry across a move.
7. A debugger doesn't stop on the measuring's RangeError. Read in V8's source and seen in Node; not tried in
   NW.js's DevTools.

## 8. Pressure test record
One test, 2026-12-20, by a fresh agent that had draft 1 and the code, and not the author's reasoning. It
built a prototype of the guard in the worktree and ran about 1,500 trials in NW.js 0.112: no crash with the
guard on, 42 with it off.

### Survived
- The measuring recursion is clean and cheap at default stack sizes (Node 24 and NW.js).
- `napi_run_script` and a native callback work at install.
- The limit doesn't move on the main thread; a worker has its own, so a per-thread floor is right.
- A debugger doesn't stop on the measuring (V8's `Debug::OnException` returns for a stack overflow).
- 24 KB a level is reachable: one inline entry gives 16.9 KB.
- The guard: no lost process in any sweep, and the document sound after every refusal (history empty, valid,
  no live instances, a following command works).

### Broke, and what changed
- **"Every call into script goes through `ForeignBindings::call`."** False one layer down: litestl's host
  enters V8 from `release` and six other places. In a small addon, any call into V8 at 39.5 KB or more below
  L kills the process, and `napi_throw_error` does at 40.5 KB. A crash through `release` was not reproduced
  in the test app. **Changed:** the floor and a safety guard move into litestl (section 4), and the claim is
  restated (section 7, 1).
- **The measuring under `--stack-size=9000`** kills Node at load. **Changed:** it is bounded by the real
  stack (4.1).
- In draft 1, an addon that was loaded with little stack left measured nothing and recorded no floor. **Changed:**
  in that case, the stack address at install became the floor (4.1).
- **`Vector<Entry, 0>`** doesn't build with MSVC. **Changed:** one inline entry (3.2).
- Draft 1 gave the wrong reason for the reserve. Draft 1 said that the reserve had to be larger than the stack used between
  two guard sites. In fact, the reserve provides stack space in which V8 can compile functions and in which JS can run under a
  call site. **Changed:** we rewrote section 5.2, and the reserve stays the same size when the C++ frames get smaller.
- **A thread-local floor in coredcc** would be coredcc's first, against the conventions and
  `docs/embedding.md`. **Changed:** the floor lives in litestl's host.
- **The guard made a working command report failure** (the `discard` scenario). **Changed:** cleanup slots
  get no reserve (5.2).
- The test with a loop of 200 runs was weak, because the range of stack depths that crash is only one padding
  frame wide, and the range moves when the frame layout changes.
  **Changed:** deterministic sweeps (5.4).
- **A1 stops testing the guard** once the frames shrink. **Changed:** the guard has tests of its own (5.4).
- **The error text varies** by run. **Changed:** tests match one phrase (5.3).
- Smaller: the cheaper form of the measuring; `Error.stackTraceLimit = Infinity` made the first form take
  up to 11.8 ms; frame addresses not from a local.

### Not checked
- The benchmark cost of one inline entry.
- MSVC builds of the guard, and MSVC Debug's frames.
- A second `napi_env`, and WASM builds.
- A few sweep outliers where the first guard site sat far shallower than its neighbours. All ended in the
  expected error.
- Whether a later NW.js removes the abort by itself. V8's main branch bounds the central stack by the
  thread's real size; which release ships that isn't known.

## 9. What was built

### Stage 1, on master 2026-12-21 (`d9fefbc`, `2f62870`)
- `PropertyBag` is 824 bytes, from 3,200.
- Stack per nesting level, in bytes. "C++" is a C++ command that runs itself with `runSub`; "script" is a
  script command that runs itself through `cdcc.invoke` (test app, N-API).

  | Build | C++ before | C++ after | Script before | Script after |
  |---|---|---|---|---|
  | clang Debug | 21,920 | 7,648 | 48,864 | 20,336 |
  | clang RelWithDebInfo | 20,832 | 6,560 | 42,928 | 16,784 |
  | MSVC Debug | not measured | 7,856 | not measured | 21,072 |
  | MSVC RelWithDebInfo | not measured | 5,936 | not measured | 15,344 |
  | WASM single-threaded, Debug | not measured | 5,648 | | |

- The script path is under 24 KB in RelWithDebInfo, so nothing else was changed.
- A1 ended at the nesting cap ("nested deeper than 32") in every run made: three each in clang RelWithDebInfo
  and Debug, one each in the two MSVC builds. V8's error did not appear.
- Tests: `tests/command/test_command_stack_frames.cc`, and the step "a script command that runs itself takes
  little stack a level" in `apps/testapp/tests/ta1.test.ts` (native backend only).
- The benchmarks could not tell whether the 5% claim holds.
  - `tools/bench.mjs --against` reads only benchmarks that print "best" times, which `scene_commands` and
    `tool_drag` don't, and it waits for a quiet machine, which this one was not.
  - Old and new programs, both built by the tool, were run in turns and compared by the best time of each
    row, twelve runs each. `scene_commands`: median change of its 62 rows +1.7%, sum of bests +1.5%, single
    rows from -36% to +75%. `tool_drag`: sum of bests -0.2%.
  - The old `tool_drag` against itself, six runs each, differed by up to 18% on a row. So no slowdown was
    found, and none under about 20% could have been.
- `test_layout_validate` failed in the local MSVC Debug gate, a 20-second timing bound that took 50 seconds.
  It fails the same way with the bag change reverted, and passes on GitHub.

### Stage 2, in litestl master 2026-12-21 (PR 55, then PR 56; `818e036`)
- PR 55 is section 4 as planned.
- An independent review after it merged found no defect on Windows or glibc. PR 56 fixed what it did find:
  - musl reports only the mapped part of the main thread's stack, which would put the floor far too high.
    The Linux bounds apply only under glibc; other libcs get no floor.
  - A measuring that failed for a reason other than the stack left a floor at the install frame, which
    refused ordinary calls a little deeper. There is now no floor unless one was recorded.
  - A sloppy-mode accessor on `Error.stackTraceLimit` could keep the two native callbacks. The script is
    strict now.
- Left alone: `ForeignHost`'s constructor doesn't check the result of creating its `WeakMap`. Older than
  this work.
- The measuring takes a median of 0.2 to 0.6 ms.

### Stage 3, on master 2026-12-21 (`153dd88` to `5bbe04d`)
- The pin is litestl `818e036`. No litestl change was needed.
- **The guard** is `checkScriptStack` in `bind/stack_guard.h`, called from `ForeignBindings::call`. It reads
  litestl's floor each time; coredcc keeps nothing of its own.
- **Cleanup slots** (no reserve): a command's `discard` and `byteSize`, a tool's `deactivate`, a modal's
  `end`, a stroke brush's `byteSize`, an object model's `release`. Every other slot of every foreign
  interface was read and is ordinary: its caller acts on the failure, or refuses before anything changes.
- When the stack is below the floor, coredcc skips the call to a cleanup slot and returns ok (`byteSize` returns 0).
  If coredcc made the call, litestl would refuse the call, and the refusal would put an error on a command that worked. The cost: a script's `discard` is not
  told at that depth.
- The test results differed from the expectations in section 5.4 in these ways:
  - "With the guard off this scenario crashed": no longer. litestl's floor alone prevents the abort, so with
    coredcc's guard off the sweeps lose no process either. What differs is the error a script sees:
    `Internal` from litestl in place of coredcc's `OutOfRange`. The tests assert on that.
  - The A1 nesting sweep and the deep-JS sweep are one sweep: a command that nests, run from a chosen
    distance above the floor.
  - Padding by a fixed number of JS frames flaked, since V8 compiles the recursion differently from run to
    run. The sweeps pad until the native stack has a chosen number of bytes left.
- **Tests:** `tests/bind/test_bind_stack_guard.cc` (a fake host and litestl's floor setter; also passes under
  WASM), and `apps/testapp/tests/ta1_stack_guard.test.ts` (native only, three sweeps of 100 runs, 9 to 22
  seconds by build). A1 no longer accepts V8's error.
- **Mutation checks:** with the floor withheld from the check, the unit test, the nesting sweep and the
  transform sweep fail. With no slot counted as cleanup, the unit test and the cleanup sweep fail.
- **Sweeps for the record,** 600 runs each, guard on and off. No process was lost in any row. "litestl" is
  its `Internal` refusal reaching the caller.

  | Build, sweep | Guard on | Guard off |
  |---|---|---|
  | clang RelWithDebInfo, nesting | guard 576, cap 23, V8 1 | litestl 395, cap 36, V8 169 |
  | clang RelWithDebInfo, cleanup | ok 400, V8 200 | ok 401, V8 199 |
  | clang RelWithDebInfo, transform | ok 416, guard 90, V8 94 | ok 480, V8 120 |
  | clang Debug, nesting | guard 580, cap 20 | litestl 422, cap 21, V8 157 |
  | clang Debug, cleanup | ok 407, V8 193 | ok 406, V8 194 |
  | clang Debug, transform | ok 410, guard 100, V8 90 | ok 473, V8 127 |
  | MSVC Debug, nesting | guard 574, cap 26 | litestl 408, cap 28, V8 164 |
  | MSVC Debug, cleanup | ok 408, V8 192 | ok 407, V8 193 |
  | MSVC Debug, transform | ok 406, guard 105, V8 89 | ok 468, V8 132 |

  - The V8 endings with the guard on are the page's own padding or the test's call running out of JS stack
    before a script slot is reached.
  - A1 by itself, with no padding, ended at the cap or the guard in 600 of 600 runs in each build.

### Stage 4, 2026-12-21
- `docs/script-hosts.md` ("Nesting", "The stack guard"), the entry in `docs/debugging.md`, and the task
  list's entry, which is closed.

### Left open
- Whether the smaller `PropertyBag` costs speed (stage 1 above): to be measured on a quiet machine.
- The test app's `pnpm run typecheck` could not check the new page code locally: it fails for want of the
  generated `coredcc-gen` modules, in the builder's worktree and in the master checkout alike.
