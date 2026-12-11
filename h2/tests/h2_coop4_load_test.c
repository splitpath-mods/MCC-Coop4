/* Exercises the optional H2 runtime through WTS in a non-MCC host. Fake
   engine and EAC modules are fixtures; optional real images are data mappings
   with DONT_RESOLVE_DLL_REFERENCES. Never launches MCC. */
#include <windows.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static bool same_folder(const wchar_t *a, const wchar_t *b) {
    wchar_t da[MAX_PATH], db[MAX_PATH];
    wcscpy(da, a);
    wcscpy(db, b);
    wchar_t *sa = wcsrchr(da, L'\\');
    wchar_t *sb = wcsrchr(db, L'\\');
    if (!sa || !sb) return false;
    *sa = 0;
    *sb = 0;
    return _wcsicmp(da, db) == 0;
}

int wmain(int argc, wchar_t **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) {
        printf("usage: load-test <wtsapi32.dll> [--eac <dll>] [--halo2 <dll>] [--halo2-image <dll>] -no-eac\n");
        return 2;
    }
    const wchar_t *proxy_path = argv[1];
    const wchar_t *eac_path = NULL, *halo2_path = NULL, *halo2_image_path = NULL;
    for (int i = 2; i < argc; i++) {
        if (!wcscmp(argv[i], L"--eac") && i + 1 < argc) eac_path = argv[++i];
        else if (!wcscmp(argv[i], L"--halo2") && i + 1 < argc) halo2_path = argv[++i];
        else if (!wcscmp(argv[i], L"--halo2-image") && i + 1 < argc) halo2_image_path = argv[++i];
        else if (!wcscmp(argv[i], L"-no-eac")) continue;
    }

    HMODULE fake_eac = NULL;
    if (eac_path) {
        fake_eac = LoadLibraryW(eac_path);
        if (!fake_eac) {
            printf("FAIL load EAC stand-in %lu\n", GetLastError());
            return 1;
        }
    }

    HMODULE proxy = LoadLibraryW(proxy_path);
    if (!proxy) {
        printf("FAIL load proxy %lu\n", GetLastError());
        return 1;
    }
    wchar_t proxy_name[MAX_PATH];
    DWORD pn = GetModuleFileNameW(proxy, proxy_name, MAX_PATH);
    if (!pn || pn >= MAX_PATH) {
        printf("FAIL proxy path\n");
        return 1;
    }

    Sleep(300); /* proxy worker -> LoadLibrary(h2_coop4.dll) */
    HMODULE mod = GetModuleHandleW(L"h2_coop4.dll");
    if(eac_path || !wcsstr(GetCommandLineW(),L"-no-eac") || wcsstr(GetCommandLineW(),L"--off")) {
        if(mod) {printf("FAIL EAC-on loaded mod\n");return 1;}
        printf("PASS EAC-on mod absent; process ID: %lu\n",GetCurrentProcessId());return 0;
    }
    if (!mod) {
        printf("FAIL proxy did not load h2_coop4.dll\n");
        return 1;
    }
    wchar_t mod_name[MAX_PATH];
    DWORD mn = GetModuleFileNameW(mod, mod_name, MAX_PATH);
    if (!mn || mn >= MAX_PATH || !same_folder(proxy_name, mod_name)) {
        printf("FAIL h2_coop4.dll is not next to the proxy\n");
        return 1;
    }
    typedef const char *(*PFN_VERSION)(void);
    PFN_VERSION version = (PFN_VERSION)(void *)GetProcAddress(mod, "H2Coop4_Version");
    if (!version || strcmp(version(), "0.1.0-dev") != 0) {
        printf("FAIL h2_coop4.dll version export\n");
        return 1;
    }

    if(!GetProcAddress(proxy,"WTSQuerySessionInformationW")) return 1;
    puts("PASS WTS proxy identity and optional sibling runtime");

    HMODULE halo2 = NULL;
    if (halo2_path) {
        halo2 = LoadLibraryW(halo2_path);
        if (!halo2) {
            printf("FAIL load halo2 stand-in %lu\n", GetLastError());
            return 1;
        }
        printf("loaded halo2 stand-in\n");
    } else if (halo2_image_path) {
        /* Map the real image without running its DllMain or resolving imports;
           this is a data mapping of a file already on disk, not a game launch. */
        halo2 = LoadLibraryExW(halo2_image_path, NULL, DONT_RESOLVE_DLL_REFERENCES);
        if (!halo2) {
            printf("FAIL map halo2 image %lu\n", GetLastError());
            return 1;
        }
        printf("mapped halo2 image (DONT_RESOLVE_DLL_REFERENCES)\n");
    }
    if (halo2) {
        Sleep(1500); /* let the worker hash and log */
        FreeLibrary(halo2);
        Sleep(600); /* let the unload notification be processed */
    }

    Sleep(400);
    printf("H2 Co-op 4 load test process ID: %lu\n", GetCurrentProcessId());
    printf("PASS proxy load, mod load, forwarding%s%s\n", halo2_path || halo2_image_path ? ", halo2 load/unload" : "",
           eac_path ? ", EAC-present run" : "");
    return 0;
}
