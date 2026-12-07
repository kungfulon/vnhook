// Win32 entry point: start the hook on its own thread once the DLL is loaded
// (by vnhook-inject, or any other loader).
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "hook_main.h"

namespace {

DWORD WINAPI hook_thread(LPVOID) {
    vnhook::hook_main();
    return 0;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        // Hooked game code calls into this module; never let it be unloaded.
        HMODULE pinned = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&hook_thread), &pinned);
        // The thread starts running once the loader lock is released.
        HANDLE t = CreateThread(nullptr, 0, hook_thread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
