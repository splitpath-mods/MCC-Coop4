/* H2 Co-op 4 worker, loader notifications and supported-image gate. GPL-3.0.
   M1 native policy hooks/transaction live in h2/m1.c. Opt-in observe installs
   passthrough diagnostics; mode=coop4 enables the guarded N1/N2/N3/N4 policy.
   No MCC disk patch or overlay is implemented here. Substantial work runs on
   the worker; Ldr callbacks only queue records under the loader lock. */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "MinHook.h"
#include "common/log.h"
#include "common/probe_data.h"
#include "h2/expected.h"
#include "h2/version.h"
#include "h2/m1.h"
#include "h2/observation.h"
#include "common/launch_policy.h"
#include "common/mode.h"
#include "../../../src/mcc_state.h"
#include "h2/runtime_state.h"

#define H2_LOG_DIR L"MccCoopResearch\\H2\\Logs"
#define H2_LOG_PREFIX L"h2coop4"
#define H2_EXCEPTION_LOG_MAX 16
#define H2_POLL_MS 100
#define H2_NOTIFY_SLOTS 8
#define H2_NOTIFY_LOADED 1u
#define H2_NOTIFY_UNLOADED 2u

/* The only export (see h2_coop4.def): module identity for a future shared
   loader or an injector. Engine behaviour is not controlled through this export. */
const char *H2Coop4_Version(void) {
    return H2_COOP4_VERSION;
}

static volatile LONG g_shutdown;

/* ---------------- module table (crash records) ----------------
   Module names only (never paths): an address is reported as h2coop4+off,
   halo2+off, mcc+off or a raw value. */
typedef struct {
    const char *name;
    uintptr_t base;
    size_t size;
} H2Module;

static H2Module g_modules[3] = {{"h2coop4", 0, 0}, {"halo2", 0, 0}, {"mcc", 0, 0}};

static size_t h2_image_size(uintptr_t base) {
    IMAGE_DOS_HEADER dos; IMAGE_NT_HEADERS64 nt;
    if(!H2ObsRead(base,&dos,sizeof dos) || dos.e_magic!=IMAGE_DOS_SIGNATURE ||
       dos.e_lfanew<0 || (unsigned)dos.e_lfanew>0x100000 || base>UINTPTR_MAX-(unsigned)dos.e_lfanew ||
       !H2ObsRead(base+(unsigned)dos.e_lfanew,&nt,sizeof nt) || nt.Signature!=IMAGE_NT_SIGNATURE) return 0;
    return nt.OptionalHeader.SizeOfImage;
}

static void h2_set_module(int i, uintptr_t base) {
    g_modules[i].base = base;
    g_modules[i].size = base ? h2_image_size(base) : 0;
}

static int h2_module_of(uintptr_t a) {
    for (int i = 0; i < 3; i++)
        if (g_modules[i].base && a >= g_modules[i].base && a - g_modules[i].base < g_modules[i].size) return i;
    return -1;
}

static void h2_addr_text(char *out, size_t cap, uintptr_t a) {
    int m = h2_module_of(a);
    if (m >= 0)
        snprintf(out, cap, "\"%s+0x%llx\"", g_modules[m].name, (unsigned long long)(a - g_modules[m].base));
    else
        snprintf(out, cap, "\"0x%llx\"", (unsigned long long)a);
}

/* ---------------- crash record ----------------
   First-chance handler: it only records and always lets the exception continue
   to the game's own handlers. Some first-chance faults are handled by the game
   and are harmless; the last one before a log ends is usually the crash. */
static volatile LONG g_exceptions;

