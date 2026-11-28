/* The delay-load hook of every coredcc addon (cmake/CoredccNapi.cmake links it in, with
 * /DELAYLOAD:node.exe). The headers' import library names NODE.EXE as the module that
 * exports napi_*. That holds in Node, but in NW.js they are in node.dll, and nw.exe
 * exports none; without this hook NW.js's page dies at the require. Answering with the
 * module already loaded also keeps Windows from loading some node.exe from the PATH. */
#ifdef _WIN32

#include <windows.h>

#include <delayimp.h>

#include <initializer_list>

namespace {

FARPROC WINAPI hostOfNodeApi(unsigned notify, PDelayLoadInfo info)
{
  if (notify != dliNotePreLoadLibrary || _stricmp(info->szDll, "node.exe") != 0) {
    return nullptr;
  }
  /* NW.js's node.dll, a shared-library Node's libnode.dll, else the executable (node.exe,
   * or another that exports N-API). Only a module that exports N-API counts. */
  for (const char *name : {"node.dll", "libnode.dll"}) {
    HMODULE host = GetModuleHandleA(name);
    if (host && GetProcAddress(host, "napi_module_register")) {
      return reinterpret_cast<FARPROC>(host);
    }
  }
  return reinterpret_cast<FARPROC>(GetModuleHandleA(nullptr));
}

} // namespace

extern "C" const PfnDliHook __pfnDliNotifyHook2 = hostOfNodeApi;

#endif
