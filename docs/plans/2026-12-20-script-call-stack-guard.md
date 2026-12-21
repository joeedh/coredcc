# A stack guard for calls into scripts, and smaller frames on the command path

- Status: draft 1, 2026-12-20. Not pressure-tested yet. Asked for by the owner on 2026-12-20: "do #2 also
  include #3", after the investigation recorded in [debugging.md](../debugging.md), "Nested script commands
  fail with 'Maximum call stack size exceeded' on N-API".
- Worktree: `C:\dev\coredcc-a1-stack-flake`, branch `a1-stack-flake`. It holds the investigation's probe as
  uncommitted `CLAUDENOTE` edits.

## 1. The problem
- Under N-API, a script command that runs commands 20-odd levels deep ends in one of two ways:
  - a clean `RangeError: Maximum call stack size exceeded`, in about 96% of runs;
  - an abort of the whole process, in about 4% (3 of 80 runs of `native-clang-release`).
- The abort is V8's `Check failed: IsOnCentralStack().` in `Isolate::Throw` (V8 14.9, NW.js 0.112).
  - V8 throws only while the stack pointer is within 1,048,576 bytes of the stack's top: its limit of 984 KB
    plus 40 KB of margin.
  - V8 checks its limit only on entry to a JS function. coredcc runs about 42.4 KB of C++ between two such
    checks on the command path, which is more than the margin.
  - Where the thread's stack starts differs by up to about 1.9 KB from run to run, which decides the outcome.
- It fails `testapp_napi`'s case "A1: a command that runs itself fails at the nesting cap" now and then, in
  coredcc's gate and in forgedcc's.
- It is a product fault too: a script can abort the host where it should get an error.

