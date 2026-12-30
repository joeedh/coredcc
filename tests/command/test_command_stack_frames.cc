/* The stack one nesting level of commands takes (docs/plans/2026-12-20-script-call-stack-guard.md,
 * section 3). Under N-API the frames share V8's stack, so a level that grows brings the abort in
 * the plan's section 1 closer. */
#include "command_fixture.h"

#include <cstdint>
#include <cstdio>

#if defined(_MSC_VER)
#include <intrin.h>
#define FRAME_ADDRESS() (uintptr_t(_AddressOfReturnAddress()))
#else
#define FRAME_ADDRESS() (uintptr_t(__builtin_frame_address(0)))
#endif

test_init;

/* Bytes one level may take: the value measured on 2026-12-21 (in the comment) plus a quarter.
 * Clang here includes clang-cl. */
#if defined(__clang__)
#ifdef NDEBUG
constexpr uintptr_t kLevelBound = 8200; /* clang RelWithDebInfo: 6,560 */
#else
constexpr uintptr_t kLevelBound = 9560; /* clang Debug: 7,648 */
#endif
#else
#ifdef NDEBUG
constexpr uintptr_t kLevelBound = 7420; /* MSVC RelWithDebInfo: 5,936 */
#else
constexpr uintptr_t kLevelBound = 9820; /* MSVC Debug: 7,856 */
#endif
#endif

static uintptr_t g_frames[64];
static int g_levels = 0;

namespace {
/* A command that runs itself, and records the frame address of each exec. */
struct Recurse {
  Status canRun(Context &) const
  {
    return Status();
  }
  Status exec(Context &ctx)
  {
    g_frames[g_levels++] = FRAME_ADDRESS();
    const CommandDef *self = ctx.runtime().ext<CommandRegistry>().find("frames.recurse");
    return ctx.executor()->runSub(ctx, *self, self->newInputs()).status();
  }
  void undo(Context &)
  {
  }
  uint64_t byteSize() const
  {
    return 0;
  }
  void discard()
  {
  }
  static lbt::Struct<Recurse> *defineBindings()
  {
    auto *st = new lbt::Struct<Recurse>("frames::Recurse", sizeof(Recurse));
    BIND_COMMAND_CORE(st);
    return st;
  }
};
} // namespace

static void test_level_spacing()
{
  Setup s;
  test_assert(addNativeCommand<Recurse>(s.w.rt, CommandDef("frames.recurse")).ok());
  g_levels = 0;
  Status r = s.ex.run(s.ctx, "frames.recurse", PropertyBag()).status();
  test_assert(r.code() == StatusCode::OutOfRange);
  test_assert(g_levels == CommandExecutor::kMaxNesting);

  /* Level 0 is entered from run(), the others from runSub(): measure those. */
  uintptr_t worst = 0;
  for (int i = 2; i < g_levels; i++) {
    const uintptr_t d = g_frames[i - 1] - g_frames[i];
    worst = d > worst ? d : worst;
  }
  std::printf("PropertyBag: %zu bytes; one level: %zu bytes (largest of %d)\n",
              sizeof(PropertyBag), size_t(worst), g_levels - 2);
  if (worst >= kLevelBound) {
    std::fprintf(stderr,
                 "one nesting level takes %zu bytes of stack, bound is %zu. See "
                 "docs/plans/2026-12-20-script-call-stack-guard.md section 3: look at "
                 "sizeof(PropertyBag) (%zu) and at the frames on the path from "
                 "CommandExecutor::runSub to the command's exec.\n",
                 size_t(worst), size_t(kLevelBound), sizeof(PropertyBag));
    test_assert(worst < kLevelBound);
  }
}

int main()
{
  test_level_spacing();
  return test_end();
}
