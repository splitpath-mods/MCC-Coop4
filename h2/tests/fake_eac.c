/* Stand-in "EasyAntiCheat_x64.dll" for the offline refusal test. The mod only
   checks GetModuleHandleW for that name; the file content is irrelevant.
   Built as test-modules\EasyAntiCheat_x64.dll. */
#include <windows.h>

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reason;
    (void)reserved;
    return TRUE;
}