static LONG CALLBACK h2_on_exception(EXCEPTION_POINTERS *ep) {
    const EXCEPTION_RECORD *r = ep->ExceptionRecord;
    switch (r->ExceptionCode) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_IN_PAGE_ERROR:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case 0xC0000374u /* heap corruption */:
        break;
    default:
        return EXCEPTION_CONTINUE_SEARCH;
    }
    LONG k = InterlockedIncrement(&g_exceptions);
    if (k > H2_EXCEPTION_LOG_MAX) return EXCEPTION_CONTINUE_SEARCH;
    DWORD keep = GetLastError();
    const CONTEXT *c = ep->ContextRecord;
    char at[48], frames[420];
    size_t fl = 0;
    int nf = 0;
    h2_addr_text(at, sizeof at, (uintptr_t)c->Rip);
    /* return-address candidates: stack words that point into a known module */
    const NT_TIB *tib = (const NT_TIB *)NtCurrentTeb();
    uintptr_t sp = (uintptr_t)c->Rsp, top = (uintptr_t)tib->StackBase;
    frames[fl++] = '[';
    if (sp < (uintptr_t)tib->StackLimit || sp >= top) sp = top; /* not this thread's stack: no scan */
    for (uintptr_t p = sp & ~(uintptr_t)7; p + 8 <= top && p < sp + 0x1000 && nf < 12; p += 8) {
        uintptr_t v=0;
        if(!H2ObsRead(p,&v,sizeof v)) continue;
        if (h2_module_of(v) < 0) continue;
        char one[48];
        h2_addr_text(one, sizeof one, v);
        int w = snprintf(frames + fl, sizeof frames - fl, "%s%s", nf ? "," : "", one);
        if (w < 0 || (size_t)w >= sizeof frames - fl - 2) break;
        fl += (size_t)w;
        nf++;
    }
    frames[fl++] = ']';
    frames[fl] = 0;
    int access = -1;
    unsigned long long fault = 0;
    if ((r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || r->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
        r->NumberParameters >= 2) {
        access = (int)r->ExceptionInformation[0];
        fault = r->ExceptionInformation[1];
    }
    h2_log_event_try("{\"event\":\"exception\",\"n\":%ld,\"code\":\"0x%08lx\",\"at\":%s,\"access\":%d,"
                 "\"fault_addr\":\"0x%llx\",\"thread\":%lu,\"stack_modules\":%s,"
                 "\"rax\":\"0x%llx\",\"rbx\":\"0x%llx\",\"rcx\":\"0x%llx\",\"rdx\":\"0x%llx\","
                 "\"rsi\":\"0x%llx\",\"rdi\":\"0x%llx\",\"r8\":\"0x%llx\",\"r9\":\"0x%llx\"}",
                 k, (unsigned long)r->ExceptionCode, at, access, fault, GetCurrentThreadId(), frames,
                 (unsigned long long)c->Rax, (unsigned long long)c->Rbx, (unsigned long long)c->Rcx,
                 (unsigned long long)c->Rdx, (unsigned long long)c->Rsi, (unsigned long long)c->Rdi,
                 (unsigned long long)c->R8, (unsigned long long)c->R9);
    h2_log_flush_now();
    SetLastError(keep);
    return EXCEPTION_CONTINUE_SEARCH;
}

/* ---------------- system header ---------------- */
typedef LONG(WINAPI *H2_RtlGetVersion)(OSVERSIONINFOW *);

static bool h2_module_sha(HMODULE module, char out[65]) {
    wchar_t path[1024];
    out[0] = 0;
    DWORD n = GetModuleFileNameW(module, path, 1024);
    if (!n || n >= 1024 || !H2HashFile(path, out)) {
        strcpy(out, "unreadable");
        return false;
    }
    return true;
}

/* Hash a loaded halo2.dll while holding a temporary reference, so a concurrent
   unload cannot free the image in the middle of the hash. The reference is
   released immediately: this scaffold does not pin the engine. */
static bool h2_hash_halo2(uintptr_t base, char out[65], size_t *image_size) {
    HMODULE ref = NULL;
    out[0] = 0;
    *image_size = 0;
    if (!GetModuleHandleExW(0, L"halo2.dll", &ref)) {
        strcpy(out, "unreadable");
        return false;
    }
    bool ok = false;
    if ((uintptr_t)ref == base) {
        wchar_t path[1024];
        DWORD n = GetModuleFileNameW((HMODULE)base, path, 1024);
        if (n && n < 1024) ok = H2HashFile(path, out);
        *image_size = h2_image_size(base);
    }
    FreeLibrary(ref);
    if (!ok) strcpy(out, "unreadable");
    return ok;
}

