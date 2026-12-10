/* Loads the built wtsapi32.dll proxy into this (non-MCC) process and checks
   that forwarded WTS calls work and the mod refuses to hook a foreign host. */
#include <windows.h>
#include <wtsapi32.h>
#include <stdio.h>

int wmain(int argc, wchar_t **argv) {
    if (argc != 2) { printf("usage: load-test <dll>\n"); return 2; }
    HMODULE m = LoadLibraryW(argv[1]);
    if (!m) { printf("FAIL load %lu\n", GetLastError()); return 1; }
    typedef BOOL (WINAPI *QueryFn)(HANDLE, DWORD, WTS_INFO_CLASS, LPWSTR *, DWORD *);
    typedef void (WINAPI *FreeFn)(PVOID);
    QueryFn query = (QueryFn)(void *)GetProcAddress(m, "WTSQuerySessionInformationW");
    FreeFn release = (FreeFn)(void *)GetProcAddress(m, "WTSFreeMemory");
    if (!query || !release || !GetProcAddress(m, "WTSRegisterSessionNotification") || !GetProcAddress(m, "WTSWaitSystemEvent")) {
        printf("FAIL exports\n"); return 1;
    }
    LPWSTR buffer = NULL; DWORD bytes = 0;
    if (!query(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSUserName, &buffer, &bytes) || !buffer) {
        printf("FAIL forwarded query %lu\n", GetLastError()); return 1;
    }
    release(buffer);
    Sleep(1500); /* let the worker write its refusal */
    printf("CE coop4 load test process ID: %lu\n", GetCurrentProcessId());
    printf("PASS forwarded WTSQuerySessionInformationW (%lu bytes) and WTSFreeMemory\n", bytes);
    return 0;
}
