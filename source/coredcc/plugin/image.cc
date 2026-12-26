#include "coredcc/plugin/image.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace coredcc::detail {

#if defined(_WIN32)

namespace {

Status error(StatusCode code, const std::string &message)
{
  return Status::error(code, message.c_str());
}

std::wstring wide(std::string_view s)
{
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring out(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
  return out;
}

std::string narrow(const std::wstring &s)
{
  const int size = int(s.size());
  const int n =
      WideCharToMultiByte(CP_UTF8, 0, s.data(), size, nullptr, 0, nullptr, nullptr);
  std::string out(size_t(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), size, out.data(), n, nullptr, nullptr);
  return out;
}

std::wstring absolute(const std::wstring &path)
{
  const DWORD room = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
  std::wstring out(size_t(room), L'\0');
  out.resize(GetFullPathNameW(path.c_str(), room, out.data(), nullptr));
  return out;
}

/* The system's text for the calling thread's last error. */
std::string lastError()
{
  const DWORD code = GetLastError();
  wchar_t text[512];
  DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                           nullptr,
                           code,
                           0,
                           text,
                           DWORD(std::size(text)),
                           nullptr);
  while (n > 0 && (text[n - 1] <= L' ' || text[n - 1] == L'.')) {
    n--;
  }
  return narrow(std::wstring(text, n)) + " (error " + std::to_string(code) + ")";
}

/* The first bytes of a small file, or an error. */
Result<std::string> readSmall(const std::wstring &path)
{
  const HANDLE file = CreateFileW(path.c_str(),
                                  GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_DELETE,
                                  nullptr,
                                  OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL,
                                  nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    return error(StatusCode::NotFound, lastError());
  }
  char text[256];
  DWORD n = 0;
  const bool read = ReadFile(file, text, DWORD(sizeof(text)), &n, nullptr) != 0;
  CloseHandle(file);
  return read ? Result<std::string>(std::string(text, n))
              : Result<std::string>(error(StatusCode::Internal, "can't be read"));
}

/* The host's build id in a plugin's .build file, whose lines are "coredcc-plugin 1" and
 * the id. Empty if it is something else. */
std::string buildIdIn(std::string_view text)
{
  constexpr std::string_view kFirst = "coredcc-plugin 1\n";
  if (!text.starts_with(kFirst)) {
    return "";
  }
  text.remove_prefix(kFirst.size());
  return std::string(text.substr(0, text.find('\n')));
}

} // namespace

Result<PluginImage> openPluginImage(std::string_view path, const std::string &hostBuild)
{
  const std::wstring file = absolute(wide(path));
  const std::string name = narrow(file);
  const std::string plugin = "plugin '" + name + "'";
  const Result<std::string> note = readSmall(file + L".build");
  if (!note.ok()) {
    return error(StatusCode::NotFound,
                 plugin + ": the file '" + name +
                     ".build' that buildPlugin writes: " + note.status().message());
  }
  const std::string build = buildIdIn(*note);
  if (build != hostBuild) {
    return error(StatusCode::FailedPrecondition,
                 plugin + " was built for another build of this program ('" + build +
                     "', and this is '" + hostBuild + "'): build it again");
  }

  /* No dialog for a DLL that is missing, whatever the host's settings. */
  DWORD mode = 0;
  SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &mode);
  const HMODULE image =
      LoadLibraryExW(file.c_str(),
                     nullptr,
                     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  std::string why;
  if (!image) {
    /* Windows catches a crash there. abort ends the process. */
    const bool initializer = GetLastError() == ERROR_DLL_INIT_FAILED;
    why = lastError() + (initializer ? ": a static initializer of it crashed" : "");
  }
  SetThreadErrorMode(mode, nullptr);
  if (!image) {
    return error(StatusCode::FailedPrecondition, plugin + " can't be loaded: " + why);
  }
  /* No FreeLibrary from here on, also for an error: see image.h. */
  const auto entryFn = reinterpret_cast<PluginEntryFn>(
      reinterpret_cast<void *>(GetProcAddress(image, "coredccPlugin")));
  if (!entryFn) {
    return error(StatusCode::InvalidArgument, plugin + " has no COREDCC_PLUGIN");
  }
  const PluginEntry *entry = entryFn();
  if (entry->version != PluginEntry::kVersion || entry->hostBuild != hostBuild) {
    return error(StatusCode::FailedPrecondition,
                 plugin + " isn't the one that its .build file is for: build it again");
  }
  if (entry->host != pluginHostKey()) {
    return error(StatusCode::FailedPrecondition,
                 plugin +
                     " got a second copy of this program's image. The image has to be "
                     "loaded under the file name it was linked with");
  }
  PluginImage out;
  out.entry = entry;
  out.path = name;
  return out;
}

#else

Result<PluginImage> openPluginImage(std::string_view, const std::string &)
{
  return Status::error(StatusCode::Unsupported,
                       "C++ plugins work only on Windows so far");
}

#endif

} // namespace coredcc::detail