static void h2_system_info(void) {
    OSVERSIONINFOW v;
    memset(&v, 0, sizeof v);
    v.dwOSVersionInfoSize = sizeof v;
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    H2_RtlGetVersion get_version = ntdll ? (H2_RtlGetVersion)(void *)GetProcAddress(ntdll, "RtlGetVersion") : NULL;
    if (get_version) get_version(&v);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    MEMORYSTATUSEX ms;
    memset(&ms, 0, sizeof ms);
    ms.dwLength = sizeof ms;
    GlobalMemoryStatusEx(&ms);
    char self[65], exe[65], proxy[65], halo2[65] = "";
    HMODULE proxy_module=GetModuleHandleW(L"wtsapi32.dll");
    if(proxy_module) h2_module_sha(proxy_module,proxy);else strcpy(proxy,"unavailable");
    if (g_modules[0].base) h2_module_sha((HMODULE)g_modules[0].base, self);
    else strcpy(self, "unreadable");
    h2_module_sha(NULL, exe);
    HMODULE h2 = GetModuleHandleW(L"halo2.dll");
    bool halo2_present = h2 != NULL;
    if (h2) {
        size_t ignored = 0;
        h2_hash_halo2((uintptr_t)h2, halo2, &ignored);
    }
    wchar_t path[1024];
    bool steam = false;
    DWORD n = GetModuleFileNameW(NULL, path, 1024);
    if (n && n < 1024) {
        CharLowerBuffW(path, n);
        steam = wcsstr(path, L"\\steamapps\\") != NULL;
    }
    SYSTEMTIME t;
    GetSystemTime(&t);
    h2_log_event("{\"event\":\"system_info\",\"build\":\"" H2_COOP4_VERSION "\",\"log_format\":%d,"
                 "\"proxy_sha256\":\"%s\",\"mod_sha256\":\"%s\",\"mcc_sha256\":\"%s\",\"mcc_supported\":%s,"
                 "\"halo2_present\":%s,\"halo2_sha256\":\"%s\","
                 "\"windows\":\"%lu.%lu.%lu\",\"cpus\":%lu,\"ram_mb\":%llu,\"steam_install\":%s,"
                 "\"no_eac_arg\":%s,\"utc\":\"%04u-%02u-%02uT%02u:%02u:%02uZ\"}",
                 H2_LOG_FORMAT, proxy, self, exe,
                 (!strcmp(exe,H2_MCC_SHA256) || !strcmp(exe,H2_MCC_CEH2_SHA256)) ? "true" : "false",
                 halo2_present ? "true" : "false", halo2, v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber,
                 si.dwNumberOfProcessors, (unsigned long long)(ms.ullTotalPhys >> 20), steam ? "true" : "false",
                 H2HasNoEacArgument(GetCommandLineW()) ? "true" : "false", t.wYear, t.wMonth, t.wDay, t.wHour,
                 t.wMinute, t.wSecond);
}

/* ---------------- anti-cheat policy ---------------- */
static bool h2_eac_present(void) {
    return GetModuleHandleW(L"EasyAntiCheat_x64.dll") || GetModuleHandleW(L"EasyAntiCheat_EOS.dll");
}

static volatile LONG g_eac_refused;

static void h2_refuse_eac(void) {
    if (InterlockedCompareExchange(&g_eac_refused, 1, 0) == 0) {
        H2M1Revoke();
        h2_log_event("{\"event\":\"refused\",\"reason\":\"eac_present\"}");
        h2_log_flush_now();
    }
}

/* ---------------- halo2.dll notification + state ----------------
   The callback runs under the loader lock, so it only filters BaseDllName,
   appends a fixed-size record to a lock-free ring and signals the worker. */
