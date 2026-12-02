/* Linked into every native test executable. On Windows, a failed CRT assert or abort()
 * opens a dialog (Abort/Retry/Ignore in debug builds, then Windows Error Reporting) and
 * the test hangs until someone clicks it. This sends CRT reports to stderr and turns the
 * dialogs off, so a failing test prints its message and exits with code 3.
 *
 * It also reports a crash (docs/debugging.md, "A native test dies of an access violation
 * now and then"): the exception, where, the call chain as offsets to symbolize, how the
 * address relates to the stack, and how much memory was left. */

#ifdef _WIN32

#include <crtdbg.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include <windows.h>

namespace {

void put(const char *text, int size)
{
  DWORD written = 0;
  if (size > 0) {
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), text, DWORD(size), &written, nullptr);
  }
}

/* "name.exe+0x1234" for an address in a loaded module, else the address. Returns the
 * length written. */
int where(char *out, size_t room, const void *address)
{
  HMODULE module = nullptr;
  char path[MAX_PATH];
  const DWORD flags =
      GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
  int n = 0;
  if (address && GetModuleHandleExA(flags, static_cast<LPCSTR>(address), &module) &&
      GetModuleFileNameA(module, path, sizeof(path)) > 0)
  {
    const char *slash = strrchr(path, '\\');
    n = snprintf(out,
                 room,
                 "%s+0x%llX",
                 slash ? slash + 1 : path,
                 static_cast<unsigned long long>(uintptr_t(address) - uintptr_t(module)));
  } else {
    n = snprintf(out, room, "0x%p", address);
  }
  /* snprintf returns what it would have written. */
  return n < int(room) ? n : int(room) - 1;
}

/* Runs on the crashing thread, so it uses a little stack and no heap. When the stack
 * itself is gone it can't run, and the test dies without this report. */
LONG WINAPI reportCrash(EXCEPTION_POINTERS *info)
{
  const EXCEPTION_RECORD &rec = *info->ExceptionRecord;
  char line[512];
  char place[MAX_PATH + 32];
  where(place, sizeof(place), rec.ExceptionAddress);
  put(line, snprintf(line, sizeof(line), "\ncrash: exception 0x%08lX at %s\n", rec.ExceptionCode, place));

  const NT_TIB *tib = reinterpret_cast<const NT_TIB *>(NtCurrentTeb());
  MEMORY_BASIC_INFORMATION stack{};
  VirtualQuery(tib->StackLimit, &stack, sizeof(stack));
  const uintptr_t base = uintptr_t(tib->StackBase);
  const uintptr_t committed = uintptr_t(tib->StackLimit);
  const uintptr_t reserved = uintptr_t(stack.AllocationBase);
  if (rec.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec.NumberParameters >= 2) {
    const uintptr_t target = uintptr_t(rec.ExceptionInformation[1]);
    const char *about = "outside this thread's stack";
    if (target >= reserved && target < committed) {
      about = "in the part of the stack that is reserved and not committed: the stack "
              "could not grow, which is what running out of memory does";
    } else if (target >= committed && target < base) {
      about = "in this thread's stack";
    } else if (target < 0x10000) {
      about = "a null pointer, or a field of one";
    }
    put(line,
        snprintf(line,
                 sizeof(line),
                 "  %s 0x%p, %s\n",
                 rec.ExceptionInformation[0] ? "write to" : "read of",
                 reinterpret_cast<void *>(target),
                 about));
  }
  put(line,
      snprintf(line,
               sizeof(line),
               "  stack: %llu KB used of %llu KB\n",
               static_cast<unsigned long long>((base - committed) / 1024),
               static_cast<unsigned long long>((base - reserved) / 1024)));
  MEMORYSTATUSEX memory{};
  memory.dwLength = sizeof(memory);
  if (GlobalMemoryStatusEx(&memory)) {
    put(line,
        snprintf(line,
                 sizeof(line),
                 "  memory: %llu MB left to commit, %llu MB of RAM free\n",
                 static_cast<unsigned long long>(memory.ullAvailPageFile >> 20),
                 static_cast<unsigned long long>(memory.ullAvailPhys >> 20)));
  }
  void *frames[32];
  const USHORT count = CaptureStackBackTrace(0, 32, frames, nullptr);
  const char *heading = "  frames (llvm-symbolizer --relative-address --obj=<exe> <offset>):\n";
  put(heading, int(strlen(heading)));
  for (USHORT i = 0; i < count; i++) {
    const int n = where(place, sizeof(place), frames[i]);
    put("    ", 4);
    put(place, n);
    put("\n", 1);
  }
  return EXCEPTION_CONTINUE_SEARCH; /* the exit code stays the exception's */
}

struct NoDialogs {
  NoDialogs()
  {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(0, _CALL_REPORTFAULT); /* keep the message, skip WER */
    SetUnhandledExceptionFilter(&reportCrash);
#ifdef _DEBUG
    for (int type : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
      _CrtSetReportMode(type, _CRTDBG_MODE_FILE);
      _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
    }
#endif
  }
};

const NoDialogs g_noDialogs;

} // namespace

#endif
