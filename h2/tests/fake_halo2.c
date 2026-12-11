/* Stand-in "halo2.dll" for the offline loader test. It is not the game image:
   the mod must log halo2_loaded, reject the unknown hash and log
   halo2_unloaded. Built as test-modules\halo2.dll. */
#include <windows.h>

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reason;
    (void)reserved;
    return TRUE;
}