typedef struct {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
} H2_UNICODE_STRING;

typedef struct {
    ULONG Flags;
    const H2_UNICODE_STRING *FullDllName;
    const H2_UNICODE_STRING *BaseDllName;
    PVOID DllBase;
    ULONG SizeOfImage;
} H2_LDR_DLL_LOADED_NOTIFICATION_DATA;

typedef struct {
    const H2_UNICODE_STRING *FullDllName;
    const H2_UNICODE_STRING *BaseDllName;
    PVOID DllBase;
    ULONG SizeOfImage;
} H2_LDR_DLL_UNLOADED_NOTIFICATION_DATA;

typedef union {
    ULONG Flags;
    H2_LDR_DLL_LOADED_NOTIFICATION_DATA Loaded;
    H2_LDR_DLL_UNLOADED_NOTIFICATION_DATA Unloaded;
} H2_LDR_DLL_NOTIFICATION_DATA;

typedef VOID(NTAPI *H2_LDR_NOTIFY_CALLBACK)(ULONG, const H2_LDR_DLL_NOTIFICATION_DATA *, PVOID);
typedef NTSTATUS(NTAPI *H2_LdrRegisterDllNotification)(ULONG, H2_LDR_NOTIFY_CALLBACK, PVOID, PVOID *);
typedef NTSTATUS(NTAPI *H2_LdrUnregisterDllNotification)(PVOID);

typedef struct {
    uintptr_t base;
    size_t size;
    unsigned reason;
} H2Notify;

static H2Notify g_notify[H2_NOTIFY_SLOTS];
static volatile LONG g_notify_write, g_notify_read;
static HANDLE g_wake;
static PVOID g_notify_cookie;
static bool g_notify_registered;

static bool h2_name_is_halo2(const H2_UNICODE_STRING *name) {
    static const wchar_t want[] = L"halo2.dll";
    if (!name || !name->Buffer || name->Length != 9 * sizeof(wchar_t)) return false;
    for (unsigned i = 0; i < 9; i++) {
        wchar_t c = name->Buffer[i];
        if (c >= L'A' && c <= L'Z') c = (wchar_t)(c + (L'a' - L'A'));
        if (c != want[i]) return false;
    }
    return true;
}

static VOID NTAPI h2_dll_notify(ULONG reason, const H2_LDR_DLL_NOTIFICATION_DATA *data, PVOID context) {
    (void)context;
    if (reason != H2_NOTIFY_LOADED && reason != H2_NOTIFY_UNLOADED) return;
    const H2_UNICODE_STRING *name = reason == H2_NOTIFY_LOADED ? data->Loaded.BaseDllName : data->Unloaded.BaseDllName;
    if (!h2_name_is_halo2(name)) return;
    LONG w = g_notify_write;
    if (w - g_notify_read >= H2_NOTIFY_SLOTS) return; /* ring full: the poll still catches state */
    H2Notify *e = &g_notify[w % H2_NOTIFY_SLOTS];
    e->base = (uintptr_t)(reason == H2_NOTIFY_LOADED ? data->Loaded.DllBase : data->Unloaded.DllBase);
    e->size = (size_t)(reason == H2_NOTIFY_LOADED ? data->Loaded.SizeOfImage : 0);
    e->reason = reason;
    InterlockedExchange(&g_notify_write, w + 1);
    if (g_wake) SetEvent(g_wake);
}

/* ---------------- halo2 state machine ---------------- */
static uintptr_t g_halo2_base;
static size_t g_halo2_size;
static bool g_halo2_verified, g_halo2_terminal;

static void h2_handle_unload(uintptr_t base) {
    if (g_halo2_base != base) return;
    H2M1EngineUnloaded();
    g_halo2_terminal=true;
    bool was_verified = g_halo2_verified;
    size_t size = g_halo2_size;
    g_halo2_base = 0;
    g_halo2_size = 0;
    g_halo2_verified = false;
    h2_set_module(1, 0);
    h2_log_event("{\"event\":\"halo2_unloaded\",\"base\":\"0x%llx\",\"size\":%llu,\"was_verified\":%s}",
                 (unsigned long long)base, (unsigned long long)size, was_verified ? "true" : "false");
}

