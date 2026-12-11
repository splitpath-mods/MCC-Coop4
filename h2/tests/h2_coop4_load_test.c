/* Loads the built dsound.dll proxy into this (non-MCC) process and checks:
     - all 12 dsound exports exist, resolve by the expected ordinal, and return
       the same result as the real System32\dsound.dll for invalid arguments;
     - the proxy loads h2_coop4.dll from its own folder;
     - optionally, a halo2.dll is loaded (a stand-in, or the real image with
       DONT_RESOLVE_DLL_REFERENCES) and unloaded so the mod can log
       halo2_loaded / halo2_unloaded;
     - optionally, a module named EasyAntiCheat_x64.dll is loaded first, so the
       mod refuses that launch.
   The process command line must contain "-no-eac"; Build.ps1 adds it.
   Prints "process ID: N" so the caller can find the JSONL log. */
#include <windows.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

typedef struct {
    unsigned long Data1;
    unsigned short Data2;
    unsigned short Data3;
    unsigned char Data4[8];
} H2_GUID;

typedef HRESULT(WINAPI *PFN_CREATE)(const H2_GUID *, void **, void *);
typedef HRESULT(WINAPI *PFN_ENUM)(void *, void *);
typedef HRESULT(WINAPI *PFN_FULLDUPLEX)(const H2_GUID *, const H2_GUID *, const void *, const void *, HWND, DWORD,
                                        void **, void **, void **, void *);
typedef HRESULT(WINAPI *PFN_CANUNLOAD)(void);
typedef HRESULT(WINAPI *PFN_GETCLASSOBJECT)(const H2_GUID *, const H2_GUID *, void **);
typedef HRESULT(WINAPI *PFN_GETDEVICEID)(const H2_GUID *, H2_GUID *);

/* Export order is ordinal order (1..12) in System32\dsound.dll. */
static const char *const k_names[12] = {
    "DirectSoundCreate",
    "DirectSoundEnumerateA",
    "DirectSoundEnumerateW",
    "DllCanUnloadNow",
    "DllGetClassObject",
    "DirectSoundCaptureCreate",
    "DirectSoundCaptureEnumerateA",
    "DirectSoundCaptureEnumerateW",
    "GetDeviceID",
    "DirectSoundFullDuplexCreate",
    "DirectSoundCreate8",
    "DirectSoundCaptureCreate8",
};

static HRESULT invoke(void *fn, int index) {
    switch (index) {
    case 0:  /* DirectSoundCreate */
    case 5:  /* DirectSoundCaptureCreate */
    case 10: /* DirectSoundCreate8 */
    case 11: /* DirectSoundCaptureCreate8 */
        return ((PFN_CREATE)fn)(NULL, NULL, NULL);
    case 1: /* DirectSoundEnumerateA */
    case 2: /* DirectSoundEnumerateW */
    case 6: /* DirectSoundCaptureEnumerateA */
    case 7: /* DirectSoundCaptureEnumerateW */
        return ((PFN_ENUM)fn)(NULL, NULL);
    case 3: /* DllCanUnloadNow */
        return ((PFN_CANUNLOAD)fn)();
    case 4: { /* DllGetClassObject: unknown CLSID -> the same error from both */
        H2_GUID zero;
        void *out = NULL;
        memset(&zero, 0, sizeof zero);
        return ((PFN_GETCLASSOBJECT)fn)(&zero, &zero, &out);
    }
    case 8: { /* GetDeviceID */
        H2_GUID device;
        memset(&device, 0, sizeof device);
        return ((PFN_GETDEVICEID)fn)(NULL, &device);
    }
    case 9: /* DirectSoundFullDuplexCreate */
        return ((PFN_FULLDUPLEX)fn)(NULL, NULL, NULL, NULL, NULL, 0, NULL, NULL, NULL, NULL);
    }
    return E_FAIL;
}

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
        printf("usage: load-test <dsound.dll> [--eac <dll>] [--halo2 <dll>] [--halo2-image <dll>] -no-eac\n");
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
    if(eac_path || !wcsstr(GetCommandLineW(),L"-no-eac")) {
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

    wchar_t system_dir[MAX_PATH];
    UINT sn = GetSystemDirectoryW(system_dir, MAX_PATH);
    if (!sn || sn >= MAX_PATH - 12) {
        printf("FAIL system directory\n");
        return 1;
    }
    wchar_t system_dsound[MAX_PATH];
    if (swprintf(system_dsound, MAX_PATH, L"%ls\\dsound.dll", system_dir) < 0) {
        printf("FAIL system dsound path\n");
        return 1;
    }
    HMODULE real = LoadLibraryW(system_dsound);
    if (!real) {
        printf("FAIL load System32 dsound %lu\n", GetLastError());
        return 1;
    }

    int forwarded = 0;
    for (int i = 0; i < 12; i++) {
        FARPROC p = GetProcAddress(proxy, k_names[i]);
        FARPROC s = GetProcAddress(real, k_names[i]);
        if (!p || !s) {
            printf("FAIL export %s (proxy %p system %p)\n", k_names[i], (void *)p, (void *)s);
            return 1;
        }
        FARPROC by_ordinal = GetProcAddress(proxy, MAKEINTRESOURCEA(i + 1));
        FARPROC system_by_ordinal = GetProcAddress(real, MAKEINTRESOURCEA(i + 1));
        if (by_ordinal != p || system_by_ordinal != s) {
            printf("FAIL ordinal %d does not match %s\n", i + 1, k_names[i]);
            return 1;
        }
        HRESULT hp = invoke((void *)p, i);
        HRESULT hs = invoke((void *)s, i);
        if (hp != hs) {
            printf("FAIL forward %s: proxy 0x%08lx system 0x%08lx\n", k_names[i], (unsigned long)hp,
                   (unsigned long)hs);
            return 1;
        }
        forwarded++;
    }
    printf("PASS %d dsound exports forward (names, ordinals 1-12, behavior)\n", forwarded);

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