## 2. What is built
Two changes, as the owner asked:
1. **A guard** (the report's fix 2): coredcc refuses to call into a script when too little stack is left, and
   returns a Status. Section 3.
2. **Smaller frames** (the report's fix 3): each nesting level of commands uses less stack, so more levels
   fit and the guard has more room. Section 4.

Not in scope:
- C++ that runs out of stack without calling a script.
- Hosts that aren't N-API. WASM keeps coredcc's frames in linear memory, and reaches the cap of 32 today.
- Changing `CommandExecutor::kMaxNesting`.

## 3. The guard

### 3.1 Where
- Every call from C++ into a script goes through `ForeignBindings::call` (`bind/foreign_command.cc`), which
  calls litestl's `foreign::call`. This is read from the code and to be confirmed in stage 1: a call into
  script that bypasses it would be unguarded.
- The guard is the first thing in that function:
  - no floor known for this thread: call as today;
  - the address of a local is below `floor + reserve`: return a Status and don't call;
  - otherwise call as today.
- It guards commands, and also script objects, transforms, tools and whatever else is foreign, with one check.

### 3.2 The floor: measured once, when the addon loads
- The floor is the lowest stack address at which V8 still runs JS on this thread.
- `coredcc::script::napi::install` (`bind/napi/addon.cc`) measures it:
  1. It makes a native function that records the lowest address of a local it has seen.
  2. It runs a short script (`napi_run_script`) in which a JS function calls the native one and then itself,
     until V8 throws RangeError. The script catches the error.
  3. The lowest address recorded is the floor, give or take one small JS frame.
- **Why measure, and not compute "stack top minus 984 KB":**
  - no code per operating system to find a thread's stack;
  - no copy of a V8 constant;
  - right under `--stack-size`, and in a thread whose stack V8 sized differently.
- **Is the measuring itself safe?** The overflow happens in plain JS, whose frames are far smaller than the
  40 KB margin, so V8 throws cleanly. To be shown in stage 1 by running it many times.
- **Where the floor is kept:** in a thread-local of coredcc's N-API layer, beside the per-process record that
  `install` already keeps for its one `napi_env`. `bind/` reads it through one function,
  `script::stackFloor()`, which returns null where no host set one.
  - This is state outside a `Runtime`, which the conventions rule out for registries. It describes the
    thread's stack, not a registry, and a `Runtime` doesn't exist yet when the addon loads. The alternative
    is to carry it in litestl's foreign host, which is already per thread; that needs a litestl PR.
- **A host may set it itself:** `script::setStackFloor(const void *)`, for a host that knows its limit or
  wants no measuring. Null turns the guard off.

### 3.3 The reserve
- 64 KB (`kScriptStackReserve`), a constant.
- **Safety needs no reserve at all.** A call that goes ahead starts with the stack pointer above the floor,
  so the script's entry, a few KB lower, is far inside V8's 40 KB margin. Either V8 runs it or throws cleanly.
- **The reserve makes the outcome the same in every run.** When commands nest, the first guard site below
  `floor + 64 KB` refuses. The site before it was above that line, and everything between two sites is less
  than 64 KB (about 43 KB today, less after section 4), so V8's own check can't fire first.
- It costs 64 KB of the 984 KB: about one and a half levels today.

### 3.4 The error
- `OutOfRange`, like the nesting cap: "too little stack left to call into a script (N calls deep)", where N
  is `ForeignBindings::callDepth()`.
- An outer script level sees it as a thrown error and may wrap it. What code and message the outermost caller
  gets is to be read off the first run and written into the test and the docs.

### 3.5 Tests
- **A1 in `ta1.test.ts`:** on native it expects coredcc's stack error or, if all 32 levels fit, the cap's
  error. It no longer accepts V8's RangeError, so a frame that grows past the reserve shows as a failure
  and not as a crash.
- **A second script path:** one case that recurses through something other than a command (a script object
  or transform that calls back into script, whichever is simplest), to show the guard is at the call site.
- **The floor:** a test-only function of the test app's addon compares the measured floor with the thread's
  stack top minus V8's limit, on Windows, within a few KB.
- **A loop, run once for the record:** A1 alone, 200 runs of `native-clang-release` and 100 of
  `native-clang-debug`, with no crash. At the old rate of 4%, 200 clean runs happen by chance 3 times in
  10,000.
- **Load time:** how long the measuring takes at addon load, in Debug and RelWithDebInfo. If it is above
  5 ms, stop and report.

## 4. Smaller frames

### 4.1 What is large
- One level of a script command that runs itself takes 42,928 bytes (RelWithDebInfo, measured by the probe).
- `PropertyBag` is 3,200 bytes: its `litestl::util::Vector<Entry>` keeps four entries inline, and an entry
  holds a `PropertyDef` of 680 bytes.
- `CommandExecutor::subRun` is about 10 KB and `start` about 7.7 KB (the investigation's figures). Both hold
  a `PropertyBag` by value and a `Result<PropertyBag>`.

### 4.2 The changes, in order, each measured before the next
1. **`PropertyBag` keeps no entries inline.** Its vector gets an inline size of 0, or 1 if litestl's
   `Vector` doesn't take 0. Every frame that holds a bag shrinks with it.
   - Cost: a heap allocation for each bag that had four entries or fewer. Measured with `tools/bench.mjs`
     on the command benchmarks, before and after. A slowdown above 5% on any of them is reported to the owner
     before the change is kept.
2. **Whatever is still large on the path** from the script's `invoke` to the next script call: `runCommand`,
   `subRun`, `start`, `execRecord`, `ForeignCommand`'s calls and `makeInstance`. Found with the probe and the
   method of debugging.md, "Measuring a function's stack frame". Likely means: build a bag in place, pass by
   reference, move a rarely used local into a function of its own.
3. Stop when a level takes 24 KB or less in RelWithDebInfo, or when the next change would cost readability
   for little. 24 KB lets all 32 levels fit, since 32 x 24 KB is 768 KB, and about 860 KB is usable.
   - Debug has no target. Its figure is measured and written down.

### 4.3 A test that keeps them small
- **Native:** a C++ command that runs itself records the address of a local at each level. The test asserts
  the spacing is under a bound: the measured value plus a quarter, per configuration.
- **Test app:** a test-only function of the addon returns the current stack address. A script command reads
  it at each of five levels, and the case asserts the spacing is under a bound set the same way.
- Both fail with a message that names this plan and says what to look at.

## 5. Stages
Each stage is a commit or a few, and ends with `node tools/gate.mjs pre-commit`. Stages 2 and 3 also run
`node tools/gate.mjs ci --only native-msvc-debug`.

| Stage | What | Shows |
|---|---|---|
| 0 | Baseline in the worktree: `sizeof(PropertyBag)`, bytes per level on the script path and the C++ path in Debug and RelWithDebInfo, the command benchmarks | the numbers of section 4.1 on this tree |
| 1 | The floor: measuring it in `install`, `stackFloor()` and `setStackFloor()`, its test, its load time. Confirm that every call into script goes through `ForeignBindings::call` | the floor is right and cheap |
| 2 | The guard, the error, A1's new expectations, the second script path, the loops of section 3.5 | no crash in 300 runs |
| 3 | Smaller frames (section 4.2) and their tests (4.3), benchmarks again | bytes per level, before and after |
| 4 | Docs: debugging.md's entry gets its fix, `script-hosts.md` gets the guard and the floor, the task list's entry "The nested-command test has almost no stack to spare" is closed. The probe's `CLAUDENOTE` code is gone or has become the test-only functions | |

## 6. What the plan depends on
For the pressure test to attack.
1. Every C++ call into a script passes through `ForeignBindings::call`.
2. V8's limit doesn't move after the addon loads, so a floor measured once stays right.
3. The measuring recursion overflows cleanly and never hits the abort it is there to prevent.
4. `napi_run_script` and a native callback are available in `install`, in Node and in NW.js's page.
5. Nothing between two guard sites uses more than 64 KB, so coredcc's error wins over V8's in every run.
6. An address comparison is a valid depth test here: the stack grows down on every N-API target.
7. The addon serves one thread, so one thread-local floor is enough.
8. `PropertyBag` without inline entries costs little time, and nothing depends on entries staying put when
   a bag is moved.
9. 24 KB a level is reachable without rewriting the executor.

## 7. Not checked
- Whether a later NW.js removes the abort by itself. V8's main branch bounds the central stack by the
  thread's real size; which release ships that isn't known. The guard is wanted either way, for the error.
- The rate of the abort in Debug builds.