static void h2_handle_load(uintptr_t base, size_t size) {
    if(g_halo2_terminal) return; /* unexpected unload requires process restart */
    if (g_halo2_base == base) return;
    if (g_halo2_base) {h2_handle_unload(g_halo2_base);return;}
    if (h2_eac_present()) {
        h2_refuse_eac();
        return;
    }
    /* Hold the notified image across hashing, PE inspection and M1 pinning.
       The callback's address alone is not an owning module reference. */
    HMODULE acquire = NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)base, &acquire) ||
        (uintptr_t)acquire != base) {
        if (acquire) FreeLibrary(acquire);
        h2_log_event("{\"event\":\"refused\",\"reason\":\"halo2_acquire_race\"}");
        return;
    }
    g_halo2_base = base;
    size_t hashed_size = 0;
    char sha[65];
    bool hashed = h2_hash_halo2(base, sha, &hashed_size);
    if (!size) size = hashed_size;
    g_halo2_size = size;
    g_halo2_verified = hashed && strcmp(sha, H2_HALO2_SHA256) == 0;
    h2_set_module(1, base);
    H2Mode mode=H2ReadMode();
    if(mode==H2_MODE_OFF) {FreeLibrary(acquire);return;}
    bool coop4 = mode==H2_MODE_COOP4;
    h2_log_event("{\"event\":\"halo2_loaded\",\"base\":\"0x%llx\",\"size\":%llu,\"sha256\":\"%s\","
                 "\"verified\":%s,\"mode\":\"%s\"}",
                 (unsigned long long)base, (unsigned long long)size, sha,
                 g_halo2_verified ? "true" : "false", coop4 ? "coop4" : "observe");
    if (!g_halo2_verified) {
        h2_log_event("{\"event\":\"refused\",\"reason\":\"halo2_engine_not_supported\",\"required\":\"%s\","
                     "\"actual\":\"%s\"}",
                     H2_HALO2_SHA256, sha);
    } else {
        if(!h2_log_ready() || !H2RuntimeAllowed(coop4)) {
            h2_log_event("{\"event\":\"refused\",\"reason\":\"runtime_state_or_log_unavailable\"}");
            FreeLibrary(acquire);return;
        }
        h2_log_event("{\"event\":\"engine_mode\",\"mode\":\"%s\"}", coop4 ? "coop4" : "observe");
        H2M1Install(base, size, coop4);
    }
    FreeLibrary(acquire);
}

static void h2_drain_notifications(void) {
    LONG r = g_notify_read, w = g_notify_write;
    while (r != w) {
        H2Notify e = g_notify[r % H2_NOTIFY_SLOTS];
        if (e.reason == H2_NOTIFY_LOADED) h2_handle_load(e.base, e.size);
        else h2_handle_unload(e.base);
        r++;
        InterlockedExchange(&g_notify_read, r);
    }
}

static void h2_register_notification(void) {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    H2_LdrRegisterDllNotification reg =
        ntdll ? (H2_LdrRegisterDllNotification)(void *)GetProcAddress(ntdll, "LdrRegisterDllNotification") : NULL;
    if (!reg) {
        h2_log_event("{\"event\":\"loader_notify\",\"available\":false,\"fallback\":\"poll_%dms\"}", H2_POLL_MS);
        return;
    }
    NTSTATUS status = reg(0, h2_dll_notify, NULL, &g_notify_cookie);
    if (status < 0) {
        h2_log_event("{\"event\":\"loader_notify\",\"available\":false,\"status\":\"0x%08lx\",\"fallback\":\"poll_%dms\"}",
                     (unsigned long)status, H2_POLL_MS);
        return;
    }
    g_notify_registered = true;
    h2_log_event("{\"event\":\"loader_notify\",\"available\":true,\"poll_fallback_ms\":%d}", H2_POLL_MS);
}

