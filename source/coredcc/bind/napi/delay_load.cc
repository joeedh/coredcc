/* The delay-load hook of every coredcc addon (cmake/CoredccNapi.cmake links it in, with
 * /DELAYLOAD:node.exe). The headers' import library names NODE.EXE as the module that
 * exports napi_*. That holds in Node, but in NW.js they are in node.dll, and nw.exe
 * exports none; without this hook NW.js's page dies at the require. Answering with the
 * module already loaded also keeps Windows from loading some node.exe from the PATH. */
#ifdef _WIN32

#include <windows.h>

#include <delayimp.h>

namespace {

FARPROC WINAPI hostOfNodeApi(unsigned notify, PDelayLoadInfo info)
{
  if (notify != dliNotePreLoadLibrary || _stricmp(info->szDll, "node.exe") != 0) {
    return nullptr;
  }
  HMODULE host = GetModuleHandleA("node.dll"); /* NW.js */
  if (!host) {
    host = GetModuleHandleA(nullptr); /* node.exe, or an executable that exports N-API */
  }
  return reinterpret_cast<FARPROC>(host);
}

} // namespace

extern "C" const PfnDliHook __pfnDliNotifyHook2 = hostOfNodeApi;

#endif
