#include <windows.h>

// The editor must be able to read a definition even when this DLL cannot initialize.
BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
    return reason != DLL_PROCESS_ATTACH;
}