static void h2_unregister_notification(void) {
    if (!g_notify_registered) return;
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    H2_LdrUnregisterDllNotification unreg =
        ntdll ? (H2_LdrUnregisterDllNotification)(void *)GetProcAddress(ntdll, "LdrUnregisterDllNotification") : NULL;
    if (unreg) unreg(g_notify_cookie);
    g_notify_registered = false;
}

/* ---------------- worker ---------------- */
static DWORD WINAPI h2_worker(void *unused) {
    (void)unused;
    if(H2ReadMode()==H2_MODE_OFF) return 0;
    if(!h2_launch_allowed()) {
        OutputDebugStringW(L"H2 Co-op 4: refused anti-cheat launch\n");return 0;
    }
    h2_log_open(H2_LOG_DIR, H2_LOG_PREFIX);
    if(!h2_log_ready()) {
        OutputDebugStringW(L"H2 Co-op 4: refused; asynchronous log unavailable\n");return 0;
    }
    h2_log_event("{\"event\":\"h2coop4_start\",\"version\":\"" H2_COOP4_VERSION "\",\"package_version\":\"" MCC_PACKAGE_VERSION "\",\"pid\":%lu,\"log_format\":%d}",
                 GetCurrentProcessId(), H2_LOG_FORMAT);
    {
        HMODULE self = NULL;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           (LPCWSTR)(void *)h2_worker, &self);
        h2_set_module(0, (uintptr_t)self);
        h2_set_module(2, (uintptr_t)GetModuleHandleW(NULL));
    }
    AddVectoredExceptionHandler(1, h2_on_exception);
    if (!H2HasNoEacArgument(GetCommandLineW())) {
        h2_log_event("{\"event\":\"refused\",\"reason\":\"anti_cheat_enabled_launch\",\"hint\":\"launch MCC with anti-cheat off (-no-eac)\"}");
        h2_log_flush_now();
        return 0;
    }
    if (h2_eac_present()) {
        h2_refuse_eac();
        return 0;
    }

    g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    h2_register_notification();
    h2_drain_notifications();

    /* An already-loaded halo2.dll is picked up here; normally the notification
       (or the poll below) sees it later. */
    HMODULE h = GetModuleHandleW(L"halo2.dll");
    if (h) h2_handle_load((uintptr_t)h, h2_image_size((uintptr_t)h));

    h2_system_info();

    while (!g_shutdown) {
        if (g_wake) WaitForSingleObject(g_wake, H2_POLL_MS);
        else Sleep(H2_POLL_MS);
        h2_drain_notifications();
        /* Polling fallback: LdrRegisterDllNotification is undocumented, and
           this also covers a module that was loaded before the worker ran. */
        HMODULE now = GetModuleHandleW(L"halo2.dll");
        if (!g_halo2_terminal && now && (uintptr_t)now != g_halo2_base) h2_handle_load((uintptr_t)now, h2_image_size((uintptr_t)now));
        else if (!now && g_halo2_base) h2_handle_unload(g_halo2_base);
        H2M1Poll();
        if (h2_eac_present()) {
            h2_refuse_eac();
            h2_unregister_notification();
            break;
        }
    }
    h2_log_flush_now();
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        HANDLE thread = CreateThread(NULL, 0, h2_worker, NULL, 0, NULL);
        if (thread) CloseHandle(thread);
    } else if (reason == DLL_PROCESS_DETACH) {
        InterlockedExchange(&g_shutdown, 1);
        H2M1Stop();
        /* a log without this line ended in a crash or a forced kill */
        h2_log_event_try("{\"event\":\"process_exit\",\"exceptions_seen\":%ld,\"process_terminating\":%s}",
                     g_exceptions, reserved ? "true" : "false");
        h2_log_flush_now();
    }
    return TRUE;
}


